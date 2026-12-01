#include "updater.h"
#include "image.h"

#include <winhttp.h>
#include <bcrypt.h>
#include <objbase.h>
#include <process.h>
#include <algorithm>
#include <charconv>
#include <cstring>
#include <set>
#include <string_view>

namespace {
constexpr wchar_t Server[] = L"github.com";
constexpr wchar_t Releases[] = L"/syzeXq/Vyriz/releases/";
constexpr wchar_t UpdateMutex[] = L"Local\\Vyriz.Update.1";
constexpr wchar_t StageName[] = L".vyriz-update";
constexpr wchar_t Identity[] = L"vyriz-stage-1";
constexpr wchar_t ManifestName[] = L"manifest.txt";
constexpr DWORD MetadataLimit = 48 * 1024, FileLimit = 32 * 1024 * 1024;
constexpr DWORD PackageLimit = 96 * 1024 * 1024;
constexpr std::size_t MaxFiles = 48;
#ifdef _WIN64
constexpr char Architecture[] = "x64";
#else
constexpr char Architecture[] = "x86";
#endif

struct Handle {
    HANDLE value;
    explicit Handle(HANDLE handle = nullptr) : value(handle) {}
    ~Handle() { if (*this) CloseHandle(value); }
    explicit operator bool() const { return value && value != INVALID_HANDLE_VALUE; }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

struct Internet {
    HINTERNET value;
    ~Internet() { if (value) WinHttpCloseHandle(value); }
    explicit operator bool() const { return value != nullptr; }
};

struct Locations {
    std::wstring exe, folder, stage;
    explicit Locations(std::wstring target) : exe(std::move(target)) {
        const auto slash = exe.find_last_of(L"\\/");
        if (slash != exe.npos) {
            folder = exe.substr(0, slash + 1);
            stage = JoinPath(folder, StageName);
        }
    }
    std::wstring item(const wchar_t* name) const { return JoinPath(stage, name); }
    std::wstring indexed(std::size_t index, const wchar_t* ext) const {
        return JoinPath(stage, std::to_wstring(index) + ext);
    }
    std::wstring destination(const UpdateFile& file) const {
        return file.path == L"@app" ? exe : JoinPath(folder, file.path);
    }
};

std::wstring Executable() {
    std::wstring name(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!n || n >= name.size()) return {};
    name.resize(n);
    return name;
}

std::wstring Wide(std::string_view bytes) {
    if (bytes.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0);
    if (!size) return {};
    std::wstring decoded(size, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), decoded.data(), size)) return {};
    return decoded;
}

std::string ReadSmall(const std::wstring& path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file) return {};
    const auto size = GetFileSize(file.value, nullptr);
    if (!size || size > MetadataLimit) return {};
    std::string data(size, '\0');
    DWORD got = 0;
    if (!ReadFile(file.value, data.data(), size, &got, nullptr) || got != size) return {};
    return data;
}

bool WriteSmall(const std::wstring& path, const std::string& content) {
    Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_FLAG_WRITE_THROUGH, nullptr));
    DWORD written = 0;
    const auto size = static_cast<DWORD>(content.size());
    return file && WriteFile(file.value, content.data(), size, &written, nullptr) &&
        written == size && FlushFileBuffers(file.value);
}

bool Version(std::string_view text, std::array<unsigned, 3>& version) {
    const char* first = text.data();
    const char* end = first + text.size();
    for (std::size_t index = 0; index < version.size(); ++index) {
        const auto number = std::from_chars(first, end, version[index]);
        if (number.ec != std::errc{} || version[index] > 65535 ||
            (number.ptr - first > 1 && *first == '0')) return false;
        if (index + 1 == version.size()) return number.ptr == end;
        if (number.ptr == end || *number.ptr != '.') return false;
        first = number.ptr + 1;
    }
    return false;
}

bool SafeName(std::string_view name) {
    if (name.empty() || name.size() > 80 || name.back() == '.') return false;
    for (unsigned char c : name)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              c == '.' || c == '-' || c == '_')) return false;
    std::string first(name.substr(0, name.find('.')));
    for (char& c : first) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (first == "CON" || first == "PRN" || first == "AUX" || first == "NUL" ||
        (first.size() == 4 && (first.rfind("COM", 0) == 0 || first.rfind("LPT", 0) == 0) &&
          first.back() >= '0' && first.back() <= '9')) return false;
    return true;
}

