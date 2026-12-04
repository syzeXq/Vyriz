#include "save_recovery.h"

#include <objbase.h>
#include <algorithm>
#include <array>
#include <cwchar>

namespace {
constexpr std::uint32_t Magic = 0x31535256; // VRS1
constexpr std::uint32_t FieldLimit = 32768;
constexpr std::uint64_t PixelLimit = 48ull * 1024 * 1024;

struct Header {
    std::uint32_t magic, width, height, format, quality, error;
    std::uint32_t lengths[4];
};

static_assert(sizeof(Header) == 40);
static_assert(sizeof(wchar_t) == 2);

bool Transfer(HANDLE file, void* data, DWORD bytes, bool write) {
    DWORD moved = 0;
    return (write ? WriteFile(file, data, bytes, &moved, nullptr)
                  : ReadFile(file, data, bytes, &moved, nullptr)) && moved == bytes;
}

bool SafeFilename(const std::wstring& name) {
    return !name.empty() && name != L"." && name != L".." && name.find_first_of(L"<>:\"/\\|?*") == name.npos &&
        std::none_of(name.begin(), name.end(), [](wchar_t ch) { return ch < 32; });
}

bool ReadHeader(HANDLE file, Header& header, RecoverySave* record) {
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || !Transfer(file, &header, sizeof(header), false) ||
        header.magic != Magic || header.format >= static_cast<unsigned>(ImageFormat::Count) ||
        header.quality < 1 || header.quality > 100 || !header.width || !header.height) return false;
    const auto pixels = std::uint64_t(header.width) * header.height;
    if (pixels > PixelLimit) return false;
    std::uint64_t fields = 0;
    for (const auto size : header.lengths) {
        if (size > FieldLimit) return false;
        fields += size * sizeof(wchar_t);
    }
    const auto bytes = sizeof(header) + fields + pixels * 4;
    if (length.QuadPart < 0 || static_cast<std::uint64_t>(length.QuadPart) != bytes) return false;
    if (!record) {
        LARGE_INTEGER offset{};
        offset.QuadPart = fields;
        return SetFilePointerEx(file, offset, nullptr, FILE_CURRENT) != FALSE;
    }
    const std::array<std::wstring*, 4> strings{&record->name, &record->folder, &record->path, &record->application};
    for (std::size_t i = 0; i < strings.size(); ++i) {
        auto& text = *strings[i];
        text.resize(header.lengths[i]);
        if (!Transfer(file, text.data(), static_cast<DWORD>(text.size() * sizeof(wchar_t)), false) ||
            text.find(L'\0') != text.npos) return false;
    }
    if (!SafeFilename(record->name)) return false;
    record->error = header.error;
    record->bytes = bytes;
    record->options = {static_cast<ImageFormat>(header.format), static_cast<int>(header.quality)};
    return true;
}

HANDLE OpenRecovery(const std::wstring& file) {
    return CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}

bool RecoveryName(const std::wstring& name, const wchar_t* extension) {
    if (name.size() != 43 || name.compare(0, 5, L"save-") != 0 || name.compare(37, 6, extension) != 0) return false;
    constexpr wchar_t hex[] = L"0123456789ABCDEFabcdef";
    return name.substr(5, 32).find_first_not_of(hex) == name.npos;
}
}

bool WriteRecoverySave(const std::wstring& directory, RecoverySave& record, const Image& image) {
    if (directory.empty() || !image || image.bytes() > PixelLimit * 4 || !SafeFilename(record.name) || !EnsureFolder(directory))
        return false;
    const std::array<const std::wstring*, 4> fields{&record.name, &record.folder, &record.path, &record.application};
    Header header{Magic, static_cast<std::uint32_t>(image.width), static_cast<std::uint32_t>(image.height),
                  static_cast<std::uint32_t>(record.options.format), static_cast<std::uint32_t>(record.options.jpegQuality),
                  record.error, {}};
    std::uint64_t bytes = sizeof(header) + image.bytes();
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (fields[i]->size() > FieldLimit) return false;
        header.lengths[i] = static_cast<std::uint32_t>(fields[i]->size());
        bytes += fields[i]->size() * sizeof(wchar_t);
    }
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return false;
    wchar_t guid[40]{};
    if (!StringFromGUID2(id, guid, std::size(guid))) return false;
    std::wstring stem = L"save-";
    for (const auto character : guid) {
        if (!character) break;
        if (character != L'{' && character != L'}' && character != L'-') stem += character;
    }
    const auto destination = JoinPath(directory, stem + L".vsave");
    const auto partial = JoinPath(directory, stem + L".vpart");
    const auto file = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    bool written = Transfer(file, &header, sizeof(header), true);
    for (const auto field : fields)
        written = written && Transfer(file, const_cast<wchar_t*>(field->data()), static_cast<DWORD>(field->size() * sizeof(wchar_t)), true);
    written = written && Transfer(file, image.pixels, static_cast<DWORD>(image.bytes()), true) && FlushFileBuffers(file);
    CloseHandle(file);
    if (!written || !MoveFileExW(partial.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(partial.c_str());
        return false;
    }
    record.file = destination;
    record.bytes = bytes;
    return true;
}

std::vector<RecoverySave> ReadRecoverySaves(const std::wstring& directory) {
    std::vector<RecoverySave> result;
    if (directory.empty()) return result;
    struct Entry { RecoverySave record; FILETIME time; };
    std::vector<Entry> entries;
    WIN32_FIND_DATAW data{};
    const auto find = FindFirstFileW(JoinPath(directory, L"save-*").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return result;
    do {
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const auto name = std::wstring(data.cFileName);
        const auto path = JoinPath(directory, name);
        if (RecoveryName(name, L".vpart")) {
            DeleteFileW(path.c_str());
            continue;
        }
        if (!RecoveryName(name, L".vsave")) continue;
        const auto file = OpenRecovery(path);
        if (file == INVALID_HANDLE_VALUE) continue;
        Header header{};
        RecoverySave record;
        const bool valid = ReadHeader(file, header, &record);
        CloseHandle(file);
        if (valid) {
            record.file = path;
            entries.push_back({std::move(record), data.ftLastWriteTime});
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        const int time = CompareFileTime(&a.time, &b.time);
        return time < 0 || (!time && a.record.file < b.record.file);
    });
    for (auto& entry : entries) result.push_back(std::move(entry.record));
    return result;
}

Image LoadRecoveryImage(const std::wstring& path) {
    const auto file = OpenRecovery(path);
    if (file == INVALID_HANDLE_VALUE) return {};
    Header header{};
    Image image;
    if (ReadHeader(file, header, nullptr)) {
        image = Image::Allocate(static_cast<int>(header.width), static_cast<int>(header.height));
        if (image && !Transfer(file, image.pixels, static_cast<DWORD>(image.bytes()), false)) image = {};
    }
    CloseHandle(file);
    return image;
}

bool DeleteRecoverySave(const std::wstring& path) {
    return path.empty() || DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND ||
        GetLastError() == ERROR_PATH_NOT_FOUND;
}
