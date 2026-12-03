#include "history_tools.h"
#include <algorithm>
#include <cwchar>
#include <shlobj.h>
#include <shobjidl.h>

namespace {
constexpr std::wstring_view Header = L"VYRIZ-OCR-1\n";
constexpr std::size_t IndexLimit = 1000, TextLimit = 2048, PathLimit = 1024;
constexpr DWORD FileLimit = 7 * 1024 * 1024;

bool ValidPath(std::wstring_view path) {
    return !path.empty() && path.size() <= PathLimit &&
        path.find_first_of(L"\r\n\t") == path.npos && path.find(L'\0') == path.npos;
}
}

bool ReadCapture(const std::wstring& path, CaptureStamp& stamp) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
    stamp = {info.ftLastWriteTime, info.ftCreationTime,
             (std::uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow};
    return true;
}

std::wstring SearchText(std::wstring_view value) {
    std::wstring text;
    for (const auto ch : value) {
        if (ch <= L' ' || ch == L'\u00a0') {
            if (!text.empty() && text.back() != L' ') text += L' ';
        } else text += ch;
    }
    if (!text.empty() && text.back() == L' ') text.pop_back();
    if (!text.empty()) CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

bool CaptureTextIndex::PathLess::operator()(const std::wstring& a, const std::wstring& b) const {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
}

void CaptureTextIndex::load(std::wstring path) {
    path_ = std::move(path);
    if (path_.empty()) return;
    const auto file = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const auto size = GetFileSize(file, nullptr);
    std::wstring data;
    if (size <= FileLimit && size % sizeof(wchar_t) == 0) {
        data.resize(size / sizeof(wchar_t));
        DWORD bytes = 0;
        if (!ReadFile(file, data.data(), size, &bytes, nullptr) || bytes != size) data.clear();
    }
    CloseHandle(file);
    if (data.compare(0, Header.size(), Header) != 0) return;
    for (auto start = Header.size(); start < data.size() && entries_.size() < IndexLimit;) {
        const auto end = data.find(L'\n', start);
        if (end == data.npos) break;
        std::wstring_view row(data.data() + start, end - start);
        start = end + 1;
        const auto first = row.find(L'\t');
        if (first == row.npos) continue;
        const auto second = row.find(L'\t', first + 1);
        if (second == row.npos) continue;
        const auto name = row.substr(first + 1, second - first - 1);
        const auto text = row.substr(second + 1);
        if (!ValidPath(name) || text.size() > TextLimit || text.find(L'\0') != text.npos) continue;
        CaptureStamp stamp;
        unsigned long long bytes = 0;
        const auto token = std::wstring(row.substr(0, first));
        if (token.size() > 80 ||
            std::swscanf(token.c_str(), L"%lu,%lu,%lu,%lu,%llu",
                          &stamp.modified.dwHighDateTime, &stamp.modified.dwLowDateTime,
                          &stamp.created.dwHighDateTime, &stamp.created.dwLowDateTime, &bytes) != 5) continue;
        stamp.bytes = bytes;
        entries_.insert_or_assign(std::wstring(name), Item{stamp, std::wstring(text), ++sequence_});
    }
}

bool CaptureTextIndex::flush() {
    if (!dirty_) return true;
    if (path_.empty()) return false;
    using Record = std::pair<const std::wstring, Item>;
    std::vector<const Record*> ordered;
    for (const auto& entry : entries_) ordered.push_back(&entry);
    std::sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) { return a->second.sequence < b->second.sequence; });
    std::wstring data(Header);
    for (const auto* entry : ordered) {
        const auto& stamp = entry->second.stamp;
        data += std::to_wstring(stamp.modified.dwHighDateTime) + L"," + std::to_wstring(stamp.modified.dwLowDateTime) +
            L"," + std::to_wstring(stamp.created.dwHighDateTime) + L"," + std::to_wstring(stamp.created.dwLowDateTime) +
            L"," + std::to_wstring(stamp.bytes) + L"\t" + entry->first + L"\t" + entry->second.text + L"\n";
    }
    const auto temporary = path_ + L".tmp";
    const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto size = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    DWORD written = 0;
    const bool saved = WriteFile(file, data.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    if (saved && MoveFileExW(temporary.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        dirty_ = false;
        return true;
    }
    DeleteFileW(temporary.c_str());
    return false;
}

bool CaptureTextIndex::contains(const CaptureEntry& entry, std::wstring_view query) const {
    const auto found = entries_.find(entry.path);
    return found != entries_.end() && found->second.stamp == entry.stamp &&
           found->second.text.find(query) != std::wstring::npos;
}

void CaptureTextIndex::remember(const CaptureEntry& entry, std::wstring_view text) {
    if (!ValidPath(entry.path)) return;
    auto normalized = SearchText(text.substr(0, TextLimit));
    entries_.insert_or_assign(entry.path, Item{entry.stamp, std::move(normalized), ++sequence_});
    if (entries_.size() > IndexLimit) {
        const auto oldest = std::min_element(entries_.begin(), entries_.end(), [](const auto& a, const auto& b) {
            return a.second.sequence < b.second.sequence;
        });
        entries_.erase(oldest);
    }
    dirty_ = true;
}

void CaptureTextIndex::forget(const std::wstring& path) { if (entries_.erase(path)) dirty_ = true; }

bool CaptureTextIndex::clear() {
    if (path_.empty()) return false;
    const auto temporary = path_ + L".tmp";
    if (!DeleteFileW(temporary.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    if (!DeleteFileW(path_.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    entries_.clear();
    dirty_ = false;
    return true;
}

bool CanRecycleCapture(const std::wstring& path) {
    // Only offer the Windows Recycle Bin on fixed local drive paths.
    if (path.size() < 4 || path[1] != L':' || path[2] != L'\\') return false;
    const auto root = path.substr(0, 3);
    return GetDriveTypeW(root.c_str()) == DRIVE_FIXED;
}

std::vector<std::wstring> RecycleCaptures(HWND owner, const std::vector<CaptureEntry>& entries) {
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return {};
    IFileOperation* operation = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileOperation, reinterpret_cast<void**>(&operation)))) {
        if (SUCCEEDED(initialized)) CoUninitialize();
        return {};
    }
    operation->SetOwnerWindow(owner);
    std::vector<std::wstring> queued;
    if (SUCCEEDED(operation->SetOperationFlags(FOFX_RECYCLEONDELETE | FOF_ALLOWUNDO | FOF_WANTNUKEWARNING))) {
        for (const auto& entry : entries) {
            CaptureStamp now;
            if (!CanRecycleCapture(entry.path) || !ReadCapture(entry.path, now) || !(now == entry.stamp)) continue;
            IShellItem* item = nullptr;
            if (FAILED(SHCreateItemFromParsingName(entry.path.c_str(), nullptr, IID_IShellItem,
                                                   reinterpret_cast<void**>(&item)))) continue;
            if (SUCCEEDED(operation->DeleteItem(item, nullptr))) queued.push_back(entry.path);
            item->Release();
        }
        if (!queued.empty()) operation->PerformOperations();
    }
    operation->Release();
    if (SUCCEEDED(initialized)) CoUninitialize();
    queued.erase(std::remove_if(queued.begin(), queued.end(), [](const auto& path) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        const auto error = GetLastError();
        return error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND;
    }), queued.end());
    return queued;
}