bool ManagedPath(std::string_view path, std::string_view arch) {
    if (path == "@app" || path == (arch == "x64" ? "recorder-x64.exe" : "recorder-x86.exe")) return true;
    if (path.rfind("Vyriz-files/", 0) != 0 || path.size() > 180) return false;
    std::size_t start = 0;
    for (;;) {
        const auto end = path.find('/', start);
        if (!SafeName(path.substr(start, end == path.npos ? end : end - start))) return false;
        if (end == path.npos) return true;
        start = end + 1;
    }
}

bool Digest(std::string_view hex, std::array<unsigned char, 32>& bytes) {
    if (hex.size() != bytes.size() * 2) return false;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        unsigned value = 0;
        const char* first = hex.data() + i * 2;
        const auto parsed = std::from_chars(first, first + 2, value, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != first + 2) return false;
        bytes[i] = static_cast<unsigned char>(value);
    }
    return true;
}

struct CaseInsensitive {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

bool Parse(const std::string& text, UpdateRelease& release) {
    if (text.empty() || text.size() > MetadataLimit || text.find('\0') != text.npos) return false;
    std::string_view lines(text), line;
    const auto get = [&]() {
        if (lines.empty()) return false;
        const auto end = lines.find('\n');
        line = lines.substr(0, end);
        lines.remove_prefix(end == lines.npos ? lines.size() : end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        return true;
    };
    if (!get() || line != "VYRIZ-UPDATE-1" || !get()) return false;
    std::array<unsigned, 3> parsed{};
    if (!Version(line, parsed)) return false;
    release.version = Wide(line);
    std::set<std::wstring, CaseInsensitive> destinations, assets;
    std::uint64_t bytes = 0;
    bool separated = false;
    while (get()) {
        if (line.empty()) { separated = true; break; }
        const auto field = [&]() {
            line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
            const auto end = line.find_first_of(" \t");
            const auto word = line.substr(0, end);
            line.remove_prefix(word.size());
            return word;
        };
        const auto arch = field(), path = field(), asset = field(), sizeText = field(), hash = field();
        DWORD size = 0;
        if (!field().empty() || (arch != "x86" && arch != "x64") || !ManagedPath(path, arch) || !SafeName(asset))
            return false;
        const auto end = sizeText.data() + sizeText.size();
        const auto number = std::from_chars(sizeText.data(), end, size);
        if (number.ec != std::errc{} || number.ptr != end || !size || size > FileLimit) return false;
        UpdateFile file{Wide(path), Wide(asset), size, {}};
        if (!Digest(hash, file.digest)) return false;
        if (arch != Architecture) continue;
        std::replace(file.path.begin(), file.path.end(), L'/', L'\\');
        bytes += size;
        if (release.files.size() >= MaxFiles || bytes > PackageLimit ||
            !destinations.insert(file.path).second || !assets.insert(file.asset).second) return false;
        release.files.push_back(std::move(file));
    }
    if (!separated || destinations.count(L"@app") != 1) return false;
    for (const auto& file : release.files) {
        for (auto end = file.path.find(L'\\'); end != file.path.npos; end = file.path.find(L'\\', end + 1)) {
            if (destinations.count(file.path.substr(0, end))) return false;
        }
    }
    std::stable_partition(release.files.begin(), release.files.end(), [](const auto& file) { return file.path != L"@app"; });
    while (get()) {
        const auto decoded = Wide(line);
        if (decoded.empty() && !line.empty()) return false;
        release.notes += decoded + L"\r\n";
    }
    release.manifest = text;
    return true;
}

class Hash {
public:
    ~Hash() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    bool open() {
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
        DWORD len = 0, used = 0;
        if (BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&len), sizeof(len), &used, 0) < 0 ||
            !len || len > 65536) return false;
        memory_.resize(len);
        return BCryptCreateHash(algorithm_, &hash_, memory_.data(), len, nullptr, 0, 0) >= 0;
    }
    bool add(unsigned char* data, DWORD size) { return BCryptHashData(hash_, data, size, 0) >= 0; }
    bool matches(const std::array<unsigned char, 32>& value) {
        std::array<unsigned char, 32> sum{};
        return BCryptFinishHash(hash_, sum.data(), static_cast<ULONG>(sum.size()), 0) >= 0 && sum == value;
    }
private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    std::vector<unsigned char> memory_;
};

bool Matches(const std::wstring& path, const UpdateFile& entry) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    DWORD high = 0;
    if (!file || GetFileSize(file.value, &high) != entry.size || high) return false;
    Hash hash;
    if (!hash.open()) return false;
    std::array<unsigned char, 32768> data{};
    for (;;) {
        DWORD count = 0;
        if (!ReadFile(file.value, data.data(), static_cast<DWORD>(data.size()), &count, nullptr)) return false;
        if (!count) return hash.matches(entry.digest);
        if (!hash.add(data.data(), count)) return false;
    }
}

template<class Sink>
bool Fetch(const std::wstring& path, DWORD limit, const std::atomic<bool>& cancelled, Sink sink) {
    Internet session{WinHttpOpen(L"Vyriz updater/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0)};
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    if (!session || !WinHttpSetTimeouts(session.value, 5000, 6000, 8000, 8000) ||
        !WinHttpSetOption(session.value, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) return false;
    Internet connection{WinHttpConnect(session.value, Server, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection) return false;
    Internet request{WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!request || !WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)) ||
        cancelled || !WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                         WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr)) return false;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) || status != 200) return false;
    const auto deadline = GetTickCount64() + 150000;
    DWORD total = 0;
    std::array<unsigned char, 32768> data{};
    while (!cancelled && GetTickCount64() < deadline) {
        DWORD count = 0;
        if (!WinHttpReadData(request.value, data.data(), static_cast<DWORD>(data.size()), &count)) return false;
        if (!count) return true;
        if (count > limit - total || !sink(data.data(), count)) return false;
        total += count;
    }
    return false;
}

bool PlainDirectory(const std::wstring& path) {
    const auto attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool OwnStage(const Locations& loc) {
    return !loc.folder.empty() && PlainDirectory(loc.stage) &&
        ReadSmall(loc.item(Identity)) == "Vyriz update workspace\n";
}

bool Exists(const std::wstring& file) { return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES; }

void Clean(const Locations& loc, bool worker = false) {
    if (!OwnStage(loc) || Exists(loc.item(L"journal"))) return;
    for (std::size_t i = 0; i < MaxFiles; ++i) {
        DeleteFileW(loc.indexed(i, L".bin").c_str());
        DeleteFileW(loc.indexed(i, L".bak").c_str());
    }
    for (const auto* name : {ManifestName, L"plan.tmp", L"restore.tmp"}) DeleteFileW(loc.item(name).c_str());
    if (worker || (Exists(loc.item(L"worker.exe")) && !DeleteFileW(loc.item(L"worker.exe").c_str()))) return;
    DeleteFileW(loc.item(Identity).c_str());
    if (!RemoveDirectoryW(loc.stage.c_str())) WriteSmall(loc.item(Identity), "Vyriz update workspace\n");
}

bool SafeTarget(const Locations& loc, const UpdateFile& file, bool makeDirectories) {
    if (file.path != L"@app") {
        for (auto end = file.path.find(L'\\'); end != file.path.npos; end = file.path.find(L'\\', end + 1)) {
            const auto dir = JoinPath(loc.folder, file.path.substr(0, end));
            const auto kind = GetFileAttributesW(dir.c_str());
            if (kind == INVALID_FILE_ATTRIBUTES) {
                const auto error = GetLastError();
                if (error != ERROR_PATH_NOT_FOUND && error != ERROR_FILE_NOT_FOUND) return false;
                if (!makeDirectories) return true;
                if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
            }
            if (!PlainDirectory(dir)) return false;
        }
    }
    const auto path = loc.destination(file);
    if (file.path != L"@app" && CompareStringOrdinal(loc.exe.c_str(), -1, path.c_str(), -1, TRUE) == CSTR_EQUAL)
        return false;
    const auto kind = GetFileAttributesW(path.c_str());
    if (kind == INVALID_FILE_ATTRIBUTES) {
        const auto error = GetLastError();
        return file.path != L"@app" && (error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND);
    }
    return !(kind & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

void Fail(UpdateTask& task, const wchar_t* reason) {
    task.error = reason;
    task.state = UpdateState::Failed;
}

void Check(UpdateTask& task) {
    std::string data;
    if (!Fetch(std::wstring(Releases) + L"latest/download/Vyriz-update.txt", MetadataLimit, task.cancelled,
               [&](unsigned char* chunk, DWORD n) { data.append(reinterpret_cast<const char*>(chunk), n); return true; }) ||
        !Parse(data, task.release)) {
        Fail(task, L"Could not check for updates. Try again later.");
        return;
    }
    std::array<unsigned, 3> online{}, current{};
    Version(std::string(task.release.version.begin(), task.release.version.end()), online);
    const std::wstring local = VyrizVersion;
    Version(std::string(local.begin(), local.end()), current);
    task.state = online > current ? UpdateState::Available : UpdateState::Current;
}

void Download(UpdateTask& task) {
    const Locations loc(Executable());
    Clean(loc);
    if (loc.folder.empty() || !CreateDirectoryW(loc.stage.c_str(), nullptr)) {
        Fail(task, L"Could not create an update folder beside Vyriz. Check that the folder is writable.");
        return;
    }
    if (!WriteSmall(loc.item(Identity), "Vyriz update workspace\n")) {
        DeleteFileW(loc.item(Identity).c_str());
        RemoveDirectoryW(loc.stage.c_str());
        Fail(task, L"Could not create an update folder beside Vyriz. Check that the folder is writable.");
        return;
    }
    const auto& files = task.release.files;
    const auto abort = [&](const wchar_t* message) { Clean(loc); Fail(task, message); };
    std::vector<std::size_t> changed;
    DWORD total = 0, downloaded = 0;
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (!SafeTarget(loc, files[i], false)) {
            abort(L"An update path is unavailable or unsafe.");
            return;
        }
        if (!Matches(loc.destination(files[i]), files[i])) {
            changed.push_back(i);
            total += files[i].size;
        }
    }
    const auto prefix = std::wstring(Releases) + L"download/v" + task.release.version + L"/";
    for (const auto i : changed) {
        const auto& item = files[i];
        bool good = false;
        {
            Handle file(CreateFileW(loc.indexed(i, L".bin").c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_NEW, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
            Hash hash;
            DWORD count = 0;
            good = file && hash.open() && Fetch(prefix + item.asset, item.size, task.cancelled,
                [&](unsigned char* bytes, DWORD n) {
                    DWORD written = 0;
                    if (!hash.add(bytes, n) || !WriteFile(file.value, bytes, n, &written, nullptr) || written != n)
                        return false;
                    count += n;
                    task.progress = static_cast<unsigned>(std::uint64_t(downloaded + count) * 100 / total);
                    return true;
                }) && count == item.size && hash.matches(item.digest) && FlushFileBuffers(file.value);
        }
        if (!good) {
            abort(L"The update could not be downloaded and verified.");
            return;
        }
        downloaded += item.size;
    }
    if (task.cancelled || !WriteSmall(loc.item(ManifestName), task.release.manifest)) {
        abort(L"The update could not be prepared.");
        return;
    }
    task.progress = 100;
    task.state = UpdateState::Ready;
}

using Work = void (*)(UpdateTask&);
struct Job {
    std::shared_ptr<UpdateTask> task;
    Work work;
};

unsigned __stdcall UpdateThread(void* raw) {
    std::unique_ptr<Job> job(static_cast<Job*>(raw));
    job->work(*job->task);
    return 0;
}

std::shared_ptr<UpdateTask> Run(Work work, const UpdateRelease* release = nullptr) {
    auto task = std::make_shared<UpdateTask>();
    if (release) task->release = *release;
    auto* job = new Job{task, work};
    Handle thread(reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, UpdateThread, job, 0, nullptr)));
    if (!thread) {
        delete job;
        Fail(*task, L"Could not start the update check.");
    }
    return task;
}

std::wstring SignalName() {
    GUID token{};
    wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&token)) || !StringFromGUID2(token, text, 40)) return {};
    return std::wstring(L"Local\\Vyriz.Update.") + text;
}

bool ValidSignal(const wchar_t* name) {
    const std::wstring value(name ? name : L"");
    return value.size() == 57 && value.rfind(L"Local\\Vyriz.Update.{", 0) == 0 && value.back() == L'}' &&
        value.find_first_not_of(L"0123456789ABCDEFabcdef-", 20) == value.size() - 1;
}

std::wstring Quote(const std::wstring& text) { return L"\"" + text + L"\""; }

HANDLE Launch(const std::wstring& exe, const std::wstring& args, const std::wstring& folder) {
    std::wstring command = Quote(exe) + L" " + args;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.c_str(), &startup, &process)) return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
}

bool LaunchWorker(const Locations& loc, bool recover) {
    if (!OwnStage(loc)) return false;
    const auto worker = loc.item(L"worker.exe");
    if (!recover && !CopyFileW(loc.exe.c_str(), worker.c_str(), TRUE)) return false;
    const auto signal = SignalName();
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, signal.c_str()));
    if (signal.empty() || !ready || GetLastError() == ERROR_ALREADY_EXISTS) return false;
    const auto args = std::wstring(recover ? L"--vyriz-recover " : L"--vyriz-install ") +
        Quote(loc.exe) + L" " + std::to_wstring(GetCurrentProcessId()) + L" " + Quote(signal);
    Handle child(Launch(worker, args, loc.folder));
    if (!child) return false;
    const HANDLE events[]{ready.value, child.value};
    if (WaitForMultipleObjects(2, events, FALSE, 3500) == WAIT_OBJECT_0) return true;
    TerminateProcess(child.value, 1);
    WaitForSingleObject(child.value, 1500);
    return false;
}

bool WriteJournal(const Locations& loc, const std::string& plan) {
    const auto temp = loc.item(L"plan.tmp");
    return WriteSmall(temp, plan) &&
        MoveFileExW(temp.c_str(), loc.item(L"journal").c_str(), MOVEFILE_WRITE_THROUGH);
}

bool ValidJournal(const std::string& plan, const UpdateRelease& release) {
    return plan.size() == release.files.size() && plan.find_first_not_of("-NR") == std::string::npos;
}

bool BackupFile(const std::wstring& target, const std::wstring& backup) {
    if (!CopyFileW(target.c_str(), backup.c_str(), TRUE)) return false;
    Handle file(CreateFileW(backup.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    return file && FlushFileBuffers(file.value);
}

bool Apply(const Locations& loc, const UpdateRelease& release) {
    std::string plan(release.files.size(), '-');
    for (std::size_t i = 0; i < release.files.size(); ++i) {
        const auto& item = release.files[i];
        const auto path = loc.destination(item);
        if (!SafeTarget(loc, item, false)) return false;
        if (Matches(path, item)) continue;
        if (!Matches(loc.indexed(i, L".bin"), item) || !SafeTarget(loc, item, true)) return false;
        plan[i] = Exists(path) ? 'R' : 'N';
        if (plan[i] == 'R' && !BackupFile(path, loc.indexed(i, L".bak"))) return false;
    }
    if (!WriteJournal(loc, plan)) return false;
    for (std::size_t i = 0; i < plan.size(); ++i) {
        if (plan[i] == '-') continue;
        const auto& item = release.files[i];
        if (!SafeTarget(loc, item, false) ||
            !MoveFileExW(loc.indexed(i, L".bin").c_str(), loc.destination(item).c_str(),
                         (plan[i] == 'R' ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) return false;
    }
    return true;
}

bool Rollback(const Locations& loc, const UpdateRelease& release) {
    const auto journal = loc.item(L"journal");
    if (!Exists(journal)) return true;
    const auto plan = ReadSmall(journal);
    if (!ValidJournal(plan, release)) return false;
    bool restored = true;
    for (std::size_t i = plan.size(); i-- > 0;) {
        if (plan[i] == '-') continue;
        const auto& item = release.files[i];
        const auto target = loc.destination(item);
        if (!SafeTarget(loc, item, false)) { restored = false; continue; }
        // A staged file that still exists was never moved into place.
        if (Exists(loc.indexed(i, L".bin"))) continue;
        if (plan[i] == 'N') {
            if (Exists(target) && (!Matches(target, item) || !DeleteFileW(target.c_str()))) restored = false;
        } else {
            const auto temp = loc.item(L"restore.tmp");
            DeleteFileW(temp.c_str());
            if (!BackupFile(loc.indexed(i, L".bak"), temp) ||
                !MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                restored = false;
        }
    }
    return restored && DeleteFileW(journal.c_str());
}

int Worker(const Locations& loc, DWORD parentId, const wchar_t* signal, bool recover) {
    const auto self = Executable();
    if (!ValidSignal(signal) || !OwnStage(loc) ||
        CompareStringOrdinal(self.c_str(), -1, loc.item(L"worker.exe").c_str(), -1, TRUE) != CSTR_EQUAL) return 1;
    Handle lock(CreateMutexW(nullptr, FALSE, UpdateMutex));
    if (!lock || GetLastError() == ERROR_ALREADY_EXISTS) return 1;
    Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parentId));
    Handle started(OpenEventW(EVENT_MODIFY_STATE, FALSE, signal));
    wchar_t path[32768]{};
    DWORD len = static_cast<DWORD>(std::size(path));
    if (!parent || !started || !QueryFullProcessImageNameW(parent.value, 0, path, &len) ||
        CompareStringOrdinal(path, -1, loc.exe.c_str(), -1, TRUE) != CSTR_EQUAL || !SetEvent(started.value)) return 1;
    if (WaitForSingleObject(parent.value, 45000) != WAIT_OBJECT_0) return 1;
    UpdateRelease release;
    const bool loaded = Parse(ReadSmall(loc.item(ManifestName)), release);
    if (!recover && loaded && Apply(loc, release)) {
        const auto healthy = SignalName();
        Handle ready(CreateEventW(nullptr, TRUE, FALSE, healthy.c_str()));
        if (ready && !healthy.empty()) {
            Handle child(Launch(loc.exe, L"--vyriz-updated " + Quote(healthy), loc.folder));
            if (child) {
                const HANDLE events[]{ready.value, child.value};
                if (WaitForMultipleObjects(2, events, FALSE, 35000) == WAIT_OBJECT_0 &&
                    DeleteFileW(loc.item(L"journal").c_str())) {
                    Clean(loc, true);
                    return 0;
                }
                if (WaitForSingleObject(child.value, 0) == WAIT_TIMEOUT) {
                    TerminateProcess(child.value, 1);
                    if (WaitForSingleObject(child.value, 6000) != WAIT_OBJECT_0) return 1;
                }
            }
        }
    }
    if ((loaded && Rollback(loc, release)) || (!loaded && !Exists(loc.item(L"journal")))) {
        Clean(loc, true);
        Handle restored(Launch(loc.exe, L"--vyriz-restored", loc.folder));
        if (restored) return 0;
    }
    MessageBoxW(nullptr, L"Vyriz could not restore all update files. The backups are in .vyriz-update beside the app.",
                L"Vyriz", MB_OK | MB_ICONERROR);
    return 1;
}
} // namespace

std::shared_ptr<UpdateTask> CheckVyrizUpdate() { return Run(Check); }
std::shared_ptr<UpdateTask> DownloadVyrizUpdate(const UpdateRelease& release) { return Run(Download, &release); }

bool StartVyrizInstall() { return LaunchWorker(Locations(Executable()), false); }
void CleanVyrizUpdate() { Clean(Locations(Executable())); }

bool AnotherVyrizUpdateIsRunning() {
    Handle lock(OpenMutexW(SYNCHRONIZE, FALSE, UpdateMutex));
    return bool(lock);
}

bool RunVyrizUpdateWorker(int argc, wchar_t** argv, int& status) {
    if (argc < 2) return false;
    const bool recover = std::wcscmp(argv[1], L"--vyriz-recover") == 0;
    if (!recover && std::wcscmp(argv[1], L"--vyriz-install") != 0) return false;
    status = 1;
    if (argc != 5) return true;
    wchar_t* end = nullptr;
    const auto pid = std::wcstoul(argv[3], &end, 10);
    if (pid && end && !*end) status = Worker(Locations(argv[2]), pid, argv[4], recover);
    return true;
}

bool RecoverVyrizUpdate(int& status) {
    const Locations loc(Executable());
    if (!OwnStage(loc) || !Exists(loc.item(L"journal"))) return false;
    status = LaunchWorker(loc, true) ? 0 : 1;
    if (status) MessageBoxW(nullptr, L"Vyriz could not recover an interrupted update. The backups are in .vyriz-update.",
                            L"Vyriz", MB_OK | MB_ICONERROR);
    return true;
}

std::wstring FinishVyrizUpdate(const wchar_t* signal) {
    if (!ValidSignal(signal)) return {};
    Handle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, signal));
    if (!event) return {};
    UpdateRelease release;
    const Locations loc(Executable());
    if (!OwnStage(loc) || !Parse(ReadSmall(loc.item(ManifestName)), release) || release.version != VyrizVersion)
        return {};
    SetEvent(event.value);
    return release.notes;
}
