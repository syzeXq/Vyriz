#include "i18n.h"
#include "options.h"
#include "ocr_review.h"
#include "recording.h"
#include "hotkey.h"
#include "admin_print.h"
#include "window_corners.h"
#include "editor.h"
#include "resource.h"
#include "stitch.h"
#include "tray_menu.h"
#include "updater.h"
#include "history.h"
#include "upload.h"
#include "window_region.h"
#include "light_capture.h"
#include "video_history.h"
#include "video_preview.h"
#include "save_recovery.h"
#include <atomic>

#include <bcrypt.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <process.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t Title[] = L"Vyriz";
// Keep the existing Windows and settings identifiers so an update reuses the same profile.
constexpr wchar_t WindowClass[] = L"Kadr.Tray";
constexpr wchar_t LegacyProfile[] = L"Kadr";
constexpr UINT TrayMessage = WM_APP + 1;
constexpr UINT SaveMessage = WM_APP + 2;
constexpr UINT WelcomeMessage = WM_APP + 6;
constexpr UINT UpdateMessage = WM_APP + 7;
constexpr UINT UploadMessage = WM_APP + 9;
constexpr UINT UtilityMessage = WM_APP + 12;
constexpr UINT QuickOcrMessage = WM_APP + 13;
constexpr UINT UpdateStartupTimer = 6, UpdatePollTimer = 7, HistoryTimer = 8;
constexpr int TrayId = 1;
constexpr UINT ScrollTimer = 1;
constexpr UINT TrayClickTimer = 2;
constexpr UINT ClipboardTimer = 3;
constexpr UINT DelayTimer = 4;
constexpr UINT RecordingTimer = 5;
constexpr UINT PrintScreenTimer = 9;
constexpr int FinishScrollKey = 70;
constexpr int CancelScrollKey = 71;
constexpr int UndoScrollKey = 72;
constexpr int ResumeScrollKey = 73;
constexpr int RecordingMarkerKey = 75;
constexpr int FirstHotkey = 100;
constexpr int KeysPerAction = 12;
constexpr std::size_t ScrollLimit = 48u * 1024 * 1024;
constexpr std::size_t UnsavedLimit = 64u * 1024 * 1024;
constexpr std::size_t UploadHistoryLimit = 20;
constexpr const wchar_t* ProfileNames[]{L"Chat", L"Documents", L"Work"};

enum class Action : int { Inline, Quick, After, Window, Screen, Scroll, PickWindow, Monitor, Repeat, Record, Exact, Area1, Area2, Area3, OpenImage, ReadText, RedactText, EditLast, OpenClipboard, DropImage, History, Lens, Share, Draft, SharePreview, ShareNow, PinRegion, RestorePins, CompareSlider, RecordingMarker, RecordTrial, BindRegion, DeferShare, LightRegion, ReadTextCopy, VideoHistory, RecordPause, Count };

struct ActionInfo {
    const wchar_t* title;
    const wchar_t* setting;
    const wchar_t* defaultKey;
    int control;
};
constexpr ActionInfo Actions[]{
    {L"Region with editor", L"Inline", L"Print Screen", IDC_INLINE},
    {L"Quick region", L"Quick", L"Ctrl+Print Screen", IDC_QUICK},
    {L"Region, then editor", L"Editor", L"Shift+Print Screen", IDC_EDITOR},
    {L"Active window", L"Window", L"Alt+Print Screen", IDC_WINDOW},
    {L"Entire desktop", L"Screen", L"Ctrl+Shift+Print Screen", IDC_SCREEN},
    {L"Scrolling capture", L"Scroll", L"Ctrl+Alt+Print Screen", IDC_SCROLL},
    {L"Window under pointer", L"PickWindow", L"", IDC_PICK_WINDOW},
    {L"Monitor under pointer", L"Monitor", L"", IDC_MONITOR},
    {L"Repeat last region", L"Repeat", L"", IDC_REPEAT},
    {L"Record screen…", L"Record", L"Ctrl+Alt+R", IDC_RECORD_HOTKEY},
    {L"Exact region…", L"ExactRegion", L"", 0},
    {L"Saved region 1", L"SavedRegion1", L"", 0},
    {L"Saved region 2", L"SavedRegion2", L"", 0},
    {L"Saved region 3", L"SavedRegion3", L"", 0},
    {L"Open image…", L"OpenImage", L"", 0},
    {L"Read text from region (OCR)", L"ReadText", L"Ctrl+Alt+T", 0},
    {L"Review sensitive data from region…", L"RedactText", L"", 0},
    {L"Edit last capture", L"EditLast", L"", 0},
    {L"Open clipboard image", L"OpenClipboard", L"", 0},
    {L"Drop an image…", L"DropImage", L"", 0},
    {L"Capture history…", L"History", L"", 0},
    {L"Search region with Google Lens…", L"Lens", L"Ctrl+Alt+G", IDC_LENS_HOTKEY},
    {L"Capture and share", L"Share", L"Ctrl+Alt+U", IDC_SHARE_HOTKEY},
    {L"Recover editor draft", L"Draft", L"", 0},
    {L"Preview and share", L"SharePreview", L"", 0},
    {L"Capture and share immediately", L"ShareNow", L"", 0},
    {L"Capture and pin", L"PinRegion", L"", 0},
    {L"Restore interaction with pinned images", L"RestorePins", L"", 0},
    {L"Compare with slider…", L"CompareSlider", L"", 0},
    {L"Add recording marker", L"RecordingMarker", L"", 0},
    {L"Test recording (10 seconds)…", L"RecordTrial", L"", 0},
    {L"Bind region to active window…", L"BindRegion", L"", 0},
    {L"Capture to upload later…", L"DeferShare", L"", 0},
    {L"Lightweight region", L"LightRegion", L"", 0},
    {L"Copy text from region (OCR)", L"ReadTextCopy", L"", 0},
    {L"Recording history…", L"VideoHistory", L"", 0},
    {L"Pause or resume recording", L"RecordPause", L"Ctrl+Alt+P", 0},
};
static_assert(std::size(Actions) == static_cast<int>(Action::Count));

// Keep menu IDs separate from hotkey actions. Persist stable names, never IDs.
constexpr int projectItem = 38, compareItem = 39, importItem = 40, exportItem = 41, diagnosticItem = 42;
constexpr int statusItem = 44, videoSettingsItem = 46, updateItem = 50, uploadSettingsItem = 53;
constexpr int uploadQueueItem = 57, videoTrimItem = 58, microphoneItem = 69, adminPrintItem = 74;
struct TrayTool { int id; const wchar_t* title; const wchar_t* key; };
constexpr TrayTool TrayTools[]{
    {projectItem, L"Open editable project…", L"Project"},
    {compareItem, L"Compare images…", L"Compare"},
    {importItem, L"Import settings…", L"ImportSettings"},
    {exportItem, L"Export settings…", L"ExportSettings"},
    {diagnosticItem, L"Save local diagnostic report…", L"Diagnostics"},
    {statusItem, L"Capture status", L"CaptureStatus"},
    {videoSettingsItem, L"Recording settings", L"VideoSettings"},
    {videoTrimItem, L"Trim recording…", L"VideoTrim"},
    {microphoneItem, L"Test microphone…", L"MicTest"},
    {updateItem, L"Check for updates…", L"UpdateCheckTool"},
    {uploadSettingsItem, L"Upload settings…", L"UploadSettings"},
    {uploadQueueItem, L"Upload queue…", L"UploadQueue"},
    {adminPrintItem, L"Print Screen for admin windows…", L"AdminPrint"}
};
constexpr int Command(Action a) { return int(a) + 1; }
static_assert(Command(Action::Count) <= projectItem);
using TrayCommands = std::array<int, 6>;
constexpr TrayCommands DefaultTrayCommands{Command(Action::Inline), Command(Action::Record), Command(Action::ReadText)};

const wchar_t* TrayKey(int id) {
    if (id > 0 && id <= int(Action::Count)) return Actions[id - 1].setting;
    for (const auto& tool : TrayTools) if (tool.id == id) return tool.key;
    return L"-";
}

bool ValidTrayCommands(const TrayCommands& commands) {
    for (auto i = commands.begin(); i != commands.end(); ++i)
        if (*i && (*TrayKey(*i) == L'-' || std::find(commands.begin(), i, *i) != i)) return false;
    return true;
}

struct SavedRegion {
    RECT area{};
    std::wstring name, layout, windowPath{};
};

struct UpdateOptions {
    bool check = true, automatic = false, news = true;
};

enum class UpdateView { Idle, Checking, Offered, Downloading, Prepared, Current, Failed, News };

enum class MonitorScope { Desktop, Pointer, Primary, Foreground };
constexpr const wchar_t* MonitorScopes[]{
    L"All displays", L"Display under the pointer", L"Primary display", L"Display with the active window"
};

constexpr const wchar_t* FolderLayouts[]{L"No date subfolder", L"Month (YYYY-MM)", L"Year / month (YYYY/MM)"};

RECT CaptureBounds(MonitorScope scope, HWND foreground) {
    MONITORINFO info{sizeof(info), {}, {}, 0};
    HMONITOR selected = nullptr;
    POINT cursor{};
    switch (scope) {
    case MonitorScope::Pointer:
        if (GetCursorPos(&cursor)) selected = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        break;
    case MonitorScope::Primary: selected = MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY); break;
    case MonitorScope::Foreground:
        if (foreground) selected = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
        break;
    case MonitorScope::Desktop: break;
    }
    return selected && GetMonitorInfoW(selected, &info) ? info.rcMonitor : DesktopBounds();
}

std::wstring ProcessPath(DWORD pid) {
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t path[32768]{};
    DWORD length = std::size(path);
    const bool found = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    return found ? std::wstring(path, length) : std::wstring{};
}

std::wstring WindowProcessPath(HWND window) {
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    return pid ? ProcessPath(pid) : std::wstring{};
}

bool OpenLens(HWND owner, const std::wstring& link) {
    std::wstring url = L"https://lens.google.com/uploadbyurl?url=";
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    for (const auto ch : link) {
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
            (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-' || ch == L'_') url += ch;
        else {
            url += L'%';
            url += hex[(ch >> 4) & 15];
            url += hex[ch & 15];
        }
    }
    return reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

struct Settings {
    UpdateOptions updates;
    TrayCommands trayCommands = DefaultTrayCommands;
    bool compactTray = false, autosave = false;
    bool copy = true;
    bool save = true;
    bool upload = false;
    bool lensNoticeAccepted = false;
    UploadProvider uploadProvider = UploadProvider::BasePic;
    bool shareWithPreview = false;
    MonitorScope monitorScope = MonitorScope::Desktop;
    bool right = true;
    bool notify = false;
    bool startup = false, runAsAdmin = false;
    Language language = Language::English;
    std::wstring folder;
    ExportOptions output;
    int importMegapixels = DefaultImportMegapixels;
    Appearance appearance;
    VideoSettings video;
    std::wstring ocrLanguage;
    std::array<SavedRegion, 3> regions;
    AdvancedOptions advanced;
    std::array<std::wstring, std::size(Actions)> keys;
};
struct Binding {
    UINT mods = 0, key = 0;
    int id = 0, profile = 0;
};

enum class ClipboardState { Idle, Pending, Copied, Failed };

struct RecordingSpaceProbe {
    std::wstring folder;
    unsigned session = 0;
    std::atomic<bool> ready{false};
    bool found = false;
    std::uint64_t available = 0;
};

unsigned __stdcall CheckRecordingDisk(void* payload) {
    const std::unique_ptr<std::shared_ptr<RecordingSpaceProbe>> owner(
        static_cast<std::shared_ptr<RecordingSpaceProbe>*>(payload));
    auto& probe = **owner;
    ULARGE_INTEGER available{};
    probe.found = GetDiskFreeSpaceExW(probe.folder.c_str(), &available, nullptr, nullptr) != FALSE;
    probe.available = available.QuadPart;
    probe.ready.store(true, std::memory_order_release);
    return 0;
}

struct SaveJob {
    Image image;
    std::wstring folder, name, path, savedPath, uploadPath, sourcePath, captureKey, application;
    std::wstring recoveryDirectory, recoveryFile;
    std::uint64_t recoveryBytes = 0;
    bool recoveryCleanupFailed = false;
    std::size_t decodeBudget = 0;
    ExportOptions options;
    std::shared_ptr<Image> shared;
    HWND notify = nullptr;
    UINT_PTR sequence = 0;
    std::uint64_t captureNumber = 0;
    DWORD clipboardSequence = 0;
    bool saved = false, uploadOnly = false, lens = false, explicitShare = false, deferShare = false;
    UINT_PTR uploadEpoch = 0;
    UploadProvider uploadProvider = UploadProvider::BasePic;
    DWORD error = 0;
    const Image& source() const { return shared ? *shared : image; }
    ~SaveJob() {
        if (uploadOnly && !savedPath.empty()) DeleteFileW(savedPath.c_str());
        if (!uploadPath.empty()) DeleteFileW(uploadPath.c_str());
    }
};

struct UploadJob {
    HWND notify = nullptr;
    HANDLE file = INVALID_HANDLE_VALUE;
    std::uint64_t captureNumber = 0;
    DWORD clipboardSequence = 0;
    bool lens = false, jpeg = false, explicitShare = false;
    UploadProvider provider = UploadProvider::BasePic;
    UploadedScreenshot result, removal;
    std::wstring captureKey, name, error, deferredPath;
    bool removed = false;
    std::atomic<bool> finished{false};
    ~UploadJob() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
};

enum class UploadRowKind { Saved, Failed, Active, Pending, Complete };

struct UploadRow {
    UploadRowKind kind;
    std::shared_ptr<UploadJob> job;
    std::wstring label, link;
};

struct UploadQueueDialog {
    HWND window = nullptr;
    DialogTheme theme;
    std::vector<UploadRow> rows;
};

unsigned __stdcall UploadWorker(void* data) {
    const std::unique_ptr<std::shared_ptr<UploadJob>> owner(
        static_cast<std::shared_ptr<UploadJob>*>(data));
    auto& task = **owner;
    if (!task.removal.link.empty()) task.removed = DeleteBasePicImage(task.removal);
    else task.result = UploadScreenshot(task.file, task.provider, task.jpeg);
    task.finished.store(true, std::memory_order_release);
    PostMessageW(task.notify, UploadMessage, 0, 0);
    return 0;
}

enum class UtilityKind { Batch, Report, Trim, Join, FrameSave };
struct UtilityTask {
    UtilityKind kind = UtilityKind::Batch;
    HWND notify = nullptr;
    std::vector<std::wstring> sources, captions;
    std::wstring destination, markdown;
    int width = 0, startMs = 0, endMs = 0;
    bool streamCopy = true;
    std::size_t budget = 0;
    ExportOptions format;
    Image frame;
    std::atomic<bool> cancelled{false}, done{false};
    std::size_t written = 0;
};

void RunBatchExport(UtilityTask& work) {
    for (const auto& path : work.sources) {
        if (work.cancelled) return;
        auto input = LoadPictureWithin(path.c_str(), work.budget / (work.width ? 2 : 1));
        if (!input.image || input.scaled) continue;
        if (work.width && input.image.width > work.width) {
            input.image = ResizeImage(input.image, work.width,
                std::max(1, MulDiv(input.image.height, work.width, input.image.width)));
            if (!input.image) continue;
        }
        const auto base = path.substr(path.find_last_of(L"\\/") + 1);
        const auto stem = base.substr(0, base.find_last_of(L'.')) + L"_export";
        if (SaveImage(input.image, work.destination, stem, work.format)) ++work.written;
    }
}

bool WriteUtf8File(const std::wstring& path, const std::wstring& value) {
    const auto length = static_cast<int>(value.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return false;
    std::string bytes(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, value.data(), length, bytes.data(), size, nullptr, nullptr) != size) return false;
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool saved = WriteFile(file, bytes.data(), static_cast<DWORD>(size), &written, nullptr) &&
                       written == static_cast<DWORD>(size) && FlushFileBuffers(file);
    CloseHandle(file);
    if (!saved) DeleteFileW(path.c_str());
    return saved;
}

std::wstring MarkdownCaption(std::wstring_view value) {
    std::wstring out;
    for (wchar_t ch : value) {
        if (ch == L'[' || ch == L']' || ch == L'\\' || ch == L'<' || ch == L'>' || ch == L'&') out += L'\\';
        out += ch == L'\r' || ch == L'\n' ? L' ' : ch;
    }
    return out;
}

void RunBugReport(UtilityTask& work) {
    if (!CreateDirectoryW(work.destination.c_str(), nullptr)) return;
    std::vector<std::wstring> copied;
    for (std::size_t i = 0; i < work.sources.size() && !work.cancelled; ++i) {
        const auto& source = work.sources[i];
        const auto name = L"capture-" + std::to_wstring(i + 1) + source.substr(source.find_last_of(L'.'));
        auto target = JoinPath(work.destination, name);
        if (!CopyFileW(source.c_str(), target.c_str(), TRUE)) break;
        copied.push_back(std::move(target));
        work.markdown += L"![" + MarkdownCaption(work.captions[i]) + L"](" + name + L")\n\n";
    }
    const auto report = JoinPath(work.destination, L"report.md");
    if (!work.cancelled && copied.size() == work.sources.size() && WriteUtf8File(report, work.markdown)) {
        work.destination = report;
        work.written = 1;
        return;
    }
    for (const auto& path : copied) DeleteFileW(path.c_str());
    RemoveDirectoryW(work.destination.c_str());
}

unsigned __stdcall UtilityWorker(void* data) {
    const std::unique_ptr<std::shared_ptr<UtilityTask>> owner(static_cast<std::shared_ptr<UtilityTask>*>(data));
    auto& work = **owner;
    switch (work.kind) {
    case UtilityKind::Batch: RunBatchExport(work); break;
    case UtilityKind::Report: RunBugReport(work); break;
    case UtilityKind::Trim:
        work.written = TrimVideoFile(work.sources.front(), work.destination, work.startMs, work.endMs,
                                     work.streamCopy, work.cancelled);
        break;
    case UtilityKind::Join:
        work.written = JoinRecordingParts(work.sources, work.destination, work.cancelled);
        break;
    case UtilityKind::FrameSave:
        if (!work.cancelled) work.written = SaveImageAs(work.frame, work.destination, {});
        break;
    }
    work.done.store(true, std::memory_order_release);
    PostMessageW(work.notify, UtilityMessage, 0, 0);
    return 0;
}

struct ScrollSession {
    RECT area{};
    HWND target = nullptr;
    Image previous, current, older;
    std::vector<std::vector<std::uint32_t>> strips;
    int height = 0;
    bool unmatched = false;
    bool f8 = false;
    bool escape = false, undo = false, resume = false, paused = false;
};

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path);
    std::wstring result = SUCCEEDED(hr) && path ? path : L"";
    CoTaskMemFree(path);
    return result;
}

std::wstring Trim(const std::wstring& value) {
    const auto first = value.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return {};
    return value.substr(first, value.find_last_not_of(L" \t") - first + 1);
}

std::wstring Lower(std::wstring value) {
    for (auto& ch : value) ch = static_cast<wchar_t>(std::towlower(ch));
    return value;
}

bool ParseBinding(const std::wstring& input, Binding& binding) {
    std::size_t start = 0;
    while (true) {
        const auto end = input.find(L'+', start);
        const auto word = Lower(Trim(input.substr(start, end - start)));
        if (end != std::wstring::npos) {
            UINT flag = 0;
            if (word == L"ctrl" || word == L"control") flag = MOD_CONTROL;
            if (word == L"shift") flag = MOD_SHIFT;
            if (word == L"alt") flag = MOD_ALT;
            if (word == L"win") flag = MOD_WIN;
            if (!flag || (binding.mods & flag)) return false;
            binding.mods |= flag;
            start = end + 1;
            continue;
        }
        if (word.size() == 1 && ((word[0] >= L'a' && word[0] <= L'z') ||
                                  (word[0] >= L'0' && word[0] <= L'9'))) {
            binding.key = std::towupper(word[0]);
            return binding.mods != 0;
        }
        if (word.size() >= 2 && word.size() <= 3 && word[0] == L'f') {
            int number = 0;
            for (std::size_t index = 1; index < word.size(); ++index) {
                if (word[index] < L'0' || word[index] > L'9') return false;
                number = number * 10 + (word[index] - L'0');
            }
            if (number >= 1 && number <= 24) {
                binding.key = VK_F1 + number - 1;
                return true;
            }
        }
        if (word == L"printscreen" || word == L"prtsc") {
            binding.key = VK_SNAPSHOT;
            return true;
        }
        for (const auto& [name, key] : NamedHotkeys) {
            if (_wcsicmp(word.c_str(), name) != 0) continue;
            binding.key = key;
            return key == VK_SNAPSHOT || key == VK_PAUSE || binding.mods != 0;
        }
        return false;
    }
}

bool ParseSettings(const Settings& settings, std::vector<Binding>& bindings, std::wstring& problem,
                   int* invalidAction = nullptr, const Settings* current = nullptr) {
    for (std::size_t action = 0; action < settings.keys.size(); ++action) {
        const auto& keys = settings.keys[action];
        if (Trim(keys).empty()) continue;
        std::size_t start = 0;
        for (int item = 0; ; ++item) {
            const auto end = keys.find(L',', start);
            const auto choice = Trim(keys.substr(start, end - start));
            Binding binding{};
            binding.id = FirstHotkey + static_cast<int>(action) * KeysPerAction + item;
            const auto at = choice.find(L'@');
            if (at != std::wstring::npos && choice.size() == at + 2 && choice.back() >= L'2' &&
                choice.back() <= L'1' + int(settings.advanced.profiles.size()))
                binding.profile = choice.back() - L'1';
            if (item == KeysPerAction || (at != std::wstring::npos && !binding.profile) ||
                !ParseBinding(choice.substr(0, at), binding)) {
                if (invalidAction) *invalidAction = int(action);
                problem = std::wstring(Tr(Actions[action].title)) + Tr(L" — check the shortcut “") + choice + L"».";
                return false;
            }
            const auto duplicate = std::find_if(bindings.begin(), bindings.end(), [&binding](const Binding& existing) {
                return existing.key == binding.key && existing.mods == binding.mods;
            });
            if (duplicate != bindings.end()) {
                const auto first = (duplicate->id - FirstHotkey) / KeysPerAction;
                if (invalidAction) {
                    const bool editFirst = current && current->keys[first] != settings.keys[first] &&
                                           current->keys[action] == settings.keys[action];
                    *invalidAction = editFirst ? first : int(action);
                }
                problem = std::wstring(Tr(L"Shortcut “")) + choice + Tr(L"” already belongs to ") +
                          Tr(Actions[first].title) + L".";
                if (first != int(action))
                    problem += L"\n" + std::wstring(Tr(L"Conflicting command")) + L" — " + Tr(Actions[action].title);
                return false;
            }
            bindings.push_back(binding);
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
    }
    return true;
}

std::wstring DefaultFolder() {
    auto pictures = KnownFolder(FOLDERID_Pictures);
    if (pictures.empty()) pictures = KnownFolder(FOLDERID_LocalAppData);
    return JoinPath(pictures, Title);
}

std::wstring DialogText(HWND window, int id) {
    HWND control = GetDlgItem(window, id);
    const int length = GetWindowTextLengthW(control);
    std::wstring value(length + 1, L'\0');
    GetWindowTextW(control, value.data(), length + 1);
    value.resize(length);
    return value;
}

bool SetStartup(bool startup) {
    constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    HKEY key = nullptr;
    LONG status = RegCreateKeyExW(HKEY_CURRENT_USER, runKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS) return false;
    if (startup) {
        wchar_t exe[MAX_PATH]{};
        const DWORD size = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!size || size >= MAX_PATH) {
            RegCloseKey(key);
            return false;
        }
        std::wstring command = L"\"" + std::wstring(exe, size) + L"\"";
        status = RegSetValueExW(key, LegacyProfile, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                               static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(key, LegacyProfile);
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

std::wstring SelectFolder(HWND owner, const std::wstring& current) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileDialog* dialog = nullptr;
    std::wstring selected;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IFileDialog, reinterpret_cast<void**>(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dialog->SetTitle(Tr(L"Screenshots folder"));
        IShellItem* start = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_IShellItem,
                                                  reinterpret_cast<void**>(&start)))) {
            dialog->SetFolder(start);
            start->Release();
        }
        if (SUCCEEDED(dialog->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) selected = path;
                CoTaskMemFree(path);
                item->Release();
            }
        }
        dialog->Release();
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return selected;
}

std::wstring RandomFilenameToken() {
    std::array<UCHAR, 8> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), DWORD(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return std::to_wstring(GetTickCount64());
    constexpr wchar_t chars[] = L"abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    std::wstring token;
    for (const UCHAR byte : bytes) token += chars[byte % (std::size(chars) - 1)];
    return token;
}

std::wstring NewFilename(std::wstring name, const std::wstring& title, const std::wstring& app,
                         unsigned number, const SYSTEMTIME& now) {
    wchar_t date[32]{}, time[32]{};
    swprintf(date, std::size(date), L"%04u-%02u-%02u", now.wYear, now.wMonth, now.wDay);
    swprintf(time, std::size(time), L"%02u-%02u-%02u-%03u", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    const std::pair<const wchar_t*, std::wstring> fields[]{
        {L"{date}", date}, {L"{time}", time}, {L"{counter}", std::to_wstring(number)},
        {L"{window}", title.empty() ? L"Desktop" : title},
        {L"{app}", app.empty() ? L"Desktop" : app.substr(0, 48)},
        {L"{random}", name.find(L"{random}") == name.npos ? std::wstring{} : RandomFilenameToken()},
    };
    for (const auto& [key, value] : fields) {
        std::size_t at = 0;
        while ((at = name.find(key, at)) != std::wstring::npos) {
            name.replace(at, std::wcslen(key), value);
            at += value.size();
        }
    }
    if (name.size() > 96) name.resize(96);
    for (auto& ch : name) if (ch < 32 || std::wcschr(L"<>:\"/\\|?*", ch)) ch = L'_';
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) name.pop_back();
    if (name.empty()) name = L"Vyriz_" + std::to_wstring(number);
    const auto base = Lower(name.substr(0, name.find(L'.')));
    if (base == L"con" || base == L"aux" || base == L"prn" || base == L"nul" ||
        (base.size() == 4 && (base.substr(0, 3) == L"com" || base.substr(0, 3) == L"lpt") &&
         base.back() >= L'0' && base.back() <= L'9')) name.insert(0, L"Vyriz_");
    return name;
}

bool SaveTemporaryImage(const Image& image, ExportOptions options, std::wstring& path) {
    wchar_t folder[MAX_PATH]{}, file[MAX_PATH]{};
    const DWORD length = GetTempPathW(MAX_PATH, folder);
    if (!length || length >= MAX_PATH || !GetTempFileNameW(folder, L"Vyr", 0, file)) return false;
    if (!SaveImageAs(image, file, options)) {
        DeleteFileW(file);
        return false;
    }
    path = file;
    return true;
}

bool BrowserImage(ImageFormat format) {
    return format == ImageFormat::Png || format == ImageFormat::Jpeg;
}

std::wstring CaptureUploadKey(const std::wstring& path, const FILETIME& time, DWORD sizeHigh, DWORD sizeLow) {
    if (path.empty() || path.size() > 1024 || path.find_first_of(L"\r\n\t|") != path.npos) return {};
    return std::to_wstring(time.dwHighDateTime) + L"." + std::to_wstring(time.dwLowDateTime) + L"." +
           std::to_wstring(sizeHigh) + L"." + std::to_wstring(sizeLow) + L"|" + path;
}

std::wstring CaptureUploadKey(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA file{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file) ||
        (file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return {};
    return CaptureUploadKey(path, file.ftLastWriteTime, file.nFileSizeHigh, file.nFileSizeLow);
}

bool SameCaptureKey(const std::wstring& a, const std::wstring& b) {
    return !a.empty() && !b.empty() && CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool SaveJobImage(SaveJob& job, bool prepareUpload = true) {
    if (!job.sourcePath.empty()) {
        if (!SameCaptureKey(job.captureKey, CaptureUploadKey(job.sourcePath))) return false;
        auto decoded = LoadPictureWithin(job.sourcePath.c_str(), job.decodeBudget);
        return decoded.image && !decoded.scaled && SameCaptureKey(job.captureKey, CaptureUploadKey(job.sourcePath)) &&
            SaveTemporaryImage(decoded.image, {}, job.savedPath);
    }
    if (job.uploadOnly) {
        const auto options = BrowserImage(job.options.format) ? job.options : ExportOptions{};
        return SaveTemporaryImage(job.source(), options, job.savedPath);
    }
    Image recovered;
    if (!job.source() && !job.recoveryFile.empty()) {
        recovered = LoadRecoveryImage(job.recoveryFile);
        if (!recovered) {
            SetLastError(ERROR_CRC);
            return false;
        }
    }
    const auto& image = recovered ? recovered : job.source();
    if (job.path.empty()) {
        if (!SaveImage(image, job.folder, job.name, job.options, &job.savedPath)) return false;
    } else {
        if (!SaveImageAs(image, job.path, job.options)) return false;
        job.savedPath = job.path;
    }
    if (prepareUpload && job.uploadEpoch) {
        job.captureKey = CaptureUploadKey(job.savedPath);
        if (!BrowserImage(job.options.format)) SaveTemporaryImage(image, {}, job.uploadPath);
    }
    return true;
}

void PreserveFailedSave(SaveJob& job) {
    if (job.uploadOnly || !job.recoveryFile.empty()) return;
    RecoverySave record{{}, job.name, job.folder, job.path, job.application, job.options, job.error};
    if (WriteRecoverySave(job.recoveryDirectory, record, job.source())) {
        job.recoveryFile = std::move(record.file);
        job.recoveryBytes = record.bytes;
    }
}

void RunSave(SaveJob& job, bool prepareUpload = true) {
    job.saved = SaveJobImage(job, prepareUpload);
    job.error = job.saved ? 0 : GetLastError();
    if (job.saved) job.recoveryCleanupFailed = !DeleteRecoverySave(job.recoveryFile);
    else PreserveFailedSave(job);
}

unsigned __stdcall SaveWorker(void* data) {
    auto& job = *static_cast<SaveJob*>(data);
    RunSave(job);
    PostMessageW(job.notify, SaveMessage, job.sequence, 0);
    return 0;
}

constexpr int OpenCapturesFolder = 61, ShowLastVideo = 48, ShowLastScreenshot = 49;
constexpr int RecentBase = 1000, RecentCommands = 6;
struct TrayPopup {
    TrayMenu menu;
    int contextId = 0;
    HMENU history = nullptr;
    bool loaded = false;
    std::vector<std::wstring> recent;
    explicit TrayPopup(const Appearance& appearance) : menu(appearance) {}
};

class App {
public:
    bool initialize(HINSTANCE instance);
    int run();
    void updateLaunched(std::wstring notes, bool restored);
    static App* active;
    bool applyToolbar(HWND owner, const std::wstring& toolbar);
    bool applyAdvanced(HWND owner, const Settings& draft);

private:
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND settingsWindow_ = nullptr;
    HWND updateWindow_ = nullptr;
    DialogTheme updateTheme_;
    std::shared_ptr<UpdateTask> updateTask_;
    UpdateRelease updateOffer_;
    UpdateView updateView_ = UpdateView::Idle;
    std::wstring updateError_, startupNews_;
    bool restartDeferred_ = false;
    bool updateManual_ = false, autoFlow_ = false, updateRestored_ = false, choosingUpdates_ = false;
    HFONT settingsFont_ = nullptr, settingsHeading_ = nullptr, settingsTitle_ = nullptr;
    PrivateFont settingsFontResource_;
    bool settingsHighContrast_ = false;
    int settingsPage_ = IDC_PAGE_CAPTURE, invalidHotkey_ = 0, invalidHotkeyAction_ = -1;
    Appearance appearanceDraft_;
    TrayCommands trayCommandsDraft_ = DefaultTrayCommands;
    bool compactTrayDraft_ = false;
    AdvancedOptions advancedDraft_;
    std::array<std::wstring, std::size(Actions)> advancedKeysDraft_;
    DialogTheme settingsTheme_;
    COLORREF settingsColors_[16]{};
    HICON icon_ = nullptr;
    UINT taskbarCreated_ = 0;
    Settings settings_;
    std::wstring settingsFile_;
    std::vector<Binding> bindings_;
    AdminPrint::Session adminPrint_;
    PrintScreenFallback printScreen_;
    int printScreenId_ = 0;
    void configurePrintScreen(int id);
    std::optional<ScrollSession> scroll_;
    std::deque<std::unique_ptr<SaveJob>> pending_;
    std::unique_ptr<SaveJob> saving_;
    std::deque<std::unique_ptr<SaveJob>> failedSaves_;
    std::wstring recoveryDirectory_;
    void loadFailedSaves();
    bool trimFailedSaves();
    bool hasVolatileSaves() const;
    UINT_PTR retryNotice_ = 0;
    std::wstring lastSaved_;
    UINT_PTR uploadEpoch_ = 1;
    std::shared_ptr<UploadJob> upload_;
    std::deque<std::shared_ptr<UploadJob>> pendingUploads_;
    std::deque<UploadedScreenshot> uploadHistory_;
    std::deque<std::shared_ptr<UploadJob>> failedUploads_, deferredUploads_;
    unsigned uploadCount_ = 0;
    void rememberFailedUpload(std::shared_ptr<UploadJob> task, std::wstring error);
    UploadQueueDialog* uploadQueueDialog_ = nullptr;
    void showUploadQueue();
    void refreshUploadQueue(const std::wstring& preferred = {});
    void uploadQueueAction(HWND window, int command);
    static INT_PTR CALLBACK UploadQueueProc(HWND, UINT, WPARAM, LPARAM);
    void loadDeferredUploads();
    bool deferUpload(const std::shared_ptr<UploadJob>& task);
    void resumeDeferredUpload(HWND owner, const std::shared_ptr<UploadJob>& task);
    std::wstring uploadHistoryFile_, draftFile_;
    void loadUploadHistory();
    void saveUploadHistory();
    void retryUpload(UploadProvider provider, std::shared_ptr<UploadJob> selected = {});
    void recoverDraft();
    bool captureUploads() const;
    void queueUpload(const SaveJob& job);
    void queueUploadDeletion(const UploadedScreenshot& image);
    void startUpload();
    void completeUpload();
    bool saveFailed_ = false;
    ClipboardState clipboardState_ = ClipboardState::Idle;
    Recorder recorder_;
    VideoSettings recordingOptions_;
    std::wstring lastVideo_, recordingFolder_;
    std::shared_ptr<RecordingSpaceProbe> recordingSpaceProbe_;
    ULONGLONG nextRecordingSpaceCheck_ = 0;
    std::uint64_t freeRecordingBytes_ = 0;
    bool recordingSpaceKnown_ = false;
    unsigned recordingSpaceSession_ = 0;
    HistoryIndex videos_;
    bool recordingMarkerKey_ = false, recordingTrial_ = false, trialCancelled_ = false;
    std::shared_ptr<UtilityTask> utility_;
    HANDLE utilityThread_ = nullptr;
    void startUtility(std::shared_ptr<UtilityTask> task);
    void completeUtility();
    void exportCaptures(std::vector<std::wstring> sources, bool bugReport);
    void trimVideo(std::wstring source = {});
    void openVideoHistory(const std::wstring& onlySession = {});
    void videoFrame(const std::wstring& source, int initialMs);
    void joinVideos(std::vector<std::wstring> parts);
    void openRecordingMarkers(const std::vector<std::wstring>& parts);
    bool choosingRecording_ = false, choosingRegion_ = false, hotkeyRecording_ = false;
    int exactSlot_ = -1;
    std::wstring exactName_, exactLayout_;
    ULONGLONG lastRecordingSecond_ = 0;
    HANDLE worker_ = nullptr;
    UINT_PTR nextSequence_ = 0;
    std::shared_ptr<Image> clipboard_;
    int clipboardRetries_ = 0;
    bool trayReady_ = false;
    bool welcomeNeeded_ = false;
    HBRUSH settingsBrush_ = nullptr, settingsRailBrush_ = nullptr;
    Palette settingsPalette_{};
    Image settingsBackground_;
    int paintedSettingsPage_ = 0;
    bool exiting_ = false;
    bool reviewingOcr_ = false;
    DWORD lastOcrError_ = 0;
    HANDLE quickOcrWorker_ = nullptr, quickOcrCancel_ = nullptr;
    DWORD quickOcrClipboard_ = 0;
    void startQuickOcr(Image image);
    void closeQuickOcr(bool cancel);
    void completeQuickOcr(const OcrResult& result);
    int activeProfile_ = 0;
    bool automaticProfile_ = false;
    Action lastAction_ = Action::Inline;
    DWORD lastSaveError_ = 0;
    RECT lastRegion_{};
    std::wstring windowTitle_, windowApp_;
    std::deque<std::wstring> recent_;
    HistoryIndex history_;
    unsigned fileCounter_ = 0;
    std::uint64_t captureNumber_ = 0;
    bool shareCapture_ = false;
    std::wstring lastCapturePath_;
    std::shared_ptr<Image> lastCapturePixels_;
    struct Delayed {
        Action action;
        HWND foreground;
        int profile;
        ULONGLONG deadline;
        HWND display;
        unsigned secondsShown = 0;
    };
    TrayPopup* trayPopup_ = nullptr;
    std::optional<Delayed> delayed_;

    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
    static INT_PTR CALLBACK SettingsProc(HWND, UINT, WPARAM, LPARAM);
    static INT_PTR CALLBACK UpdateProc(HWND, UINT, WPARAM, LPARAM);
    void configureUpdates(HWND owner);
    void checkUpdate(bool manual);
    void downloadUpdate(bool automatic);
    void updateTick();
    void closeUpdate();
    void renderUpdate(bool show = false);
    bool updateBusy() const;
    Settings readSettingsDraft(HWND window, int& invalid) const;
    bool settingsChanged(HWND window) const;
    bool saveSettingsWindow(HWND window, bool showErrors = true);
    bool saveSection(HWND owner, const Settings& candidate);
    void highlightHotkey(HWND window, int action, bool focus);
    bool finishSettingsEdits(bool restarting);
    void navigateSettings(HWND window, int page);
    static void EditorComplete(EditorResult, Image, RECT);
    LRESULT message(UINT message, WPARAM wparam, LPARAM lparam);
    void start(Action action, HWND foreground = nullptr, int profile = 0, bool delayed = false);
    void output(Image image, EditorResult result = EditorResult::Captured);
    CaptureProfile captureProfile() const;
    std::wstring captureLabel() const;
    void editLastCapture();
    void cancelDelay();
    void tickDelay();
    void undoScroll();
    void resumeScroll();
    std::vector<std::wstring> captureFolders() const;
    std::vector<std::wstring> recentFiles() const;
    void openHistory();
    void editTrayCommands(HWND owner);
    void openClipboardImage();
    void openDropWindow();
    void openDocument(const std::wstring& path);
    bool copyRecentImage(const std::wstring& path);
    std::wstring linkForCapture(const std::wstring& path) const;
    bool copyCaptureLink(const std::wstring& path);
    void shareHistoryCapture(const std::wstring& path);
    void revealCapture(const std::wstring& path);
    void compare(bool slider = false);
    void diagnostic();
    void openProject();
    void openImage();
    void exactCapture(int slot, HWND foreground);
    void bindRegion(HWND foreground);
    void finishBoundRegion(RECT region);
    HWND anchorWindow_ = nullptr;
    RECT anchorClient_{};
    void finishExact(RECT area);
    void recordShortcut(HWND owner);
    void settingsTransfer(bool save);
    void enqueue(std::unique_ptr<SaveJob> job);
    void startSave();
    void completeSave(bool notify);
    void saveOutcome(std::unique_ptr<SaveJob> result, bool notify);
    void showOutputStatus();
    void retrySave(UINT_PTR sequence);
    void showFailedSaves();
    bool confirmUnsavedExit();
    void beginRecording(RECT area);
    void checkRecording();
    void checkRecordingSpace();
    void stopRecording();
    void toggleRecordingPause();
    void testMicrophone();
    void configureRecording();
    void tryClipboard();
    void readSettings();
    Settings loadSettings(const std::wstring& path) const;
    bool writeSettings(const Settings& settings, const std::wstring& path = {});
    void showSettings(int page = IDC_PAGE_CAPTURE);
    void refreshSettingsStyle(HWND window);
    void refreshSettingsFonts(HWND window);
    void releaseSettingsFonts();
    bool applySettings(const Settings& candidate, std::wstring& problem, int* invalidAction = nullptr);
    bool setBindings(const std::vector<Binding>& desired, std::wstring& problem);
    void addTray();
    void updateTray();
    void menu();
    void fillRecentMenu(TrayPopup& popup);
    void report(const wchar_t* text, bool error = false, UINT_PTR retry = 0);
    void beginScroll(RECT bounds);
    void sampleScroll();
    void endScroll(bool save, const wchar_t* note = nullptr);
    void shutdown();
};

App* App::active = nullptr;

int ReadNumber(const std::wstring& text, int fallback, int low, int high) {
    wchar_t* end = nullptr;
    const long number = std::wcstol(text.c_str(), &end, 10);
    return end != text.c_str() && !*end && number >= low && number <= high ? int(number) : fallback;
}

COLORREF ReadColor(const std::wstring& text, COLORREF fallback) {
    return static_cast<COLORREF>(ReadNumber(text, static_cast<int>(fallback), 0, 0xffffff));
}

void App::loadUploadHistory() {
    if (uploadHistoryFile_.empty()) return;
    HANDLE file = CreateFileW(uploadHistoryFile_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const DWORD size = GetFileSize(file, nullptr);
    std::wstring data;
    if (size <= 128 * 1024 && size % sizeof(wchar_t) == 0) {
        data.resize(size / sizeof(wchar_t));
        DWORD read = 0;
        if (!ReadFile(file, data.data(), size, &read, nullptr) || read != size) data.clear();
    }
    CloseHandle(file);
    const auto token = [](std::wstring_view value) {
        constexpr std::wstring_view allowed = L"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-";
        return !value.empty() && value.size() <= 128 && value.find_first_not_of(allowed) == value.npos;
    };
    constexpr std::wstring_view base = L"https://basepic.com/", kappa = L"https://kappalol.com/",
                               kappaDelete = L"https://kappalol.com/delete?";
    for (std::size_t start = 0; start < data.size() && uploadHistory_.size() < UploadHistoryLimit;) {
        const auto end = data.find(L'\n', start);
        if (end == data.npos) break;
        std::wstring_view row(data.data() + start, end - start);
        start = end + 1;
        std::array<std::wstring_view, 5> fields{};
        for (std::size_t i = 0; i < fields.size(); ++i) {
            const auto tab = row.find(L'\t');
            fields[i] = row.substr(0, tab);
            row = tab == row.npos ? std::wstring_view{} : row.substr(tab + 1);
        }
        const auto [link, deletion, id, key, capture] = fields;
        if (link.empty() || link.size() > 512 || link.find_first_not_of(
            L"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-.:/") != link.npos) continue;
        const bool baseValid = link.substr(0, base.size()) == base && token(id) && token(key) && deletion.empty();
        const bool kappaValid = link.substr(0, kappa.size()) == kappa && id.empty() && key.empty() &&
            deletion.substr(0, kappaDelete.size()) == kappaDelete && token(deletion.substr(kappaDelete.size()));
        if (!baseValid && !kappaValid) continue;
        UploadedScreenshot item;
        item.link = link;
        item.deleteLink = deletion;
        item.id = id;
        item.deleteKey = key;
        if (capture.size() <= 1100 && capture.find(L'\0') == capture.npos) item.captureKey = capture;
        uploadHistory_.push_back(std::move(item));
    }
}

void App::saveUploadHistory() {
    if (uploadHistoryFile_.empty()) return;
    std::wstring data;
    for (const auto& image : uploadHistory_)
        data += image.link + L"\t" + image.deleteLink + L"\t" + image.id + L"\t" + image.deleteKey +
                L"\t" + image.captureKey + L"\n";
    const auto temporary = uploadHistoryFile_ + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        const DWORD size = static_cast<DWORD>(data.size() * sizeof(wchar_t));
        DWORD written = 0;
        const bool saved = WriteFile(file, data.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file);
        CloseHandle(file);
        if (saved && MoveFileExW(temporary.c_str(), uploadHistoryFile_.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
        DeleteFileW(temporary.c_str());
    }
    report(Tr(L"Could not save upload history."), true);
}

void App::readSettings() {
    auto local = KnownFolder(FOLDERID_LocalAppData);
    if (!local.empty()) {
        std::wstring configFolder = JoinPath(local, LegacyProfile);
        if (EnsureFolder(configFolder)) {
            settingsFile_ = JoinPath(configFolder, L"settings.ini");
            uploadHistoryFile_ = JoinPath(configFolder, L"uploads.tsv");
            draftFile_ = JoinPath(configFolder, L"editor-draft.vyriz");
            recoveryDirectory_ = JoinPath(configFolder, L"SaveRecovery");
        }
    }
    welcomeNeeded_ = !GetPrivateProfileIntW(LegacyProfile, L"Onboarded", 0, settingsFile_.c_str()) &&
        GetPrivateProfileIntW(LegacyProfile, L"Language", 99, settingsFile_.c_str()) == 99;
    settings_ = loadSettings(settingsFile_);
    loadUploadHistory();
    loadDeferredUploads();
    SetEditorDraftPath(draftFile_);
    if (!settingsFile_.empty()) {
        history_.setPath(settingsFile_ + L".history");
        videos_.setPath(settingsFile_ + L".videos");
    }
    UiLanguage = settings_.language;
    loadFailedSaves();
}

Settings App::loadSettings(const std::wstring& path) const {
    Settings candidate;
    const auto setting = [&](const wchar_t* key, const wchar_t* fallback) {
        if (path.empty()) return std::wstring(fallback);
        wchar_t text[2048]{};
        GetPrivateProfileStringW(LegacyProfile, key, fallback, text, std::size(text), path.c_str());
        return std::wstring(text);
    };
    const auto language=setting(L"Language",L"");
    candidate.language=static_cast<Language>(ReadNumber(language,0,0,2));
    candidate.copy = setting(L"Copy", L"1") == L"1";
    candidate.save = setting(L"Save", L"1") == L"1";
    candidate.upload = setting(L"UploadScreenshots", L"0") == L"1";
    candidate.shareWithPreview = setting(L"ShareWithPreview", L"0") == L"1";
    candidate.lensNoticeAccepted = setting(L"LensNoticeAccepted", L"0") == L"1";
    candidate.uploadProvider = setting(L"UploadProvider", L"BasePic") == L"Kappa"
        ? UploadProvider::Kappa : UploadProvider::BasePic;
    candidate.monitorScope = static_cast<MonitorScope>(ReadNumber(setting(L"MonitorScope", L""), 0, 0, 3));
    candidate.right = setting(L"RightButton", L"1") == L"1";
    candidate.notify = setting(L"Notifications", L"0") == L"1";
    candidate.runAsAdmin = setting(L"RunAsAdmin", L"0") == L"1";
    candidate.startup = setting(L"Startup", L"0") == L"1";
    candidate.updates.check = setting(L"UpdateCheck", L"1") == L"1";
    candidate.updates.automatic = candidate.updates.check && setting(L"UpdateAutomatic", L"0") == L"1";
    candidate.updates.news = setting(L"UpdateNews", L"1") == L"1";
    candidate.autosave = setting(L"AutosaveSettings", L"0") == L"1";
    candidate.compactTray = setting(L"CompactTray", L"0") == L"1";
    for (std::size_t i = 0; i < candidate.trayCommands.size(); ++i) {
        const auto key = L"TrayCommand" + std::to_wstring(i + 1);
        const auto token = setting(key.c_str(), L"");
        if (token == L"-") candidate.trayCommands[i] = 0;
        else {
            const auto choice = std::find_if(std::begin(Actions), std::end(Actions),
                [&](const auto& action) { return token == action.setting; });
            if (choice != std::end(Actions)) candidate.trayCommands[i] = int(choice - std::begin(Actions)) + 1;
            for (const auto& tool : TrayTools) if (token == tool.key) candidate.trayCommands[i] = tool.id;
        }
    }
    if (!ValidTrayCommands(candidate.trayCommands)) candidate.trayCommands = DefaultTrayCommands;
    candidate.folder = setting(L"Folder", DefaultFolder().c_str());
    const auto format = setting(L"ImageFormat", L"PNG");
    for (std::size_t i = 0; i < std::size(ImageFormats); ++i) {
        if (format == ImageFormats[i].name) candidate.output.format = static_cast<ImageFormat>(i);
    }
    candidate.output.jpegQuality = ReadNumber(setting(L"JpegQuality", L"100"), 100, 1, 100);
    const int megapixels = ReadNumber(setting(L"ImportMegapixels", L"8"), DefaultImportMegapixels, 0, 32);
    for (const auto& size : ImportSizes) {
        if (size.megapixels == megapixels) candidate.importMegapixels = megapixels;
    }
    auto& appearance = candidate.appearance;
    appearance.theme = static_cast<Theme>(ReadNumber(setting(L"Theme", L"0"), 0, 0, int(Theme::Count) - 1));
    appearance.accent = ReadColor(setting(L"Accent", L""), DefaultAccent);
    appearance.panel = ReadColor(setting(L"PanelColor", L""), CLR_INVALID);
    appearance.pen = ReadColor(setting(L"PenColor", L""), DefaultPenColor);
    appearance.penSize = ReadNumber(setting(L"PenSize", L"4"), 4, 1, 28);
    appearance.toolbarFont = {setting(L"ToolbarFont", DefaultFont), setting(L"ToolbarFontFile", L"")};
    appearance.textFont = {setting(L"TextFont", DefaultFont), setting(L"TextFontFile", L"")};
    appearance.settingsFont = {setting(L"SettingsFont", DefaultFont), setting(L"SettingsFontFile", L"")};
    appearance.trayFont = {setting(L"TrayFont", L""), setting(L"TrayFontFile", L"")};
    for (std::size_t i = 0; i < candidate.keys.size(); ++i)
        candidate.keys[i] = setting(Actions[i].setting, Actions[i].defaultKey);
    if (setting(L"LensShortcutConfigured", L"0") != L"1" && candidate.keys[static_cast<int>(Action::Lens)].empty())
        candidate.keys[static_cast<int>(Action::Lens)] = Actions[static_cast<int>(Action::Lens)].defaultKey;
    const auto shareIndex = static_cast<int>(Action::Share);
    if (setting(Actions[shareIndex].setting, L"@missing") == L"@missing") {
        const auto defaultShare = std::move(candidate.keys[shareIndex]);
        candidate.keys[shareIndex].clear();
        std::vector<Binding> existing;
        std::wstring problem;
        Binding share{};
        if (ParseBinding(defaultShare, share) && ParseSettings(candidate, existing, problem) &&
            std::none_of(existing.begin(), existing.end(), [&](const Binding& other) {
                return other.mods == share.mods && other.key == share.key;
            })) candidate.keys[shareIndex] = defaultShare;
    }
    auto& options = candidate.advanced;
    auto& highlight = options.highlight;
    highlight.enabled = setting(L"CaptureHighlight", L"1") == L"1";
    highlight.controls = setting(L"HighlightControls", L"1") == L"1";
    highlight.border = ReadColor(setting(L"HighlightBorder", L""), highlight.border);
    const auto brightness = 3 * GetRValue(highlight.border) + 6 * GetGValue(highlight.border) + GetBValue(highlight.border);
    highlight.borderAlternate = ReadColor(setting(L"HighlightBorderAlternate", L""),
                                          brightness < 1280 ? RGB(255, 255, 255) : highlight.borderAlternate);
    highlight.fill = ReadColor(setting(L"HighlightFill", L""), highlight.fill);
    highlight.borderOpacity = ReadNumber(setting(L"HighlightBorderOpacity", L""), highlight.borderOpacity, 0, 100);
    highlight.fillOpacity = ReadNumber(setting(L"HighlightFillOpacity", L""), highlight.fillOpacity, 0, 100);
    options.autoTrim = setting(L"AutoTrim", L"0") == L"1";
    options.cursor = setting(L"Cursor", L"0") == L"1";
    options.loupe = setting(L"Loupe", L"0") == L"1";
    options.snap = setting(L"Snap", L"1") == L"1";
    options.toolbarBottom = setting(L"ToolbarBottom", L"0") == L"1";
    options.filename = setting(L"Filename", options.filename.c_str());
    const bool oldDefaultName = options.filename == L"Kadr_{date}_{time}" || options.filename == L"Vyriz_{date}_{time}";
    if (oldDefaultName) options.filename = AdvancedOptions{}.filename;
    options.toolbar = setting(L"Toolbar", L"");
    options.delay = ReadNumber(setting(L"Delay", L""), 0, 0, 10);
    options.scrollTop = ReadNumber(setting(L"ScrollTop", L""), 0, 0, 2000);
    options.scrollBottom = ReadNumber(setting(L"ScrollBottom", L""), 0, 0, 2000);
    options.exportSize = ReadNumber(setting(L"ExportSize", L""), 100, 1, 100);
    options.exportWidth = ReadNumber(setting(L"ExportWidth", L""), 0, 0, 16384);
    options.memoryMiB = ReadNumber(setting(L"MemoryMiB", L""), 96, 16, 192);
    const auto oldDateFolders = setting(L"DateFolders", L"");
    const int migratedLayout = oldDateFolders == L"1" ? 2 : oldDateFolders == L"0" && !oldDefaultName ? 0 : 1;
    options.folderLayout = ReadNumber(setting(L"FolderLayout", L""), migratedLayout, 0, 2);
    options.keepUnsaved = setting(L"KeepUnsaved", L"0") == L"1";
    options.toolbarSize = ReadNumber(setting(L"ToolbarSize", L""), 32, 24, 48);
    for (std::size_t i = 0; i < options.profiles.size(); ++i) {
        auto& profile = options.profiles[i];
        const auto key = L"Profile" + std::to_wstring(i + 2);
        profile.copy = setting((key + L"Copy").c_str(), profile.copy ? L"1" : L"0") == L"1";
        profile.save = setting((key + L"Save").c_str(), profile.save ? L"1" : L"0") == L"1";
        profile.folder = setting((key + L"Folder").c_str(), L"");
        profile.output.format = static_cast<ImageFormat>(ReadNumber(setting((key + L"Format").c_str(), L""),
            int(profile.output.format), 0, int(ImageFormat::Count) - 1));
        profile.output.jpegQuality = ReadNumber(setting((key + L"Quality").c_str(), L""),
            profile.output.jpegQuality, 1, 100);
        profile.name = setting((key + L"Name").c_str(), L"").substr(0, 48);
        profile.applications = setting((key + L"Applications").c_str(), L"").substr(0, 512);
        profile.sharing = static_cast<ProfileSharing>(ReadNumber(setting((key + L"Sharing").c_str(), L""), 0, 0, 2));
        profile.ocr = setting((key + L"Ocr").c_str(), L"0") == L"1";
    }
    candidate.video.codec = ReadNumber(setting(L"VideoEncoder", L""), 0, 0, 3);
    candidate.video.width = ReadNumber(setting(L"VideoWidth", L""), 854, 0, 8192);
    candidate.video.height = ReadNumber(setting(L"VideoHeight", L""), 480, 0, 8192);
    candidate.video.fps = ReadNumber(setting(L"VideoFPS", L""), 10, 1, 60);
    candidate.video.bitrate = ReadNumber(setting(L"VideoBitrate", L""), 1600, 64, 100000);
    candidate.video.threads = ReadNumber(setting(L"VideoThreads", L""), 1, 1, 4);
    candidate.video.limitSeconds = ReadNumber(setting(L"VideoSeconds", L""), 0, 0, 86400);
    const int segmentSeconds = ReadNumber(setting(L"VideoSegmentSeconds", L""), 0, 0, 1800);
    if (std::find(std::begin(RecordingSplitIntervals), std::end(RecordingSplitIntervals), segmentSeconds) !=
        std::end(RecordingSplitIntervals)) candidate.video.segmentSeconds = segmentSeconds;
    candidate.video.quality = ReadNumber(setting(L"VideoQuality", L""), 7, 2, 31);
    candidate.video.cursor = ReadNumber(setting(L"VideoCursor", L""), 1, 0, 1);
    candidate.video.source = ReadNumber(setting(L"VideoSource", L""), 0, 0, 2);

    candidate.video.audio = setting(L"VideoAudio", L"");
    candidate.video.folder = setting(L"VideoFolder", L"");
    if (candidate.video.width == 1) candidate.video.width = 854;
    if (candidate.video.height == 1) candidate.video.height = 480;
    for (std::size_t i = 0; i < candidate.regions.size(); ++i) {
        auto& region = candidate.regions[i];
        const auto key = L"Region" + std::to_wstring(i + 1);
        const auto coordinates = setting((key + L"Pixels").c_str(), L"");
        RECT area{};
        if (swscanf(coordinates.c_str(), L"%ld,%ld,%ld,%ld", &area.left, &area.top, &area.right, &area.bottom) == 4 &&
            area.left >= -1000000 && area.top >= -1000000 && area.right <= 1000000 && area.bottom <= 1000000 &&
            !IsRectEmpty(&area)) region.area = area;
        region.name = setting((key + L"Name").c_str(), L"").substr(0, 48);
        region.layout = setting((key + L"Layout").c_str(), L"");
        region.windowPath = setting((key + L"WindowPath").c_str(), L"");
        if (!region.windowPath.empty() && (region.area.left < 0 || region.area.top < 0 ||
            region.area.right > 100000 || region.area.bottom > 100000)) region.area = {};
    }
    candidate.ocrLanguage = setting(L"OcrLanguage", L"").substr(0, 80);
    if (candidate.ocrLanguage.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-") !=
        std::wstring::npos) candidate.ocrLanguage.clear();
    return candidate;
}

std::wstring SettingsText(const Settings& settings) {
    std::wstring data = L"\ufeff[Kadr]\r\n";
    const auto add = [&data](const wchar_t* key, const std::wstring& value) {
        data += key;
        data += L'=';
        data += value;
        data += L"\r\n";
    };
    add(L"VideoEncoder", std::to_wstring(settings.video.codec));
    add(L"VideoWidth", std::to_wstring(settings.video.width));
    add(L"VideoHeight", std::to_wstring(settings.video.height));
    add(L"VideoFPS", std::to_wstring(settings.video.fps));
    add(L"VideoBitrate", std::to_wstring(settings.video.bitrate));
    add(L"VideoThreads", std::to_wstring(settings.video.threads));
    add(L"VideoSeconds", std::to_wstring(settings.video.limitSeconds));
    add(L"VideoSegmentSeconds", std::to_wstring(settings.video.segmentSeconds));
    add(L"VideoQuality", std::to_wstring(settings.video.quality));
    add(L"VideoCursor", std::to_wstring(settings.video.cursor));
    add(L"VideoSource", std::to_wstring(settings.video.source));

    add(L"VideoAudio", settings.video.audio);
    add(L"VideoFolder", settings.video.folder);
    add(L"Onboarded", L"1");
    add(L"Language", std::to_wstring(static_cast<int>(settings.language)));
    add(L"Copy", settings.copy ? L"1" : L"0");
    add(L"Save", settings.save ? L"1" : L"0");
    add(L"UploadScreenshots", settings.upload ? L"1" : L"0");
    add(L"ShareWithPreview", settings.shareWithPreview ? L"1" : L"0");
    add(L"LensNoticeAccepted", settings.lensNoticeAccepted ? L"1" : L"0");
    add(L"UploadProvider", settings.uploadProvider == UploadProvider::Kappa ? L"Kappa" : L"BasePic");
    add(L"MonitorScope", std::to_wstring(static_cast<int>(settings.monitorScope)));
    add(L"RightButton", settings.right ? L"1" : L"0");
    add(L"Notifications", settings.notify ? L"1" : L"0");
    add(L"RunAsAdmin", settings.runAsAdmin ? L"1" : L"0");
    add(L"Startup", settings.startup ? L"1" : L"0");
    add(L"UpdateCheck", settings.updates.check ? L"1" : L"0");
    add(L"UpdateAutomatic", settings.updates.automatic ? L"1" : L"0");
    add(L"UpdateNews", settings.updates.news ? L"1" : L"0");
    add(L"AutosaveSettings", settings.autosave ? L"1" : L"0");
    add(L"LensShortcutConfigured", L"1");
    add(L"CompactTray", settings.compactTray ? L"1" : L"0");
    for (std::size_t i = 0; i < settings.trayCommands.size(); ++i) {
        const auto command = settings.trayCommands[i];
        add((L"TrayCommand" + std::to_wstring(i + 1)).c_str(),
            TrayKey(command));
    }
    add(L"Folder", settings.folder);
    add(L"ImageFormat", ImageFormats[static_cast<int>(settings.output.format)].name);
    add(L"JpegQuality", std::to_wstring(settings.output.jpegQuality));
    add(L"ImportMegapixels", std::to_wstring(settings.importMegapixels));
    const auto& appearance = settings.appearance;
    add(L"Theme", std::to_wstring(static_cast<int>(appearance.theme)));
    add(L"Accent", std::to_wstring(appearance.accent));
    add(L"PanelColor", appearance.panel == CLR_INVALID ? L"" : std::to_wstring(appearance.panel));
    add(L"PenColor", std::to_wstring(appearance.pen));
    add(L"PenSize", std::to_wstring(appearance.penSize));
    add(L"ToolbarFont", appearance.toolbarFont.face);
    add(L"ToolbarFontFile", appearance.toolbarFont.file);
    add(L"TextFont", appearance.textFont.face);
    add(L"TextFontFile", appearance.textFont.file);
    add(L"SettingsFont", appearance.settingsFont.face);
    add(L"SettingsFontFile", appearance.settingsFont.file);
    add(L"TrayFont", appearance.trayFont.face);
    add(L"TrayFontFile", appearance.trayFont.file);
    const auto& options = settings.advanced;
    const auto& highlight = options.highlight;
    add(L"CaptureHighlight", highlight.enabled ? L"1" : L"0");
    add(L"HighlightControls", highlight.controls ? L"1" : L"0");
    add(L"HighlightBorder", std::to_wstring(highlight.border));
    add(L"HighlightBorderAlternate", std::to_wstring(highlight.borderAlternate));
    add(L"HighlightFill", std::to_wstring(highlight.fill));
    add(L"HighlightBorderOpacity", std::to_wstring(highlight.borderOpacity));
    add(L"HighlightFillOpacity", std::to_wstring(highlight.fillOpacity));
    add(L"AutoTrim", options.autoTrim ? L"1" : L"0");
    add(L"Cursor", options.cursor ? L"1" : L"0");
    add(L"Loupe", options.loupe ? L"1" : L"0");
    add(L"Snap", options.snap ? L"1" : L"0");
    add(L"ToolbarBottom", options.toolbarBottom ? L"1" : L"0");
    add(L"Filename", options.filename);
    add(L"Toolbar", options.toolbar);
    add(L"Delay", std::to_wstring(options.delay));
    add(L"ScrollTop", std::to_wstring(options.scrollTop));
    add(L"ScrollBottom", std::to_wstring(options.scrollBottom));
    add(L"ExportSize", std::to_wstring(options.exportSize));
    add(L"ExportWidth", std::to_wstring(options.exportWidth));
    add(L"MemoryMiB", std::to_wstring(options.memoryMiB));
    add(L"DateFolders", options.folderLayout ? L"1" : L"0");
    add(L"FolderLayout", std::to_wstring(options.folderLayout));
    add(L"KeepUnsaved", options.keepUnsaved ? L"1" : L"0");
    add(L"ToolbarSize", std::to_wstring(options.toolbarSize));
    for (std::size_t i = 0; i < options.profiles.size(); ++i) {
        const auto& profile = options.profiles[i];
        const auto key = L"Profile" + std::to_wstring(i + 2);
        add((key + L"Copy").c_str(), profile.copy ? L"1" : L"0");
        add((key + L"Save").c_str(), profile.save ? L"1" : L"0");
        add((key + L"Folder").c_str(), profile.folder);
        add((key + L"Format").c_str(), std::to_wstring(int(profile.output.format)));
        add((key + L"Quality").c_str(), std::to_wstring(profile.output.jpegQuality));
        add((key + L"Name").c_str(), profile.name);
        add((key + L"Applications").c_str(), profile.applications);
        add((key + L"Sharing").c_str(), std::to_wstring(int(profile.sharing)));
        add((key + L"Ocr").c_str(), profile.ocr ? L"1" : L"0");
    }
    for (std::size_t i = 0; i < settings.regions.size(); ++i) {
        const auto& region = settings.regions[i];
        const auto key = L"Region" + std::to_wstring(i + 1);
        const auto& r = region.area;
        add((key + L"Pixels").c_str(), std::to_wstring(r.left) + L"," + std::to_wstring(r.top) + L"," +
            std::to_wstring(r.right) + L"," + std::to_wstring(r.bottom));
        add((key + L"Name").c_str(), region.name);
        add((key + L"Layout").c_str(), region.layout);
        add((key + L"WindowPath").c_str(), region.windowPath);
    }
    add(L"OcrLanguage", settings.ocrLanguage);
    for (std::size_t i = 0; i < settings.keys.size(); ++i) add(Actions[i].setting, settings.keys[i]);
    return data;
}

bool App::writeSettings(const Settings& settings, const std::wstring& path) {
    const auto& destination = path.empty() ? settingsFile_ : path;
    if (destination.empty()) return false;
    const auto data = SettingsText(settings);

    const std::wstring temporary = destination + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    DWORD written = 0;
    const bool ok = WriteFile(file, data.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, destination.c_str());
        return true;
    }
    DeleteFileW(temporary.c_str());
    return false;
}

void App::configurePrintScreen(int id) {
    KillTimer(hwnd_, PrintScreenTimer);
    printScreen_ = {};
    if (!id && !hotkeyRecording_) adminPrint_.close();
    if (bool(id) != bool(printScreenId_)) {
        RAWINPUTDEVICE keyboard{1, 6, DWORD(id ? RIDEV_INPUTSINK : RIDEV_REMOVE), id ? hwnd_ : nullptr};
        if (!RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard))) id = 0;
    }
    printScreenId_ = id;
}

bool App::setBindings(const std::vector<Binding>& desired, std::wstring& problem) {
    for (const auto& key : bindings_) UnregisterHotKey(hwnd_, key.id);
    bindings_.clear();
    for (const auto& key : desired) {
        if (RegisterHotKey(hwnd_, key.id, key.mods | MOD_NOREPEAT, key.key)) {
            bindings_.push_back(key);
        } else {
            const auto action = (key.id - FirstHotkey) / KeysPerAction;
            if (!problem.empty()) problem += L"\n";
            problem += std::wstring(Tr(Actions[action].title)) + Tr(L" — Windows could not register this shortcut. It may be in use or reserved.");
        }
    }
    // Only back up a registered, unmodified region shortcut. Never start
    // uploads, recording or unattended captures from raw keyboard events.
    int regionKey = 0;
    for (const auto& key : bindings_) {
        const auto action = static_cast<Action>((key.id - FirstHotkey) / KeysPerAction);
        if (key.key == VK_SNAPSHOT && !key.mods && (action == Action::Inline || action == Action::Quick ||
            action == Action::After || action == Action::LightRegion)) regionKey = key.id;
    }
    configurePrintScreen(regionKey);
    return problem.empty();
}

bool App::applySettings(const Settings& candidate, std::wstring& problem, int* invalidAction) {
    const bool usesDefaultFolder = candidate.save || std::any_of(candidate.advanced.profiles.begin(),
        candidate.advanced.profiles.end(), [](const CaptureProfile& item) { return item.save && item.folder.empty(); });
    const bool relativeProfile = std::any_of(candidate.advanced.profiles.begin(), candidate.advanced.profiles.end(),
        [](const CaptureProfile& item) { return item.save && !item.folder.empty() && PathIsRelativeW(item.folder.c_str()); });
    if (relativeProfile || (usesDefaultFolder && (candidate.folder.empty() || PathIsRelativeW(candidate.folder.c_str())))) {
        problem = Tr(L"Choose a save folder or enter its full path.");
        return false;
    }
    std::vector<Binding> desired;
    if (!ParseSettings(candidate, desired, problem, invalidAction, &settings_)) return false;

    // Reuse working registrations when only non-keyboard settings changed.
    const bool keysChanged = candidate.keys != settings_.keys;
    auto previous = bindings_;
    const auto restoreKeys = [&] {
        if (!keysChanged) return;
        std::wstring ignored;
        setBindings(previous, ignored);
    };
    if (keysChanged) {
        // Existing unavailable shortcuts do not prevent fixing another action.
        setBindings(desired, problem);
        for (const auto& key : desired) {
            const int action = (key.id - FirstHotkey) / KeysPerAction;
            const bool changed = candidate.keys[action] != settings_.keys[action];
            const bool registered = std::any_of(bindings_.begin(), bindings_.end(),
                                                [&key](const Binding& active) { return active.id == key.id; });
            if (!registered && changed) {
                if (invalidAction) *invalidAction = action;
                restoreKeys();
                return false;
            }
        }
        // Keep the notice for optional shortcuts that the OS still owns.
    }
    const bool startupChanged = candidate.startup != settings_.startup;
    if (startupChanged && !SetStartup(candidate.startup)) {
        restoreKeys();
        problem = Tr(L"Windows could not change startup settings.");
        return false;
    }
    if (!writeSettings(candidate)) {
        if (startupChanged) SetStartup(settings_.startup);
        restoreKeys();
        problem = Tr(L"Could not write settings to LocalAppData.");
        return false;
    }
    cancelDelay();
    if (!candidate.advanced.keepUnsaved || (lastCapturePixels_ &&
        lastCapturePixels_->bytes() > std::size_t(candidate.advanced.memoryMiB) * 1024 * 1024))
        lastCapturePixels_.reset();
    if (settings_.upload != candidate.upload || settings_.uploadProvider != candidate.uploadProvider) {
        ++uploadEpoch_;
        pendingUploads_.erase(std::remove_if(pendingUploads_.begin(), pendingUploads_.end(),
            [](const auto& job) { return !job->lens && !job->explicitShare && job->removal.link.empty(); }), pendingUploads_.end());
    }
    settings_ = candidate;
    UiLanguage = settings_.language;
    updateTray();
    return true;
}

void App::addTray() {
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = TrayId;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = TrayMessage;
    icon.hIcon = icon_;
    wcscpy(icon.szTip, L"Vyriz");
    trayReady_ = Shell_NotifyIconW(NIM_ADD, &icon);
}

void App::updateTray() {
    if (!trayReady_) return;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = TrayId;
    icon.uFlags = NIF_TIP;
    if (recorder_.busy()) {
        const auto seconds = recorder_.elapsed();
        swprintf(icon.szTip, std::size(icon.szTip), L"Vyriz · %ls · %02u:%02u",
                      Tr(recorder_.paused() ? L"Recording paused" : recorder_.stopping() ? L"Finishing video" : L"Recording"),
                 unsigned(seconds / 60), unsigned(seconds % 60));
    } else if (scroll_)
        swprintf(icon.szTip, std::size(icon.szTip), L"%ls · %zu / %d px · %ls",
                 Tr(L"Scrolling capture"), scroll_->strips.size(), scroll_->height,
                 scroll_->paused ? Tr(L"F6 resume") : Tr(L"F7 undo · F8 finish"));
    else wcscpy(icon.szTip, L"Vyriz");
    Shell_NotifyIconW(NIM_MODIFY, &icon);
}

void App::report(const wchar_t* text, bool error, UINT_PTR retry) {
    retryNotice_ = retry;
    if (!trayReady_) {
        if (error) MessageBoxW(hwnd_, text, Title, MB_OK | MB_ICONWARNING);
        return;
    }
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = TrayId;
    icon.uFlags = NIF_INFO;
    icon.dwInfoFlags = (error ? NIIF_WARNING : NIIF_INFO) | NIIF_NOSOUND;
    wcscpy(icon.szInfoTitle, Title);
    wcsncpy(icon.szInfo, text, std::size(icon.szInfo) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &icon);
}

bool App::initialize(HINSTANCE instance) {
    active = this;
    instance_ = instance;
    icon_ = LoadIconW(instance, MAKEINTRESOURCEW(IDI_VYRIZ));
    InitCommonControls();
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = instance;
    type.lpfnWndProc = WindowProc;
    type.lpszClassName = WindowClass;
    type.hIcon = icon_;
    if (!RegisterClassExW(&type)) return false;
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, WindowClass, Title, WS_POPUP, 0, 0, 0, 0,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) return false;

    readSettings();
    if (settings_.startup) SetStartup(true);
    addTray();
    if (!trayReady_) SetTimer(hwnd_, TrayClickTimer, 1500, nullptr);
    std::vector<Binding> desired;
    std::wstring problem;
    if (!ParseSettings(settings_, desired, problem)) {
        desired.clear();
        for (std::size_t i = 0; i < settings_.keys.size(); ++i) settings_.keys[i] = Actions[i].defaultKey;
        std::wstring ignored;
        ParseSettings(settings_, desired, ignored);
    }
    setBindings(desired, problem);
    if (!problem.empty()) report(problem.c_str(), true);
    if (welcomeNeeded_) PostMessageW(hwnd_,WelcomeMessage,0,0);
    SetTimer(hwnd_, UpdateStartupTimer, 6000, nullptr);
    return true;
}

int App::run() {
    MSG event{};
    while (GetMessageW(&event, nullptr, 0, 0) > 0) {
        if (settingsWindow_ && (event.hwnd == settingsWindow_ || IsChild(settingsWindow_, event.hwnd)) &&
            IsDialogMessageW(settingsWindow_, &event)) continue;
        if (updateWindow_ && IsDialogMessageW(updateWindow_, &event)) continue;
        TranslateMessage(&event);
        DispatchMessageW(&event);
    }
    return static_cast<int>(event.wParam);
}

void App::EditorComplete(EditorResult result, Image image, RECT area) {
    if (result == EditorResult::SharePreview) {
        EditorInput input;
        input.previewShare = true;
        input.ocrLanguage = active->settings_.ocrLanguage;
        input.outputLabel = std::wstring(Tr(L"Public upload")) + L" · " + UploadProviderName(active->settings_.uploadProvider);
        OpenEditor(active->instance_, Mode::Inline, false, active->settings_.appearance, active->settings_.importMegapixels,
                   active->settings_.advanced, EditorComplete, input, std::move(image));
        return;
    }
    if (result == EditorResult::Captured || result == EditorResult::LocalCapture || result == EditorResult::Share ||
        result == EditorResult::DeferShare || result == EditorResult::Copy || result == EditorResult::Save ||
        result == EditorResult::SaveAs || result == EditorResult::Pin || result == EditorResult::Ocr ||
        result == EditorResult::ReviewSensitive || result == EditorResult::Lens || result == EditorResult::OcrCopy) {
        if (result == EditorResult::Captured && !IsRectEmpty(&area)) {
            active->lastRegion_ = area;
            active->finishExact(area);
        }
        active->output(std::move(image), result);
    }
    if (!IsEditorOpen()) active->shareCapture_ = false;
    if (result == EditorResult::Scroll) active->beginScroll(area);
    if (result == EditorResult::Record) active->beginRecording(area);
    if (result == EditorResult::BindRegion) active->finishBoundRegion(area);
    else if (result == EditorResult::Cancelled || result == EditorResult::Failed) active->anchorWindow_ = nullptr;
    if (result == EditorResult::Failed) active->report(Tr(L"Could not capture the screen."), true);
}

void App::cancelDelay() {
    KillTimer(hwnd_, DelayTimer);
    if (delayed_ && delayed_->display) DestroyWindow(delayed_->display);
    delayed_.reset();
}

void App::tickDelay() {
    if (!delayed_) return;
    auto& item = *delayed_;
    const auto now = GetTickCount64();
    if (now >= item.deadline && !trayPopup_) {
        const auto launch = item;
        cancelDelay();
        if (launch.display) DwmFlush();
        start(launch.action, launch.foreground, launch.profile, true);
        return;
    }
    const unsigned seconds = now < item.deadline ? static_cast<unsigned>((item.deadline - now + 999) / 1000) : 1;
    if (!item.display || seconds == item.secondsShown) return;
    item.secondsShown = seconds;
    const auto caption = std::wstring(Tr(L"Capture in")) + L" " + std::to_wstring(seconds) + L" s";
    SetWindowTextW(item.display, caption.c_str());
}

bool IsStillCapture(Action action) {
    switch (action) {
    case Action::Inline: case Action::Quick: case Action::After: case Action::Window: case Action::Screen:
    case Action::Scroll: case Action::PickWindow: case Action::Monitor: case Action::Repeat: case Action::Exact:
    case Action::Area1: case Action::Area2: case Action::Area3: case Action::BindRegion: case Action::PinRegion: case Action::Lens: case Action::Share: case Action::SharePreview: case Action::ShareNow: case Action::DeferShare: case Action::LightRegion: case Action::ReadTextCopy:
        return true;
    default: return false;
    }
}

bool MatchesApplication(const std::wstring& rules, const std::wstring& executable) {
    if (executable.empty()) return false;
    for (std::size_t start = 0; start < rules.size();) {
        const auto end = rules.find_first_of(L",;", start);
        auto item = Trim(rules.substr(start, end - start));
        if (item.size() >= 4 && !_wcsicmp(item.c_str() + item.size() - 4, L".exe")) item.resize(item.size() - 4);
        if (CompareStringOrdinal(item.c_str(), -1, executable.c_str(), -1, TRUE) == CSTR_EQUAL) return true;
        if (end == rules.npos) break;
        start = end + 1;
    }
    return false;
}

void App::start(Action action, HWND foreground, int profile, bool delayed) {
    if (exiting_ || choosingRecording_ || choosingRegion_ || hotkeyRecording_ || reviewingOcr_) return;
    if (recorder_.busy()) {
        if (action == Action::Record) stopRecording();
        else if (action == Action::RecordPause) toggleRecordingPause();
        else if (!recordingTrial_ && action == Action::RecordingMarker && recorder_.mark())
            report(Tr(L"Recording marker added."));
        return;
    }
    if (scroll_) {
        if (action == Action::Scroll) endScroll(true);
        return;
    }
    if (action == Action::RestorePins) { RestorePinnedClicks(); return; }
    if (action == Action::RecordingMarker || action == Action::RecordPause) return;
    if (settingsWindow_ && !IsStillCapture(action)) { SetForegroundWindow(settingsWindow_); return; }
    if (IsLightCaptureOpen()) { FocusLightCapture(); return; }
    if (IsEditorOpen()) { FocusEditor(); return; }
    if (!foreground) foreground = GetForegroundWindow();
    cancelDelay();
    if (settings_.advanced.delay && !delayed && action != Action::Record && action != Action::RecordTrial && action != Action::BindRegion && action != Action::OpenImage &&
        action != Action::ReadText && action != Action::ReadTextCopy && action != Action::VideoHistory && action != Action::RedactText && action != Action::Lens && action != Action::EditLast && action != Action::Draft &&
        action != Action::OpenClipboard && action != Action::DropImage && action != Action::History && action != Action::CompareSlider) {
        if (!SetTimer(hwnd_, DelayTimer, 100, nullptr)) {
            report(Tr(L"Could not start the capture timer."), true);
            return;
        }
        POINT cursor{};
        GetCursorPos(&cursor);
        MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
        RECT work = DesktopBounds();
        if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor))
            work = monitor.rcWork;
        HWND display = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", nullptr,
            WS_POPUP | WS_BORDER | SS_CENTER | SS_CENTERIMAGE, work.right - 208, work.top + 16, 192, 44,
            nullptr, nullptr, instance_, nullptr);
        delayed_ = Delayed{action, foreground, profile, GetTickCount64() + settings_.advanced.delay * 1000, display};
        if (display) {
            SendMessageW(display, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
            tickDelay();
            ShowWindow(display, SW_SHOWNOACTIVATE);
        } else report(Tr(L"Delayed capture scheduled. Open the tray menu to cancel."));
        return;
    }
    exactSlot_ = -1;
    activeProfile_ = profile;
    automaticProfile_ = false;
    const bool previewShare = action == Action::SharePreview || (action == Action::Share && settings_.shareWithPreview);
    shareCapture_ = action == Action::ShareNow || (action == Action::Share && !previewShare);
    lastAction_ = action;
    windowTitle_.clear();
    windowApp_.clear();
    const bool matchProfile = !profile && (action == Action::LightRegion || (IsStillCapture(action) && action < Action::OpenImage)) &&
        std::any_of(settings_.advanced.profiles.begin(), settings_.advanced.profiles.end(),
                    [](const auto& item) { return !item.applications.empty(); });
    if (IsStillCapture(action) && foreground && foreground != hwnd_) {
        const auto path = WindowProcessPath(foreground);
        if (!path.empty()) {
            windowApp_ = path.substr(path.find_last_of(L"\\/") + 1);
            if (windowApp_.size() > 4 && _wcsicmp(windowApp_.c_str() + windowApp_.size() - 4, L".exe") == 0)
                windowApp_.resize(windowApp_.size() - 4);
        }
    }
    if (matchProfile) {
        const auto& profiles = settings_.advanced.profiles;
        const auto found = std::find_if(profiles.begin(), profiles.end(), [&](const auto& item) {
            return MatchesApplication(item.applications, windowApp_);
        });
        if (found != profiles.end()) {
            activeProfile_ = static_cast<int>(found - profiles.begin()) + 1;
            automaticProfile_ = true;
        }
    }
    if (settings_.advanced.filename.find(L"{window}") != std::wstring::npos) {
        wchar_t title[256]{};
        if (foreground && foreground != hwnd_) GetWindowTextW(foreground, title, std::size(title));
        windowTitle_ = title;
    }
    const auto open = [&](Mode mode, bool right = false) {
        EditorInput input;
        input.captureBounds = CaptureBounds(settings_.monitorScope, foreground);
        input.previewShare = previewShare;
        input.pinResult = action == Action::PinRegion;
        if (mode == Mode::DeferShare) input.outputLabel = Tr(L"Save for later");
        else if (mode != Mode::Lens && mode != Mode::Recording && mode != Mode::ReadText && mode != Mode::ReviewSensitive)
            input.outputLabel = previewShare
                ? std::wstring(Tr(L"Public upload")) + L" · " + UploadProviderName(settings_.uploadProvider)
                : captureLabel();
        OpenEditor(instance_, mode, right, settings_.appearance, settings_.importMegapixels,
                   settings_.advanced, EditorComplete, input);
    };
    const bool cursor = settings_.advanced.cursor;
    switch (action) {
    case Action::Exact: exactCapture(-1, foreground); break;
    case Action::BindRegion: bindRegion(foreground); break;
    case Action::OpenImage: openImage(); break;
    case Action::OpenClipboard: openClipboardImage(); break;
    case Action::DropImage: openDropWindow(); break;
    case Action::History: openHistory(); break;
    case Action::VideoHistory: openVideoHistory(); break;
    case Action::Draft: recoverDraft(); break;
    case Action::DeferShare: open(Mode::DeferShare); break;
    case Action::Share: case Action::SharePreview: case Action::ShareNow: case Action::PinRegion: open(Mode::Quick); break;
    case Action::CompareSlider: compare(true); break;
    case Action::EditLast: editLastCapture(); break;
    case Action::LightRegion:
    case Action::ReadTextCopy: {
        const bool copyText = action == Action::ReadTextCopy;
        if (copyText && quickOcrWorker_) {
            report(Tr(L"Text recognition is already running."), true);
            break;
        }
        auto options = settings_.advanced;
        if (copyText) options.cursor = false;
        if (!OpenLightCapture(instance_, CaptureBounds(settings_.monitorScope, foreground), options,
                              copyText ? EditorResult::OcrCopy : EditorResult::Captured, EditorComplete))
            report(Tr(L"Could not open the lightweight region selector."), true);
        break;
    }
    case Action::ReadText: open(Mode::ReadText); break;
    case Action::RedactText: open(Mode::ReviewSensitive); break;
    case Action::Lens: {
        if (!settings_.lensNoticeAccepted) {
            const auto message = std::wstring(Tr(L"Search uploads the selected region and opens Google Lens. Anyone with the link can view it.")) +
                L"\n\n" + Tr(L"Image host") + L": " + UploadProviderName(settings_.uploadProvider);
            choosingRegion_ = true;
            const bool accepted = MessageBoxW(settingsWindow_ ? settingsWindow_ : hwnd_, message.c_str(),
                L"Google Lens", MB_OKCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON2) == IDOK;
            choosingRegion_ = false;
            if (!accepted || exiting_) return;
            settings_.lensNoticeAccepted = true;
            if (!writeSettings(settings_)) report(Tr(L"Could not write settings to LocalAppData."), true);
        }
        open(Mode::Lens);
        break;
    }
    case Action::Area1: case Action::Area2: case Action::Area3:
        exactCapture(static_cast<int>(action) - static_cast<int>(Action::Area1), foreground);
        break;
    case Action::RecordTrial:
        recordingTrial_ = true;
        trialCancelled_ = false;
        recordingOptions_ = settings_.video;
        open(Mode::Recording);
        break;
    case Action::Record: {
        recordingTrial_ = false;
        choosingRecording_ = true;
        recordingOptions_ = settings_.video;
        const bool confirmed = PickVideoSource(hwnd_, settings_.appearance, recordingOptions_);
        choosingRecording_ = false;
        if (!confirmed || exiting_) return;
        if (recordingOptions_.source == 0) {
            open(Mode::Recording);
        } else {
            RECT area = DesktopBounds();
            if (recordingOptions_.source == 1) {
                POINT mouse{};
                GetCursorPos(&mouse);
                MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
                if (GetMonitorInfoW(MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &monitor))
                    area = monitor.rcMonitor;
            }
            beginRecording(area);
        }
        break;
    }
    case Action::Inline: open(Mode::Inline, settings_.right); break;
    case Action::Quick: open(Mode::Quick); break;
    case Action::After: open(Mode::After); break;
    case Action::Scroll: open(Mode::Scroll); break;
    case Action::PickWindow: open(Mode::WindowPick); break;
    case Action::Monitor: {
        POINT mouse{};
        GetCursorPos(&mouse);
        MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
        if (GetMonitorInfoW(MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &monitor))
            output(Image::Capture(monitor.rcMonitor, cursor));
        break;
    }
    case Action::Repeat: {
        const RECT desktop = DesktopBounds();
        RECT region{};
        if (IntersectRect(&region, &desktop, &lastRegion_)) output(Image::Capture(region, cursor));
        else report(Tr(L"Capture a region first."), true);
        break;
    }
    case Action::Window: {
        if (!foreground || foreground == hwnd_ || IsIconic(foreground)) {
            report(Tr(L"First select a window to capture."), true);
            return;
        }
        RECT window{};
        if (FAILED(DwmGetWindowAttribute(foreground, DWMWA_EXTENDED_FRAME_BOUNDS, &window, sizeof(window))) &&
            !GetWindowRect(foreground, &window)) {
            report(Tr(L"Could not determine window bounds."), true);
            return;
        }
        const RECT desktop = DesktopBounds();
        RECT clipped{};
        if (!IntersectRect(&clipped, &desktop, &window)) {
            report(Tr(L"The selected window is off screen."), true);
            return;
        }
        output(Image::Capture(clipped, cursor));
        break;
    }
    case Action::Screen: output(Image::Capture(DesktopBounds(), cursor)); break;
    default: break;
    }
}

CaptureProfile App::captureProfile() const {
    return activeProfile_ ? settings_.advanced.profiles[activeProfile_ - 1]
                          : CaptureProfile{settings_.copy, settings_.save, settings_.folder, settings_.output};
}

bool App::captureUploads() const {
    if (automaticProfile_) return false;
    const auto mode = activeProfile_ ? settings_.advanced.profiles[activeProfile_ - 1].sharing
                                    : ProfileSharing::Inherit;
    return shareCapture_ || mode == ProfileSharing::Share || (mode == ProfileSharing::Inherit && settings_.upload);
}

void App::recoverDraft() {
    const auto drafts = EditorDraftFiles();
    if (drafts.empty()) {
        report(Tr(L"No editor draft is available."), true);
        return;
    }
    std::vector<std::wstring> labels;
    for (const auto& path : drafts) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        FILETIME local{};
        SYSTEMTIME modified{};
        GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data);
        FileTimeToLocalFileTime(&data.ftLastWriteTime, &local);
        FileTimeToSystemTime(&local, &modified);
        wchar_t label[75]{};
        std::swprintf(label, std::size(label), L"%zu  ·  %04u-%02u-%02u %02u:%02u:%02u",
                      labels.size() + 1, modified.wYear, modified.wMonth, modified.wDay,
                      modified.wHour, modified.wMinute, modified.wSecond);
        labels.emplace_back(label);
    }
    std::vector<InputField> fields{{L"Editor draft", L"0", std::move(labels)}};
    choosingRegion_ = true;
    const bool chosen = EditFields(hwnd_, settings_.appearance, L"Recover editor draft", fields);
    choosingRegion_ = false;
    if (!chosen || exiting_) return;
    EditorInput input;
    input.file = drafts[FieldNumber(fields.front().value, 0, int(drafts.size() - 1), 0)];
    input.localOnly = true;
    OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, input);
}

std::wstring App::captureLabel() const {
    const auto profile = captureProfile();
    auto label = profile.name.empty() ? std::wstring(Tr(activeProfile_ ? ProfileNames[activeProfile_ - 1] : L"Main profile"))
                                      : profile.name;
    label += L" · ";
    if (shareCapture_) return std::wstring(Tr(L"Public upload")) + L" · " + UploadProviderName(settings_.uploadProvider);
    if (profile.ocr) return label + L"OCR";
    if (profile.copy) label += Tr(L"Clipboard");
    if (profile.copy && profile.save) label += L" + ";
    if (profile.save) label += ImageFormats[static_cast<int>(profile.output.format)].name;
    if (captureUploads()) {
        if (profile.copy || profile.save) label += L" + ";
        label += Tr(L"Upload");
    } else if (!profile.copy && !profile.save) label += Tr(L"No automatic output");
    return label;
}

void App::editLastCapture() {
    EditorInput input;
    Image document;
    const Image* pixels = lastCapturePixels_.get();
    if (!pixels && captureNumber_ && lastCapturePath_.empty()) {
        if (saving_ && saving_->captureNumber == captureNumber_) pixels = &saving_->source();
        else {
            const auto waiting = std::find_if(pending_.begin(), pending_.end(), [this](const auto& job) {
                return job->captureNumber == captureNumber_;
            });
            if (waiting != pending_.end()) pixels = &(*waiting)->source();
        }
    }
    if (pixels) {
        document = pixels->crop(pixels->bounds());
        if (!document) {
            report(Tr(L"Could not reopen the capture within the memory limit."), true);
            return;
        }
    } else {
        input.file = lastCapturePath_;
        if (input.file.empty() && !captureNumber_) {
            const auto files = recentFiles();
            if (!files.empty()) input.file = files.front();
        }
        if (input.file.empty()) {
            report(Tr(L"No capture is available to reopen."), true);
            return;
        }
        input.picture = true;
    }
    input.outputLabel = captureLabel();
    OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, input, std::move(document));
}

void App::startQuickOcr(Image image) {
    if (quickOcrWorker_ || exiting_) return;
    quickOcrClipboard_ = GetClipboardSequenceNumber();
    quickOcrCancel_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (quickOcrCancel_)
        quickOcrWorker_ = StartOcr(hwnd_, std::make_shared<Image>(std::move(image)), quickOcrCancel_,
                                   settings_.ocrLanguage, QuickOcrMessage);
    if (quickOcrWorker_) return;
    closeQuickOcr(false);
    report(Tr(L"Could not start text recognition."), true);
}

void App::closeQuickOcr(bool cancel) {
    if (quickOcrWorker_) {
        if (cancel) SetEvent(quickOcrCancel_);
        WaitForSingleObject(quickOcrWorker_, INFINITE);
        CloseHandle(quickOcrWorker_);
        quickOcrWorker_ = nullptr;
    }
    if (quickOcrCancel_) {
        CloseHandle(quickOcrCancel_);
        quickOcrCancel_ = nullptr;
    }
    if (cancel) {
        MSG message{};
        while (PeekMessageW(&message, hwnd_, QuickOcrMessage, QuickOcrMessage, PM_REMOVE))
            delete reinterpret_cast<OcrResult*>(message.lParam);
    }
}

void App::completeQuickOcr(const OcrResult& result) {
    closeQuickOcr(false);
    lastOcrError_ = result.status;
    if (exiting_) return;
    if (result.status != ERROR_SUCCESS) {
        report(Tr(result.status == ERROR_RESOURCE_LANG_NOT_FOUND
            ? L"This OCR language is unavailable. Choose an installed language and try again."
            : L"Could not recognize text. Check the Windows OCR language settings."), true);
        return;
    }
    if (Trim(result.text).empty()) {
        report(Tr(L"No text was found in the selected region."), true);
        return;
    }
    if (clipboard_ || (quickOcrClipboard_ && quickOcrClipboard_ != GetClipboardSequenceNumber())) {
        report(Tr(L"The clipboard changed during recognition. The new clipboard contents were kept."), true);
        return;
    }
    if (!CopyText(hwnd_, result.text)) {
        report(Tr(L"Could not copy the recognized text."), true);
        return;
    }
    report(Tr(L"Recognized text copied to the clipboard."));
}

void App::output(Image image, EditorResult result) {
    if (!image) { report(Tr(L"Could not capture the screen."), true); return; }
    if (result == EditorResult::OcrCopy) { startQuickOcr(std::move(image)); return; }
    if (result == EditorResult::Pin) { PinImage(instance_, std::move(image)); return; }
    if (result == EditorResult::Captured && captureProfile().ocr && !shareCapture_) result = EditorResult::Ocr;
    if (result == EditorResult::Ocr || result == EditorResult::ReviewSensitive) {
        if (reviewingOcr_ || exiting_) return;
        reviewingOcr_ = true;
        const HWND editorWindow = GetEditorWindow();
        const auto review = ShowOcrReview(editorWindow ? editorWindow : hwnd_, settings_.appearance, std::move(image),
                                          settings_.ocrLanguage, result == EditorResult::ReviewSensitive);
        reviewingOcr_ = false;
        lastOcrError_ = review.status;
        if (!exiting_ && review.language != settings_.ocrLanguage) {
            auto update = settings_;
            update.ocrLanguage = review.language;
            if (writeSettings(update)) settings_.ocrLanguage = std::move(update.ocrLanguage);
            else report(Tr(L"Could not write settings to LocalAppData."), true);
        }
        return;
    }
    const auto& options = settings_.advanced;
    const auto profile = captureProfile();
    const bool share = result == EditorResult::Share;
    const bool capture = result == EditorResult::Captured || result == EditorResult::LocalCapture || share;
    const bool lens = result == EditorResult::Lens;
    if (capture) {
        ++captureNumber_;
        lastCapturePixels_.reset();
        lastCapturePath_.clear();
    }
    const bool allowCache = capture && options.keepUnsaved;
    const auto cacheLimit = std::min(UnsavedLimit, std::size_t(options.memoryMiB) * 1024 * 1024);
    const bool copy = result == EditorResult::Copy || (capture && profile.copy);
    const bool save = result == EditorResult::Save || result == EditorResult::SaveAs ||
                      (capture && profile.save);
    const bool defer = result == EditorResult::DeferShare;
    const bool upload = defer || lens || share || (result == EditorResult::Captured && captureUploads());
    if (!copy && !save && !upload && !allowCache) return;
    const int width = lens ? image.width : options.exportWidth ? options.exportWidth
                    : std::max(1, MulDiv(image.width, options.exportSize, 100));
    if (width != image.width) {
        auto resized = ResizeImage(image, width, std::max(1, MulDiv(image.height, width, image.width)));
        if (!resized) {
            report(Tr(L"Could not resize the image within the memory limit."), true);
            return;
        }
        image = std::move(resized);
    }
    auto outputOptions = lens ? ExportOptions{} : profile.output;
    std::wstring path;
    if (result == EditorResult::SaveAs) {
        constexpr wchar_t filter[] = L"PNG (*.png)\0*.png\0JPEG (*.jpg)\0*.jpg\0BMP (*.bmp)\0*.bmp\0TIFF (*.tiff)\0*.tiff\0";
        DWORD index = static_cast<DWORD>(outputOptions.format) + 1;
        path = PickPath(hwnd_, true, filter, nullptr, &index);
        if (path.empty()) return;
        outputOptions.format = static_cast<ImageFormat>(index - 1);
        const auto dot = path.find_last_of(L'.'), slash = path.find_last_of(L"\\/");
        if (dot == std::wstring::npos || dot < slash) path += ImageFormats[index - 1].extension;
        else {
            const auto extension = Lower(path.substr(dot));
            if (extension == L".png") outputOptions.format = ImageFormat::Png;
            else if (extension == L".jpg" || extension == L".jpeg") outputOptions.format = ImageFormat::Jpeg;
            else if (extension == L".bmp") outputOptions.format = ImageFormat::Bmp;
            else if (extension == L".tiff" || extension == L".tif") outputOptions.format = ImageFormat::Tiff;
            else path += ImageFormats[index - 1].extension;
        }
    }
    GdiFlush();
    const bool keep = allowCache && image.bytes() <= cacheLimit;
    auto shared = copy || keep ? std::make_shared<Image>(std::move(image)) : nullptr;
    if (keep) lastCapturePixels_ = shared;
    if (copy) {
        clipboard_ = shared;
        clipboardState_ = ClipboardState::Pending;
        clipboardRetries_ = 8;
        tryClipboard();
    }
    if (save || upload) {
        auto job = std::make_unique<SaveJob>();
        job->image = std::move(image);
        job->shared = std::move(shared);
        job->folder = profile.folder.empty() ? settings_.folder : profile.folder;
        SYSTEMTIME now{};
        GetLocalTime(&now);
        if (options.folderLayout && path.empty() && save) {
            wchar_t folder[16]{};
            std::swprintf(folder, std::size(folder), options.folderLayout == 2 ? L"%04u\\%02u" : L"%04u-%02u", now.wYear, now.wMonth);
            job->folder = JoinPath(job->folder, folder);
        }
        job->name = NewFilename(options.filename, windowTitle_, windowApp_, ++fileCounter_, now);
        job->path = std::move(path);
        job->captureNumber = capture ? captureNumber_ : 0;
        if (capture) job->application = windowApp_;
        job->uploadOnly = !save;
        job->lens = lens;
        job->deferShare = defer;
        job->explicitShare = defer || share || (result == EditorResult::Captured &&
            (shareCapture_ || profile.sharing == ProfileSharing::Share));
        if (upload) {
            job->uploadEpoch = uploadEpoch_;
            job->uploadProvider = settings_.uploadProvider;
            job->clipboardSequence = GetClipboardSequenceNumber();
        }
        job->options = outputOptions;
        job->notify = hwnd_;
        enqueue(std::move(job));
    }
}

void App::tryClipboard() {
    if (!clipboard_) return;
    if (CopyImage(hwnd_, *clipboard_)) {
        clipboard_.reset();
        KillTimer(hwnd_, ClipboardTimer);
        clipboardState_ = ClipboardState::Copied;
        if (settings_.notify) report(Tr(L"Screenshot copied to the clipboard."));
        return;
    }
    if (--clipboardRetries_ > 0 && SetTimer(hwnd_, ClipboardTimer, 30, nullptr)) return;
    clipboard_.reset();
    KillTimer(hwnd_, ClipboardTimer);
    clipboardState_ = ClipboardState::Failed;
    report(Tr(L"Could not copy the screenshot. Another app may be using the clipboard."), true);
}

void App::enqueue(std::unique_ptr<SaveJob> job) {
    if (!job->uploadOnly) job->recoveryDirectory = recoveryDirectory_;
    job->sequence = ++nextSequence_;
    std::size_t queuedBytes = job->source().bytes();
    if (saving_) queuedBytes += saving_->source().bytes();
    for (const auto& queued : pending_) queuedBytes += queued->source().bytes();
    if ((saving_ || !pending_.empty()) && (queuedBytes > 96u * 1024 * 1024 || pending_.size() >= 6)) {
        job->error = ERROR_BUSY;
        PreserveFailedSave(*job);
        saveOutcome(std::move(job), true);
        return;
    }
    pending_.push_back(std::move(job));
    startSave();
}

void App::startSave() {
    while (!saving_ && !pending_.empty()) {
        saving_ = std::move(pending_.front());
        pending_.pop_front();
        worker_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, SaveWorker, saving_.get(), 0, nullptr));
        if (worker_) return;
        RunSave(*saving_);
        completeSave(true);
    }
}

void App::completeSave(bool notify) {
    if (!saving_) return;
    if (worker_) {
        WaitForSingleObject(worker_, INFINITE);
        CloseHandle(worker_);
        worker_ = nullptr;
    }
    saveOutcome(std::move(saving_), notify);
}

namespace {
constexpr std::size_t FailedSaveBytes = 96u * 1024u * 1024u;

std::wstring SaveJobName(const SaveJob& job) {
    if (!job.path.empty()) return job.path.substr(job.path.find_last_of(L"\\/") + 1);
    return job.name + ImageFormats[static_cast<unsigned>(job.options.format)].extension;
}

const wchar_t* SaveFailure(DWORD error) {
    if (error == ERROR_BUSY) return Tr(L"The save queue is busy.");
    if (error == ERROR_CRC) return Tr(L"The recovery copy is missing or damaged.");
    if (error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL) return Tr(L"The disk is full.");
    if (error == ERROR_ACCESS_DENIED || error == ERROR_WRITE_PROTECT) return Tr(L"The destination is not writable.");
    if (error == ERROR_PATH_NOT_FOUND || error == ERROR_DIRECTORY || error == ERROR_INVALID_DRIVE ||
        error == ERROR_BAD_NETPATH || error == ERROR_NOT_READY) return Tr(L"The destination folder is unavailable.");
    return Tr(L"Could not write the screenshot.");
}
}

void App::loadFailedSaves() {
    for (auto& entry : ReadRecoverySaves(recoveryDirectory_)) {
        auto job = std::make_unique<SaveJob>();
        job->recoveryFile = std::move(entry.file);
        job->recoveryBytes = entry.bytes;
        job->name = std::move(entry.name);
        job->folder = std::move(entry.folder);
        job->path = std::move(entry.path);
        job->application = std::move(entry.application);
        job->options = entry.options;
        job->error = entry.error;
        job->sequence = ++nextSequence_;
        job->notify = hwnd_;
        failedSaves_.push_front(std::move(job));
    }
    trimFailedSaves();
}

bool App::trimFailedSaves() {
    std::uint64_t disk = 0;
    std::size_t memory = 0;
    for (const auto& entry : failedSaves_) {
        disk += entry->recoveryBytes;
        memory += entry->source().bytes();
    }
    bool removed = false;
    while (failedSaves_.size() > RecoverySaveLimit || disk > RecoverySaveBytes || memory > FailedSaveBytes) {
        const auto oldest = std::find_if(failedSaves_.rbegin(), failedSaves_.rend(), [&](const auto& item) {
            if (item == failedSaves_.front()) return false;
            return failedSaves_.size() > RecoverySaveLimit || (disk > RecoverySaveBytes && item->recoveryBytes) ||
                   (memory > FailedSaveBytes && item->source().bytes());
        });
        if (oldest == failedSaves_.rend() || !DeleteRecoverySave((*oldest)->recoveryFile)) break;
        disk -= (*oldest)->recoveryBytes;
        memory -= (*oldest)->source().bytes();
        failedSaves_.erase(std::prev(oldest.base()));
        removed = true;
    }
    return removed;
}

bool App::hasVolatileSaves() const {
    return std::any_of(failedSaves_.begin(), failedSaves_.end(),
                       [](const auto& job) { return job->recoveryFile.empty(); });
}

void App::saveOutcome(std::unique_ptr<SaveJob> result, bool notify) {
    if (result->uploadOnly) {
        if (result->deferShare || (notify && (result->lens || result->explicitShare || (settings_.upload && result->uploadEpoch == uploadEpoch_)))) {
            if (result->saved) queueUpload(*result);
            else report(Tr(L"Could not prepare the screenshot for upload."), true);
        }
        return;
    }
    lastSaveError_ = result->error;
    saveFailed_ = !result->saved;
    if (saveFailed_) {
        const auto sequence = result->sequence;
        const bool persisted = !result->recoveryFile.empty();
        if (persisted) {
            result->image = {};
            result->shared.reset();
        }
        failedSaves_.push_front(std::move(result));
        const bool removed = trimFailedSaves();
        if (notify) {
            const auto& item = *failedSaves_.front();
            auto name = SaveJobName(item);
            if (name.size() > 72) name = name.substr(0, 69) + L"…";
            auto message = name + L"\n" + SaveFailure(item.error) + L" " +
                Tr(L"Click to choose another folder.");
            if (!persisted) message += L"\n" + std::wstring(Tr(L"The recovery copy could not be saved. Keep Vyriz open."));
            if (removed) message += L"\n" + std::wstring(Tr(L"The oldest screenshot was removed from the full save queue."));
            report(message.c_str(), true, sequence);
        }
        return;
    }
    if (notify && result->recoveryCleanupFailed)
        report(Tr(L"The screenshot saved, but the recovery copy could not be removed."), true);
    lastSaved_ = result->savedPath;
    if (result->captureNumber && result->captureNumber == captureNumber_) {
        lastCapturePath_ = lastSaved_;
        lastCapturePixels_.reset();
    }
    if (!lastSaved_.empty()) {
        recent_.erase(std::remove(recent_.begin(), recent_.end(), lastSaved_), recent_.end());
        recent_.push_front(lastSaved_);
        if (recent_.size() > 8) recent_.pop_back();
        if (!result->path.empty() || !result->application.empty()) {
            history_.remember(lastSaved_, result->application);
            SetTimer(hwnd_, HistoryTimer, 1200, nullptr);
        }
    }
    if (notify && settings_.notify) {
        auto message = std::wstring(Tr(L"Screenshot saved.")) + L" " + lastSaved_;
        report(message.c_str());
    }
    if (notify && (result->explicitShare || (settings_.upload && result->uploadEpoch == uploadEpoch_))) queueUpload(*result);
}

void App::queueUpload(const SaveJob& job) {
    const bool temporary = job.uploadOnly || !BrowserImage(job.options.format);
    const auto& path = temporary && !job.uploadOnly ? job.uploadPath : job.savedPath;
    if (path.empty()) {
        report(Tr(L"Could not prepare the screenshot for upload."), true);
        return;
    }
    auto task = std::make_shared<UploadJob>();
    const DWORD flags = FILE_FLAG_SEQUENTIAL_SCAN | (temporary ? FILE_FLAG_DELETE_ON_CLOSE : 0);
    task->file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, flags, nullptr);
    if (task->file == INVALID_HANDLE_VALUE) {
        report(Tr(L"Could not open the screenshot for upload."), true);
        return;
    }
    task->notify = hwnd_;
    task->captureNumber = job.captureNumber;
    task->clipboardSequence = job.clipboardSequence;
    task->lens = job.lens;
    task->explicitShare = job.explicitShare;
    task->provider = job.uploadProvider;
    task->captureKey = job.captureKey;
    const auto source = !job.sourcePath.empty() ? job.sourcePath : !job.uploadOnly ? job.savedPath : std::wstring{};
    task->name = L"#" + std::to_wstring(++uploadCount_) + L" · " +
        (source.empty() ? job.name : source.substr(source.find_last_of(L"\\/") + 1));
    if (!task->captureKey.empty() && !temporary) {
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(task->file, &info) || !SameCaptureKey(task->captureKey,
            CaptureUploadKey(path, info.ftLastWriteTime, info.nFileSizeHigh, info.nFileSizeLow))) {
            report(Tr(L"The capture changed before it could be shared."), true);
            return;
        }
    }
    task->jpeg = job.options.format == ImageFormat::Jpeg;
    if (job.deferShare) {
        if (deferUpload(task)) {
            report(Tr(L"Screenshot saved to the deferred upload queue."));
            refreshUploadQueue();
        }
        else report(Tr(L"Could not save for later. The queue holds up to 8 images of at most 32 MiB each."), true);
        return;
    }
    if (pendingUploads_.size() >= 8) {
        rememberFailedUpload(std::move(task), Tr(L"The upload queue is full. Retry the last upload from the tray."));
        refreshUploadQueue();
        return;
    }
    pendingUploads_.push_back(std::move(task));
    startUpload();
    refreshUploadQueue();
}

namespace {
constexpr std::size_t DeferredLimit = 8;
constexpr LONGLONG DeferredBytes = 32LL * 1024 * 1024;

bool DeferredSize(HANDLE file) {
    LARGE_INTEGER size{};
    return GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= DeferredBytes;
}
}

void App::loadDeferredUploads() {
    if (settingsFile_.empty()) return;
    const auto folder = settingsFile_ + L".deferred";
    WIN32_FIND_DATAW entry{};
    const auto search = FindFirstFileW(JoinPath(folder, L"*").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        if (entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const std::wstring filename = entry.cFileName;
        if (filename.size() < 16 || filename[1] != L'-' || filename[10] != L'-' || (filename.front() != L'B' && filename.front() != L'K')) continue;
        const auto path = JoinPath(folder, filename);
        const auto extension = filename.substr(filename.find_last_of(L'.') + 1);
        if (extension == L"part") {
            DeleteFileW(path.c_str());
            continue;
        }
        if ((extension != L"png" && extension != L"jpg") || entry.nFileSizeHigh ||
            !entry.nFileSizeLow || entry.nFileSizeLow > DeferredBytes || deferredUploads_.size() >= DeferredLimit) continue;
        auto task = std::make_shared<UploadJob>();
        task->name = filename.substr(11);
        task->deferredPath = path;
        task->provider = filename.front() == L'K' ? UploadProvider::Kappa : UploadProvider::BasePic;
        task->jpeg = extension == L"jpg";
        task->explicitShare = true;
        task->notify = hwnd_;
        deferredUploads_.push_back(std::move(task));
    } while (FindNextFileW(search, &entry));
    FindClose(search);
}

bool App::deferUpload(const std::shared_ptr<UploadJob>& task) {
    const auto count = deferredUploads_.size() + (upload_ && !upload_->deferredPath.empty() ? 1 : 0) +
        std::count_if(pendingUploads_.begin(), pendingUploads_.end(), [](const auto& item) { return !item->deferredPath.empty(); });
    if (settingsFile_.empty() || count >= DeferredLimit || !DeferredSize(task->file)) return false;
    const auto folder = settingsFile_ + L".deferred";
    if (!EnsureFolder(folder)) return false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        auto name = task->name.substr(0, 96);
        for (auto& ch : name) if (ch < 32 || std::wcschr(L"<>:\"/\\|?*", ch)) ch = L'_';
        auto token = RandomFilenameToken();
        token.resize(8, L'0');
        const auto path = JoinPath(folder, std::wstring(task->provider == UploadProvider::Kappa ? L"K-" : L"B-") +
            token + L"-" + name + (task->jpeg ? L".jpg" : L".png"));
        const auto temporary = path + L".part";
        const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) continue;
        LARGE_INTEGER previous{};
        const bool positioned = SetFilePointerEx(task->file, {}, &previous, FILE_CURRENT) &&
                                SetFilePointerEx(task->file, {}, nullptr, FILE_BEGIN);
        bool copied = positioned;
        std::array<char, 64 * 1024> buffer{};
        DWORD size = 0, written = 0;
        while (copied) {
            copied = ReadFile(task->file, buffer.data(), DWORD(buffer.size()), &size, nullptr) != FALSE;
            if (!copied || !size) break;
            copied = WriteFile(file, buffer.data(), size, &written, nullptr) && written == size;
        }
        copied = copied && FlushFileBuffers(file);
        CloseHandle(file);
        if (copied && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
            CloseHandle(task->file);
            task->file = INVALID_HANDLE_VALUE;
            task->lens = false;
            task->result = {};
            task->error.clear();
            task->deferredPath = path;
            deferredUploads_.push_back(task);
            return true;
        }
        if (positioned) SetFilePointerEx(task->file, previous, nullptr, FILE_BEGIN);
        DeleteFileW(temporary.c_str());
        return false;
    }
    return false;
}

void App::resumeDeferredUpload(HWND owner, const std::shared_ptr<UploadJob>& task) {
    const auto prompt = std::wstring(Tr(L"Upload this saved capture? Anyone with the link can view it.")) +
        L"\n\n" + task->name + L"\n" + UploadProviderName(task->provider);
    const bool accepted = MessageBoxW(owner, prompt.c_str(), Tr(L"Upload queue"),
        MB_OKCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON2) == IDOK;
    if (!accepted || exiting_) return;
    if (pendingUploads_.size() >= DeferredLimit) {
        report(Tr(L"The upload queue is full. Try again shortly."), true);
        return;
    }
    task->file = CreateFileW(task->deferredPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (task->file == INVALID_HANDLE_VALUE || !DeferredSize(task->file)) {
        if (task->file != INVALID_HANDLE_VALUE) CloseHandle(task->file);
        task->file = INVALID_HANDLE_VALUE;
        report(Tr(L"Could not open the screenshot for upload."), true);
        return;
    }
    deferredUploads_.erase(std::find(deferredUploads_.begin(), deferredUploads_.end(), task));
    task->captureNumber = captureNumber_;
    task->clipboardSequence = GetClipboardSequenceNumber();
    task->notify = hwnd_;
    task->finished.store(false);
    task->error.clear();
    pendingUploads_.push_back(task);
    startUpload();
}

void App::rememberFailedUpload(std::shared_ptr<UploadJob> task, std::wstring error) {
    task->error = std::move(error);
    report(task->error.c_str(), true);
    if (!task->deferredPath.empty()) {
        CloseHandle(task->file);
        task->file = INVALID_HANDLE_VALUE;
        deferredUploads_.push_back(std::move(task));
        return;
    }
    failedUploads_.push_front(std::move(task));
    if (failedUploads_.size() > 8) failedUploads_.pop_back();
}

void App::retryUpload(UploadProvider provider, std::shared_ptr<UploadJob> task) {
    if (failedUploads_.empty()) return;
    if (!task) task = failedUploads_.front();
    const auto selected = std::find(failedUploads_.begin(), failedUploads_.end(), task);
    if (selected == failedUploads_.end()) return;
    if (pendingUploads_.size() >= 8) {
        report(Tr(L"The upload queue is full. Try again shortly."), true);
        return;
    }
    if (!SetFilePointerEx(task->file, {}, nullptr, FILE_BEGIN)) {
        report(Tr(L"Could not open the screenshot for upload."), true);
        return;
    }
    failedUploads_.erase(selected);
    task->provider = provider;
    task->explicitShare = true;
    task->captureNumber = captureNumber_;
    task->clipboardSequence = GetClipboardSequenceNumber();
    task->result = {};
    task->error.clear();
    task->finished.store(false);
    pendingUploads_.push_back(std::move(task));
    startUpload();
}

namespace {
constexpr std::pair<int, const wchar_t*> QueueButtons[]{
    {IDC_QUEUE_SEND, L"Send"}, {IDC_QUEUE_REMOVE, L"Remove from queue"},
    {IDC_QUEUE_COPY, L"Copy link"}, {IDC_QUEUE_DEFER, L"Save for later"},
    {IDC_QUEUE_BASEPIC, L"Retry with BasePic"}, {IDC_QUEUE_KAPPA, L"Retry with Kappa"},
    {IDCANCEL, L"Close"},
};

const UploadRow* SelectedUpload(const UploadQueueDialog& dialog) {
    const auto selection = SendDlgItemMessageW(dialog.window, IDC_QUEUE_LIST, LB_GETCURSEL, 0, 0);
    return selection >= 0 && std::size_t(selection) < dialog.rows.size() ? &dialog.rows[selection] : nullptr;
}

void UpdateQueueButtons(const UploadQueueDialog& dialog) {
    const auto* row = SelectedUpload(dialog);
    const bool saved = row && row->kind == UploadRowKind::Saved;
    const bool failed = row && row->kind == UploadRowKind::Failed;
    EnableWindow(GetDlgItem(dialog.window, IDC_QUEUE_SEND), saved);
    EnableWindow(GetDlgItem(dialog.window, IDC_QUEUE_REMOVE), saved || failed);
    EnableWindow(GetDlgItem(dialog.window, IDC_QUEUE_COPY), row && row->kind == UploadRowKind::Complete);
    for (const int id : {IDC_QUEUE_DEFER, IDC_QUEUE_BASEPIC, IDC_QUEUE_KAPPA})
        EnableWindow(GetDlgItem(dialog.window, id), failed);
}
}

void App::refreshUploadQueue(const std::wstring& preferred) {
    if (!uploadQueueDialog_ || !uploadQueueDialog_->window) return;
    auto& dialog = *uploadQueueDialog_;
    const auto* selected = SelectedUpload(dialog);
    const auto keepJob = selected ? selected->job : nullptr;
    const auto keepLink = !preferred.empty() ? preferred : selected ? selected->link : std::wstring{};
    const int oldRow = int(SendDlgItemMessageW(dialog.window, IDC_QUEUE_LIST, LB_GETCURSEL, 0, 0));
    const auto add = [&](const std::shared_ptr<UploadJob>& job, UploadRowKind kind, const wchar_t* status) {
        if (!job || !job->removal.link.empty()) return;
        auto label = std::wstring(Tr(status)) + L" · " + job->name + L" · " + UploadProviderName(job->provider);
        if (!job->error.empty()) label += L" · " + job->error;
        dialog.rows.push_back({kind, job, std::move(label), {}});
    };
    dialog.rows.clear();
    for (const auto& job : deferredUploads_) add(job, UploadRowKind::Saved, L"Saved for later");
    for (const auto& job : failedUploads_) add(job, UploadRowKind::Failed, L"Failed");
    add(upload_, UploadRowKind::Active, L"Uploading");
    for (const auto& job : pendingUploads_) add(job, UploadRowKind::Pending, L"Queued");
    for (const auto& item : uploadHistory_)
        dialog.rows.push_back({UploadRowKind::Complete, {}, std::wstring(Tr(L"Uploaded")) + L" · " + item.link, item.link});

    const HWND list = GetDlgItem(dialog.window, IDC_QUEUE_LIST);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int next = std::clamp(oldRow, 0, std::max(0, int(dialog.rows.size()) - 1));
    for (const auto& row : dialog.rows) {
        const auto item = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(row.label.c_str()));
        if ((!keepLink.empty() && row.link == keepLink) || (keepLink.empty() && keepJob && row.job == keepJob))
            next = int(item);
    }
    if (!dialog.rows.empty()) SendMessageW(list, LB_SETCURSEL, next, 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    SetDlgItemTextW(dialog.window, IDC_QUEUE_STATUS,
        dialog.rows.empty() ? Tr(L"No uploads in the queue or history.") : L"");
    UpdateQueueButtons(dialog);
}

void App::uploadQueueAction(HWND window, int command) {
    const auto* row = SelectedUpload(*uploadQueueDialog_);
    if (!row || exiting_) return;
    const auto job = row->job;
    if (command == IDC_QUEUE_COPY && row->kind == UploadRowKind::Complete) {
        if (!CopyText(hwnd_, row->link)) {
            SetDlgItemTextW(window, IDC_QUEUE_STATUS, Tr(L"Could not copy the link."));
            return;
        }
        KillTimer(hwnd_, ClipboardTimer);
        clipboard_.reset();
        clipboardState_ = ClipboardState::Copied;
        SetDlgItemTextW(window, IDC_QUEUE_STATUS, Tr(L"Link copied to the clipboard."));
        return;
    }
    if (row->kind == UploadRowKind::Saved) {
        if (command == IDC_QUEUE_SEND) resumeDeferredUpload(window, job);
        if (command == IDC_QUEUE_REMOVE) {
            if (!DeleteFileW(job->deferredPath.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
                SetDlgItemTextW(window, IDC_QUEUE_STATUS, Tr(L"Could not remove the saved upload."));
                return;
            }
            const auto found = std::find(deferredUploads_.begin(), deferredUploads_.end(), job);
            if (found != deferredUploads_.end()) deferredUploads_.erase(found);
        }
    } else if (row->kind == UploadRowKind::Failed) {
        if (command == IDC_QUEUE_BASEPIC || command == IDC_QUEUE_KAPPA) {
            retryUpload(command == IDC_QUEUE_KAPPA ? UploadProvider::Kappa : UploadProvider::BasePic, job);
        } else if (command == IDC_QUEUE_REMOVE || command == IDC_QUEUE_DEFER) {
            if (command == IDC_QUEUE_DEFER && !deferUpload(job)) {
                SetDlgItemTextW(window, IDC_QUEUE_STATUS,
                    Tr(L"Could not save for later. The queue holds up to 8 images of at most 32 MiB each."));
                return;
            }
            const auto found = std::find(failedUploads_.begin(), failedUploads_.end(), job);
            if (found != failedUploads_.end()) failedUploads_.erase(found);
        }
    }
    refreshUploadQueue();
}

INT_PTR CALLBACK App::UploadQueueProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto* app = reinterpret_cast<App*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        auto& dialog = *app->uploadQueueDialog_;
        dialog.window = window;
        SetWindowTextW(window, Tr(L"Upload queue"));
        for (const auto& [id, label] : QueueButtons) SetDlgItemTextW(window, id, Tr(label));
        dialog.theme.apply(window, app->settings_.appearance, true);
        app->refreshUploadQueue();
        return TRUE;
    }
    const auto app = reinterpret_cast<App*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!app) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_NCDESTROY) {
        app->uploadQueueDialog_->window = nullptr;
        return FALSE;
    }
    if (message == WM_COMMAND) {
        if (LOWORD(wparam) == IDC_QUEUE_LIST && HIWORD(wparam) == LBN_SELCHANGE)
            UpdateQueueButtons(*app->uploadQueueDialog_);
        else if (HIWORD(wparam) == BN_CLICKED) app->uploadQueueAction(window, LOWORD(wparam));
        return TRUE;
    }
    return app->uploadQueueDialog_->theme.handle(window, message, wparam, lparam);
}

void App::showUploadQueue() {
    if (uploadQueueDialog_ || choosingRegion_ || exiting_) return;
    UploadQueueDialog dialog;
    uploadQueueDialog_ = &dialog;
    choosingRegion_ = true;
    DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_UPLOAD_QUEUE), settingsWindow_ ? settingsWindow_ : hwnd_,
                    UploadQueueProc, reinterpret_cast<LPARAM>(this));
    choosingRegion_ = false;
    uploadQueueDialog_ = nullptr;
}

void App::queueUploadDeletion(const UploadedScreenshot& image) {
    if (MessageBoxW(hwnd_, Tr(L"Delete this uploaded image from BasePic?"), Title,
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES || exiting_) return;
    if (pendingUploads_.size() >= 8) {
        report(Tr(L"The upload queue is full. Try the deletion again shortly."), true);
        return;
    }
    if ((upload_ && upload_->removal.link == image.link) ||
        std::any_of(pendingUploads_.begin(), pendingUploads_.end(),
            [&](const auto& job) { return job->removal.link == image.link; })) return;
    auto task = std::make_shared<UploadJob>();
    task->notify = hwnd_;
    task->removal = image;
    pendingUploads_.push_front(std::move(task));
    startUpload();
}

void App::startUpload() {
    while (!upload_ && !pendingUploads_.empty()) {
        auto task = std::move(pendingUploads_.front());
        pendingUploads_.pop_front();
        auto* workerData = new std::shared_ptr<UploadJob>(task);
        const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, UploadWorker, workerData, 0, nullptr));
        if (thread) {
            CloseHandle(thread);
            upload_ = std::move(task);
        } else {
            delete workerData;
            if (task->file != INVALID_HANDLE_VALUE)
                rememberFailedUpload(std::move(task), Tr(L"Could not start the screenshot upload."));
            else report(Tr(L"Could not start the screenshot upload."), true);
        }
    }
}

void App::completeUpload() {
    if (!upload_ || !upload_->finished.load(std::memory_order_acquire)) return;
    auto task = std::move(upload_);
    const auto* selected = uploadQueueDialog_ && uploadQueueDialog_->window ? SelectedUpload(*uploadQueueDialog_) : nullptr;
    const auto preferred = selected && selected->job == task ? task->result.link : std::wstring{};
    if (!task->removal.link.empty()) {
        if (task->removed) {
            uploadHistory_.erase(std::remove_if(uploadHistory_.begin(), uploadHistory_.end(),
                [&](const auto& image) { return image.link == task->removal.link; }), uploadHistory_.end());
            saveUploadHistory();
            report(Tr(L"Uploaded image deleted."));
        } else report(Tr(L"Could not delete the uploaded image."), true);
    } else if (task->result.link.empty()) {
        auto error = std::wstring(Tr(task->result.inlineFailed ? L"The host did not return an image that opens in the browser."
                                                               : L"Screenshot upload failed."));
        if (task->result.status) error += L" (HTTP " + std::to_wstring(task->result.status) + L")";
        rememberFailedUpload(std::move(task), std::move(error));
    } else {
        task->result.captureKey = std::move(task->captureKey);
        uploadHistory_.erase(std::remove_if(uploadHistory_.begin(), uploadHistory_.end(),
            [&](const auto& image) {
                return image.link == task->result.link &&
                    (image.captureKey.empty() || SameCaptureKey(image.captureKey, task->result.captureKey));
            }), uploadHistory_.end());
        uploadHistory_.push_front(std::move(task->result));
        if (uploadHistory_.size() > UploadHistoryLimit) uploadHistory_.pop_back();
        saveUploadHistory();
        if (!task->deferredPath.empty()) {
            CloseHandle(task->file);
            task->file = INVALID_HANDLE_VALUE;
            if (!DeleteFileW(task->deferredPath.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
                report(Tr(L"Could not remove the saved upload."), true);
        }
        if (task->lens) {
            if (!OpenLens(hwnd_, uploadHistory_.front().link))
                report(Tr(L"Could not open Google Lens. The link is in Recent uploads."), true);
            startUpload();
            refreshUploadQueue(preferred);
            return;
        }
        const bool copied = (task->explicitShare || (settings_.upload && settings_.uploadProvider == task->provider)) && task->captureNumber == captureNumber_ && !clipboard_ &&
            task->clipboardSequence == GetClipboardSequenceNumber() && CopyText(hwnd_, uploadHistory_.front().link);
        if (!copied || settings_.notify)
            report(Tr(copied ? L"Screenshot uploaded. Link copied to the clipboard."
                             : L"Screenshot uploaded. Copy its link from the tray."));
    }
    startUpload();
    refreshUploadQueue(preferred);
}

void App::showOutputStatus() {
    constexpr const wchar_t* clipboardLabels[]{
        L"No clipboard action this session.", L"Waiting for the clipboard.", L"Screenshot copied to the clipboard.",
        L"Clipboard copy failed."
    };
    auto status = std::wstring(Tr(clipboardLabels[static_cast<int>(clipboardState_)]));
    status += L"\n\n";
    if (saving_ || !pending_.empty()) {
        status += Tr(L"Screenshots waiting to save");
        status += L" " + std::to_wstring(pending_.size() + bool(saving_));
        status += L"\n";
    }
    if (saveFailed_) status += Tr(L"The last save failed.");
    else if (!lastSaved_.empty()) status += Tr(L"Screenshot saved.");
    else status += Tr(L"No screenshot saved this session.");
    if (!lastSaved_.empty()) status += L"\n" + lastSaved_;
    if (!failedSaves_.empty())
        status += L"\n\n" + std::wstring(Tr(L"Unsaved screenshots")) + L"  " + std::to_wstring(failedSaves_.size());
    if (!lastVideo_.empty()) status += L"\n\n" + std::wstring(Tr(L"Video saved")) + L"\n" + lastVideo_;
    if (upload_ || !pendingUploads_.empty()) {
        status += L"\n\n" + std::wstring(Tr(L"Screenshots waiting for upload"));
        status += L" " + std::to_wstring(pendingUploads_.size() + bool(upload_));
    }
    if (!uploadHistory_.empty()) status += L"\n\n" + uploadHistory_.front().link;
    MessageBoxW(hwnd_, status.c_str(), Tr(L"Capture status"), MB_OK | MB_ICONINFORMATION);
}

namespace {
struct FailedSaveRow {
    UINT_PTR sequence;
    std::wstring name, path;
    DWORD error;
};

struct FailedSaveDialog {
    const Appearance& appearance;
    const std::vector<FailedSaveRow>& rows;
    DialogTheme theme;
    UINT_PTR selected = 0;
    bool discard = false;
};

INT_PTR CALLBACK FailedSaveProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& dialog = *reinterpret_cast<FailedSaveDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Unsaved screenshots"));
        SetDlgItemTextW(window, IDC_SAVE_QUEUE_RETRY, Tr(L"Choose folder and retry…"));
        SetDlgItemTextW(window, IDC_SAVE_QUEUE_DISCARD, Tr(L"Discard"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Close"));
        for (const auto& entry : dialog.rows)
            SendDlgItemMessageW(window, IDC_SAVE_QUEUE_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.name.c_str()));
        SendDlgItemMessageW(window, IDC_SAVE_QUEUE_LIST, LB_SETCURSEL, 0, 0);
        dialog.theme.apply(window, dialog.appearance, true);
        SendMessageW(window, WM_COMMAND, MAKEWPARAM(IDC_SAVE_QUEUE_LIST, LBN_SELCHANGE), 0);
        return TRUE;
    }
    const auto dialog = reinterpret_cast<FailedSaveDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!dialog) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const auto index = SendDlgItemMessageW(window, IDC_SAVE_QUEUE_LIST, LB_GETCURSEL, 0, 0);
        if (index < 0 || std::size_t(index) >= dialog->rows.size()) return TRUE;
        const auto& row = dialog->rows[index];
        const auto id = LOWORD(wparam);
        if (id == IDC_SAVE_QUEUE_LIST) {
            SetDlgItemTextW(window, IDC_SAVE_QUEUE_ERROR, SaveFailure(row.error));
            SetDlgItemTextW(window, IDC_SAVE_QUEUE_PATH, row.path.c_str());
        } else if (id == IDC_SAVE_QUEUE_RETRY || id == IDC_SAVE_QUEUE_DISCARD) {
            if (id == IDC_SAVE_QUEUE_DISCARD && MessageBoxW(window, Tr(L"Discard this unsaved screenshot?"),
                 Tr(L"Unsaved screenshots"), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return TRUE;
            dialog->selected = row.sequence;
            dialog->discard = id == IDC_SAVE_QUEUE_DISCARD;
            EndDialog(window, IDOK);
        }
        return TRUE;
    }
    return dialog->theme.handle(window, message, wparam, lparam);
}
}

void App::showFailedSaves() {
    if (choosingRegion_ || exiting_) return;
    if (failedSaves_.empty()) {
        MessageBoxW(settingsWindow_ ? settingsWindow_ : hwnd_, Tr(L"No unsaved screenshots."),
                    Tr(L"Unsaved screenshots"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::vector<FailedSaveRow> rows;
    for (const auto& job : failedSaves_)
        rows.push_back({job->sequence, SaveJobName(*job),
                        job->path.empty() ? JoinPath(job->folder, SaveJobName(*job)) : job->path, job->error});
    FailedSaveDialog dialog{settings_.appearance, rows, {}, 0, false};
    choosingRegion_ = true;
    DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_SAVE_QUEUE), settingsWindow_ ? settingsWindow_ : hwnd_,
                    FailedSaveProc, reinterpret_cast<LPARAM>(&dialog));
    choosingRegion_ = false;
    if (!dialog.selected || exiting_) return;
    if (dialog.discard) {
        const auto found = std::find_if(failedSaves_.begin(), failedSaves_.end(),
            [&](const auto& job) { return job->sequence == dialog.selected; });
        if (found != failedSaves_.end()) {
            if (DeleteRecoverySave((*found)->recoveryFile)) failedSaves_.erase(found);
            else report(Tr(L"Could not remove the recovery copy."), true);
        }
    } else retrySave(dialog.selected);
}

namespace {
struct RetryFolderDialog {
    const Appearance& appearance;
    std::wstring name, folder;
    DialogTheme theme;
};

INT_PTR CALLBACK RetryFolderProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& dialog = *reinterpret_cast<RetryFolderDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Retry saving screenshot"));
        SetDlgItemTextW(window, IDC_RETRY_NAME, dialog.name.c_str());
        SetDlgItemTextW(window, IDC_RETRY_FOLDER, dialog.folder.c_str());
        SetDlgItemTextW(window, IDC_RETRY_BROWSE, Tr(L"Choose folder…"));
        SetDlgItemTextW(window, IDOK, Tr(L"Retry save"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Cancel"));
        dialog.theme.apply(window, dialog.appearance, true);
        return TRUE;
    }
    const auto dialog = reinterpret_cast<RetryFolderDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!dialog) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDC_RETRY_BROWSE) {
        const auto folder = SelectFolder(window, Trim(DialogText(window, IDC_RETRY_FOLDER)));
        if (!folder.empty()) SetDlgItemTextW(window, IDC_RETRY_FOLDER, folder.c_str());
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        auto folder = Trim(DialogText(window, IDC_RETRY_FOLDER));
        if (folder.empty() || PathIsRelativeW(folder.c_str())) {
            MessageBoxW(window, Tr(L"Choose a save folder or enter its full path."),
                        Tr(L"Retry saving screenshot"), MB_OK | MB_ICONINFORMATION);
            SetFocus(GetDlgItem(window, IDC_RETRY_FOLDER));
            return TRUE;
        }
        dialog->folder = std::move(folder);
        EndDialog(window, IDOK);
        return TRUE;
    }
    return dialog->theme.handle(window, message, wparam, lparam);
}
}

void App::retrySave(UINT_PTR sequence) {
    if (!sequence || choosingRegion_ || IsLightCaptureOpen() || IsEditorOpen() || exiting_) return;
    const auto find = [&] {
        return std::find_if(failedSaves_.begin(), failedSaves_.end(), [&](const auto& job) { return job->sequence == sequence; });
    };
    const auto before = find();
    if (before == failedSaves_.end()) return;
    const auto& original = **before;
    auto suggested = original.path.empty() ? original.folder : original.path.substr(0, original.path.find_last_of(L"\\/") + 1);
    while (!suggested.empty()) {
        const DWORD attributes = GetFileAttributesW(suggested.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) break;
        if (!PathRemoveFileSpecW(suggested.data())) {
            suggested.clear();
            break;
        }
        suggested.resize(std::wcslen(suggested.c_str()));
    }
    RetryFolderDialog dialog{settings_.appearance, SaveJobName(original), std::move(suggested), {}};
    choosingRegion_ = true;
    const auto accepted = DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_RETRY_FOLDER),
        settingsWindow_ ? settingsWindow_ : hwnd_, RetryFolderProc, reinterpret_cast<LPARAM>(&dialog)) == IDOK;
    choosingRegion_ = false;
    if (!accepted || exiting_) return;
    const auto after = find();
    if (after == failedSaves_.end()) {
        report(Tr(L"This screenshot is no longer in the save queue."), true);
        return;
    }
    auto job = std::move(*after);
    failedSaves_.erase(after);
    if (!job->path.empty()) {
        const auto name = SaveJobName(*job);
        job->name = name.substr(0, name.find_last_of(L'.'));
    }
    job->folder = std::move(dialog.folder);
    job->path.clear();
    job->error = 0;
    enqueue(std::move(job));
}

bool App::confirmUnsavedExit() {
    return !hasVolatileSaves() || MessageBoxW(settingsWindow_ ? settingsWindow_ : hwnd_,
        Tr(L"Some screenshots are still unsaved and will be lost when you exit. Exit Vyriz?"),
        Title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

void App::beginRecording(RECT area) {
    if (exiting_ || recorder_.busy()) return;
    std::wstring error;
    auto folder = recordingOptions_.folder.empty() ? settings_.folder : recordingOptions_.folder;
    if (recordingTrial_) {
        wchar_t temporary[MAX_PATH]{};
        const DWORD length = GetTempPathW(std::size(temporary), temporary);
        if (!length || length >= std::size(temporary)) {
            report(Tr(L"Could not start recording."), true);
            return;
        }
        folder = temporary;
    }
    if (!recordingTrial_ && EnsureFolder(folder)) {
        ULARGE_INTEGER available{};
        const auto recommended = RecordingSpaceNeeded(recordingOptions_);
        if (GetDiskFreeSpaceExW(folder.c_str(), &available, nullptr, nullptr) && available.QuadPart < recommended) {
            constexpr std::uint64_t MiB = 1024 * 1024;
            const auto message = std::wstring(Tr(L"The recording folder is low on free space.")) + L"\n\n" + folder +
                L"\n" + Tr(L"Available") + L"  " + std::to_wstring(available.QuadPart / MiB) + L" MiB\n" +
                Tr(L"Recommended") + L"  " + std::to_wstring((recommended + MiB - 1) / MiB) + L" MiB\n\n" +
                Tr(L"Start recording anyway?");
            choosingRecording_ = true;
            const bool proceed = MessageBoxW(hwnd_, message.c_str(), Tr(L"Recording disk space"),
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
            choosingRecording_ = false;
            if (!proceed || exiting_) return;
        }
    }
    DwmFlush();
    if (!recorder_.start(area, recordingOptions_, folder, error, recordingTrial_, !recordingTrial_)) {
        MessageBoxW(hwnd_, error.c_str(), Tr(L"Recording"), MB_OK | MB_ICONWARNING);
        return;
    }
    lastRecordingSecond_ = 0;
    recordingFolder_ = folder;
    ++recordingSpaceSession_;
    recordingSpaceKnown_ = false;
    nextRecordingSpaceCheck_ = GetTickCount64() + 1000;
    if (!recorder_.firstPart().empty()) {
        videos_.remember(recorder_.firstPart());
        videos_.flush();
    }
    if (!SetTimer(hwnd_, RecordingTimer, 250, nullptr)) {
        auto result = recorder_.complete(true);
        const wchar_t* reason = Tr(L"Could not monitor the recording.");
        MessageBoxW(hwnd_, reason, Title, MB_OK | MB_ICONWARNING);
        return;
    }
    if (!recordingTrial_ && settings_.keys[static_cast<int>(Action::RecordingMarker)].empty())
        recordingMarkerKey_ = RegisterHotKey(hwnd_, RecordingMarkerKey, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M') != FALSE;
    updateTray();
}

void App::configureRecording() {
    if (recorder_.busy() || choosingRecording_) return;
    choosingRecording_ = true;
    const bool confirmed = ChooseVideo(hwnd_, settings_.appearance, settings_.video);
    choosingRecording_ = false;
    if (confirmed && !writeSettings(settings_)) report(Tr(L"Could not write settings to LocalAppData."), true);
}

void App::stopRecording() {
    if (recordingTrial_) trialCancelled_ = true;
    const bool wasPaused = recorder_.paused();
    recorder_.requestFinish();
    if (wasPaused) checkRecording();
    else updateTray();
}

void App::testMicrophone() {
    if (recorder_.busy() || choosingRecording_ || choosingRegion_ || exiting_) return;
    choosingRecording_ = true;
    ShowMicrophoneCheck(hwnd_, settings_.appearance, settings_.video.audio);
    choosingRecording_ = false;
}

void App::toggleRecordingPause() {
    if (recordingTrial_ || !recorder_.busy()) return;
    if (recorder_.paused()) {
        std::wstring error;
        if (!SetTimer(hwnd_, RecordingTimer, 250, nullptr)) {
            report(Tr(L"Could not monitor the recording."), true);
            return;
        }
        DwmFlush();
        if (!recorder_.resume(error)) {
            KillTimer(hwnd_, RecordingTimer);
            report(error.c_str(), true);
            return;
        }
        nextRecordingSpaceCheck_ = GetTickCount64() + 1000;
        report(Tr(L"Recording resumed."));
    } else if (!recorder_.requestPause()) return;
    updateTray();
}

namespace {
struct RecordingTestDialog {
    const Appearance& appearance;
    const std::wstring& details;
    const std::wstring& suggestion;
    DialogTheme theme;
};

INT_PTR CALLBACK RecordingTestProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& dialog = *reinterpret_cast<RecordingTestDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Recording test results"));
        SetDlgItemTextW(window, IDC_RECORD_TEST_DETAILS, dialog.details.c_str());
        SendDlgItemMessageW(window, IDC_RECORD_TEST_DETAILS, EM_SETSEL, 0, 0);
        SetDlgItemTextW(window, IDC_RECORD_TEST_SUGGESTION, dialog.suggestion.c_str());
        SetDlgItemTextW(window, IDC_RECORD_TEST_COPY, Tr(L"Copy results"));
        SetDlgItemTextW(window, IDC_RECORD_TEST_APPLY, Tr(L"Apply lighter profile"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Close"));
        ShowWindow(GetDlgItem(window, IDC_RECORD_TEST_APPLY), dialog.suggestion.empty() ? SW_HIDE : SW_SHOW);
        dialog.theme.apply(window, dialog.appearance, true);
        return TRUE;
    }
    const auto dialog = reinterpret_cast<RecordingTestDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!dialog) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        if (LOWORD(wparam) == IDC_RECORD_TEST_COPY) {
            SetDlgItemTextW(window, IDC_RECORD_TEST_STATUS, Tr(CopyText(window, dialog->details)
                ? L"Recording results copied." : L"Could not copy the recording results."));
            return TRUE;
        }
        if (LOWORD(wparam) == IDC_RECORD_TEST_APPLY && !dialog->suggestion.empty()) {
            EndDialog(window, IDOK);
            return TRUE;
        }
    }
    return dialog->theme.handle(window, message, wparam, lparam);
}
}

void App::checkRecordingSpace() {
    if (recordingTrial_ || recorder_.stopping() || recordingFolder_.empty()) return;
    if (recordingSpaceProbe_) {
        if (!recordingSpaceProbe_->ready.load(std::memory_order_acquire)) return;
        const auto sample = std::move(recordingSpaceProbe_);
        if (sample->session == recordingSpaceSession_) {
            recordingSpaceKnown_ = sample->found;
            freeRecordingBytes_ = sample->available;
            if (sample->found && recorder_.stopIfLowSpace(sample->available)) {
                report(Tr(L"Low disk space. Finishing the recording…"), true);
                updateTray();
                return;
            }
        }
    }
    const auto now = GetTickCount64();
    if (now < nextRecordingSpaceCheck_) return;
    nextRecordingSpaceCheck_ = now + 3000;
    auto probe = std::make_shared<RecordingSpaceProbe>();
    probe->folder = recordingFolder_;
    probe->session = recordingSpaceSession_;
    auto* payload = new std::shared_ptr<RecordingSpaceProbe>(probe);
    const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, CheckRecordingDisk, payload, 0, nullptr));
    if (!thread) { delete payload; return; }
    CloseHandle(thread);
    recordingSpaceProbe_ = std::move(probe);
}

void App::checkRecording() {
    auto result = recorder_.complete();
    if (recorder_.paused()) {
        KillTimer(hwnd_, RecordingTimer);
        if (result.markerError) report(Tr(L"Could not save recording markers."), true);
        else report(Tr(L"Recording paused."));
        updateTray();
        return;
    }
    if (recorder_.active()) {
        checkRecordingSpace();
        const auto seconds = recorder_.elapsed();
        if (recordingTrial_ && seconds >= 10 && !recorder_.stopping()) recorder_.requestStop();
        if (lastRecordingSecond_ != seconds) {
            lastRecordingSecond_ = seconds;
            updateTray();
        }
        return;
    }
    KillTimer(hwnd_, RecordingTimer);
    recordingFolder_.clear();
    if (recordingMarkerKey_) UnregisterHotKey(hwnd_, RecordingMarkerKey);
    recordingMarkerKey_ = false;
    updateTray();
    if (recordingTrial_) {
        recordingTrial_ = false;
        if (trialCancelled_ || exiting_) return;
        const int fpsTenths = result.measuredMs ? MulDiv(result.frames, 10000, result.measuredMs) : 0;
        const int missing = std::max(0, MulDiv(recordingOptions_.fps, result.measuredMs, 1000) - result.frames);
        constexpr const wchar_t* codecs[]{L"MPEG-4 · MP4", L"Motion JPEG · MOV",
                                          L"H.264 software · MP4", L"H.264 hardware · MP4"};
        const auto dimensions = std::to_wstring(result.width) + L" × " + std::to_wstring(result.height);
        auto details = std::wstring(Tr(L"Encoder")) + L"  " + Tr(codecs[recordingOptions_.codec]) + L"\r\n" +
            Tr(L"Output resolution") + L"  " + dimensions + L"\r\n" +
            Tr(L"Actual / configured FPS") + L"  " + std::to_wstring(fpsTenths / 10) + L"." +
            std::to_wstring(fpsTenths % 10) + L" / " + std::to_wstring(recordingOptions_.fps) + L"\r\n" +
            Tr(L"Estimated missing frames") + L"  " + std::to_wstring(missing) + L"\r\n" +
            Tr(L"Encoder-reported dropped frames") + L"  " + std::to_wstring(result.dropped);
        if (!result.saved) details += L"\r\n" + std::wstring(Tr(L"The encoder could not finish the test."));
        auto lighter = settings_;
        auto& video = lighter.video;
        std::wstring suggestion;
        if (!result.saved || result.dropped || fpsTenths < recordingOptions_.fps * 9) {
            video.codec = 0;
            video.width = std::min(854, video.width ? video.width : 854);
            video.height = std::min(480, video.height ? video.height : 480);
            video.fps = std::max(1, std::min({10, video.fps, fpsTenths > 0 ? fpsTenths * 4 / 50 : 8}));
            video.bitrate = std::min(1600, video.bitrate);
            video.threads = 1;
            suggestion = std::wstring(Tr(L"Apply the lighter profile?")) + L"\r\nMPEG-4 · " +
                std::to_wstring(video.width) + L" × " + std::to_wstring(video.height) + L" · " +
                std::to_wstring(video.fps) + L" FPS";
        }
        choosingRecording_ = true;
        RecordingTestDialog dialog{settings_.appearance, details, suggestion, {}};
        const bool apply = DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_RECORD_TEST), hwnd_, RecordingTestProc,
                                           reinterpret_cast<LPARAM>(&dialog)) == IDOK;
        choosingRecording_ = false;
        if (apply && !exiting_) {
            if (writeSettings(lighter)) settings_.video = lighter.video;
            else report(Tr(L"Could not write settings to LocalAppData."), true);
        }
        return;
    }
    if (result.saved) {
        lastVideo_ = result.file;
        videos_.remember(lastVideo_);
        videos_.flush();
        if (result.markerError) report(Tr(L"Could not save recording markers."), true);
        auto message = std::wstring(Tr(result.lowSpace ? L"Recording stopped to protect the remaining disk space."
                                                        : L"Video saved"));
        if (result.partCount) message += L"  ·  " + std::wstring(Tr(L"Parts saved")) + L"  " + std::to_wstring(result.partCount);
        if (!result.details.empty()) {
            message += L"\n" + std::wstring(Tr(L"Completed parts are available. Encoder log")) + L"\n" + result.details;
            MessageBoxW(hwnd_, message.c_str(), Tr(L"Recording"), MB_OK | MB_ICONWARNING);
        } else {
            message += L"\n" + result.file;
            report(message.c_str());
        }
    } else if (!result.details.empty()) {
        auto message = std::wstring(Tr(L"Recording failed. Encoder log")) + L"\n" + result.details;
        if (result.lowSpace) message = std::wstring(Tr(L"Recording stopped to protect the remaining disk space.")) + L"\n\n" + message;
        if (!result.file.empty()) message += L"\n\n" + std::wstring(Tr(L"Partial video")) + L"\n" + result.file;
        MessageBoxW(hwnd_, message.c_str(), Tr(L"Recording"), MB_OK | MB_ICONWARNING);
    }
}

void App::beginScroll(RECT area) {
    area.top += settings_.advanced.scrollTop;
    area.bottom -= settings_.advanced.scrollBottom;
    if (Height(area) < 64) { report(Tr(L"Scrolling margins leave fewer than 64 pixels."), true); return; }
    scroll_.emplace();
    scroll_->area = area;
    const POINT center{area.left + Width(area) / 2, area.top + Height(area) / 2};
    scroll_->target = GetAncestor(WindowFromPoint(center), GA_ROOT);
    scroll_->f8 = RegisterHotKey(hwnd_, FinishScrollKey, MOD_NOREPEAT, VK_F8);
    scroll_->escape = RegisterHotKey(hwnd_, CancelScrollKey, MOD_NOREPEAT, VK_ESCAPE);
    scroll_->undo = RegisterHotKey(hwnd_, UndoScrollKey, MOD_NOREPEAT, VK_F7);
    scroll_->resume = RegisterHotKey(hwnd_, ResumeScrollKey, MOD_NOREPEAT, VK_F6);
    if (!SetTimer(hwnd_, ScrollTimer, 220, nullptr)) {
        endScroll(false);
        report(Tr(L"Could not start scrolling capture."), true);
        return;
    }
    updateTray();
}

void App::sampleScroll() {
    if (!scroll_ || scroll_->paused) return;
    auto& session = *scroll_;
    const POINT center{session.area.left + Width(session.area) / 2,
                       session.area.top + Height(session.area) / 2};
    if (session.target && GetAncestor(WindowFromPoint(center), GA_ROOT) != session.target) return;
    const int width = Width(session.area), height = Height(session.area);
    if (std::size_t(width) * height * 4 > ScrollLimit) {
        endScroll(false);
        report(Tr(L"Select a smaller scrolling region."), true);
        return;
    }
    if (!session.current) session.current = Image::Allocate(width, height);
    auto& frame = session.current;
    if (!frame) {
        endScroll(false);
        report(Tr(L"Not enough memory for scrolling capture."), true);
        return;
    }
    if (!frame.captureInto(session.area)) return;
    if (!session.previous) {
        session.height = height;
        session.strips.emplace_back(frame.pixels, frame.pixels + std::size_t(width) * height);
        std::swap(session.previous, session.current);
        updateTray();
        return;
    }
    auto match = MatchScroll(session.previous.pixels, frame.pixels, width, height);
    if (match.kind == MatchKind::Unchanged) {
        session.unmatched = false;
        return;
    }
    if (session.strips.size() == 1 && settings_.advanced.autoTrim && match.kind == MatchKind::Unmatched) {
        const auto before = stitch::Describe(session.previous.pixels, width, height);
        const auto after = stitch::Describe(frame.pixels, width, height);
        const auto fixed = [&](int first, int step) {
            int same = 0, detail = 0;
            while (same < height / 4 && before[first + same * step].hash == after[first + same * step].hash) {
                detail += before[first + same * step].weight > 1;
                ++same;
            }
            return detail >= 3 && same < height / 4 ? same : 0;
        };
        const int top = fixed(0, 1), bottom = fixed(height - 1, -1);
        if ((top || bottom) && height - top - bottom >= 64) {
            const int inner = height - top - bottom;
            const auto offset = std::size_t(top) * width;
            auto trimmed = MatchScroll(session.previous.pixels + offset, frame.pixels + offset, width, inner);
            if (trimmed.kind == MatchKind::Forward) {
                const RECT bounds{0, top, width, height - bottom};
                auto first = session.previous.crop(bounds);
                auto second = frame.crop(bounds);
                if (first && second) {
                    session.area.top += top;
                    session.area.bottom -= bottom;
                    session.previous = std::move(first);
                    frame = std::move(second);
                    session.height = inner;
                    session.strips.front().assign(session.previous.pixels,
                        session.previous.pixels + std::size_t(width) * inner);
                    match = trimmed;
                }
            }
        }
    }
    session.unmatched = match.kind == MatchKind::Unmatched;
    if (session.unmatched) return;
    if (std::size_t(session.height + match.rows) * frame.width * 4 > ScrollLimit) {
        endScroll(true, Tr(L"The size limit was reached. The captured part was saved."));
        return;
    }
    auto* first = frame.pixels + std::size_t(frame.height - match.rows) * frame.width;
    session.strips.emplace_back(first, frame.pixels + std::size_t(frame.width) * frame.height);
    session.height += match.rows;
    auto reusable = std::move(session.older);
    session.older = std::move(session.previous);
    session.previous = std::move(session.current);
    if (reusable.width == session.previous.width && reusable.height == session.previous.height)
        session.current = std::move(reusable);
    updateTray();
}

void App::undoScroll() {
    if (!scroll_ || scroll_->strips.size() < 2 || !scroll_->older) return;
    auto& session = *scroll_;
    session.height -= int(session.strips.back().size() / Width(session.area));
    session.strips.pop_back();
    session.current = std::move(session.previous);
    session.previous = std::move(session.older);
    session.unmatched = false;
    session.paused = true;
    KillTimer(hwnd_, ScrollTimer);
    updateTray();
    report(Tr(L"Last frame removed. Scroll back before pressing F6 to resume."));
}

void App::resumeScroll() {
    if (!scroll_ || !scroll_->paused) return;
    scroll_->paused = !SetTimer(hwnd_, ScrollTimer, 220, nullptr);
    updateTray();
}

void App::endScroll(bool save, const wchar_t* note) {
    if (!scroll_) return;
    KillTimer(hwnd_, ScrollTimer);
    ScrollSession session = std::move(*scroll_);
    scroll_.reset();
    if (session.f8) UnregisterHotKey(hwnd_, FinishScrollKey);
    if (session.escape) UnregisterHotKey(hwnd_, CancelScrollKey);
    if (session.undo) UnregisterHotKey(hwnd_, UndoScrollKey);
    if (session.resume) UnregisterHotKey(hwnd_, ResumeScrollKey);
    updateTray();
    if (!save) return;

    if (session.strips.empty()) {
        report(Tr(L"Scrolling capture did not receive a first frame."), true);
        return;
    }
    Image result;
    if (session.strips.size() == 1) {
        result = std::move(session.previous);
    } else {
        result = Image::Allocate(Width(session.area), session.height);
        if (!result) {
            report(Tr(L"Not enough memory to assemble the long screenshot."), true);
            return;
        }
        auto* destination = result.pixels;
        for (const auto& strip : session.strips)
            destination = std::copy(strip.begin(), strip.end(), destination);
    }
    session.strips.clear();
    session.previous = {};
    session.current = {};
    session.older = {};
    output(std::move(result));
    if (note) report(note, true);
    else if (session.unmatched)
        report(Tr(L"The last frame did not align. The captured part was saved. Scroll in smaller steps."), true);
}

bool CopyFileToClipboard(HWND owner, const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    const auto bytes = sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
    if (!block) return false;
    auto* drop = static_cast<DROPFILES*>(GlobalLock(block));
    if (!drop) { GlobalFree(block); return false; }
    drop->pFiles = sizeof(DROPFILES);
    drop->fWide = TRUE;
    std::memcpy(drop + 1, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(block);
    if (!OpenClipboard(owner)) { GlobalFree(block); return false; }
    const bool copied = EmptyClipboard() && SetClipboardData(CF_HDROP, block);
    CloseClipboard();
    if (!copied) GlobalFree(block);
    return copied;
}

std::vector<std::wstring> App::captureFolders() const {
    std::vector<std::wstring> folders{settings_.folder};
    for (const auto& profile : settings_.advanced.profiles)
        if (!profile.folder.empty() && std::find(folders.begin(), folders.end(), profile.folder) == folders.end())
            folders.push_back(profile.folder);
    return folders;
}

std::vector<std::wstring> App::recentFiles() const {
    std::vector<std::wstring> result;
    for (auto& entry : CollectCaptureFiles(captureFolders(), {recent_.begin(), recent_.end()}, 8))
        result.push_back(std::move(entry.path));
    return result;
}

bool App::copyRecentImage(const std::wstring& path) {
    auto image = LoadPicture(path.c_str(), 0);
    if (!image.image || image.scaled || !CopyImage(hwnd_, image.image)) return false;
    KillTimer(hwnd_, ClipboardTimer);
    clipboard_.reset();
    clipboardState_ = ClipboardState::Copied;
    return true;
}

std::wstring App::linkForCapture(const std::wstring& path) const {
    if (uploadHistory_.empty()) return {};
    const auto key = CaptureUploadKey(path);
    const auto found = std::find_if(uploadHistory_.begin(), uploadHistory_.end(), [&](const auto& item) {
        return SameCaptureKey(item.captureKey, key);
    });
    return found == uploadHistory_.end() ? std::wstring{} : found->link;
}

bool App::copyCaptureLink(const std::wstring& path) {
    const auto link = linkForCapture(path);
    if (link.empty() || !CopyText(hwnd_, link)) return false;
    KillTimer(hwnd_, ClipboardTimer);
    clipboard_.reset();
    clipboardState_ = ClipboardState::Copied;
    return true;
}

void App::shareHistoryCapture(const std::wstring& path) {
    if (!linkForCapture(path).empty()) {
        if (copyCaptureLink(path)) report(Tr(L"Link copied to the clipboard."));
        else report(Tr(L"Could not copy the link."), true);
        return;
    }
    const auto key = CaptureUploadKey(path);
    if (key.empty()) { report(Tr(L"Could not open the screenshot for upload."), true); return; }
    const auto same = [&](const auto& job) { return SameCaptureKey(key, job->captureKey); };
    const auto sameSource = [&](const auto& job) { return !job->sourcePath.empty() && same(job); };
    if ((upload_ && same(upload_)) || (saving_ && sameSource(saving_)) ||
        std::any_of(pendingUploads_.begin(), pendingUploads_.end(), same) ||
        std::any_of(pending_.begin(), pending_.end(), sameSource)) {
        report(Tr(L"This capture is already waiting to upload."));
        return;
    }
    const auto provider = settings_.uploadProvider;
    const auto name = path.substr(path.find_last_of(L"\\/") + 1);
    const auto prompt = std::wstring(Tr(L"Upload this saved capture? Anyone with the link can view it.")) +
        L"\n\n" + name + L"\n" + UploadProviderName(provider);
    choosingRegion_ = true;
    const bool accepted = MessageBoxW(hwnd_, prompt.c_str(), Title, MB_OKCANCEL | MB_ICONINFORMATION | MB_DEFBUTTON2) == IDOK;
    choosingRegion_ = false;
    if (!accepted || exiting_) return;
    auto job = std::make_unique<SaveJob>();
    job->captureKey = key;
    job->explicitShare = true;
    job->captureNumber = captureNumber_;
    job->clipboardSequence = GetClipboardSequenceNumber();
    job->uploadProvider = provider;
    const auto dot = path.find_last_of(L'.');
    const auto extension = dot == path.npos ? std::wstring{} : Lower(path.substr(dot));
    if (extension == L".png" || extension == L".jpg" || extension == L".jpeg") {
        job->savedPath = path;
        job->options.format = extension == L".png" ? ImageFormat::Png : ImageFormat::Jpeg;
        queueUpload(*job);
    } else {
        job->sourcePath = path;
        job->decodeBudget = std::size_t(settings_.advanced.memoryMiB) * 1024 * 1024;
        job->uploadOnly = true;
        job->notify = hwnd_;
        enqueue(std::move(job));
    }
}

void App::revealCapture(const std::wstring& path) {
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(path.c_str());
    if (item) { SHOpenFolderAndSelectItems(item, 0, nullptr, 0); ILFree(item); }
}

void App::openHistory() {
    choosingRegion_ = true;
    auto choice = ShowCaptureHistory(hwnd_, settings_.appearance, history_, captureFolders(),
        {recent_.begin(), recent_.end()}, [this](const auto& path) { return linkForCapture(path); },
        [this](const auto& path) { return copyRecentImage(path); },
        [this](const auto& path) { return copyCaptureLink(path); }, settings_.advanced.memoryMiB, settings_.ocrLanguage);
    choosingRegion_ = false;
    if (exiting_) return;
    if (choice.combined) {
        EditorInput input;
        input.localOnly = true;
        OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
                   settings_.advanced, EditorComplete, input, std::move(choice.combined));
        return;
    }
    switch (choice.action) {
    case HistoryAction::Open: openDocument(choice.path); break;
    case HistoryAction::Share: shareHistoryCapture(choice.path); break;
    case HistoryAction::Reveal: revealCapture(choice.path); break;
    case HistoryAction::Batch: case HistoryAction::Report:
        exportCaptures(std::move(choice.selected), choice.action == HistoryAction::Report);
        break;
    default: break;
    }
}

void App::startUtility(std::shared_ptr<UtilityTask> task) {
    if (utility_ || exiting_) return;
    task->notify = hwnd_;
    auto* payload = new std::shared_ptr<UtilityTask>(task);
    const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, UtilityWorker, payload, 0, nullptr));
    if (!thread) {
        delete payload;
        report(Tr(L"Could not start the file operation."), true);
        return;
    }
    utilityThread_ = thread;
    utility_ = std::move(task);
    report(Tr(L"Working in the background."));
}

void App::completeUtility() {
    if (!utility_ || !utility_->done.load(std::memory_order_acquire)) return;
    auto work = std::move(utility_);
    CloseHandle(utilityThread_);
    utilityThread_ = nullptr;
    if (exiting_) return;
    if (work->kind == UtilityKind::Batch) {
        const auto text = std::wstring(Tr(L"Exported images")) + L" " + std::to_wstring(work->written) +
            L" / " + std::to_wstring(work->sources.size()) + L"\n\n" + work->destination;
        MessageBoxW(hwnd_, text.c_str(), Tr(L"Batch export"), MB_OK | MB_ICONINFORMATION);
        if (work->written && !exiting_)
            ShellExecuteW(hwnd_, L"open", work->destination.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (!work->written) {
        const wchar_t* error = L"Could not create the bug report.";
        if (work->kind == UtilityKind::Trim) error = L"Could not trim this recording.";
        if (work->kind == UtilityKind::Join) error = L"Could not join the parts. Check free space and keep the original parts together.";
        if (work->kind == UtilityKind::FrameSave) error = L"Could not save the video frame.";
        report(Tr(error), true);
        return;
    }
    if (work->kind == UtilityKind::Report) report(Tr(L"Bug report saved."));
    else if (work->kind == UtilityKind::FrameSave) report(Tr(L"Video frame saved."));
    else {
        videos_.remember(work->destination);
        videos_.flush();
        report(Tr(work->kind == UtilityKind::Join ? L"Joined video saved." : L"Trimmed video saved."));
    }
    revealCapture(work->destination);
}

void App::exportCaptures(std::vector<std::wstring> sources, bool bugReport) {
    if (utility_) { report(Tr(L"A file operation is already running."), true); return; }
    auto work = std::make_shared<UtilityTask>();
    work->sources = std::move(sources);
    if (work->sources.empty()) return;
    choosingRegion_ = true;
    struct EndChoice { bool& flag; ~EndChoice() { flag = false; } } endChoice{choosingRegion_};
    if (bugReport) {
        work->kind = UtilityKind::Report;
        std::vector<InputField> fields{{L"Report title", L"", {}}, {L"Steps to reproduce", L"", {}},
            {L"Expected result", L"", {}}, {L"Actual result", L"", {}}};
        if (!EditFields(hwnd_, settings_.appearance, L"Build bug report…", fields) || exiting_) return;
        for (std::size_t first = 0; first < work->sources.size(); first += 6) {
            std::vector<InputField> captions;
            for (std::size_t i = first; i < std::min(first + 6, work->sources.size()); ++i) {
                const auto& source = work->sources[i];
                captions.push_back({std::wstring(Tr(L"Caption")) + L" " + std::to_wstring(i + 1),
                                    source.substr(source.find_last_of(L"\\/") + 1), {}});
            }
            if (!EditFields(hwnd_, settings_.appearance, L"Screenshot captions", captions) || exiting_) return;
            for (auto& caption : captions) work->captions.push_back(std::move(caption.value));
        }
        const auto parent = SelectFolder(hwnd_, settings_.folder);
        if (parent.empty() || exiting_) return;
        GUID guid{};
        if (FAILED(CoCreateGuid(&guid))) return;
        wchar_t token[40]{};
        StringFromGUID2(guid, token, 40);
        work->destination = JoinPath(parent, L"Vyriz-report-" + std::wstring(token + 1, 8));
        const std::wstring title = fields[0].value.empty() ? Tr(L"Bug report") : fields[0].value;
        work->markdown = L"# " + title + L"\n\n";
        for (std::size_t i = 1; i < 4; ++i)
            work->markdown += L"## " + std::wstring(Tr(fields[i].label.c_str())) + L"\n\n" + fields[i].value + L"\n\n";
        work->markdown += L"## " + std::wstring(Tr(L"Screenshots")) + L"\n\n";
    } else {
        std::vector<InputField> fields{{L"Maximum width (0 keeps original)", L"0", {}},
            {L"Format", L"0", {L"PNG", L"JPEG", L"BMP", L"TIFF"}},
            {L"JPEG quality", std::to_wstring(settings_.output.jpegQuality), {}}};
        if (!EditFields(hwnd_, settings_.appearance, L"Batch export", fields) || exiting_) return;
        work->width = FieldNumber(fields[0].value, 0, 30000, -1);
        work->format.format = static_cast<ImageFormat>(FieldNumber(fields[1].value, 0, int(ImageFormat::Count) - 1, 0));
        work->format.jpegQuality = FieldNumber(fields[2].value, 1, 100, 0);
        if (work->width < 0 || !work->format.jpegQuality) {
            report(Tr(L"Enter a valid width and JPEG quality."), true);
            return;
        }
        work->budget = std::size_t(settings_.advanced.memoryMiB) * 1024 * 1024;
        work->destination = SelectFolder(hwnd_, settings_.folder);
        if (work->destination.empty() || exiting_) return;
    }
    startUtility(std::move(work));
}


void App::openVideoHistory(const std::wstring& onlySession) {
    const auto folder = settings_.video.folder.empty() ? settings_.folder : settings_.video.folder;
    choosingRegion_ = true;
    auto result = ShowVideoHistory(hwnd_, settings_.appearance, {folder, settings_.folder}, videos_.saved(),
                                   !utility_ && !recorder_.busy(), onlySession);
    choosingRegion_ = false;
    if (exiting_ || result.action == VideoHistoryAction::None) return;
    if (GetFileAttributesW(result.path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        report(Tr(L"The recording is no longer available."), true);
        return;
    }
    switch (result.action) {
    case VideoHistoryAction::Open:
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd_, L"open", result.path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            report(Tr(L"Could not open the recording."), true);
        break;
    case VideoHistoryAction::Reveal: revealCapture(result.path); break;
    case VideoHistoryAction::Trim: trimVideo(std::move(result.path)); break;
    case VideoHistoryAction::Frame: videoFrame(result.path, 0); break;
    case VideoHistoryAction::Join: joinVideos(std::move(result.parts)); break;
    case VideoHistoryAction::Marker: openRecordingMarkers(result.parts); break;
    default: break;
    }
}

void App::videoFrame(const std::wstring& source, int initialMs) {
    if (utility_ || recorder_.busy() || choosingRegion_ || exiting_) return;
    choosingRegion_ = true;
    auto result = PreviewVideoFrame(hwnd_, settings_.appearance, source, initialMs,
        std::size_t(settings_.advanced.memoryMiB) * 1024 * 1024);
    choosingRegion_ = false;
    if (exiting_ || !result.frame) return;
    switch (result.action) {
    case VideoFrameAction::Copy:
        if (CopyImage(hwnd_, result.frame)) {
            KillTimer(hwnd_, ClipboardTimer);
            clipboard_.reset();
            clipboardState_ = ClipboardState::Copied;
            report(Tr(L"Video frame copied."));
        } else report(Tr(L"Could not copy the video frame."), true);
        break;
    case VideoFrameAction::Save: {
        auto work = std::make_shared<UtilityTask>();
        work->kind = UtilityKind::FrameSave;
        work->frame = std::move(result.frame);
        work->destination = std::move(result.destination);
        startUtility(std::move(work));
        break;
    }
    case VideoFrameAction::Edit: {
        if (IsEditorOpen()) {
            report(Tr(L"Close the current editor before opening a video frame."), true);
            break;
        }
        EditorInput input;
        input.picture = true;
        input.localOnly = true;
        OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
            settings_.advanced, EditorComplete, input, std::move(result.frame));
        break;
    }
    default: break;
    }
}

void App::joinVideos(std::vector<std::wstring> parts) {
    if (parts.size() < 2 || utility_ || recorder_.busy() || choosingRegion_ || exiting_) return;
    choosingRegion_ = true;
    const auto& first = parts.front();
    const bool mov = !_wcsicmp(first.c_str() + first.rfind(L'.'), L".mov");
    const auto destination = PickPath(hwnd_, true, mov ? L"MOV (*.mov)\0*.mov\0" : L"MP4 (*.mp4)\0*.mp4\0",
                                      mov ? L"mov" : L"mp4");
    choosingRegion_ = false;
    if (destination.empty() || exiting_) return;
    const auto dot = destination.rfind(L'.');
    if (dot == destination.npos || _wcsicmp(destination.c_str() + dot, mov ? L".mov" : L".mp4") ||
        GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
        report(Tr(L"Choose a new filename with the same video format."), true);
        return;
    }
    auto work = std::make_shared<UtilityTask>();
    work->kind = UtilityKind::Join;
    work->destination = destination;
    work->sources = std::move(parts);
    startUtility(std::move(work));
}

void App::openRecordingMarkers(const std::vector<std::wstring>& parts) {
    if (utility_ || recorder_.busy() || choosingRegion_ || exiting_) return;
    const auto markers = RecordingMarkers(parts);
    if (markers.empty()) {
        report(Tr(L"No marker times could be matched to the available video."), true);
        return;
    }
    std::vector<std::wstring> labels;
    for (std::size_t i = 0; i < markers.size(); ++i) {
        const auto at = markers[i].sessionMs;
        wchar_t time[32]{};
        std::swprintf(time, std::size(time), L"%02d:%02d:%02d.%03d",
                      at / 3600000, at / 60000 % 60, at / 1000 % 60, at % 1000);
        auto label = L"#" + std::to_wstring(i + 1) + L"  ·  " + time;
        if (parts.size() > 1) {
            const auto& path = markers[i].part;
            label += L"  ·  " + path.substr(path.find_last_of(L"\\/") + 1);
        }
        labels.push_back(std::move(label));
    }
    std::vector<InputField> fields{{L"Recording marker", L"0", std::move(labels)}};
    choosingRegion_ = true;
    const bool selected = EditFields(hwnd_, settings_.appearance, L"Go to marker…", fields);
    choosingRegion_ = false;
    if (selected && !exiting_) {
        const auto& marker = markers[FieldNumber(fields.front().value, 0, int(markers.size() - 1), 0)];
        videoFrame(marker.part, marker.partMs);
    }
}

void App::trimVideo(std::wstring source) {
    if (utility_ || recorder_.busy() || choosingRegion_ || exiting_) return;
    choosingRegion_ = true;
    struct EndChoice { bool& flag; ~EndChoice() { flag = false; } } endChoice{choosingRegion_};
    constexpr wchar_t videos[] = L"Videos (*.mp4;*.mov)\0*.mp4;*.mov\0";
    if (source.empty()) source = PickPath(hwnd_, false, videos, nullptr);
    if (source.empty() || exiting_) return;
    std::vector<InputField> fields{{L"Start (seconds)", L"0", {}}, {L"End (seconds, blank uses full length)", L"", {}},
        {L"Trimming mode", L"0", {L"Fast (nearest keyframe)", L"Precise (re-encode)"}}};
    while (EditFields(hwnd_, settings_.appearance, L"Trim recording…", fields) && !exiting_) {
        const int start = ParseVideoTime(fields[0].value, 0), end = ParseVideoTime(fields[1].value, 0);
        if (start < 0 || end < 0 || (!Trim(fields[1].value).empty() && end <= start)) {
            MessageBoxW(hwnd_, Tr(L"Enter a start time and a later end time in seconds."),
                        Tr(L"Trim recording…"), MB_OK | MB_ICONINFORMATION);
            continue;
        }
        constexpr wchar_t output[] = L"MP4 (*.mp4)\0*.mp4\0MOV (*.mov)\0*.mov\0";
        const auto destination = PickPath(hwnd_, true, output, L"mp4");
        if (destination.empty() || exiting_) return;
        const auto extension = Lower(destination.substr(destination.find_last_of(L'.') + 1));
        if (extension != L"mp4" && extension != L"mov") {
            report(Tr(L"Choose a new .mp4 or .mov filename."), true);
            return;
        }
        auto work = std::make_shared<UtilityTask>();
        work->kind = UtilityKind::Trim;
        work->sources.push_back(source);
        work->destination = destination;
        work->startMs = start;
        work->endMs = end;
        work->streamCopy = fields[2].value == L"0";
        startUtility(std::move(work));
        return;
    }
}

void App::compare(bool slider) {
    if (choosingRegion_ || exiting_) return;
    choosingRegion_ = true;
    struct EndChoice { bool& flag; ~EndChoice() { flag = false; } } endChoice{choosingRegion_};
    constexpr wchar_t filter[] = L"Images (*.png;*.jpg;*.bmp;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0All files\0*.*\0";
    const auto first = PickPath(hwnd_, false, Tr(filter), nullptr);
    if (first.empty() || exiting_) return;
    const auto second = PickPath(hwnd_, false, Tr(filter), nullptr);
    if (second.empty() || exiting_) return;
    const auto budget = slider ? std::size_t(settings_.advanced.memoryMiB) * 1024 * 1024 : std::size_t{};
    auto a = slider ? LoadPictureWithin(first.c_str(), budget) : LoadPicture(first.c_str(), 0);
    auto b = slider ? LoadPictureWithin(second.c_str(), budget - a.image.bytes()) : LoadPicture(second.c_str(), 0);
    if (!a.image || !b.image || a.scaled || b.scaled) {
        report(Tr(L"Could not load both original images for comparison."), true);
        return;
    }
    if (slider) {
        PinImage(instance_, std::move(a.image), std::move(b.image));
        return;
    }
    const int width = std::max(a.image.width, b.image.width);
    const int height = std::max(a.image.height, b.image.height);
    auto difference = Image::Allocate(width, height);
    if (!difference) { report(Tr(L"Could not allocate the comparison image."), true); return; }
    GdiFlush();
    std::uint64_t changed = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool first = x < a.image.width && y < a.image.height;
            const bool second = x < b.image.width && y < b.image.height;
            const unsigned pixel = first ? a.image.pixels[std::size_t(y) * a.image.width + x] : 0;
            const bool differs = first != second || (first && ((pixel ^
                b.image.pixels[std::size_t(y) * b.image.width + x]) & 0xffffff));
            changed += differs;
            difference.pixels[std::size_t(y) * width + x] = differs ? 0x00ff26bf : ((pixel & 0x00fcfcfc) >> 2);
        }
    }
    auto detail = std::wstring(Tr(L"Changed pixels")) + L": " + std::to_wstring(changed);
    report(detail.c_str());
    constexpr wchar_t png[] = L"PNG (*.png)\0*.png\0";
    detail += L"\n\n" + std::wstring(Tr(L"Save the highlighted changes as a PNG?"));
    if (MessageBoxW(hwnd_, detail.c_str(), Tr(L"Compare images"), MB_YESNO | MB_ICONINFORMATION) == IDYES) {
        const auto path = PickPath(hwnd_, true, png, L"png");
        if (!path.empty() && !SaveImageAs(difference, path, {})) report(Tr(L"Could not save the comparison."), true);
    }
    PinImage(instance_, std::move(difference));
}

BOOL CALLBACK AppendMonitor(HMONITOR display, HDC, LPRECT, LPARAM param) {
    auto& text = *reinterpret_cast<std::wstring*>(param);
    MONITORINFO info{sizeof(info), {}, {}, 0};
    if (GetMonitorInfoW(display, &info))
        text += L"Monitor: " + std::to_wstring(Width(info.rcMonitor)) + L"x" +
            std::to_wstring(Height(info.rcMonitor)) + L"\r\n";
    return TRUE;
}

void App::diagnostic() {
    constexpr wchar_t filter[] = L"Text (*.txt)\0*.txt\0";
    const auto path = PickPath(hwnd_, true, filter, L"txt");
    if (path.empty()) return;
    const auto active = static_cast<unsigned>(bindings_.size());
    std::wstring data = L"\ufeffVyriz " + std::wstring(VyrizVersion) + L"\r\n";
    data += L"Executable: " + ProcessPath(GetCurrentProcessId()) + L"\r\n";
    data += sizeof(void*) == 8 ? L"Architecture: x64\r\n" : L"Architecture: x86\r\n";
    data += L"Registered hotkeys: " + std::to_wstring(active) + L"\r\n";
    data += L"Output format: " + std::wstring(ImageFormats[int(settings_.output.format)].name) + L"\r\n";
    data += L"Memory limit (MiB): " + std::to_wstring(settings_.advanced.memoryMiB) + L"\r\n";
    EnumDisplayMonitors(nullptr, nullptr, AppendMonitor, reinterpret_cast<LPARAM>(&data));
    data += L"Last capture mode: " + std::wstring(Actions[static_cast<int>(lastAction_)].setting) + L"\r\n";
    data += L"Last save status: " + std::to_wstring(lastSaveError_) + L"\r\n";
    data += L"Last OCR status: " + std::to_wstring(lastOcrError_) + L"\r\n";
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    const DWORD bytes = DWORD(data.size() * sizeof(wchar_t));
    const bool saved = file != INVALID_HANDLE_VALUE && WriteFile(file, data.data(), bytes, &written, nullptr) && written == bytes;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!saved) report(Tr(L"Could not write the diagnostic report."), true);
}

void App::openProject() {
    if (IsEditorOpen()) { FocusEditor(); return; }
    const auto path = PickPath(hwnd_, false, L"Vyriz projects (*.vyriz;*.kadr)\0*.vyriz;*.kadr\0", nullptr);
    if (path.empty()) return;
    activeProfile_ = 0;
    automaticProfile_ = false;
    windowTitle_.clear();
    windowApp_.clear();
    OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, {path, false, {}, captureLabel()});
}

void App::settingsTransfer(bool save) {
    const auto path = PickPath(hwnd_, save, L"Vyriz settings (*.ini)\0*.ini\0", L"ini");
    if (path.empty()) return;
    if (save) {
        if (!writeSettings(settings_, path)) report(Tr(L"Could not export the settings."), true);
        return;
    }
    if (!GetPrivateProfileIntW(LegacyProfile, L"Onboarded", 0, path.c_str())) {
        report(Tr(L"Choose a settings file exported by Vyriz."), true);
        return;
    }
    auto selected = loadSettings(path);
    selected.runAsAdmin = settings_.runAsAdmin;
    selected.upload = settings_.upload;
    selected.lensNoticeAccepted = settings_.lensNoticeAccepted;
    selected.uploadProvider = settings_.uploadProvider;
    std::wstring problem;
    if (!applySettings(selected, problem) || !problem.empty())
        MessageBoxW(hwnd_, problem.c_str(), Tr(L"Settings · Vyriz"), MB_ICONINFORMATION);
}

BOOL CALLBACK CollectDisplayLayout(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto& items = *reinterpret_cast<std::vector<std::wstring>*>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        const RECT& bounds = info.rcMonitor;
        items.push_back(std::wstring(info.szDevice) + L":" + std::to_wstring(bounds.left) + L"," +
                        std::to_wstring(bounds.top) + L"," + std::to_wstring(bounds.right) + L"," +
                        std::to_wstring(bounds.bottom));
    }
    return TRUE;
}

std::wstring CurrentDisplayLayout() {
    std::vector<std::wstring> displays;
    EnumDisplayMonitors(nullptr, nullptr, CollectDisplayLayout, reinterpret_cast<LPARAM>(&displays));
    std::sort(displays.begin(), displays.end());
    std::wstring result;
    for (const auto& item : displays) result += item + L";";
    return result;
}

BOOL CALLBACK CollectDisplayBounds(HMONITOR, HDC, LPRECT bounds, LPARAM data) {
    reinterpret_cast<std::vector<RECT>*>(data)->push_back(*bounds);
    return TRUE;
}

bool RegionIsDisplayed(const RECT& region) {
    std::vector<RECT> displays;
    if (!EnumDisplayMonitors(nullptr, nullptr, CollectDisplayBounds, reinterpret_cast<LPARAM>(&displays))) return false;
    return DisplaysCoverRegion(region, displays);
}

RECT ScreenClient(HWND window) {
    RECT bounds{};
    if (!window || !IsWindowVisible(window) || IsIconic(window) || !GetClientRect(window, &bounds)) return {};
    SetLastError(ERROR_SUCCESS);
    if (!MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&bounds), 2) && GetLastError() != ERROR_SUCCESS)
        return {};
    return bounds;
}

void App::bindRegion(HWND foreground) {
    anchorWindow_ = foreground ? GetAncestor(foreground, GA_ROOT) : nullptr;
    anchorClient_ = ScreenClient(anchorWindow_);
    DWORD owner = 0;
    if (anchorWindow_) GetWindowThreadProcessId(anchorWindow_, &owner);
    if (owner == GetCurrentProcessId() || IsRectEmpty(&anchorClient_)) {
        report(Tr(L"Select the target window before binding a region."), true);
        return;
    }
    RECT visible{};
    const auto desktop = DesktopBounds();
    if (!IntersectRect(&visible, &anchorClient_, &desktop) || Width(visible) < 2 || Height(visible) < 2) {
        report(Tr(L"Select the target window before binding a region."), true);
        return;
    }
    EditorInput input;
    input.bindResult = true;
    input.captureBounds = visible;
    input.outputLabel = Tr(L"Select a region to bind to this window");
    OpenEditor(instance_, Mode::Quick, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, input);
}

void App::finishBoundRegion(RECT region) {
    const auto window = anchorWindow_;
    const auto client = ScreenClient(window);
    anchorWindow_ = nullptr;
    RECT inside{};
    if (!EqualRect(&client, &anchorClient_) || !IntersectRect(&inside, &region, &client) ||
        !EqualRect(&inside, &region)) {
        report(Tr(L"The target window moved. Select the region again."), true);
        return;
    }
    if (!RegionIsDisplayed(region)) {
        report(Tr(L"Part of the saved region is outside the active displays. Move the window and try again."), true);
        return;
    }
    const auto path = WindowProcessPath(window);
    if (path.empty()) {
        report(Tr(L"Could not identify the target application."), true);
        return;
    }
    std::vector<std::wstring> slots;
    for (std::size_t i = 0; i < settings_.regions.size(); ++i) {
        auto label = std::wstring(Tr(Actions[static_cast<int>(Action::Area1) + i].title));
        if (!settings_.regions[i].name.empty()) label += L" · " + settings_.regions[i].name;
        slots.push_back(std::move(label));
    }
    std::vector<InputField> fields{{L"Save region to", L"0", std::move(slots)}, {L"Region name", L"", {}}};
    choosingRegion_ = true;
    const bool accepted = EditFields(hwnd_, settings_.appearance, L"Bind region to active window…", fields);
    choosingRegion_ = false;
    if (!accepted || exiting_) return;
    const int slot = FieldNumber(fields[0].value, 0, int(settings_.regions.size()) - 1, 0);
    if (!IsRectEmpty(&settings_.regions[slot].area)) {
        choosingRegion_ = true;
        const bool replace = MessageBoxW(hwnd_, Tr(L"Replace the selected saved region?"), Title,
                                         MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
        choosingRegion_ = false;
        if (!replace || exiting_) return;
    }
    auto update = settings_;
    update.regions[slot] = {WindowRelativeRegion(region, client), Trim(fields[1].value).substr(0, 48), {}, path};
    if (writeSettings(update)) {
        settings_.regions[slot] = std::move(update.regions[slot]);
        report(Tr(L"Window-bound region saved."));
    } else report(Tr(L"Could not write settings to LocalAppData."), true);
}

void App::exactCapture(int slot, HWND foreground) {
    const RECT desktop = DesktopBounds();
    const auto layout = CurrentDisplayLayout();
    if (Width(desktop) <= 0 || Height(desktop) <= 0) return;
    RECT initial = lastRegion_;
    if (slot >= 0 && !IsRectEmpty(&settings_.regions[slot].area)) {
        const auto& saved = settings_.regions[slot];
        if (!saved.windowPath.empty()) {
            const auto window = foreground ? GetAncestor(foreground, GA_ROOT) : nullptr;
            const auto client = ScreenClient(window);
            if (IsRectEmpty(&client) || CompareStringOrdinal(saved.windowPath.c_str(), -1,
                WindowProcessPath(window).c_str(), -1, TRUE) != CSTR_EQUAL) {
                report(Tr(L"Activate the matching application to capture this saved region."), true);
                return;
            }
            const RECT bounds = WindowScreenRegion(saved.area, client);
            if (IsRectEmpty(&bounds)) {
                report(Tr(L"The saved region is too small. Enlarge the window and try again."), true);
                return;
            }
            if (!RegionIsDisplayed(bounds)) {
                report(Tr(L"Part of the saved region is outside the active displays. Move the window and try again."), true);
                return;
            }
            auto image = Image::Capture(bounds, settings_.advanced.cursor);
            if (image) lastRegion_ = bounds;
            output(std::move(image));
            return;
        }
        initial = saved.area;
        RECT inside{};
        if (!layout.empty() && layout == saved.layout && IntersectRect(&inside, &initial, &desktop) &&
            EqualRect(&inside, &initial)) {
            auto image = Image::Capture(initial, settings_.advanced.cursor);
            if (image) lastRegion_ = initial;
            output(std::move(image));
            return;
        }
    }
    RECT inside{};
    if (!IntersectRect(&inside, &initial, &desktop))
        initial = {desktop.left, desktop.top, desktop.left + std::min(640, Width(desktop)),
                   desktop.top + std::min(480, Height(desktop))};
    else initial = inside;
    const std::vector<std::wstring> sizes{L"Custom width and height", L"640 × 480", L"1280 × 720", L"1920 × 1080",
                                          L"Square (width × width)", L"16:9 (from width)"};
    const std::vector<std::wstring> slots{L"Do not save", L"Saved region 1", L"Saved region 2", L"Saved region 3"};
    std::vector<InputField> fields{
        {L"Left (X), pixels", std::to_wstring(initial.left), {}},
        {L"Top (Y), pixels", std::to_wstring(initial.top), {}},
        {L"Width, pixels", std::to_wstring(Width(initial)), {}},
        {L"Height, pixels", std::to_wstring(Height(initial)), {}},
        {L"Size preset", L"0", sizes},
        {L"Save region to", std::to_wstring(slot + 1), slots},
        {L"Region name", slot >= 0 ? settings_.regions[slot].name : L"", {}},
    };
    int width = 0, height = 0, left = 0, top = 0;
    for (;;) {
        choosingRegion_ = true;
        const bool accepted = EditFields(hwnd_, settings_.appearance, L"Exact region…", fields);
        choosingRegion_ = false;
        if (!accepted || exiting_) return;

        left = FieldNumber(fields[0].value, desktop.left, desktop.right - 1, desktop.right);
        top = FieldNumber(fields[1].value, desktop.top, desktop.bottom - 1, desktop.bottom);
        width = FieldNumber(fields[2].value, 1, Width(desktop), 0);
        height = FieldNumber(fields[3].value, 1, Height(desktop), 0);
        switch (FieldNumber(fields[4].value, 0, 5, 0)) {
        case 1: width = 640; height = 480; break;
        case 2: width = 1280; height = 720; break;
        case 3: width = 1920; height = 1080; break;
        case 4: height = width; break;
        case 5: height = MulDiv(width, 9, 16); break;
        }
        const RECT current = DesktopBounds();
        if (!EqualRect(&current, &desktop) || CurrentDisplayLayout() != layout) {
            report(Tr(L"The displays changed. Open Exact region again."), true);
            return;
        }
        if (width > 0 && height > 0 && width <= desktop.right - left && height <= desktop.bottom - top) break;
        MessageBoxW(hwnd_, Tr(L"The region must fit inside the desktop."), Title, MB_OK | MB_ICONINFORMATION);
    }
    const RECT region{left, top, left + width, top + height};
    exactSlot_ = FieldNumber(fields[5].value, 0, static_cast<int>(settings_.regions.size()), 0) - 1;
    exactName_ = Trim(fields[6].value).substr(0, 48);
    exactLayout_ = layout;
    DwmFlush();
    OpenEditor(instance_, Mode::Exact, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, {{}, false, region, captureLabel()});
}

void App::finishExact(RECT area) {
    if (exactSlot_ < 0 || IsRectEmpty(&area)) return;
    const auto slot = static_cast<std::size_t>(exactSlot_);
    exactSlot_ = -1;
    if (exactLayout_ != CurrentDisplayLayout()) return;
    Settings update = settings_;
    update.regions[slot] = {area, exactName_, exactLayout_};
    if (writeSettings(update)) settings_.regions = std::move(update.regions);
    else report(Tr(L"Could not write settings to LocalAppData."), true);
}

constexpr wchar_t ImageFilter[] =
    L"Images (*.png;*.jpg;*.bmp;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0All files\0*.*\0";

void App::openDocument(const std::wstring& path) {
    if (path.empty() || exiting_ || recorder_.busy() || scroll_) return;
    if (IsEditorOpen()) { FocusEditor(); return; }
    activeProfile_ = 0;
    automaticProfile_ = false;
    shareCapture_ = false;
    lastAction_ = Action::Inline;
    windowTitle_.clear();
    windowApp_.clear();
    OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, {path, true, {}, captureLabel()});
}

void App::openImage() {
    choosingRegion_ = true;
    const auto path = PickPath(hwnd_, false, Tr(ImageFilter), nullptr);
    choosingRegion_ = false;
    openDocument(path);
}

void App::openClipboardImage() {
    auto image = ClipboardImage(hwnd_, settings_.importMegapixels);
    if (!image) {
        MessageBoxW(hwnd_, Tr(L"The clipboard does not contain a supported image."), Title, MB_OK | MB_ICONINFORMATION);
        return;
    }
    OpenEditor(instance_, Mode::Inline, false, settings_.appearance, settings_.importMegapixels,
               settings_.advanced, EditorComplete, {{}, true, {}, captureLabel()}, std::move(image));
}

struct PictureDrop {
    const Appearance& appearance;
    DialogTheme theme;
    std::wstring path;
};

INT_PTR CALLBACK PictureDropProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& draft = *reinterpret_cast<PictureDrop*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Open image"));
        SetDlgItemTextW(window, IDC_DROP_LABEL, Tr(L"Drop an image here"));
        SetDlgItemTextW(window, IDOK, Tr(L"Open image…"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Close"));
        DragAcceptFiles(window, TRUE);
        draft.theme.apply(window, draft.appearance);
        return TRUE;
    }
    auto* draft = reinterpret_cast<PictureDrop*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!draft) return FALSE;
    if (message == WM_DROPFILES) {
        draft->path = DroppedPicture(reinterpret_cast<HDROP>(wparam));
        if (!draft->path.empty()) EndDialog(window, IDOK);
        else MessageBoxW(window, Tr(L"Could not open the dropped image."), Title, MB_OK | MB_ICONINFORMATION);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        draft->path = PickPath(window, false, Tr(ImageFilter), nullptr);
        if (!draft->path.empty()) EndDialog(window, IDOK);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    return draft->theme.handle(window, message, wparam, lparam);
}

void App::openDropWindow() {
    PictureDrop draft{settings_.appearance, {}, {}};
    choosingRegion_ = true;
    auto result = DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_PICTURE_DROP), hwnd_, PictureDropProc,
                                  reinterpret_cast<LPARAM>(&draft));
    choosingRegion_ = false;
    if (result == IDOK) openDocument(draft.path);
}

void App::editTrayCommands(HWND owner) {
    std::vector<std::wstring> choices{L"No command"};
    std::vector<int> ids{0};
    for (const auto& action : Actions) {
        choices.emplace_back(action.title);
        ids.push_back(int(ids.size()));
    }
    for (const auto& tool : TrayTools) {
        choices.emplace_back(tool.title);
        ids.push_back(tool.id);
    }
    const wchar_t* slots[]{L"First command", L"Second command", L"Third command",
                          L"Fourth command", L"Fifth command", L"Sixth command"};
    std::vector<InputField> fields;
    for (std::size_t i = 0; i < trayCommandsDraft_.size(); ++i) {
        const auto command = trayCommandsDraft_[i];
        fields.push_back({slots[i], std::to_wstring(std::find(ids.begin(), ids.end(), command) - ids.begin()), choices});
    }
    fields.push_back({L"Tray layout", compactTrayDraft_ ? L"1" : L"0", {L"Standard", L"Pinned commands first"}});
    while (EditFields(owner, appearanceDraft_, L"Tray commands", fields)) {
        TrayCommands commands;
        for (std::size_t i = 0; i < commands.size(); ++i) {
            commands[i] = ids[FieldNumber(fields[i].value, 0, int(ids.size()) - 1, 0)];
        }
        if (!ValidTrayCommands(commands)) {
            MessageBoxW(owner, Tr(L"Choose different tray commands."), Title, MB_OK | MB_ICONINFORMATION);
            continue;
        }
        trayCommandsDraft_ = commands;
        compactTrayDraft_ = fields.back().value == L"1";
        SetDlgItemTextW(owner, IDC_SETTINGS_STATUS, L"");
        return;
    }
}

void App::recordShortcut(HWND owner) {
    Settings update = settings_;
    update.keys = advancedKeysDraft_;
    for (std::size_t i = 0; i < std::size(Actions); ++i)
        if (GetDlgItem(owner, Actions[i].control)) update.keys[i] = Trim(DialogText(owner, Actions[i].control));

    std::vector<std::wstring> actions;
    for (const auto& info : Actions) actions.emplace_back(Tr(info.title));
    std::vector<std::wstring> profiles{L"Main profile"};
    for (std::size_t i = 0; i < advancedDraft_.profiles.size(); ++i) {
        const auto& name = advancedDraft_.profiles[i].name;
        profiles.push_back(name.empty() ? ProfileNames[i] : name);
    }
    std::vector<InputField> fields{
        {L"Capture action", std::to_wstring(std::max(0, invalidHotkeyAction_)), actions},
        {L"Shortcut", L"", {}, true},
        {L"Capture profile", L"0", profiles},
        {L"Existing shortcuts", L"0", {L"Keep and add", L"Replace for this action"}},
    };

    const auto previous = bindings_;
    hotkeyRecording_ = true;
    configurePrintScreen(0);
    for (const auto& binding : bindings_) UnregisterHotKey(hwnd_, binding.id);
    bindings_.clear();
    const bool accepted = EditFields(owner, appearanceDraft_, L"Record shortcut…", fields);
    hotkeyRecording_ = false;
    if (exiting_) return;
    std::wstring registrationProblem;
    if (!setBindings(previous, registrationProblem))
        MessageBoxW(owner, registrationProblem.c_str(), Tr(L"Hotkeys · Vyriz"), MB_OK | MB_ICONWARNING);
    if (!accepted || fields[1].value.empty() || !IsWindow(owner)) return;

    const int action = FieldNumber(fields[0].value, 0, static_cast<int>(Action::Count) - 1, 0);
    const int profile = FieldNumber(fields[2].value, 0, int(advancedDraft_.profiles.size()), 0);
    auto& keys = update.keys[action];
    if (fields[3].value == L"1") keys.clear();
    if (!keys.empty()) keys += L", ";
    keys += fields[1].value;
    if (profile) keys += L"@" + std::to_wstring(profile + 1);
    std::vector<Binding> bindings;
    std::wstring problem;
    if (ParseSettings(update, bindings, problem)) {
        Binding probe{};
        if (!ParseBinding(fields[1].value, probe)) return;
        const bool registered = std::any_of(bindings_.begin(), bindings_.end(), [&](const Binding& other) {
            return other.mods == probe.mods && other.key == probe.key;
        });
        constexpr int probeId = 74;
        if (!registered && !RegisterHotKey(hwnd_, probeId, probe.mods | MOD_NOREPEAT, probe.key))
            problem = std::wstring(Tr(Actions[action].title)) + Tr(L" — Windows could not register this shortcut. It may be in use or reserved.");
        else if (!registered) UnregisterHotKey(hwnd_, probeId);
        if (problem.empty()) {
            advancedKeysDraft_ = std::move(update.keys);
            highlightHotkey(owner, -1, false);
            if (GetDlgItem(owner, Actions[action].control))
                SetDlgItemTextW(owner, Actions[action].control, advancedKeysDraft_[action].c_str());
            return;
        }
    }
    MessageBoxW(owner, problem.c_str(), Tr(L"Hotkeys · Vyriz"), MB_OK | MB_ICONWARNING);
    highlightHotkey(owner, action, true);
}

void App::fillRecentMenu(TrayPopup& popup) {
    popup.loaded = true;
    popup.recent = recentFiles();
    if (!popup.recent.empty()) DeleteMenu(popup.history, 0, MF_BYPOSITION);
    for (std::size_t i = 0; i < popup.recent.size(); ++i) {
        const auto& path = popup.recent[i];
        auto name = path.substr(path.find_last_of(L"\\/") + 1);
        if (name.size() > 52) name = name.substr(0, 34) + L"…" + name.substr(name.size() - 14);
        for (std::size_t p = 0; (p = name.find(L'&', p)) != name.npos; p += 2) name.insert(p, 1, L'&');
        HMENU file = popup.menu.submenu(popup.history, name.c_str());
        const auto id = static_cast<UINT>(RecentBase + i * RecentCommands);
        popup.menu.add(file, id, Tr(L"Open"));
        popup.menu.add(file, id + 1, Tr(L"Copy image"));
        popup.menu.add(file, id + 2, Tr(L"Show in Explorer"));
        popup.menu.separator(file);
        popup.menu.add(file, id + 3, Tr(L"Copy path"));
        popup.menu.add(file, id + 4, Tr(L"Copy filename"));
        popup.menu.add(file, id + 5, Tr(L"Copy file"));
    }
    popup.menu.separator(popup.history);
    popup.menu.add(popup.history, static_cast<int>(Action::History) + 1, Tr(Actions[static_cast<int>(Action::History)].title));
    popup.menu.add(popup.history, OpenCapturesFolder, Tr(L"Open screenshots folder"));
    if (!lastSaved_.empty()) popup.menu.add(popup.history, ShowLastScreenshot, Tr(L"Show last screenshot in Explorer"));
    if (!lastVideo_.empty()) popup.menu.add(popup.history, ShowLastVideo, Tr(L"Show last video in Explorer"));
}

void App::menu() {
    if (reviewingOcr_ || trayPopup_ || IsLightCaptureOpen()) return;
    const HWND foreground = GetForegroundWindow();
    TrayPopup popup(settings_.appearance);
    const HMENU root = popup.menu.root();
    if (!root) return;
    constexpr int settingsItem = 60, exitItem = 62, finishItem = 63, cancelItem = 64;
    constexpr int undoItem = 65, resumeItem = 66, delayItem = 76;
    constexpr int retryItem = 45, stopVideoItem = 47;
    constexpr int uploadBase = 80, uploadCommands = 4;
    constexpr int retryBasePic = 54, retryKappa = 55, discardDraftItem = 56;
    constexpr int videoMarkersItem = 59, currentSessionItem = 67, videoFolderItem = 68;
    const auto uploads = uploadHistory_;
    const auto currentRecordingFolder = recordingFolder_;
    const auto drafts = recorder_.busy() || scroll_ ? std::vector<std::wstring>{} : EditorDraftFiles();
    const auto add = [&](HMENU parent, int id, const wchar_t* title, bool enabled = true) {
        popup.menu.add(parent, id, Tr(title), enabled);
    };
    const auto separator = [&](HMENU parent) { popup.menu.separator(parent); };
    const auto submenu = [&](HMENU parent, const wchar_t* title) {
        return popup.menu.submenu(parent, Tr(title));
    };
    const auto action = [&](HMENU parent, Action action, const wchar_t* label = nullptr) {
        const auto index = static_cast<std::size_t>(action);
        std::wstring title = Tr(label ? label : Actions[index].title);
        if (action >= Action::Area1 && action <= Action::Area3) {
            const auto& region = settings_.regions[index - static_cast<std::size_t>(Action::Area1)];
            if (IsRectEmpty(&region.area)) return;
            if (!region.name.empty()) {
                title = region.name;
                for (std::size_t at = 0; (at = title.find(L'&', at)) != title.npos; at += 2)
                    title.insert(at, 1, L'&');
            }
        }
        const int key = FirstHotkey + static_cast<int>(index) * KeysPerAction;
        const auto registered = std::any_of(bindings_.begin(), bindings_.end(), [key](const Binding& item) {
            return item.id == key;
        });
        if (registered) title += L"\t" + settings_.keys[index].substr(0, settings_.keys[index].find(L','));
        popup.menu.add(parent, static_cast<UINT>(index + 1), std::move(title));
    };

    if (recorder_.busy()) {
        const bool finalizing = recorder_.active() && recorder_.stopping();
        add(root, stopVideoItem, finalizing ? L"Finishing video" : recordingTrial_ ? L"Cancel recording test" : L"Stop recording", !finalizing);
        if (!recordingTrial_ && !finalizing) {
            action(root, Action::RecordPause, recorder_.paused() ? L"Resume recording" : L"Pause recording");
        }
        if (!recordingTrial_ && recorder_.active() && !finalizing) {
            if (recordingMarkerKey_)
                popup.menu.add(root, static_cast<int>(Action::RecordingMarker) + 1,
                               std::wstring(Tr(L"Add recording marker")) + L"\tCtrl+Alt+M");
            else action(root, Action::RecordingMarker);
        }
        if (!recordingTrial_) {
            separator(root);
            if (recordingSpaceKnown_) {
                auto space = std::wstring(Tr(L"Free space")) + L"  ·  " +
                    std::to_wstring(freeRecordingBytes_ / (1024 * 1024)) + L" MiB";
                popup.menu.add(root, 0, std::move(space), false);
            }
            if (!recorder_.firstPart().empty()) {
                const auto parts = CompletedRecordingParts(recorder_.firstPart(), true).size();
                auto label = std::wstring(Tr(L"Current recording parts…")) + L"  (" + std::to_wstring(parts) + L")";
                popup.menu.add(root, currentSessionItem, std::move(label), parts > 0);
            }
            add(root, videoFolderItem, L"Open recording folder");
        }
    } else if (scroll_) {
        auto stats = std::to_wstring(scroll_->strips.size()) + L" " + Tr(L"frames") +
            L" · " + std::to_wstring(scroll_->height) + L" px";
        popup.menu.add(root, 0, std::move(stats), false);
        add(root, finishItem, L"Finish scrolling capture");
        add(root, cancelItem, L"Cancel scrolling capture");
        add(root, undoItem, L"Undo last scrolling frame\tF7", scroll_->strips.size() > 1 && bool(scroll_->older));
        if (scroll_->paused) add(root, resumeItem, L"Resume scrolling capture\tF6");
    } else {
        if (delayed_) add(root, delayItem, L"Cancel delayed capture");
        if (!failedSaves_.empty()) add(root, retryItem, L"Save queue…");
        if (delayed_ || !failedSaves_.empty()) separator(root);
        const auto pinned = [&](int id) {
            const auto& pins = settings_.trayCommands;
            return std::find(pins.begin(), pins.end(), id) != pins.end();
        };
        const auto tool = [&](HMENU parent, int id) {
            if (parent != root && pinned(id)) return;
            for (const auto& item : TrayTools) if (item.id == id) {
                const bool helper = id == adminPrintItem;
                add(parent, id, helper && adminPrint_.active() ? L"Disable Print Screen for admin windows" : item.title,
                    (!helper || printScreenId_) && (id != videoTrimItem || !utility_));
            }
        };
        const auto available = [&](HMENU parent, Action item) {
            if (!pinned(Command(item))) action(parent, item);
        };
        for (const int id : settings_.trayCommands) {
            if (!id) continue;
            if (id > int(Action::Count)) tool(root, id);
            else {
                const auto item = static_cast<Action>(id - 1);
                action(root, item, item == Action::ReadText ? L"Recognize text (OCR)" : nullptr);
            }
        }
        if (GetMenuItemCount(root)) separator(root);
        const HMENU groups = settings_.compactTray ? submenu(root, L"All commands") : root;
        const HMENU modes = submenu(groups, L"Capture modes");
        for (const auto item : {Action::Inline, Action::Quick, Action::After, Action::LightRegion, Action::Window,
             Action::PickWindow, Action::Monitor, Action::Screen, Action::Scroll, Action::Exact, Action::Repeat,
             Action::BindRegion, Action::Area1, Action::Area2, Action::Area3}) available(modes, item);
        const HMENU tools = submenu(groups, L"Tools");
        const HMENU images = submenu(tools, L"Images and projects");
        for (auto item : {Action::EditLast, Action::OpenImage, Action::OpenClipboard, Action::DropImage}) available(images, item);
        tool(images, projectItem);
        tool(images, compareItem);
        for (auto item : {Action::CompareSlider, Action::PinRegion, Action::RestorePins}) available(images, item);
        if (!drafts.empty()) {
            available(images, Action::Draft);
            add(images, discardDraftItem, L"Discard newest editor draft…", !IsEditorOpen());
        }
        const HMENU text = submenu(tools, L"Text and search");
        for (auto item : {Action::ReadText, Action::ReadTextCopy, Action::RedactText, Action::Lens}) available(text, item);
        const HMENU video = submenu(tools, L"Screen recording");
        for (auto item : {Action::Record, Action::RecordTrial, Action::VideoHistory}) available(video, item);
        for (int id : {videoSettingsItem, videoTrimItem, microphoneItem}) tool(video, id);
        const auto markers = lastVideo_ + L".markers.txt";
        if (!lastVideo_.empty() && GetFileAttributesW(markers.c_str()) != INVALID_FILE_ATTRIBUTES)
            add(video, videoMarkersItem, L"Go to last recording marker…");
        const HMENU sharing = submenu(tools, L"Sharing");
        for (auto item : {Action::Share, settings_.shareWithPreview ? Action::ShareNow : Action::SharePreview,
                          Action::DeferShare}) available(sharing, item);
        tool(sharing, uploadSettingsItem);
        tool(sharing, uploadQueueItem);
        if (!failedUploads_.empty()) {
            const auto retry = submenu(sharing, L"Retry last upload");
            add(retry, retryBasePic, L"BasePic");
            add(retry, retryKappa, L"Kappa");
        }
        if (!uploads.empty()) {
            const auto uploaded = submenu(sharing, L"Recent uploads");
            for (std::size_t i = 0; i < uploads.size(); ++i) {
                const auto file = popup.menu.submenu(uploaded, uploads[i].link.c_str());
                add(file, uploadBase + int(i) * uploadCommands, L"Copy link");
                add(file, uploadBase + int(i) * uploadCommands + 1,
                    uploads[i].deleteLink.empty() ? L"Delete uploaded image…" : L"Copy deletion link");
                add(file, uploadBase + int(i) * uploadCommands + 3, L"Open image in browser");
                add(file, uploadBase + int(i) * uploadCommands + 2, L"Search with Google Lens");
            }
        }
        const HMENU maintenance = submenu(tools, L"Maintenance");
        for (int id : {statusItem, adminPrintItem, exportItem, importItem, diagnosticItem, updateItem}) tool(maintenance, id);
        for (int i = GetMenuItemCount(tools) - 1; i >= 0; --i)
            if (GetMenuItemCount(GetSubMenu(tools, i)) == 0) DeleteMenu(tools, i, MF_BYPOSITION);
        popup.history = submenu(groups, L"Recent captures…");
        add(popup.history, 0, L"No recent captures", false);
        separator(root);
        add(root, settingsItem, L"Settings…");
    }
    add(root, exitItem, L"Exit");

    POINT mouse{};
    GetCursorPos(&mouse);
    if (scroll_) KillTimer(hwnd_, ScrollTimer);
    SetForegroundWindow(hwnd_);
    trayPopup_ = &popup;
    const int choice = TrackPopupMenu(root, TPM_RETURNCMD, mouse.x, mouse.y, 0, hwnd_, nullptr);
    trayPopup_ = nullptr;
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    if (scroll_ && !scroll_->paused && choice != finishItem && choice != cancelItem && choice != exitItem && choice != undoItem)
        SetTimer(hwnd_, ScrollTimer, 220, nullptr);
    if (popup.contextId) {
        auto pins = settings_.trayCommands;
        auto slot = std::find(pins.begin(), pins.end(), popup.contextId);
        const bool remove = slot != pins.end();
        if (!remove) slot = std::find(pins.begin(), pins.end(), 0);
        TrayPopup context(settings_.appearance);
        const auto menu = context.menu.root();
        if (!menu) return;
        if (slot == pins.end()) {
            context.menu.add(menu, 0, Tr(L"Replace a quick action"), false);
            for (size_t i = 0; i < pins.size(); ++i) {
                if (pins[i] <= int(Action::Count)) context.menu.add(menu, UINT(i+1), Tr(Actions[pins[i]-1].title));
                else for (const auto& item : TrayTools) if (item.id == pins[i]) context.menu.add(menu, UINT(i+1), Tr(item.title));
            }
        } else context.menu.add(menu, UINT(slot - pins.begin() + 1),
            Tr(remove ? L"Remove from quick access" : L"Add to quick access"));
        GetCursorPos(&mouse);
        trayPopup_ = &context;
        const UINT result = TrackPopupMenu(menu, TPM_RETURNCMD, mouse.x, mouse.y, 0, hwnd_, nullptr);
        trayPopup_ = nullptr;
        if (result && result <= pins.size()) {
            const auto before = pins;
            pins[result-1] = remove ? 0 : popup.contextId;
            auto changed = settings_;
            changed.trayCommands = pins;
            if (!ValidTrayCommands(pins) || !writeSettings(changed))
                report(Tr(L"Could not write settings to LocalAppData."), true);
            else {
                settings_.trayCommands = pins;
                if (settingsWindow_) {
                    if (trayCommandsDraft_ == before) trayCommandsDraft_ = pins;
                    else {
                        auto& draft = trayCommandsDraft_;
                        for (auto& id : draft) if (id == popup.contextId) id = 0;
                        if (!remove) draft[result-1] = popup.contextId;
                    }
                }
            }
        }
        return;
    }
    if (choice >= 1 && choice <= static_cast<int>(Action::Count)) {
        if (foreground && foreground != hwnd_) SetForegroundWindow(foreground);
        DwmFlush();
        start(static_cast<Action>(choice - 1), foreground);
    } else if (choice == stopVideoItem) stopRecording();
    else if (choice == videoSettingsItem) configureRecording();
    else if (choice == videoTrimItem) trimVideo();
    else if (choice == adminPrintItem) {
        if (adminPrint_.active()) adminPrint_.close();
        else if (printScreenId_ && !adminPrint_.launch(hwnd_, ProcessPath(GetCurrentProcessId())))
            report(Tr(L"Could not start the Print Screen helper."), true);
    }
    else if (choice == microphoneItem) testMicrophone();
    else if (choice == videoMarkersItem) {
        auto parts = CompletedRecordingParts(lastVideo_);
        if (parts.empty()) parts.push_back(lastVideo_);
        openRecordingMarkers(parts);
    }
    else if (choice == currentSessionItem) {
        const auto part = recorder_.firstPart();
        if (!part.empty()) openVideoHistory(part);
    }
    else if (choice == videoFolderItem) {
        if (!currentRecordingFolder.empty())
            ShellExecuteW(hwnd_, L"open", currentRecordingFolder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    else if (choice == statusItem) showOutputStatus();
    else if (choice == retryBasePic || choice == retryKappa) retryUpload(choice == retryKappa ? UploadProvider::Kappa : UploadProvider::BasePic);
    else if (choice == discardDraftItem && !IsEditorOpen()) {
        if (!drafts.empty() && MessageBoxW(hwnd_, Tr(L"Discard the newest local editor draft?"), Title,
                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES && !IsEditorOpen() &&
            !DeleteFileW(drafts.front().c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
            report(Tr(L"Could not discard the editor draft."), true);
    }
    else if (choice == uploadSettingsItem) showSettings(IDC_PAGE_UPLOAD);
    else if (choice == uploadQueueItem) showUploadQueue();
    else if (choice >= uploadBase && std::size_t((choice - uploadBase) / uploadCommands) < uploads.size()) {
        const auto index = choice - uploadBase;
        const auto& uploaded = uploads[index / uploadCommands];
        if (index % uploadCommands == 2) {
            if (!OpenLens(hwnd_, uploaded.link)) report(Tr(L"Could not open Google Lens. The link is in Recent uploads."), true);
        } else if (index % uploadCommands == 3) {
            ShellExecuteW(hwnd_, L"open", uploaded.link.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (index % uploadCommands == 1 && uploaded.deleteLink.empty()) {
            queueUploadDeletion(uploaded);
        } else if (!CopyText(hwnd_, index % uploadCommands ? uploaded.deleteLink : uploaded.link))
            report(Tr(L"Could not copy the link. Another app may be using the clipboard."), true);
        else {
            KillTimer(hwnd_, ClipboardTimer);
            clipboard_.reset();
            clipboardState_ = ClipboardState::Copied;
        }
    }
    else if (choice == updateItem) checkUpdate(true);
    else if (choice == retryItem) showFailedSaves();
    else if (choice == ShowLastVideo || choice == ShowLastScreenshot) {
        const auto& path = choice == ShowLastVideo ? lastVideo_ : lastSaved_;
        revealCapture(path);
    } else if (choice == settingsItem) showSettings();
    else if (choice == OpenCapturesFolder) {
        if (EnsureFolder(settings_.folder)) ShellExecuteW(hwnd_, L"open", settings_.folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else report(Tr(L"Could not open the screenshots folder."), true);
    } else if (choice == finishItem || choice == cancelItem) endScroll(choice == finishItem);
    else if (choice == undoItem) {
        undoScroll();
        if (scroll_ && !scroll_->paused) SetTimer(hwnd_, ScrollTimer, 220, nullptr);
    } else if (choice == resumeItem) resumeScroll();
    else if (choice == delayItem) cancelDelay();
    else if (choice == projectItem) openProject();
    else if (choice == compareItem) compare();
    else if (choice == importItem || choice == exportItem) settingsTransfer(choice == exportItem);
    else if (choice == diagnosticItem) diagnostic();
    else if (choice == exitItem) { if (finishSettingsEdits(false) && confirmUnsavedExit()) shutdown(); }
    else if (choice >= RecentBase && std::size_t((choice - RecentBase) / RecentCommands) < popup.recent.size()) {
        const auto& path = popup.recent[(choice - RecentBase) / RecentCommands];
        const int command = (choice - RecentBase) % RecentCommands;
        const auto finishCopy = [&](bool copied) {
            if (!copied) {
                report(Tr(L"Could not copy the recent capture."), true);
                return;
            }
            KillTimer(hwnd_, ClipboardTimer);
            clipboard_.reset();
            clipboardState_ = ClipboardState::Copied;
        };
        switch (command) {
        case 0: ShellExecuteW(hwnd_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case 1: finishCopy(copyRecentImage(path)); break;
        case 2: revealCapture(path); break;
        case 3: case 4: case 5: {
            const bool copied = command == 5 ? CopyFileToClipboard(hwnd_, path)
                : CopyText(hwnd_, command == 3 ? path : path.substr(path.find_last_of(L"\\/") + 1));
            finishCopy(copied);
            break;
        }
        }
    }
}

constexpr int CaptureFields[] = {
    IDC_SECTION_OUTPUT, IDC_COPY, IDC_SAVE, IDC_LABEL_FOLDER, IDC_FOLDER, IDC_BROWSE, IDC_OPEN_SAVE_QUEUE,
    IDC_SECTION_BEHAVIOR, IDC_RIGHT, IDC_NOTIFY, IDC_STARTUP, IDC_RUN_ADMIN, IDC_HELP_ADMIN, IDC_HELP_RIGHT_DRAG,
};
constexpr int HotkeyFields[] = {
    IDC_SECTION_KEYS, IDC_LABEL_INLINE, IDC_INLINE, IDC_LABEL_QUICK, IDC_QUICK, IDC_LABEL_EDITOR, IDC_EDITOR,
    IDC_LABEL_WINDOW, IDC_WINDOW, IDC_LABEL_SCREEN, IDC_SCREEN, IDC_LABEL_SCROLL, IDC_SCROLL,
    IDC_KEY_HINT, IDC_RESET_KEYS, IDC_RECORD_SHORTCUT, IDC_LENS_HOTKEY, IDC_LABEL_LENS_HOTKEY, IDC_SHARE_HOTKEY, IDC_LABEL_SHARE_HOTKEY,
};
constexpr int ImageFields[] = {
    IDC_SECTION_IMAGE, IDC_LABEL_FORMAT, IDC_FORMAT, IDC_FORMAT_HINT, IDC_LABEL_QUALITY,
    IDC_QUALITY, IDC_QUALITY_HINT, IDC_LABEL_IMPORT_SIZE, IDC_IMPORT_SIZE, IDC_IMPORT_HINT, IDC_HELP_IMPORT,
};
constexpr int StyleFields[] = {
    IDC_SECTION_THEME, IDC_LABEL_THEME, IDC_THEME, IDC_PALETTE_PRESET_LABEL, IDC_PALETTE_PRESET,
    IDC_ACCENT, IDC_PANEL_COLOR, IDC_THEME_PREVIEW,
    IDC_SECTION_STYLE, IDC_PEN_COLOR, IDC_LABEL_PEN_SIZE, IDC_PEN_SIZE, IDC_RESET_STYLE, IDC_TRAY_COMMANDS, IDC_HELP_TRAY,
};
constexpr int FontFields[] = {
    IDC_SETTINGS_FONT_LABEL, IDC_SETTINGS_FONT_FACE, IDC_SETTINGS_FONT_INSTALLED, IDC_SETTINGS_FONT_FILE,
    IDC_TRAY_FONT_LABEL, IDC_TRAY_FONT_FACE, IDC_TRAY_FONT_INSTALLED, IDC_TRAY_FONT_FILE,
    IDC_LABEL_TOOLBAR_FONT, IDC_TOOLBAR_FACE, IDC_TOOLBAR_FONT, IDC_TOOLBAR_FILE,
    IDC_LABEL_TEXT_FONT, IDC_TEXT_FACE, IDC_TEXT_FONT, IDC_TEXT_FILE, IDC_RESET_UI_FONTS,
};
constexpr int HighlightFields[] = {
    IDC_HIGHLIGHT_ENABLED, IDC_HIGHLIGHT_CONTROLS, IDC_HIGHLIGHT_BORDER, IDC_HIGHLIGHT_BORDER_ALT, IDC_HIGHLIGHT_FILL,
    IDC_HIGHLIGHT_BORDER_LABEL, IDC_HIGHLIGHT_FILL_LABEL, IDC_HIGHLIGHT_BORDER_OPACITY, IDC_HIGHLIGHT_FILL_OPACITY,
    IDC_HIGHLIGHT_PREVIEW, IDC_HIGHLIGHT_HINT, IDC_HELP_NATIVE_CONTROLS, IDC_HELP_OUTLINE,
};

constexpr int UploadFields[] = {
    IDC_UPLOAD, IDC_UPLOAD_PUBLIC, IDC_UPLOAD_CLIPBOARD, IDC_UPLOAD_PROVIDER, IDC_UPLOAD_PROVIDER_LABEL, IDC_UPLOAD_PREVIEW,
    IDC_HELP_UPLOAD, IDC_HELP_UPLOAD_PREVIEW, IDC_OPEN_UPLOAD_QUEUE
};
constexpr int MonitorFields[] = {IDC_MONITOR_SCOPE, IDC_MONITOR_SCOPE_LABEL, IDC_MONITOR_SCOPE_HINT, IDC_HELP_MONITORS};
bool ShowSettingHelp(HWND window, int id) {
    constexpr struct {
        int id;
        const wchar_t* title;
        const wchar_t* text;
    } topics[] = {
        {IDC_HELP_AUTOSAVE, L"Autosave settings",
         L"Applies valid changes when you switch settings pages, close settings or let an update restart Vyriz. Turn it off if you prefer to review changes and press Save yourself."},
        {IDC_HELP_ADMIN, L"Run as administrator on next launch",
         L"Windows will ask for approval at launch. This gives all of Vyriz administrator rights. Cancel the prompt for a normal launch. For Print Screen alone, use the helper in Tools."},
        {IDC_HELP_RIGHT_DRAG, L"Right-drag to capture the region",
         L"With this enabled, drag with the right mouse button to capture and use the left button to draw. With it off, select the Region tool to capture with the left button."},
        {IDC_HELP_IMPORT, L"Import size",
         L"Images larger than this limit are reduced proportionally when opened or inserted. A lower limit saves memory, especially with several layers. This does not change your original file or set screenshot resolution."},
        {IDC_HELP_NATIVE_CONTROLS, L"Also highlight native controls",
         L"Hover over standard Windows controls to select a smaller target inside a window. Some apps draw their own controls, so only the window may be available. Turn this off to select whole windows more easily."},
        {IDC_HELP_OUTLINE, L"Selection outline",
         L"These two colors alternate along the dashed edge of a hovered window and a region you drag. Choose one light color and one dark color for contrast. Outline and fill opacity affect the preview only."},
        {IDC_HELP_UPLOAD, L"Automatically upload screenshots",
         L"Sends screenshots to the selected image host after capture. Anyone with the link can open them. Turn this off to share manually, or use Capture to upload later to keep a local copy until you choose to send it."},
        {IDC_HELP_UPLOAD_PREVIEW, L"Preview before Capture and share",
         L"Opens the editor before the Capture and share command sends an image. Use it to check the region and cover sensitive information. This setting applies to that command, while automatic upload has its own switch."},
        {IDC_HELP_MONITORS, L"Region capture area",
         L"Choose whether the region selector opens across all monitors or on one monitor. One monitor usually uses less memory. Entire desktop, Exact region and saved window-bound regions use their own bounds."},
        {IDC_HELP_MEMORY, L"Layer / undo memory, MiB",
         L"Limits how much memory the editor keeps for layers and undo. Lower values suit PCs with limited RAM but keep fewer undo steps. Raise the limit if you need to edit larger images."},
        {IDC_HELP_SCROLL, L"Detect fixed scrolling edges",
         L"Tries to remove repeated headers and toolbars from a scrolling capture. If a page moves or detection misses the edges, use the manual trim settings and scroll in smaller steps."},
        {IDC_HELP_TRAY, L"Tray commands…",
         L"Choose the shortcuts placed directly in the tray menu. Keep frequently used commands there and open the grouped menus for the rest."},
    };
    const auto topic = std::find_if(std::begin(topics), std::end(topics), [id](const auto& entry) {
        return entry.id == id;
    });
    if (topic == std::end(topics)) return false;
    MessageBoxW(window, Tr(topic->text), Tr(topic->title), MB_OK | MB_ICONINFORMATION);
    return true;
}

void ShowSettingsPage(HWND window, int page);

constexpr std::pair<int, const wchar_t*> SettingsPages[]{
    {IDC_PAGE_CAPTURE, L"Capture"}, {IDC_PAGE_HOTKEYS, L"Hotkeys"}, {IDC_PAGE_IMAGE, L"Image"},
    {IDC_PAGE_STYLE, L"Appearance"}, {IDC_PAGE_FONTS, L"Fonts"}, {IDC_PAGE_HIGHLIGHT, L"Highlight"}, {IDC_PAGE_UPLOAD, L"Upload"},
    {IDC_PAGE_MONITORS, L"Displays"},
};

void ShowSettingsPage(HWND window, int page) {
    for (const auto& [id, label] : SettingsPages) {
        CheckDlgButton(window, id, id == page ? BST_CHECKED : BST_UNCHECKED);
        if (id == page) SetDlgItemTextW(window, IDC_SETTINGS_PAGE_TITLE, Tr(label));
    }
    const auto show = [window, page](int tab, const auto& fields) {
        for (int id : fields) ShowWindow(GetDlgItem(window, id), page == tab ? SW_SHOW : SW_HIDE);
    };
    show(IDC_PAGE_CAPTURE, CaptureFields);
    show(IDC_PAGE_HOTKEYS, HotkeyFields);
    show(IDC_PAGE_IMAGE, ImageFields);
    show(IDC_PAGE_STYLE, StyleFields);
    show(IDC_PAGE_FONTS, FontFields);
    show(IDC_PAGE_HIGHLIGHT, HighlightFields);
    show(IDC_PAGE_UPLOAD, UploadFields);
    show(IDC_PAGE_MONITORS, MonitorFields);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

int ReadCombo(HWND window, int id, int count) {
    const LRESULT choice = SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
    return choice >= 0 && choice < count ? int(choice) : 0;
}

struct WelcomeChoice {
    DialogTheme dialog; Language language; Theme theme; };

void FillLanguages(HWND window, int id, Language language) {
    for (const auto* name : {L"English", L"Українська", L"Русский"})
        SendDlgItemMessageW(window,id,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
    SendDlgItemMessageW(window,id,CB_SETCURSEL,static_cast<int>(language),0);
}

void FillThemes(HWND window, int id, Theme theme) {
    SendDlgItemMessageW(window,id,CB_RESETCONTENT,0,0);
    for (const auto* name : {Tr(L"Dark"), Tr(L"Light"), Tr(L"System")})
        SendDlgItemMessageW(window,id,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
    SendDlgItemMessageW(window,id,CB_SETCURSEL,static_cast<int>(theme),0);
}

void LabelWelcome(HWND window) {
    SetWindowTextW(window,Tr(L"Welcome to Vyriz"));
    SetDlgItemTextW(window,IDC_LABEL_LANGUAGE,Tr(L"Interface language"));
    SetDlgItemTextW(window,IDC_WELCOME_LABEL_THEME,Tr(L"Theme"));
    SetDlgItemTextW(window,IDC_WELCOME_HINT,Tr(L"Press Print Screen to capture. Draw with the left button and capture an area with the right button."));
    SetDlgItemTextW(window,IDOK,Tr(L"Use these settings"));
    SetDlgItemTextW(window,IDC_WELCOME_CUSTOMIZE,Tr(L"Customize…"));
}

INT_PTR CALLBACK WelcomeProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message==WM_INITDIALOG) {
        auto* choice=reinterpret_cast<WelcomeChoice*>(lparam);
        SetWindowLongPtrW(window,DWLP_USER,lparam);
        FillLanguages(window,IDC_LANGUAGE,choice->language);
        FillThemes(window,IDC_WELCOME_THEME,choice->theme);
        LabelWelcome(window);
        Appearance appearance;
        appearance.theme = choice->theme;
        choice->dialog.apply(window, appearance);
        return TRUE;
    }
    auto* choice=reinterpret_cast<WelcomeChoice*>(GetWindowLongPtrW(window,DWLP_USER));
    if (!choice) return FALSE;
    if (message==WM_COMMAND && HIWORD(wparam)==CBN_SELCHANGE && LOWORD(wparam)==IDC_LANGUAGE) {
        choice->theme=static_cast<Theme>(ReadCombo(window,IDC_WELCOME_THEME,int(Theme::Count)));
        UiLanguage=choice->language=static_cast<Language>(ReadCombo(window,IDC_LANGUAGE,3));
        FillThemes(window,IDC_WELCOME_THEME,choice->theme);
        LabelWelcome(window);
        return TRUE;
    }
    if (message == WM_COMMAND && HIWORD(wparam) == CBN_SELCHANGE && LOWORD(wparam) == IDC_WELCOME_THEME) {
        choice->theme = static_cast<Theme>(ReadCombo(window, IDC_WELCOME_THEME, int(Theme::Count)));
        Appearance appearance;
        appearance.theme = choice->theme;
        choice->dialog.apply(window, appearance);
        return TRUE;
    }
    if (message==WM_COMMAND && (LOWORD(wparam)==IDOK || LOWORD(wparam)==IDCANCEL || LOWORD(wparam)==IDC_WELCOME_CUSTOMIZE)) {
        choice->theme=static_cast<Theme>(ReadCombo(window,IDC_WELCOME_THEME,int(Theme::Count)));
        EndDialog(window,LOWORD(wparam));
        return TRUE;
    }
    return choice->dialog.handle(window, message, wparam, lparam);
}

bool App::saveSection(HWND owner, const Settings& candidate) {
    if (IsEditorOpen() || IsLightCaptureOpen()) {
        if (IsLightCaptureOpen()) FocusLightCapture();
        else FocusEditor();
        return false;
    }
    if (SettingsText(candidate) == SettingsText(settings_)) return true;
    std::wstring problem;
    const bool saved = applySettings(candidate, problem);
    if (!problem.empty()) MessageBoxW(owner, problem.c_str(), Title, MB_OK | MB_ICONWARNING);
    return saved;
}

bool App::applyToolbar(HWND owner, const std::wstring& toolbar) {
    auto candidate = settings_;
    candidate.advanced.toolbar = toolbar;
    if (!saveSection(owner, candidate)) return false;
    // Cancel in the parent must not undo a toolbar already applied.
    advancedDraft_.toolbar = toolbar;
    return true;
}

bool App::applyAdvanced(HWND owner, const Settings& draft) {
    auto candidate = settings_;
    candidate.advanced = draft.advanced;
    // Highlight and unrelated shortcuts belong to the outer dialog.
    candidate.advanced.highlight = settings_.advanced.highlight;
    for (auto action : {Action::PickWindow, Action::Monitor, Action::Repeat, Action::Record}) {
        const auto i = static_cast<int>(action);
        candidate.keys[i] = draft.keys[i];
    }
    return saveSection(owner, candidate);
}

struct AdvancedDraft {
    Settings settings;
    Appearance appearance;
    DialogTheme theme;
};

void Labels(HWND window, const wchar_t* title, std::initializer_list<std::pair<int, const wchar_t*>> items) {
    SetWindowTextW(window, Tr(title));
    for (const auto& item : items) SetDlgItemTextW(window, item.first, Tr(item.second));
}

struct ProfileDraft {
    decltype(AdvancedOptions::profiles) profiles;
    int index = 0;
    Appearance appearance;
    DialogTheme theme;
    CaptureProfile main;
    bool autoUpload;
};

void ShowProfile(HWND window, const CaptureProfile& profile, int index) {
    const auto name = GetDlgItem(window, IDC_PROFILE_DISPLAY_NAME);
    SendMessageW(name, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(Tr(ProfileNames[index])));
    SetDlgItemTextW(window, IDC_PROFILE_DISPLAY_NAME, profile.name.c_str());
    SetDlgItemTextW(window, IDC_PROFILE_APPLICATIONS, profile.applications.c_str());
    SendDlgItemMessageW(window, IDC_PROFILE_SHARING, CB_SETCURSEL, static_cast<int>(profile.sharing), 0);
    CheckDlgButton(window, IDC_PROFILE_OCR, profile.ocr ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(window, IDC_PROFILE_COPY, profile.copy ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(window, IDC_PROFILE_SAVE, profile.save ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(window, IDC_PROFILE_FOLDER, profile.folder.c_str());
    SendDlgItemMessageW(window, IDC_PROFILE_FORMAT, CB_SETCURSEL, static_cast<int>(profile.output.format), 0);
    SetDlgItemInt(window, IDC_PROFILE_QUALITY, profile.output.jpegQuality, FALSE);
}

bool TakeProfile(HWND window, CaptureProfile& profile) {
    profile.name = Trim(DialogText(window, IDC_PROFILE_DISPLAY_NAME));
    profile.applications = Trim(DialogText(window, IDC_PROFILE_APPLICATIONS));
    profile.sharing = static_cast<ProfileSharing>(ReadCombo(window, IDC_PROFILE_SHARING, 3));
    profile.ocr = IsDlgButtonChecked(window, IDC_PROFILE_OCR) == BST_CHECKED;
    profile.copy = IsDlgButtonChecked(window, IDC_PROFILE_COPY) == BST_CHECKED;
    profile.save = IsDlgButtonChecked(window, IDC_PROFILE_SAVE) == BST_CHECKED;
    profile.folder = Trim(DialogText(window, IDC_PROFILE_FOLDER));
    profile.output.format = static_cast<ImageFormat>(ReadCombo(window, IDC_PROFILE_FORMAT, int(ImageFormat::Count)));
    const int quality = ReadNumber(DialogText(window, IDC_PROFILE_QUALITY), 0, 1, 100);
    if (!quality && profile.output.format == ImageFormat::Jpeg) {
        MessageBoxW(window, Tr(L"Enter a JPEG quality from 1 to 100."), Title, MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (quality) profile.output.jpegQuality = quality;
    return true;
}

struct ProfileDiff {
    const Appearance& appearance;
    const std::wstring& content;
    DialogTheme theme;
};

INT_PTR CALLBACK ProfileDiffProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* diff = reinterpret_cast<ProfileDiff*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        diff = reinterpret_cast<ProfileDiff*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        Labels(window, L"Profile comparison", {{IDCANCEL, L"Close"}});
        SetDlgItemTextW(window, IDC_PROFILE_DIFF_TEXT, diff->content.c_str());
        SendDlgItemMessageW(window, IDC_PROFILE_DIFF_TEXT, EM_SETSEL, 0, 0);
        diff->theme.apply(window, diff->appearance);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wparam) == IDCANCEL || LOWORD(wparam) == IDOK))) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    return diff && diff->theme.handle(window, message, wparam, lparam);
}

void CompareProfiles(HWND window, const ProfileDraft& draft) {
    std::vector<std::wstring> names{Tr(L"Main profile")};
    for (std::size_t i = 0; i < draft.profiles.size(); ++i) {
        const auto& name = draft.profiles[i].name;
        auto label = std::wstring(L"@") + std::to_wstring(i + 2) + L"  " + (name.empty() ? Tr(ProfileNames[i]) : name);
        names.push_back(std::move(label));
    }
    std::vector<InputField> selection{{L"Compare from", L"0", names},
                                      {L"Compare with", std::to_wstring(draft.index + 1), names}};
    if (!EditFields(window, draft.appearance, L"Compare profiles…", selection)) return;
    const int from = FieldNumber(selection[0].value, 0, int(names.size() - 1), 0);
    const int to = FieldNumber(selection[1].value, 0, int(names.size() - 1), 0);
    const auto& a = from ? draft.profiles[from - 1] : draft.main;
    const auto& b = to ? draft.profiles[to - 1] : draft.main;
    const auto onOff = [](bool on) { return std::wstring(Tr(on ? L"On" : L"Off")); };
    const auto folder = [&](const CaptureProfile& profile) {
        return profile.save ? (profile.folder.empty() ? draft.main.folder : profile.folder) : std::wstring(Tr(L"Off"));
    };
    const auto format = [](const CaptureProfile& profile) {
        return profile.save ? ImageFormats[static_cast<int>(profile.output.format)].name : Tr(L"Off");
    };
    const auto quality = [](const CaptureProfile& profile) {
        return profile.save && profile.output.format == ImageFormat::Jpeg
            ? std::to_wstring(profile.output.jpegQuality) : std::wstring(L"—");
    };
    const auto uploads = [&](const CaptureProfile& profile) {
        return profile.sharing == ProfileSharing::Share ||
            (profile.sharing == ProfileSharing::Inherit && draft.autoUpload);
    };
    const auto policy = [](ProfileSharing value) {
        constexpr const wchar_t* policies[]{L"Follow upload settings", L"Local only", L"Upload to the selected host"};
        return Tr(policies[static_cast<int>(value)]);
    };
    std::wstring text = names[from] + L"  →  " + names[to] + L"\r\n\r\n";
    std::wstring differences;
    const auto row = [&](const wchar_t* label, const std::wstring& oldValue, const std::wstring& newValue) {
        if (oldValue != newValue)
            differences += std::wstring(Tr(label)) + L"\r\n" + oldValue + L"  →  " + newValue + L"\r\n\r\n";
    };
    row(L"Copy to clipboard", onOff(a.copy), onOff(b.copy));
    row(L"Save to file", onOff(a.save), onOff(b.save));
    row(L"Screenshots folder", folder(a), folder(b));
    row(L"Format", format(a), format(b));
    row(L"JPEG quality", quality(a), quality(b));
    row(L"Sharing", policy(a.sharing), policy(b.sharing));
    row(L"Automatic upload", onOff(uploads(a)), onOff(uploads(b)));
    row(L"Recognize text instead (OCR)", onOff(a.ocr), onOff(b.ocr));
    row(L"Applications", a.applications.empty() ? L"—" : a.applications,
        b.applications.empty() ? L"—" : b.applications);
    text += differences.empty() ? Tr(L"These profiles have the same capture settings.") : differences;
    ProfileDiff result{draft.appearance, text, {}};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PROFILE_DIFF), window, ProfileDiffProc,
                    reinterpret_cast<LPARAM>(&result));
}

INT_PTR CALLBACK ProfilesProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& draft = *reinterpret_cast<ProfileDraft*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        Labels(window, L"Capture profiles", {{IDC_PROFILE_NAME, L"Profile"}, {IDC_PROFILE_COPY, L"Copy to clipboard"},
            {IDC_PROFILE_SAVE, L"Save to file"}, {IDC_PROFILE_FOLDER_LABEL, L"Screenshots folder"},
            {IDC_PROFILE_FORMAT_LABEL, L"Format"}, {IDC_PROFILE_QUALITY_LABEL, L"JPEG quality"},
            {IDC_PROFILE_BROWSE, L"Browse…"}, {IDC_PROFILE_COMPARE, L"Compare profiles…"}, {IDOK, L"Apply"}, {IDCANCEL, L"Cancel"},
            {IDC_PROFILE_DISPLAY_NAME_LABEL, L"Profile name"}, {IDC_PROFILE_SHARING_LABEL, L"Sharing"},
            {IDC_PROFILE_OCR, L"Recognize text instead (OCR)"},
            {IDC_PROFILE_APPS_LABEL, L"Applications"},
            {IDC_PROFILE_HELP, L"Add @2, @3 or @4 to a shortcut to select that profile. An empty folder uses the main folder."}});
        SendDlgItemMessageW(window, IDC_PROFILE_DISPLAY_NAME, EM_SETLIMITTEXT, 48, 0);
        SendDlgItemMessageW(window, IDC_PROFILE_APPLICATIONS, EM_SETLIMITTEXT, 512, 0);
        SendDlgItemMessageW(window, IDC_PROFILE_APPLICATIONS, EM_SETCUEBANNER, FALSE,
                            reinterpret_cast<LPARAM>(L"chrome.exe, firefox.exe"));
        for (const wchar_t* item : {L"Follow upload settings", L"Local only", L"Upload to the selected host"})
            SendDlgItemMessageW(window, IDC_PROFILE_SHARING, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(item)));
        for (const wchar_t* item : {L"2", L"3", L"4"})
            SendDlgItemMessageW(window, IDC_PROFILE_NUMBER, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendDlgItemMessageW(window, IDC_PROFILE_NUMBER, CB_SETCURSEL, 0, 0);
        for (const auto& format : ImageFormats)
            SendDlgItemMessageW(window, IDC_PROFILE_FORMAT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(format.name));
        ShowProfile(window, draft.profiles.front(), 0);
        draft.theme.apply(window, draft.appearance);
        return TRUE;
    }
    auto* draft = reinterpret_cast<ProfileDraft*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!draft) return FALSE;
    if (message == WM_COMMAND) {
        switch (LOWORD(wparam)) {
        case IDC_PROFILE_NUMBER:
            if (HIWORD(wparam) == CBN_SELCHANGE) {
                if (TakeProfile(window, draft->profiles[draft->index])) {
                    draft->index = ReadCombo(window, IDC_PROFILE_NUMBER, int(draft->profiles.size()));
                    ShowProfile(window, draft->profiles[draft->index], draft->index);
                } else SendDlgItemMessageW(window, IDC_PROFILE_NUMBER, CB_SETCURSEL, draft->index, 0);
            }
            return TRUE;
        case IDC_PROFILE_COMPARE:
            if (TakeProfile(window, draft->profiles[draft->index])) CompareProfiles(window, *draft);
            return TRUE;
        case IDC_PROFILE_BROWSE: {
            const auto folder = SelectFolder(window, DialogText(window, IDC_PROFILE_FOLDER));
            if (!folder.empty()) SetDlgItemTextW(window, IDC_PROFILE_FOLDER, folder.c_str());
            return TRUE;
        }
        case IDOK:
            if (TakeProfile(window, draft->profiles[draft->index])) EndDialog(window, IDOK);
            return TRUE;
        case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
        default: break;
        }
    }
    return draft->theme.handle(window, message, wparam, lparam);
}

struct ToolbarDraft {
    std::wstring value;
    std::vector<int> order;
    std::vector<bool> shown;
    Appearance appearance;
    DialogTheme theme;
};

void FillToolbarList(HWND window, const ToolbarDraft& draft, int selected) {
    SendDlgItemMessageW(window, IDC_TOOLBAR_LIST, LB_RESETCONTENT, 0, 0);
    for (const auto item : draft.order) {
        auto name = std::wstring(draft.shown[item] ? L"✓  " : L"–  ") + ToolbarLabel(item);
        SendDlgItemMessageW(window, IDC_TOOLBAR_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    }
    SendDlgItemMessageW(window, IDC_TOOLBAR_LIST, LB_SETCURSEL, selected, 0);
}

void ResetToolbar(ToolbarDraft& draft, bool shown) {
    draft.order.clear();
    draft.shown.assign(ConfigurableTools(), shown);
    if (shown) for (int i = 0; i < ConfigurableTools(); ++i) draft.order.push_back(i);
}

INT_PTR CALLBACK ToolbarProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& draft = *reinterpret_cast<ToolbarDraft*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        ResetToolbar(draft, draft.value.empty());
        if (!draft.value.empty()) {
            std::size_t from = 0;
            while (from < draft.value.size()) {
                const auto comma = draft.value.find(L',', from);
                const int item = ReadNumber(draft.value.substr(from, comma - from), -1, 0, ConfigurableTools() - 1);
                if (item >= 0 && !draft.shown[item]) {
                    draft.shown[item] = true;
                    draft.order.push_back(item);
                }
                if (comma == std::wstring::npos) break;
                from = comma + 1;
            }
            for (int i = 0; i < ConfigurableTools(); ++i) if (!draft.shown[i]) draft.order.push_back(i);
        }
        Labels(window, L"Toolbar buttons", {{IDC_TOOLBAR_TOGGLE, L"Show / hide"}, {IDC_TOOLBAR_UP, L"Move up"},
            {IDC_TOOLBAR_DOWN, L"Move down"}, {IDC_TOOLBAR_ALL, L"Reset"}, {IDOK, L"Apply"}, {IDCANCEL, L"Cancel"},
            {IDC_CUSTOM_TOOLBAR_HINT, L"Select a tool to show, hide or reorder it. More actions, Done and Close are always available."}});
        FillToolbarList(window, draft, 0);
        draft.theme.apply(window, draft.appearance);
        return TRUE;
    }
    auto* draft = reinterpret_cast<ToolbarDraft*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!draft) return FALSE;
    if (message == WM_COMMAND) {
        const int selected = static_cast<int>(SendDlgItemMessageW(window, IDC_TOOLBAR_LIST, LB_GETCURSEL, 0, 0));
        switch (LOWORD(wparam)) {
        case IDC_TOOLBAR_LIST:
            if (HIWORD(wparam) != LBN_DBLCLK) return TRUE;
            [[fallthrough]];
        case IDC_TOOLBAR_TOGGLE:
            if (selected >= 0) {
                const int item = draft->order[selected];
                draft->shown[item] = !draft->shown[item];
                FillToolbarList(window, *draft, selected);
            }
            return TRUE;
        case IDC_TOOLBAR_UP: case IDC_TOOLBAR_DOWN: {
            const int next = selected + (LOWORD(wparam) == IDC_TOOLBAR_UP ? -1 : 1);
            if (selected >= 0 && next >= 0 && next < static_cast<int>(draft->order.size())) {
                std::swap(draft->order[selected], draft->order[next]);
                FillToolbarList(window, *draft, next);
            }
            return TRUE;
        }
        case IDC_TOOLBAR_ALL:
            ResetToolbar(*draft, true);
            FillToolbarList(window, *draft, 0);
            return TRUE;
        case IDOK:
            draft->value.clear();
            for (const auto item : draft->order) {
                if (!draft->shown[item]) continue;
                if (!draft->value.empty()) draft->value += L',';
                draft->value += std::to_wstring(item);
            }
            if (draft->value.empty()) draft->value = L"-";
            if (!App::active->applyToolbar(window, draft->value)) return TRUE;
            EndDialog(window, IDOK);
            return TRUE;
        case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
        default: break;
        }
    }
    return draft->theme.handle(window, message, wparam, lparam);
}

constexpr int DelaySeconds[]{0, 2, 5, 10};

INT_PTR CALLBACK AdvancedProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& draft = *reinterpret_cast<AdvancedDraft*>(lparam);
        const auto& options = draft.settings.advanced;
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        Labels(window, L"Advanced settings", {
            {IDC_ADV_CURSOR, L"Include pointer"}, {IDC_ADV_LOUPE, L"Selection magnifier"},
            {IDC_ADV_SNAP, L"Snap while moving layers"}, {IDC_ADV_BOTTOM, L"Toolbar at the bottom"},
            {IDC_ADV_AUTOTRIM, L"Detect fixed scrolling edges"}, {IDC_ADV_DELAY_LABEL, L"Capture delay"},
            {IDC_ADV_TOP_LABEL, L"Scroll trim top, px"}, {IDC_ADV_SCROLL_BOTTOM_LABEL, L"Scroll trim bottom, px"},
            {IDC_ADV_SIZE_LABEL, L"Export scale, %"}, {IDC_ADV_WIDTH_LABEL, L"Export width, px (0 = auto)"},
            {IDC_ADV_MEMORY_LABEL, L"Layer / undo memory, MiB"}, {IDC_ADV_BUTTON_LABEL, L"Toolbar button size, px"},
            {IDC_ADV_PICK_LABEL, L"Window under pointer"}, {IDC_ADV_MONITOR_LABEL, L"Monitor under pointer"},
            {IDC_ADV_REPEAT_LABEL, L"Repeat last region"}, {IDC_RECORD_LABEL, L"Recording hotkey"}, {IDC_ADV_NAME_LABEL, L"Filename template"},
            {IDC_ADV_HELP, L"Filename fields: {app}, {random}, {date}, {time}, {window}, {counter}. Add @2, @3 or @4 after a shortcut for a capture profile."},

            {IDC_ADV_KEEP_UNSAVED, L"Keep the last unsaved capture in memory"},
            {IDC_ADV_PROFILES, L"Capture profiles…"}, {IDC_ADV_TOOLBAR, L"Toolbar buttons…"},
            {IDOK, L"Apply"}, {IDCANCEL, L"Cancel"}});
        for (const auto& item : {std::pair{IDC_ADV_CURSOR, options.cursor}, {IDC_ADV_LOUPE, options.loupe},
                               {IDC_ADV_SNAP, options.snap}, {IDC_ADV_BOTTOM, options.toolbarBottom},
                               {IDC_ADV_AUTOTRIM, options.autoTrim},
                               {IDC_ADV_KEEP_UNSAVED, options.keepUnsaved}})
            CheckDlgButton(window, item.first, item.second ? BST_CHECKED : BST_UNCHECKED);
        for (const auto& item : {std::pair{IDC_ADV_TOP, options.scrollTop}, {IDC_ADV_SCROLL_BOTTOM, options.scrollBottom},
                               {IDC_ADV_SIZE, options.exportSize}, {IDC_ADV_WIDTH, options.exportWidth},
                               {IDC_ADV_MEMORY, options.memoryMiB}, {IDC_ADV_BUTTON, options.toolbarSize}})
            SetDlgItemInt(window, item.first, item.second, FALSE);
        for (std::size_t i = 0; i < std::size(DelaySeconds); ++i) {
            const auto value = std::to_wstring(DelaySeconds[i]) + L" s";
            SendDlgItemMessageW(window, IDC_ADV_DELAY, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(value.c_str()));
            if (!i || DelaySeconds[i] == options.delay) SendDlgItemMessageW(window, IDC_ADV_DELAY, CB_SETCURSEL, i, 0);
        }
        SetDlgItemTextW(window, IDC_ADV_NAME, options.filename.c_str());
        for (const auto* item : FolderLayouts)
            SendDlgItemMessageW(window, IDC_ADV_DATE_FOLDERS, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(item)));
        SendDlgItemMessageW(window, IDC_ADV_DATE_FOLDERS, CB_SETCURSEL, options.folderLayout, 0);
        SendDlgItemMessageW(window, IDC_ADV_NAME, EM_SETLIMITTEXT, 96, 0);
        for (auto action : {Action::PickWindow, Action::Monitor, Action::Repeat, Action::Record}) {
            const int i = static_cast<int>(action);
            SetDlgItemTextW(window, Actions[i].control, draft.settings.keys[i].c_str());
        }
        draft.theme.apply(window, draft.appearance);
        return TRUE;
    }
    auto* draft = reinterpret_cast<AdvancedDraft*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!draft) return FALSE;
    auto& options = draft->settings.advanced;
    if (message == WM_COMMAND) {
        switch (LOWORD(wparam)) {
        case IDC_ADV_PROFILES: {
            const auto& settings = draft->settings;
            ProfileDraft profiles{options.profiles, 0, draft->appearance, {},
                {settings.copy, settings.save, settings.folder, settings.output}, settings.upload};
            if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PROFILES), window, ProfilesProc,
                                reinterpret_cast<LPARAM>(&profiles)) == IDOK) options.profiles = profiles.profiles;
            return TRUE;
        }
        case IDC_ADV_TOOLBAR: {
            ToolbarDraft toolbar{options.toolbar, {}, {}, draft->appearance, {}};
            if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_TOOLBAR), window, ToolbarProc,
                                reinterpret_cast<LPARAM>(&toolbar)) == IDOK) options.toolbar = std::move(toolbar.value);
            return TRUE;
        }
        case IDOK: {
            struct Number { int control, low, high; int& value; };
            const Number fields[]{
                {IDC_ADV_TOP, 0, 2000, options.scrollTop}, {IDC_ADV_SCROLL_BOTTOM, 0, 2000, options.scrollBottom},
                {IDC_ADV_SIZE, 1, 100, options.exportSize}, {IDC_ADV_WIDTH, 0, 16384, options.exportWidth},
                {IDC_ADV_MEMORY, 16, 192, options.memoryMiB}, {IDC_ADV_BUTTON, 24, 48, options.toolbarSize}
            };
            for (const auto& field : fields) {
                const int number = ReadNumber(DialogText(window, field.control), -1, field.low, field.high);
                if (number < 0) {
                    auto error = std::wstring(Tr(L"Enter a value in this range")) + L" " +
                        std::to_wstring(field.low) + L"–" + std::to_wstring(field.high);
                    MessageBoxW(window, error.c_str(), Title, MB_OK | MB_ICONINFORMATION);
                    SetFocus(GetDlgItem(window, field.control));
                    return TRUE;
                }
                field.value = number;
            }
            options.cursor = IsDlgButtonChecked(window, IDC_ADV_CURSOR) == BST_CHECKED;
            options.loupe = IsDlgButtonChecked(window, IDC_ADV_LOUPE) == BST_CHECKED;
            options.snap = IsDlgButtonChecked(window, IDC_ADV_SNAP) == BST_CHECKED;
            options.toolbarBottom = IsDlgButtonChecked(window, IDC_ADV_BOTTOM) == BST_CHECKED;
            options.autoTrim = IsDlgButtonChecked(window, IDC_ADV_AUTOTRIM) == BST_CHECKED;
            options.folderLayout = ReadCombo(window, IDC_ADV_DATE_FOLDERS, int(std::size(FolderLayouts)));
            options.keepUnsaved = IsDlgButtonChecked(window, IDC_ADV_KEEP_UNSAVED) == BST_CHECKED;
            options.delay = DelaySeconds[ReadCombo(window, IDC_ADV_DELAY, int(std::size(DelaySeconds)))];
            options.filename = Trim(DialogText(window, IDC_ADV_NAME));
            if (options.filename.empty()) options.filename = AdvancedOptions{}.filename;
            for (auto action : {Action::PickWindow, Action::Monitor, Action::Repeat, Action::Record}) {
                const int i = static_cast<int>(action);
                draft->settings.keys[i] = Trim(DialogText(window, Actions[i].control));
            }
            if (!App::active->applyAdvanced(window, draft->settings)) return TRUE;
            EndDialog(window, IDOK);
            return TRUE;
        }
        case IDCANCEL: EndDialog(window, IDCANCEL); return TRUE;
        default: break;
        }
    }
    return draft->theme.handle(window, message, wparam, lparam);
}

void DescribeFormat(HWND window) {
    const int selected = ReadCombo(window, IDC_FORMAT, int(ImageFormat::Count));
    const bool jpeg = selected == int(ImageFormat::Jpeg);
    EnableWindow(GetDlgItem(window, IDC_QUALITY), jpeg);
    EnableWindow(GetDlgItem(window, IDC_LABEL_QUALITY), jpeg);
    SetDlgItemTextW(window, IDC_FORMAT_HINT, Tr(ImageFormats[selected].description));
}

void DescribeColor(HWND window, int id, const wchar_t* label, COLORREF color) {
    wchar_t hex[64]{};
    std::swprintf(hex, std::size(hex), L"%ls #%02X%02X%02X", label,
                  unsigned(GetRValue(color)), unsigned(GetGValue(color)), unsigned(GetBValue(color)));
    SetDlgItemTextW(window, id, hex);
}

struct ColorPreset {
    const wchar_t* label;
    Theme theme;
    COLORREF panel, accent;
};

constexpr COLORREF PaletteRgb(unsigned value) { return RGB(value >> 16, value >> 8, value); }

// Each entry takes two colors from a public palette and uses the standard Vyriz surface and text roles.
constexpr ColorPreset ColorPresets[]{
    {L"Black and white", Theme::Dark, PaletteRgb(0x000000), PaletteRgb(0xffffff)},
    {L"Minimal", Theme::Light, PaletteRgb(0xf5f5f2), PaletteRgb(0x343d40)},
    {L"Minimal Dark", Theme::Dark, PaletteRgb(0x191a1c), PaletteRgb(0xcacccc)},
    {L"GitHub Dark", Theme::Dark, PaletteRgb(0x0d1117), PaletteRgb(0x58a6ff)},
    {L"GitHub Light", Theme::Light, PaletteRgb(0xffffff), PaletteRgb(0x0969da)},
    {L"One Dark", Theme::Dark, PaletteRgb(0x282c34), PaletteRgb(0x61afef)},
    {L"Dracula", Theme::Dark, PaletteRgb(0x282a36), PaletteRgb(0xbd93f9)},
    {L"Tokyo Night", Theme::Dark, PaletteRgb(0x1a1b26), PaletteRgb(0x7aa2f7)},
    {L"Nord", Theme::Dark, PaletteRgb(0x2e3440), PaletteRgb(0x88c0d0)},
    {L"Catppuccin Mocha", Theme::Dark, PaletteRgb(0x1e1e2e), PaletteRgb(0xcba6f7)},
    {L"Catppuccin Latte", Theme::Light, PaletteRgb(0xeff1f5), PaletteRgb(0x8839ef)},
    {L"Rosé Pine", Theme::Dark, PaletteRgb(0x191724), PaletteRgb(0xebbcba)},
    {L"Rosé Pine Dawn", Theme::Light, PaletteRgb(0xfaf4ed), PaletteRgb(0xd7827e)},
    {L"Everforest", Theme::Dark, PaletteRgb(0x2d353b), PaletteRgb(0xa7c080)},
    {L"Gruvbox Dark", Theme::Dark, PaletteRgb(0x282828), PaletteRgb(0xd79921)},
    {L"Solarized Dark", Theme::Dark, PaletteRgb(0x002b36), PaletteRgb(0x2aa198)},
    {L"Solarized Light", Theme::Light, PaletteRgb(0xfdf6e3), PaletteRgb(0x268bd2)},
    {L"Ayu Mirage", Theme::Dark, PaletteRgb(0x1f2430), PaletteRgb(0xffcc66)},
    {L"Monokai", Theme::Dark, PaletteRgb(0x272822), PaletteRgb(0xa6e22e)},
    {L"Night Owl", Theme::Dark, PaletteRgb(0x011627), PaletteRgb(0x7fdbca)},
};
constexpr auto CustomPaletteRow = std::size(ColorPresets) + 1;

int ColorPresetRow(const Appearance& appearance) {
    if (appearance.panel == CLR_INVALID && appearance.accent == DefaultAccent) return 0;
    for (std::size_t i = 0; i < std::size(ColorPresets); ++i) {
        const auto& preset = ColorPresets[i];
        if (appearance.theme == preset.theme && appearance.panel == preset.panel && appearance.accent == preset.accent)
            return static_cast<int>(i + 1);
    }
    return static_cast<int>(CustomPaletteRow);
}

void ShowColorPreset(HWND window, const Appearance& appearance) {
    const auto combo = GetDlgItem(window, IDC_PALETTE_PRESET);
    const auto row = ColorPresetRow(appearance);
    const auto count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
    if (row == static_cast<int>(CustomPaletteRow) && count == static_cast<LRESULT>(CustomPaletteRow))
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"Custom colors")));
    else if (row != static_cast<int>(CustomPaletteRow) && count > static_cast<LRESULT>(CustomPaletteRow))
        SendMessageW(combo, CB_DELETESTRING, CustomPaletteRow, 0);
    SendMessageW(combo, CB_SETCURSEL, row, 0);
}

void ShowAppearance(HWND window, const Appearance& appearance, bool resetPenSize) {
    SendDlgItemMessageW(window, IDC_THEME, CB_SETCURSEL, static_cast<int>(appearance.theme), 0);
    ShowColorPreset(window, appearance);
    DescribeColor(window, IDC_ACCENT, Tr(L"Accent"), appearance.accent);
    if (appearance.panel == CLR_INVALID) SetDlgItemTextW(window, IDC_PANEL_COLOR, Tr(L"Panel · theme default"));
    else DescribeColor(window, IDC_PANEL_COLOR, Tr(L"Panel"), appearance.panel);
    DescribeColor(window, IDC_PEN_COLOR, Tr(L"Pen"), appearance.pen);
    SetDlgItemTextW(window, IDC_TOOLBAR_FACE, appearance.toolbarFont.face.c_str());
    SetDlgItemTextW(window, IDC_TEXT_FACE, appearance.textFont.face.c_str());
    SetDlgItemTextW(window, IDC_SETTINGS_FONT_FACE, appearance.settingsFont.face.empty() ? DefaultFont : appearance.settingsFont.face.c_str());
    SetDlgItemTextW(window, IDC_TRAY_FONT_FACE, appearance.trayFont.face.empty() ? Tr(L"Windows menu font") : appearance.trayFont.face.c_str());
    if (resetPenSize) SetDlgItemInt(window, IDC_PEN_SIZE, appearance.penSize, FALSE);
    InvalidateRect(GetDlgItem(window, IDC_THEME_PREVIEW), nullptr, FALSE);
}

void PaintThemePreview(const DRAWITEMSTRUCT& item, const Appearance& appearance) {
    const Palette palette = UsePalette(appearance);
    const HDC dc = item.hDC;
    const auto font = reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
    const auto previous = font ? SelectObject(dc, font) : nullptr;
    const HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, palette.panel);
    FillRect(dc, &item.rcItem, brush);
    SetDCBrushColor(dc, palette.border);
    FrameRect(dc, &item.rcItem, brush);

    RECT title = item.rcItem;
    const LONG inset = std::max<LONG>(4, Height(title) / 8);
    InflateRect(&title, -inset, -inset);
    title.bottom = title.top + Height(title) / 2;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, palette.text);
    DrawTextW(dc, Tr(L"Editor toolbar"), -1, &title, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    RECT sample{title.left, title.bottom + 2, title.right, item.rcItem.bottom - inset};
    SetDCBrushColor(dc, palette.accent);
    FillRect(dc, &sample, brush);
    SetTextColor(dc, palette.onAccent);
    DrawTextW(dc, Tr(L"Done"), -1, &sample, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    if (previous) SelectObject(dc, previous);
}

COLORREF SettingsRail(const Palette& colors) {
    const auto channel = [](int a, int b) { return (a * 3 + b) / 4; };
    return RGB(channel(GetRValue(colors.panel), GetRValue(colors.hover)),
               channel(GetGValue(colors.panel), GetGValue(colors.hover)),
               channel(GetBValue(colors.panel), GetBValue(colors.hover)));
}

void PaintSettingsBackground(HWND window, HDC dc, int page, const Palette& palette) {
    RECT canvas{};
    GetClientRect(window, &canvas);
    const auto stock = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, palette.panel);
    FillRect(dc, &canvas, stock);
    const auto rule = [&](RECT line, COLORREF color) {
        MapDialogRect(window, &line);
        SetDCBrushColor(dc, color);
        FillRect(dc, &line, stock);
    };
    rule({0, 0, 126, 316}, SettingsRail(palette));
    rule({126, 0, 127, 316}, palette.hover);
    rule({147, 47, 452, 48}, palette.hover);
    rule({147, 278, 452, 279}, palette.hover);
    if (page == IDC_PAGE_CAPTURE) rule({147, 184, 452, 185}, palette.hover);
    if (page == IDC_PAGE_IMAGE) rule({147, 207, 452, 208}, palette.hover);
    if (page == IDC_PAGE_STYLE) rule({147, 177, 452, 178}, palette.hover);
    if (page == IDC_PAGE_FONTS)
        for (int y : {108, 158, 208}) rule({147, y, 452, y + 1}, palette.hover);
}

void ShowHighlight(HWND window, const HighlightOptions& options, bool restoreValues) {
    if (restoreValues) {
        CheckDlgButton(window, IDC_HIGHLIGHT_ENABLED, options.enabled ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_HIGHLIGHT_CONTROLS, options.controls ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemInt(window, IDC_HIGHLIGHT_BORDER_OPACITY, options.borderOpacity, FALSE);
        SetDlgItemInt(window, IDC_HIGHLIGHT_FILL_OPACITY, options.fillOpacity, FALSE);
    }
    DescribeColor(window, IDC_HIGHLIGHT_BORDER, Tr(L"Outline 1"), options.border);
    DescribeColor(window, IDC_HIGHLIGHT_BORDER_ALT, Tr(L"Outline 2"), options.borderAlternate);
    DescribeColor(window, IDC_HIGHLIGHT_FILL, Tr(L"Fill"), options.fill);
    EnableWindow(GetDlgItem(window, IDC_HIGHLIGHT_CONTROLS), options.enabled);
    InvalidateRect(GetDlgItem(window, IDC_HIGHLIGHT_PREVIEW), nullptr, FALSE);
}

void PaintHighlightSample(const DRAWITEMSTRUCT& item, const HighlightOptions& config, const Palette& colors) {
    const auto stock = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    auto outer = item.rcItem;
    SetDCBrushColor(item.hDC, colors.hover);
    FillRect(item.hDC, &outer, stock);
    RECT label = outer;
    InflateRect(&label, -8, -8);
    label.bottom = label.top + 21;
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, colors.text);
    const auto font = reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
    const auto previous = font ? SelectObject(item.hDC, font) : nullptr;
    DrawTextW(item.hDC, Tr(L"Preview"), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    if (previous) SelectObject(item.hDC, previous);
    RECT shape{label.left, label.bottom + 6, label.right, outer.bottom - 10};
    SetDCBrushColor(item.hDC, colors.panel);
    FillRect(item.hDC, &shape, stock);
    HighlightPainter(config).draw(item.hDC, shape);
}

struct UpdatePreferences {
    UpdateOptions options;
    Appearance appearance;
    DialogTheme theme;
};

INT_PTR CALLBACK UpdatePreferencesProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& draft = *reinterpret_cast<UpdatePreferences*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        Labels(window, L"Update preferences", {
            {IDC_UPDATE_CHECK, L"Check for updates when Vyriz starts"},
            {IDC_UPDATE_AUTO, L"Download and install updates automatically"},
            {IDC_UPDATE_NEWS, L"Show what changed after an update"},
            {IDC_UPDATE_CHECK_NOW, L"Check now"}, {IDOK, L"Save"}, {IDCANCEL, L"Cancel"},
        });
        CheckDlgButton(window, IDC_UPDATE_CHECK, draft.options.check ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_UPDATE_AUTO, draft.options.automatic ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_UPDATE_NEWS, draft.options.news ? BST_CHECKED : BST_UNCHECKED);
        EnableWindow(GetDlgItem(window, IDC_UPDATE_AUTO), draft.options.check);
        draft.theme.apply(window, draft.appearance);
        return TRUE;
    }
    auto* draft = reinterpret_cast<UpdatePreferences*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!draft) return FALSE;
    if (message == WM_COMMAND) {
        switch (LOWORD(wparam)) {
        case IDC_UPDATE_CHECK: {
            const bool checked = IsDlgButtonChecked(window, IDC_UPDATE_CHECK) == BST_CHECKED;
            EnableWindow(GetDlgItem(window, IDC_UPDATE_AUTO), checked);
            if (!checked) CheckDlgButton(window, IDC_UPDATE_AUTO, BST_UNCHECKED);
            return TRUE;
        }
        case IDC_UPDATE_CHECK_NOW:
        case IDOK:
            draft->options.check = IsDlgButtonChecked(window, IDC_UPDATE_CHECK) == BST_CHECKED;
            draft->options.automatic = draft->options.check && IsDlgButtonChecked(window, IDC_UPDATE_AUTO) == BST_CHECKED;
            draft->options.news = IsDlgButtonChecked(window, IDC_UPDATE_NEWS) == BST_CHECKED;
            EndDialog(window, LOWORD(wparam));
            return TRUE;
        case IDCANCEL:
            EndDialog(window, IDCANCEL);
            return TRUE;
        }
    }
    return draft->theme.handle(window, message, wparam, lparam);
}

void App::configureUpdates(HWND owner) {
    UpdatePreferences draft{settings_.updates, settings_.appearance, {}};
    choosingUpdates_ = true;
    const auto choice = DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_UPDATE_OPTIONS), owner, UpdatePreferencesProc,
                                         reinterpret_cast<LPARAM>(&draft));
    choosingUpdates_ = false;
    if (choice != IDOK && choice != IDC_UPDATE_CHECK_NOW) return;
    auto next = settings_;
    next.updates = draft.options;
    if (!writeSettings(next)) {
        MessageBoxW(owner, Tr(L"Could not write settings to LocalAppData."), Title, MB_OK | MB_ICONWARNING);
        return;
    }
    settings_.updates = draft.options;
    if (autoFlow_ && !settings_.updates.automatic) closeUpdate();
    if (choice == IDC_UPDATE_CHECK_NOW) checkUpdate(true);
}

void App::updateLaunched(std::wstring notes, bool restored) {
    startupNews_ = std::move(notes);
    updateRestored_ = restored;
    PostMessageW(hwnd_, UpdateMessage, 0, 0);
}

bool App::updateBusy() const {
    return !IsWindowEnabled(hwnd_) || welcomeNeeded_ || choosingUpdates_ || choosingRegion_ || choosingRecording_ || reviewingOcr_ ||
        IsEditorOpen() || IsLightCaptureOpen() || quickOcrWorker_ || (settingsWindow_ && !IsWindowEnabled(settingsWindow_)) ||
        hotkeyRecording_ || trayPopup_ || scroll_ || recorder_.busy() || delayed_ ||
        saving_ || !pending_.empty() || hasVolatileSaves() || clipboard_ || upload_ || !pendingUploads_.empty() || utility_;
}

void App::checkUpdate(bool manual) {
    if (exiting_) return;
    if (updateTask_ || updateView_ == UpdateView::Offered || updateView_ == UpdateView::Prepared) {
        if (manual) {
            updateManual_ = true;
            renderUpdate(true);
        }
        return;
    }
    updateManual_ = manual;
    autoFlow_ = false;
    updateOffer_ = {};
    updateView_ = UpdateView::Checking;
    updateTask_ = CheckVyrizUpdate();
    SetTimer(hwnd_, UpdatePollTimer, 200, nullptr);
    if (manual) renderUpdate(true);
}

void App::downloadUpdate(bool automatic) {
    if (updateView_ != UpdateView::Offered || updateTask_) return;
    autoFlow_ = automatic;
    restartDeferred_ = false;
    updateView_ = UpdateView::Downloading;
    updateTask_ = DownloadVyrizUpdate(updateOffer_);
    SetTimer(hwnd_, UpdatePollTimer, 200, nullptr);
    renderUpdate(true);
}

void App::updateTick() {
    if (updateTask_) {
        const auto state = updateTask_->state.load();
        if (state == UpdateState::Working) {
            if (updateWindow_ && updateView_ == UpdateView::Downloading)
                SendDlgItemMessageW(updateWindow_, IDC_UPDATE_PROGRESS, PBM_SETPOS, updateTask_->progress, 0);
            return;
        }
        auto finished = std::move(updateTask_);
        if (finished->cancelled) {
            if (state == UpdateState::Ready) CleanVyrizUpdate();
            updateView_ = UpdateView::Idle;
            KillTimer(hwnd_, UpdatePollTimer);
            return;
        }
        switch (state) {
        case UpdateState::Current:
            updateView_ = updateManual_ ? UpdateView::Current : UpdateView::Idle;
            break;
        case UpdateState::Available:
            updateOffer_ = std::move(finished->release);
            updateView_ = UpdateView::Offered;
            break;
        case UpdateState::Ready:
            updateView_ = UpdateView::Prepared;
            break;
        case UpdateState::Failed:
            updateError_ = std::move(finished->error);
            updateView_ = updateManual_ || updateWindow_ ? UpdateView::Failed : UpdateView::Idle;
            break;
        default: break;
        }
        renderUpdate();
        if (updateView_ == UpdateView::Prepared || updateView_ == UpdateView::Offered)
            SetTimer(hwnd_, UpdatePollTimer, 800, nullptr);
    }

    if (updateView_ == UpdateView::Offered) {
        if (!updateBusy()) {
            if (settings_.updates.automatic && !updateManual_) downloadUpdate(true);
            else renderUpdate(true);
        }
        if (updateView_ == UpdateView::Offered && updateWindow_) KillTimer(hwnd_, UpdatePollTimer);
        return;
    }
    if (updateView_ == UpdateView::Prepared) {
        if (restartDeferred_ || updateBusy()) return;
        restartDeferred_ = true;
        const bool ready = finishSettingsEdits(true);
        if (updateView_ != UpdateView::Prepared || exiting_) return;
        if (!ready) {
            KillTimer(hwnd_, UpdatePollTimer);
            renderUpdate(true);
            return;
        }
        restartDeferred_ = false;
        if (StartVyrizInstall()) {
            shutdown();
            return;
        }
        CleanVyrizUpdate();
        updateError_ = L"Could not restart Vyriz to install the update.";
        updateView_ = UpdateView::Failed;
        renderUpdate(true);
    }
    KillTimer(hwnd_, UpdatePollTimer);
}

void App::closeUpdate() {
    if (updateTask_) updateTask_->cancelled = true;
    if (updateView_ == UpdateView::Prepared) CleanVyrizUpdate();
    updateView_ = UpdateView::Idle;
    updateManual_ = autoFlow_ = restartDeferred_ = false;
    if (updateWindow_) DestroyWindow(updateWindow_);
    if (!updateTask_) KillTimer(hwnd_, UpdatePollTimer);
}

void App::renderUpdate(bool show) {
    if (show && !updateWindow_) {
        updateWindow_ = CreateDialogParamW(instance_, MAKEINTRESOURCEW(IDD_UPDATES), nullptr, UpdateProc,
                                         reinterpret_cast<LPARAM>(this));
        if (updateWindow_) ShowWindow(updateWindow_, updateManual_ || updateRestored_ ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    } else if (show && updateManual_ && updateWindow_) SetForegroundWindow(updateWindow_);
    if (!updateWindow_) return;
    const auto version = std::wstring(L"Vyriz ") + updateOffer_.version;
    std::wstring status, notes;
    const wchar_t* dismiss = L"Close";
    switch (updateView_) {
    case UpdateView::Checking:
        status = Tr(L"Checking for updates…");
        dismiss = L"Cancel";
        break;
    case UpdateView::Offered:
        status = version + L" — " + Tr(L"Update available");
        notes = updateOffer_.notes;
        dismiss = L"Later";
        break;
    case UpdateView::Downloading:
        status = Tr(L"Downloading and verifying update files…");
        notes = updateOffer_.notes;
        dismiss = L"Cancel";
        break;
    case UpdateView::Prepared:
        status = Tr(restartDeferred_ ? L"Update downloaded. Restart when ready."
                                     : L"Ready to restart after Vyriz finishes its current work.");
        notes = updateOffer_.notes;
        dismiss = L"Later";
        break;
    case UpdateView::Current:
        status = Tr(L"Vyriz is up to date.");
        break;
    case UpdateView::Failed:
        status = Tr(updateError_.c_str());
        break;
    case UpdateView::News:
        status = Tr(L"What’s new in Vyriz") + std::wstring(L" ") + VyrizVersion;
        notes = startupNews_;
        break;
    default: break;
    }
    SetDlgItemTextW(updateWindow_, IDC_UPDATE_STATUS, status.c_str());
    SetDlgItemTextW(updateWindow_, IDC_UPDATE_NOTES, notes.c_str());
    SetDlgItemTextW(updateWindow_, IDOK, Tr(updateView_ == UpdateView::Prepared ? L"Restart now" : L"Download and restart"));
    SetDlgItemTextW(updateWindow_, IDCANCEL, Tr(dismiss));
    const auto install = GetDlgItem(updateWindow_, IDOK);
    ShowWindow(install, updateView_ == UpdateView::Offered ||
        (updateView_ == UpdateView::Prepared && restartDeferred_) ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(updateWindow_, IDC_UPDATE_NOTES), notes.empty() ? SW_HIDE : SW_SHOW);
    ShowWindow(GetDlgItem(updateWindow_, IDC_UPDATE_PROGRESS),
               updateView_ == UpdateView::Downloading || updateView_ == UpdateView::Prepared ? SW_SHOW : SW_HIDE);
    SendDlgItemMessageW(updateWindow_, IDC_UPDATE_PROGRESS, PBM_SETPOS,
                        updateView_ == UpdateView::Prepared ? 100 : updateTask_ ? updateTask_->progress.load() : 0, 0);
}

INT_PTR CALLBACK App::UpdateProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto* app = reinterpret_cast<App*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Vyriz updates"));
        SendDlgItemMessageW(window, IDC_UPDATE_PROGRESS, PBM_SETRANGE32, 0, 100);
        app->updateTheme_.apply(window, app->settings_.appearance);
        return TRUE;
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!app) return FALSE;
    switch (message) {
    case WM_COMMAND:
        if (HIWORD(wparam) == BN_CLICKED && ShowSettingHelp(window, LOWORD(wparam))) return TRUE;
        if (LOWORD(wparam) == IDOK && app->updateView_ == UpdateView::Offered) app->downloadUpdate(false);
        else if (LOWORD(wparam) == IDOK && app->updateView_ == UpdateView::Prepared && app->restartDeferred_) {
            app->restartDeferred_ = false;
            SetTimer(app->hwnd_, UpdatePollTimer, 200, nullptr);
            app->updateTick();
        }
        if (LOWORD(wparam) == IDCANCEL) app->closeUpdate();
        return TRUE;
    case WM_CLOSE: app->closeUpdate(); return TRUE;
    case WM_NCDESTROY: app->updateWindow_ = nullptr; return FALSE;
    default: return app->updateTheme_.handle(window, message, wparam, lparam);
    }
}

void App::releaseSettingsFonts() {
    for (const auto font : {settingsFont_, settingsHeading_, settingsTitle_})
        if (font) DeleteObject(font);
    settingsFont_ = settingsHeading_ = settingsTitle_ = nullptr;
}

void App::refreshSettingsFonts(HWND window) {
    LOGFONTW log{};
    const auto baseline = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    if (!baseline || !GetObjectW(baseline, sizeof(log), &log)) return;
    ApplyFontFace(log, appearanceDraft_.settingsFont, settingsFontResource_);
    log.lfQuality = CLEARTYPE_QUALITY;
    const auto body = CreateFontIndirectW(&log);
    log.lfWeight = FW_SEMIBOLD;
    const auto heading = CreateFontIndirectW(&log);
    log.lfHeight = MulDiv(log.lfHeight, 17, 10);
    log.lfWeight = FW_BOLD;
    const auto title = CreateFontIndirectW(&log);
    for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        const int id = GetDlgCtrlID(child);
        auto font = body;
        switch (id) {
        case IDC_SETTINGS_WORDMARK: case IDC_SETTINGS_PAGE_TITLE: font = title; break;
        case IDC_SECTION_OUTPUT: case IDC_SECTION_BEHAVIOR: case IDC_SECTION_KEYS: case IDC_SECTION_IMAGE:
        case IDC_SECTION_THEME: case IDC_SECTION_STYLE: case IDC_SETTINGS_FONT_LABEL: case IDC_TRAY_FONT_LABEL:
        case IDC_LABEL_TOOLBAR_FONT: case IDC_LABEL_TEXT_FONT: font = heading; break;
        }
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : baseline), FALSE);
    }
    releaseSettingsFonts();
    settingsFont_ = body;
    settingsHeading_ = heading;
    settingsTitle_ = title;
    RECT row{0, 0, 0, 16};
    MapDialogRect(window, &row);
    for (const auto id : {IDC_LANGUAGE, IDC_FORMAT, IDC_THEME, IDC_IMPORT_SIZE, IDC_PALETTE_PRESET, IDC_MONITOR_SCOPE, IDC_UPLOAD_PROVIDER}) {
        SendDlgItemMessageW(window, id, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), row.bottom);
        SendDlgItemMessageW(window, id, CB_SETITEMHEIGHT, 0, row.bottom);
    }
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void App::refreshSettingsStyle(HWND window) {
    settingsBackground_ = {};
    settingsPalette_ = UsePalette(appearanceDraft_);
    if (settingsBrush_) DeleteObject(settingsBrush_);
    if (settingsRailBrush_) DeleteObject(settingsRailBrush_);
    settingsBrush_ = CreateSolidBrush(settingsPalette_.panel);
    settingsRailBrush_ = CreateSolidBrush(SettingsRail(settingsPalette_));
    settingsTheme_.apply(window, appearanceDraft_, true);
}

Settings App::readSettingsDraft(HWND window, int& invalid) const {
    Settings update = settings_;
    update.trayCommands = trayCommandsDraft_;
    update.compactTray = compactTrayDraft_;
    update.autosave = IsDlgButtonChecked(window, IDC_SETTINGS_AUTOSAVE) == BST_CHECKED;
    update.advanced = advancedDraft_;
    const auto& outline = DialogText(window, IDC_HIGHLIGHT_BORDER_OPACITY);
    const auto& fill = DialogText(window, IDC_HIGHLIGHT_FILL_OPACITY);
    update.advanced.highlight.borderOpacity = ReadNumber(outline, -1, 0, 100);
    update.advanced.highlight.fillOpacity = ReadNumber(fill, -1, 0, 100);
    update.language = static_cast<Language>(ReadCombo(window, IDC_LANGUAGE, 3));
    update.copy = IsDlgButtonChecked(window, IDC_COPY) == BST_CHECKED;
    update.save = IsDlgButtonChecked(window, IDC_SAVE) == BST_CHECKED;
    update.upload = IsDlgButtonChecked(window, IDC_UPLOAD) == BST_CHECKED;
    update.shareWithPreview = IsDlgButtonChecked(window, IDC_UPLOAD_PREVIEW) == BST_CHECKED;
    update.uploadProvider = static_cast<UploadProvider>(ReadCombo(window, IDC_UPLOAD_PROVIDER, 2));
    update.monitorScope = static_cast<MonitorScope>(ReadCombo(window, IDC_MONITOR_SCOPE, int(std::size(MonitorScopes))));
    update.right = IsDlgButtonChecked(window, IDC_RIGHT) == BST_CHECKED;
    update.notify = IsDlgButtonChecked(window, IDC_NOTIFY) == BST_CHECKED;
    update.runAsAdmin = IsDlgButtonChecked(window, IDC_RUN_ADMIN) == BST_CHECKED;
    update.startup = IsDlgButtonChecked(window, IDC_STARTUP) == BST_CHECKED;
    update.folder = Trim(DialogText(window, IDC_FOLDER));
    update.keys = advancedKeysDraft_;
    for (std::size_t i = 0; i < std::size(Actions); ++i)
        if (GetDlgItem(window, Actions[i].control)) update.keys[i] = Trim(DialogText(window, Actions[i].control));
    update.importMegapixels = ImportSizes[ReadCombo(window, IDC_IMPORT_SIZE, int(std::size(ImportSizes)))].megapixels;
    update.output.format = static_cast<ImageFormat>(ReadCombo(window, IDC_FORMAT, int(ImageFormat::Count)));
    const int quality = ReadNumber(DialogText(window, IDC_QUALITY), 0, 1, 100);
    if (quality) update.output.jpegQuality = quality;
    update.appearance = appearanceDraft_;
    update.appearance.theme = static_cast<Theme>(ReadCombo(window, IDC_THEME, int(Theme::Count)));
    update.appearance.penSize = ReadNumber(DialogText(window, IDC_PEN_SIZE), 0, 1, 28);
    invalid = 0;
    if (update.advanced.highlight.borderOpacity < 0) invalid = IDC_HIGHLIGHT_BORDER_OPACITY;
    else if (update.advanced.highlight.fillOpacity < 0) invalid = IDC_HIGHLIGHT_FILL_OPACITY;
    else if (update.output.format == ImageFormat::Jpeg && !quality) invalid = IDC_QUALITY;
    else if (!update.appearance.penSize) invalid = IDC_PEN_SIZE;
    return update;
}

bool App::settingsChanged(HWND window) const {
    int invalid = 0;
    const auto draft = readSettingsDraft(window, invalid);
    return invalid || SettingsText(draft) != SettingsText(settings_);
}

void App::highlightHotkey(HWND window, int action, bool focus) {
    if (const HWND old = GetDlgItem(window, invalidHotkey_)) InvalidateRect(old, nullptr, TRUE);
    invalidHotkeyAction_ = action;
    invalidHotkey_ = action < 0 ? 0 : Actions[action].control ? Actions[action].control : IDC_RECORD_SHORTCUT;
    if (!invalidHotkey_) return;
    const auto field = GetDlgItem(window, invalidHotkey_);
    InvalidateRect(field, nullptr, TRUE);
    if (!focus) return;
    settingsPage_ = IDC_PAGE_HOTKEYS;
    ShowSettingsPage(window, settingsPage_);
    SetFocus(field);
    if (invalidHotkey_ != IDC_RECORD_SHORTCUT) SendMessageW(field, EM_SETSEL, 0, -1);
}

bool App::saveSettingsWindow(HWND window, bool showErrors) {
    if (IsEditorOpen() || IsLightCaptureOpen()) {
        if (showErrors) {
            if (IsLightCaptureOpen()) FocusLightCapture();
            else FocusEditor();
        }
        return false;
    }
    int invalid = 0;
    const auto update = readSettingsDraft(window, invalid);
    if (invalid) {
        SetDlgItemTextW(window, IDC_SETTINGS_STATUS, Tr(L"Unsaved changes"));
        if (showErrors) {
            const bool opacity = invalid == IDC_HIGHLIGHT_BORDER_OPACITY || invalid == IDC_HIGHLIGHT_FILL_OPACITY;
            settingsPage_ = opacity ? IDC_PAGE_HIGHLIGHT : invalid == IDC_QUALITY ? IDC_PAGE_IMAGE : IDC_PAGE_STYLE;
            ShowSettingsPage(window, settingsPage_);
            MessageBoxW(window, Tr(opacity ? L"Enter an opacity from 0 to 100." :
                invalid == IDC_QUALITY ? L"Enter a JPEG quality from 1 to 100." : L"Enter a pen thickness from 1 to 28."),
                Title, MB_OK | MB_ICONINFORMATION);
            SetFocus(GetDlgItem(window, invalid));
        }
        return false;
    }
    std::wstring problem;
    const auto oldLanguage = settings_.language;
    const bool changed = SettingsText(update) != SettingsText(settings_);
    int invalidAction = -1;
    if (changed && !applySettings(update, problem, &invalidAction)) {
        SetDlgItemTextW(window, IDC_SETTINGS_STATUS, Tr(invalidAction < 0 ? L"Unsaved changes" : L"Check the highlighted shortcut"));
        if (showErrors) MessageBoxW(window, problem.c_str(), Tr(L"Settings · Vyriz"), MB_OK | MB_ICONWARNING);
        highlightHotkey(window, invalidAction, showErrors);
        return false;
    }
    highlightHotkey(window, -1, false);
    advancedDraft_ = settings_.advanced;
    appearanceDraft_ = settings_.appearance;
    advancedKeysDraft_ = settings_.keys;
    if (settings_.language != oldLanguage) {
        TranslateDialog(window, IDD_SETTINGS);
        SetWindowTextW(window, (std::wstring(Tr(L"Settings · Vyriz")) + L" " + VyrizVersion).c_str());
        for (const auto& [id, label] : {std::pair{IDC_ADVANCED, L"Advanced…"}, {IDC_UPDATES_BUTTON, L"Updates…"},
            {IDC_TRAY_COMMANDS, L"Tray commands…"}, {IDC_RECORD_SHORTCUT, L"Record shortcut…"}})
            SetDlgItemTextW(window, id, Tr(label));
        FillThemes(window, IDC_THEME, settings_.appearance.theme);
        SendDlgItemMessageW(window, IDC_MONITOR_SCOPE, CB_RESETCONTENT, 0, 0);
        for (const auto* item : MonitorScopes)
            SendDlgItemMessageW(window, IDC_MONITOR_SCOPE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(item)));
        SendDlgItemMessageW(window, IDC_MONITOR_SCOPE, CB_SETCURSEL, static_cast<WPARAM>(settings_.monitorScope), 0);
        SendDlgItemMessageW(window, IDC_PALETTE_PRESET, CB_RESETCONTENT, 0, 0);
        SendDlgItemMessageW(window, IDC_PALETTE_PRESET, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(L"Theme colors")));
        for (const auto& preset : ColorPresets)
            SendDlgItemMessageW(window, IDC_PALETTE_PRESET, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(preset.label)));
        DescribeFormat(window);
        ShowAppearance(window, appearanceDraft_, false);
        ShowHighlight(window, advancedDraft_.highlight, false);
        ShowSettingsPage(window, settingsPage_);
    }
    SetDlgItemTextW(window, IDC_SETTINGS_STATUS, Tr(L"Settings saved"));
    if (showErrors && !problem.empty())
        MessageBoxW(window, problem.c_str(), Tr(L"Hotkeys · Vyriz"), MB_OK | MB_ICONINFORMATION);
    return true;
}

bool App::finishSettingsEdits(bool restarting) {
    const HWND window = settingsWindow_;
    if (!window || !settingsChanged(window)) return true;
    if (IsDlgButtonChecked(window, IDC_SETTINGS_AUTOSAVE) == BST_CHECKED) return saveSettingsWindow(window);
    const int choice = MessageBoxW(window,
        Tr(restarting ? L"Save changes before restarting Vyriz? Choose No to restart without saving."
                      : L"Save changes before closing settings? Choose No to discard them."),
        Title, MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
    if (choice == IDCANCEL) return false;
    return choice == IDNO || (choice == IDYES && saveSettingsWindow(window));
}

void App::navigateSettings(HWND window, int page) {
    if (page == settingsPage_) return;
    if (IsDlgButtonChecked(window, IDC_SETTINGS_AUTOSAVE) == BST_CHECKED && settingsChanged(window))
        saveSettingsWindow(window, false);
    settingsPage_ = page;
    ShowSettingsPage(window, page);
}

void App::showSettings(int page) {
    if (scroll_ || recorder_.busy() || choosingRecording_ || choosingRegion_ || reviewingOcr_) return;
    if (settingsWindow_) {
        if (page != IDC_PAGE_CAPTURE) navigateSettings(settingsWindow_, page);
        SetForegroundWindow(settingsWindow_);
        return;
    }
    if (IsEditorOpen()) { FocusEditor(); return; }
    settingsPage_ = page;
    settingsWindow_ = CreateDialogParamW(instance_, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, SettingsProc,
                                          reinterpret_cast<LPARAM>(this));
    if (settingsWindow_) {
        ShowWindow(settingsWindow_, SW_SHOWNORMAL);
        SetForegroundWindow(settingsWindow_);
    }
}

INT_PTR CALLBACK App::SettingsProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto* app = reinterpret_cast<App*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        TranslateDialog(window, IDD_SETTINGS);
        SetWindowTextW(window, (std::wstring(Tr(L"Settings · Vyriz")) + L" " + VyrizVersion).c_str());
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(app->icon_));
        HIGHCONTRASTW contrast{};
        contrast.cbSize = sizeof(contrast);
        app->settingsHighContrast_ = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                                     (contrast.dwFlags & HCF_HIGHCONTRASTON);
        const auto& settings = app->settings_;
        CheckDlgButton(window, IDC_SETTINGS_AUTOSAVE, settings.autosave ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_COPY, settings.copy ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_SAVE, settings.save ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_UPLOAD, settings.upload ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_UPLOAD_PREVIEW, settings.shareWithPreview ? BST_CHECKED : BST_UNCHECKED);
        for (const auto provider : {UploadProvider::BasePic, UploadProvider::Kappa})
            SendDlgItemMessageW(window, IDC_UPLOAD_PROVIDER, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(UploadProviderName(provider)));
        SendDlgItemMessageW(window, IDC_UPLOAD_PROVIDER, CB_SETCURSEL, static_cast<WPARAM>(settings.uploadProvider), 0);
        for (const auto* item : MonitorScopes)
            SendDlgItemMessageW(window, IDC_MONITOR_SCOPE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(item)));
        SendDlgItemMessageW(window, IDC_MONITOR_SCOPE, CB_SETCURSEL, static_cast<WPARAM>(settings.monitorScope), 0);
        CheckDlgButton(window, IDC_RIGHT, settings.right ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_NOTIFY, settings.notify ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_RUN_ADMIN, settings.runAsAdmin ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_STARTUP, settings.startup ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(window, IDC_FOLDER, EM_SETLIMITTEXT, MAX_PATH - 20, 0);
        SetDlgItemTextW(window, IDC_FOLDER, settings.folder.c_str());
        for (std::size_t i = 0; i < settings.keys.size(); ++i) {
            if (const HWND field = GetDlgItem(window, Actions[i].control)) {
                SendMessageW(field, EM_SETLIMITTEXT, 200, 0);
                SetWindowTextW(field, settings.keys[i].c_str());
            }
        }
        for (const auto& format : ImageFormats)
            SendDlgItemMessageW(window, IDC_FORMAT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(format.name));
        FillLanguages(window,IDC_LANGUAGE,settings.language);
        FillThemes(window,IDC_THEME,settings.appearance.theme);
        SendDlgItemMessageW(window, IDC_PALETTE_PRESET, CB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(Tr(L"Theme colors")));
        for (const auto& preset : ColorPresets)
            SendDlgItemMessageW(window, IDC_PALETTE_PRESET, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(Tr(preset.label)));
        SetDlgItemTextW(window,IDC_ADVANCED,Tr(L"Advanced…"));
        SetDlgItemTextW(window,IDC_UPDATES_BUTTON,Tr(L"Updates…"));
        SetDlgItemTextW(window,IDC_TRAY_COMMANDS,Tr(L"Tray commands…"));
        SetDlgItemTextW(window,IDC_RECORD_SHORTCUT,Tr(L"Record shortcut…"));
        for (std::size_t i = 0; i < std::size(ImportSizes); ++i) {
            SendDlgItemMessageW(window, IDC_IMPORT_SIZE, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(Tr(ImportSizes[i].name)));
            if (ImportSizes[i].megapixels == settings.importMegapixels)
                SendDlgItemMessageW(window, IDC_IMPORT_SIZE, CB_SETCURSEL, i, 0);
        }
        SendDlgItemMessageW(window, IDC_FORMAT, CB_SETCURSEL, static_cast<int>(settings.output.format), 0);
        SendDlgItemMessageW(window, IDC_QUALITY, EM_SETLIMITTEXT, 3, 0);
        SendDlgItemMessageW(window, IDC_PEN_SIZE, EM_SETLIMITTEXT, 2, 0);
        SetDlgItemInt(window, IDC_QUALITY, settings.output.jpegQuality, FALSE);
        DescribeFormat(window);
        app->trayCommandsDraft_ = settings.trayCommands;
        app->compactTrayDraft_ = settings.compactTray;
        app->appearanceDraft_ = settings.appearance;
        app->advancedDraft_ = settings.advanced;
        app->advancedKeysDraft_ = settings.keys;
        app->refreshSettingsStyle(window);
        app->refreshSettingsFonts(window);
        ShowAppearance(window, app->appearanceDraft_, true);
        for (const auto id : {IDC_HIGHLIGHT_BORDER_OPACITY, IDC_HIGHLIGHT_FILL_OPACITY})
            SendDlgItemMessageW(window, id, EM_SETLIMITTEXT, 3, 0);
        ShowHighlight(window, app->advancedDraft_.highlight, true);
        ShowSettingsPage(window, app->settingsPage_);
        return TRUE;
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!app) return FALSE;
    switch (message) {
    case WM_DPICHANGED:
        app->settingsBackground_ = {};
        return FALSE;
    case WM_ERASEBKGND: {
        if (app->settingsHighContrast_) return FALSE;
        const HDC dc = reinterpret_cast<HDC>(wparam);
        RECT client{};
        GetClientRect(window, &client);
        auto& background = app->settingsBackground_;
        if (background.width != Width(client) || background.height != Height(client) ||
            app->paintedSettingsPage_ != app->settingsPage_) {
            background = {};
            const auto pixels = std::int64_t(Width(client)) * Height(client);
            if (pixels > 0 && pixels <= 4 * 1024 * 1024)
                background = Image::Allocate(Width(client), Height(client));
            if (background) {
                PaintSettingsBackground(window, background.dc, app->settingsPage_, app->settingsPalette_);
                app->paintedSettingsPage_ = app->settingsPage_;
            }
        }
        if (background) {
            RECT dirty{};
            if (GetClipBox(dc, &dirty) > NULLREGION && IntersectRect(&dirty, &dirty, &client))
                BitBlt(dc, dirty.left, dirty.top, Width(dirty), Height(dirty), background.dc,
                       dirty.left, dirty.top, SRCCOPY);
        } else PaintSettingsBackground(window, dc, app->settingsPage_, app->settingsPalette_);
        return TRUE;
    }
    case WM_DRAWITEM: {
        const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
        if (app->settingsTheme_.drawCombo(item)) return TRUE;
        if (wparam == IDC_THEME_PREVIEW) PaintThemePreview(item, app->appearanceDraft_);
        else if (wparam == IDC_HIGHLIGHT_PREVIEW)
            PaintHighlightSample(item, app->advancedDraft_.highlight, app->settingsPalette_);
        else return FALSE;
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        if (app->settingsHighContrast_) return FALSE;
        const int control = GetDlgCtrlID(reinterpret_cast<HWND>(lparam));
        const HDC dc = reinterpret_cast<HDC>(wparam);
        const bool rail = control == IDC_SETTINGS_WORDMARK || control == IDC_SETTINGS_LANGUAGE_LABEL || control == IDC_LANGUAGE;
        const auto background = rail ? SettingsRail(app->settingsPalette_) : app->settingsPalette_.panel;
        const bool subdued = control == IDC_KEY_HINT || control == IDC_QUALITY_HINT || control == IDC_IMPORT_HINT ||
            control == IDC_HIGHLIGHT_HINT || control == IDC_SETTINGS_LANGUAGE_LABEL || control == IDC_FORMAT_HINT ||
            control == IDC_SETTINGS_FONT_FACE || control == IDC_TRAY_FONT_FACE ||
            control == IDC_TOOLBAR_FACE || control == IDC_TEXT_FACE || !IsWindowEnabled(reinterpret_cast<HWND>(lparam));
        SetBkColor(dc, background);
        const auto warning = GetRValue(background) + GetGValue(background) + GetBValue(background) < 384
            ? RGB(255, 158, 156) : RGB(153, 20, 30);
        SetTextColor(dc, control == app->invalidHotkey_ && control ? warning :
                     subdued ? app->settingsPalette_.muted : app->settingsPalette_.text);
        return reinterpret_cast<INT_PTR>(rail ? app->settingsRailBrush_ : app->settingsBrush_);
    }
    case WM_COMMAND:
        if (HIWORD(wparam) == BN_CLICKED && ShowSettingHelp(window, LOWORD(wparam))) return TRUE;
        if (HIWORD(wparam) == EN_CHANGE && LOWORD(wparam) == app->invalidHotkey_)
            app->highlightHotkey(window, -1, false);
        if (const auto id = LOWORD(wparam); id != IDOK && id != IDCANCEL &&
            std::none_of(std::begin(SettingsPages), std::end(SettingsPages),
                         [id](const auto& page) { return page.first == id; }) &&
            (HIWORD(wparam) == BN_CLICKED || HIWORD(wparam) == EN_CHANGE || HIWORD(wparam) == CBN_SELCHANGE))
            SetDlgItemTextW(window, IDC_SETTINGS_STATUS, L"");
        switch (LOWORD(wparam)) {
        case IDC_PAGE_CAPTURE:
        case IDC_PAGE_HOTKEYS:
        case IDC_PAGE_IMAGE:
        case IDC_PAGE_STYLE:
        case IDC_PAGE_FONTS:
        case IDC_PAGE_HIGHLIGHT: case IDC_PAGE_UPLOAD: case IDC_PAGE_MONITORS:
            app->navigateSettings(window, LOWORD(wparam));
            return TRUE;
        case IDC_OPEN_SAVE_QUEUE:
            app->showFailedSaves();
            return TRUE;
        case IDC_OPEN_UPLOAD_QUEUE:
            app->showUploadQueue();
            return TRUE;
        case IDC_FORMAT:
            if (HIWORD(wparam) == CBN_SELCHANGE) DescribeFormat(window);
            return TRUE;
        case IDC_THEME:
            if (HIWORD(wparam) == CBN_SELCHANGE) {
                auto& appearance = app->appearanceDraft_;
                const auto theme = static_cast<Theme>(ReadCombo(window, IDC_THEME, int(Theme::Count)));
                const auto row = ColorPresetRow(appearance);
                if (theme != appearance.theme && row > 0 && row < static_cast<int>(CustomPaletteRow)) {
                    appearance.accent = DefaultAccent;
                    appearance.panel = CLR_INVALID;
                }
                appearance.theme = theme;
                app->refreshSettingsStyle(window);
                ShowAppearance(window, appearance, false);
            }
            return TRUE;
        case IDC_PALETTE_PRESET:
            if (HIWORD(wparam) == CBN_SELCHANGE) {
                const auto choice = SendDlgItemMessageW(window, IDC_PALETTE_PRESET, CB_GETCURSEL, 0, 0);
                if (choice < 0 || choice >= static_cast<LRESULT>(CustomPaletteRow)) return TRUE;
                auto& appearance = app->appearanceDraft_;
                if (choice == 0) {
                    appearance.accent = DefaultAccent;
                    appearance.panel = CLR_INVALID;
                } else {
                    const auto& preset = ColorPresets[choice - 1];
                    appearance.theme = preset.theme;
                    appearance.panel = preset.panel;
                    appearance.accent = preset.accent;
                }
                app->refreshSettingsStyle(window);
                ShowAppearance(window, appearance, false);
            }
            return TRUE;
        case IDC_UPDATES_BUTTON: app->configureUpdates(window); return TRUE;
        case IDC_TRAY_COMMANDS: app->editTrayCommands(window); return TRUE;
        case IDC_ADVANCED: {
            AdvancedDraft draft{app->settings_, app->appearanceDraft_, {}};
            draft.settings.advanced = app->advancedDraft_;
            draft.settings.keys = app->advancedKeysDraft_;
            if (DialogBoxParamW(app->instance_, MAKEINTRESOURCEW(IDD_ADVANCED), window, AdvancedProc,
                                reinterpret_cast<LPARAM>(&draft)) == IDOK) {
                app->advancedDraft_ = std::move(draft.settings.advanced);
                app->advancedKeysDraft_ = std::move(draft.settings.keys);
                SetDlgItemTextW(window, IDC_SETTINGS_STATUS,
                    Tr(app->settingsChanged(window) ? L"Unsaved changes" : L"Settings saved"));
            }
            return TRUE;
        }
        case IDC_ACCENT:
        case IDC_PANEL_COLOR:
        case IDC_PEN_COLOR: {
            auto& style = app->appearanceDraft_;
            COLORREF& target = LOWORD(wparam) == IDC_ACCENT ? style.accent
                             : LOWORD(wparam) == IDC_PANEL_COLOR ? style.panel : style.pen;
            COLORREF color = target == CLR_INVALID ? UsePalette(style).panel : target;
            if (PickColor(window, color, app->settingsColors_)) {
                target = color;
                app->refreshSettingsStyle(window);
                ShowAppearance(window, style, false);
            }
            return TRUE;
        }
        case IDC_TOOLBAR_FONT:
        case IDC_TOOLBAR_FILE:
        case IDC_TEXT_FONT:
        case IDC_TEXT_FILE:
        case IDC_SETTINGS_FONT_INSTALLED:
        case IDC_SETTINGS_FONT_FILE:
        case IDC_TRAY_FONT_INSTALLED:
        case IDC_TRAY_FONT_FILE: {
            const int id = LOWORD(wparam);
            auto& style = app->appearanceDraft_;
            auto& choice = id == IDC_TOOLBAR_FONT || id == IDC_TOOLBAR_FILE ? style.toolbarFont
                : id == IDC_SETTINGS_FONT_INSTALLED || id == IDC_SETTINGS_FONT_FILE ? style.settingsFont
                : id == IDC_TRAY_FONT_INSTALLED || id == IDC_TRAY_FONT_FILE ? style.trayFont : style.textFont;
            const bool file = id == IDC_TOOLBAR_FILE || id == IDC_TEXT_FILE ||
                id == IDC_SETTINGS_FONT_FILE || id == IDC_TRAY_FONT_FILE;
            if (file ? PickFontFile(window, choice) : PickScreenFont(window, choice)) {
                if (&choice == &style.settingsFont) app->refreshSettingsFonts(window);
                ShowAppearance(window, style, false);
            }
            return TRUE;
        }
        case IDC_RESET_UI_FONTS:
            app->appearanceDraft_.settingsFont = Appearance{}.settingsFont;
            app->appearanceDraft_.trayFont = Appearance{}.trayFont;
            app->refreshSettingsFonts(window);
            ShowAppearance(window, app->appearanceDraft_, false);
            return TRUE;
        case IDC_RESET_STYLE:
            app->appearanceDraft_ = Appearance{};
            app->refreshSettingsStyle(window);
            app->refreshSettingsFonts(window);
            ShowAppearance(window, app->appearanceDraft_, true);
            return TRUE;
        case IDC_HIGHLIGHT_ENABLED:
        case IDC_HIGHLIGHT_CONTROLS: {
            auto& options = app->advancedDraft_.highlight;
            options.enabled = IsDlgButtonChecked(window, IDC_HIGHLIGHT_ENABLED) == BST_CHECKED;
            options.controls = IsDlgButtonChecked(window, IDC_HIGHLIGHT_CONTROLS) == BST_CHECKED;
            ShowHighlight(window, options, false);
            return TRUE;
        }
        case IDC_HIGHLIGHT_BORDER:
        case IDC_HIGHLIGHT_BORDER_ALT:
        case IDC_HIGHLIGHT_FILL: {
            auto& options = app->advancedDraft_.highlight;
            auto& color = LOWORD(wparam) == IDC_HIGHLIGHT_BORDER ? options.border
                         : LOWORD(wparam) == IDC_HIGHLIGHT_BORDER_ALT ? options.borderAlternate : options.fill;
            if (PickColor(window, color, app->settingsColors_)) ShowHighlight(window, options, false);
            return TRUE;
        }
        case IDC_HIGHLIGHT_BORDER_OPACITY:
        case IDC_HIGHLIGHT_FILL_OPACITY:
            if (HIWORD(wparam) == EN_CHANGE) {
                auto& options = app->advancedDraft_.highlight;
                auto& opacity = LOWORD(wparam) == IDC_HIGHLIGHT_BORDER_OPACITY ? options.borderOpacity : options.fillOpacity;
                opacity = ReadNumber(DialogText(window, LOWORD(wparam)), opacity, 0, 100);
                InvalidateRect(GetDlgItem(window, IDC_HIGHLIGHT_PREVIEW), nullptr, FALSE);
            }
            return TRUE;
        case IDC_RECORD_SHORTCUT: app->recordShortcut(window); return TRUE;
        case IDC_RESET_KEYS:
            for (std::size_t i = 0; i < std::size(Actions); ++i) {
                if (const HWND field = GetDlgItem(window, Actions[i].control))
                    SetWindowTextW(field, Actions[i].defaultKey);
                app->advancedKeysDraft_[i] = Actions[i].defaultKey;
            }
            return TRUE;
        case IDC_BROWSE: {
            const auto result = SelectFolder(window, DialogText(window, IDC_FOLDER));
            if (!result.empty()) SetDlgItemTextW(window, IDC_FOLDER, result.c_str());
            return TRUE;
        }
        case IDOK: app->saveSettingsWindow(window); return TRUE;
        case IDCANCEL:
            if (app->finishSettingsEdits(false)) DestroyWindow(window);
            return TRUE;
        default: break;
        }
        break;
    case WM_CLOSE:
        if (app->finishSettingsEdits(false)) DestroyWindow(window);
        return TRUE;
    case WM_NCDESTROY:
        if (app->settingsBrush_) DeleteObject(app->settingsBrush_);
        if (app->settingsRailBrush_) DeleteObject(app->settingsRailBrush_);
        app->settingsBrush_ = app->settingsRailBrush_ = nullptr;
        app->settingsBackground_ = {};
        app->releaseSettingsFonts();
        app->settingsFontResource_.load({});
        app->settingsWindow_ = nullptr;
        app->invalidHotkey_ = 0;
        app->invalidHotkeyAction_ = -1;
        break;
    default: break;
    }
    return FALSE;
}

void App::shutdown() {
    if (exiting_) return;
    exiting_ = true;
    if (utility_) {
        utility_->cancelled = true;
        if (utility_->kind == UtilityKind::Join) WaitForSingleObject(utilityThread_, 2000);
        CloseHandle(utilityThread_);
        utilityThread_ = nullptr;
        utility_.reset();
    }
    if (updateTask_) updateTask_->cancelled = true;
    if (updateWindow_) DestroyWindow(updateWindow_);
    cancelDelay();
    recorder_.complete(true);
    CloseEditor();
    CloseLightCapture();
    closeQuickOcr(true);
    endScroll(false);
    if (settingsWindow_) DestroyWindow(settingsWindow_);
    pendingUploads_.clear();
    completeSave(false);
    for (const auto& item : pending_) {
        if (item->deferShare) {
            if (SaveJobImage(*item, false)) queueUpload(*item);
            continue;
        }
        if (item->uploadOnly) continue;
        RunSave(*item, false);
        if (!item->saved && item->recoveryFile.empty())
            report(Tr(L"Could not save one of the last screenshots."), true);
        else if (item->saved && (!item->path.empty() || !item->application.empty()))
            history_.remember(item->savedPath, item->application);
    }
    history_.flush();
    videos_.flush();
    pending_.clear();
    if (clipboard_) tryClipboard();
    clipboard_.reset();
    configurePrintScreen(0);
    for (const auto& binding : bindings_) UnregisterHotKey(hwnd_, binding.id);
    if (trayReady_) {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = hwnd_;
        icon.uID = TrayId;
        Shell_NotifyIconW(NIM_DELETE, &icon);
    }
    DestroyWindow(hwnd_);
}

LRESULT App::message(UINT message, WPARAM wparam, LPARAM lparam) {
    if (taskbarCreated_ && message == taskbarCreated_) {
        addTray();
        updateTray();
        return 0;
    }
    switch (message) {
    case WelcomeMessage: {
        WelcomeChoice choice{};
        choice.language = settings_.language;
        choice.theme = settings_.appearance.theme;
        const INT_PTR action=DialogBoxParamW(instance_,MAKEINTRESOURCEW(IDD_WELCOME),hwnd_,WelcomeProc,
                                            reinterpret_cast<LPARAM>(&choice));
        settings_.language=choice.language;
        settings_.appearance.theme=choice.theme;
        UiLanguage=choice.language;
        writeSettings(settings_);
        welcomeNeeded_ = false;
        updateTray();
        if (action==IDC_WELCOME_CUSTOMIZE) showSettings();
        return 0;
    }
    case WM_APP + 3:
        showSettings();
        return 0;
    case WM_MENURBUTTONUP:
        if (trayPopup_ && !scroll_ && !recorder_.busy()) {
            const int id = GetMenuItemID(reinterpret_cast<HMENU>(lparam), int(wparam));
            if (*TrayKey(id) != L'-') {
                trayPopup_->contextId = id;
                EndMenu();
            }
        }
        return 0;
    case WM_INITMENUPOPUP:
        if (trayPopup_ && trayPopup_->history == reinterpret_cast<HMENU>(wparam) && !trayPopup_->loaded)
            fillRecentMenu(*trayPopup_);
        return 0;
    case WM_MEASUREITEM:
        if (trayPopup_ && trayPopup_->menu.measure(*reinterpret_cast<MEASUREITEMSTRUCT*>(lparam))) return TRUE;
        break;
    case WM_DRAWITEM:
        if (trayPopup_ && trayPopup_->menu.draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam))) return TRUE;
        break;
    case TrayMessage:
        if (lparam == NIN_BALLOONUSERCLICK && retryNotice_) {
            const auto sequence = std::exchange(retryNotice_, 0);
            retrySave(sequence);
        } else if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
            KillTimer(hwnd_, TrayClickTimer);
            menu();
        } else if (lparam == WM_LBUTTONDBLCLK) {
            KillTimer(hwnd_, TrayClickTimer);
            showSettings();
        } else if (lparam == WM_LBUTTONUP) {
            SetTimer(hwnd_, TrayClickTimer, GetDoubleClickTime(), nullptr);
        }
        return 0;
    case UpdateMessage:
        if (updateRestored_) {
            updateView_ = UpdateView::Failed;
            updateError_ = L"The update could not be installed. Vyriz reopened the previous version.";
            renderUpdate(true);
        } else if (settings_.updates.news && !startupNews_.empty()) {
            updateView_ = UpdateView::News;
            renderUpdate(true);
        }
        return 0;
    case AdminPrint::Press:
        if (printScreenId_ && !exiting_ && !hotkeyRecording_ && adminPrint_.matches(wparam) &&
            !printScreen_.pending && GetTickCount() - DWORD(lparam) < 1000 &&
            !printScreen_.recent(DWORD(lparam)) && !printScreen_.recent(GetTickCount())) {
            printScreen_.pending = SetTimer(hwnd_, PrintScreenTimer, 60, nullptr) != 0;
        }
        return 0;
    case WM_INPUT: {
        RAWINPUT packet{};
        UINT size = sizeof(packet);
        if (printScreenId_ && !hotkeyRecording_ && !exiting_ &&
            GetRawInputData(reinterpret_cast<HRAWINPUT>(lparam), RID_INPUT, &packet, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            packet.header.dwType == RIM_TYPEKEYBOARD && packet.data.keyboard.VKey == VK_SNAPSHOT) {
            const bool modified = AdminPrint::Modified();
            if (printScreen_.input(packet.data.keyboard, GetMessageTime(), modified) &&
                !SetTimer(hwnd_, PrintScreenTimer, 60, nullptr)) printScreen_.pending = false;
        }
        break; // DefWindowProc releases foreground raw input.
    }
    case WM_TIMER:
        if (wparam == PrintScreenTimer) {
            KillTimer(hwnd_, PrintScreenTimer);
            if (printScreen_.pending && printScreenId_) {
                printScreen_.pending = false;
                if (!scroll_ && !IsEditorOpen() && !IsLightCaptureOpen())
                    return this->message(WM_HOTKEY, printScreenId_, MAKELPARAM(0, VK_SNAPSHOT));
            }
            return 0;
        }
        if (wparam == UpdateStartupTimer) {
            KillTimer(hwnd_, UpdateStartupTimer);
            if (!updateTask_ && updateView_ != UpdateView::Prepared && !AnotherVyrizUpdateIsRunning()) CleanVyrizUpdate();
            if (settings_.updates.check && updateView_ == UpdateView::Idle && !updateRestored_) checkUpdate(false);
        }
        if (wparam == UpdatePollTimer) updateTick();
        if (wparam == HistoryTimer) {
            KillTimer(hwnd_, HistoryTimer);
            history_.flush();
        }
        if (wparam == RecordingTimer) checkRecording();
        if (wparam == DelayTimer) tickDelay();
        if (wparam == ScrollTimer) sampleScroll();
        if (wparam == ClipboardTimer) tryClipboard();
        if (wparam == TrayClickTimer) {
            KillTimer(hwnd_, TrayClickTimer);
            if (!trayReady_) {
                addTray();
                if (!trayReady_) showSettings();
            } else {
                start(Action::Inline);
            }
        }
        return 0;
    case WM_HOTKEY:
        if (hotkeyRecording_) return 0;
        if (printScreenId_ && (HIWORD(lparam) == VK_SNAPSHOT || wparam == UINT(printScreenId_))) {
            if (printScreen_.pending) KillTimer(hwnd_, PrintScreenTimer);
            printScreen_.hotkey(GetMessageTime());
        }
        if (wparam == RecordingMarkerKey && recordingMarkerKey_) {
            start(Action::RecordingMarker);
            return 0;
        }
        if (scroll_) {
            if (wparam == CancelScrollKey) endScroll(false);
            else if (wparam == UndoScrollKey) undoScroll();
            else if (wparam == ResumeScrollKey) resumeScroll();
            else if (wparam == FinishScrollKey ||
                     (wparam >= FirstHotkey && (wparam - FirstHotkey) / KeysPerAction == static_cast<int>(Action::Scroll)))
                endScroll(true);
        } else if (wparam >= FirstHotkey && wparam < FirstHotkey + std::size(Actions) * KeysPerAction) {
            const auto key = std::find_if(bindings_.begin(), bindings_.end(),
                [wparam](const Binding& binding) { return UINT(binding.id) == wparam; });
            if (key != bindings_.end()) start(static_cast<Action>((wparam - FirstHotkey) / KeysPerAction), nullptr, key->profile);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        cancelDelay();
        if (recorder_.busy()) stopRecording();
        RefreshEditorDisplay();
        CloseLightCapture();
        endScroll(false);
        lastRegion_ = {};
        exactSlot_ = -1;
        return 0;
    case QuickOcrMessage: {
        const std::unique_ptr<OcrResult> result(reinterpret_cast<OcrResult*>(lparam));
        if (result) completeQuickOcr(*result);
        return 0;
    }
    case UtilityMessage: completeUtility(); return 0;
    case UploadMessage:
        completeUpload();
        return 0;
    case SaveMessage:
        if (saving_ && saving_->sequence == wparam) {
            completeSave(true);
            startSave();
        }
        return 0;
    case WM_CLOSE:
        if (confirmUnsavedExit()) shutdown();
        return 0;
    case WM_ENDSESSION:
        if (wparam) shutdown();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

LRESULT CALLBACK App::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        auto* app = static_cast<App*>(cs->lpCreateParams);
        app->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return app ? app->message(message, wparam, lparam) : DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int argc = 0, status = 1;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc == 2 && !std::wcscmp(argv[1], AdminPrint::Argument)) {
        LocalFree(argv);
        HWND tray = FindWindowW(WindowClass, nullptr);
        DWORD pid = 0;
        if (!tray || !GetWindowThreadProcessId(tray, &pid)) return 1;
        const auto path = ProcessPath(pid);
        if (path.empty() || _wcsicmp(path.c_str(), ProcessPath(GetCurrentProcessId()).c_str())) return 1;
        return AdminPrint::Run(tray, pid);
    }
    if (argv && RunVyrizUpdateWorker(argc, argv, status)) {
        LocalFree(argv);
        return status;
    }
    const bool updated = argc == 3 && std::wcscmp(argv[1], L"--vyriz-updated") == 0;
    const bool restored = argc == 2 && std::wcscmp(argv[1], L"--vyriz-restored") == 0;
    const std::wstring updateSignal = updated ? argv[2] : L"";
    if (argv) LocalFree(argv);
    // Ask Windows only on ordinary launches. Never pass user arguments or
    // restart the update worker under a different security token.
    if (!updated && !restored && !IsUserAnAdmin() && !FindWindowW(WindowClass, nullptr)) {
        const auto local = KnownFolder(FOLDERID_LocalAppData);
        const auto ini = JoinPath(JoinPath(local, LegacyProfile), L"settings.ini");
        if (!local.empty() && GetPrivateProfileIntW(LegacyProfile, L"RunAsAdmin", 0, ini.c_str())) {
            const auto path = ProcessPath(GetCurrentProcessId());
            SHELLEXECUTEINFOW launch{};
            launch.cbSize = sizeof(launch);
            launch.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
            launch.lpVerb = L"runas";
            launch.lpFile = path.c_str();
            launch.nShow = SW_SHOWNORMAL;
            if (!path.empty() && ShellExecuteExW(&launch)) return 0;
        }
    }
    WindowCorners corners;
    // Preserve the single-instance identity shared with older Vyriz and Kadr builds.
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\Kadr.Screenshot.1");
    if (!single) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND window = FindWindowW(WindowClass, nullptr);
        if (window) {
            const auto running = WindowProcessPath(window);
            const auto launched = ProcessPath(GetCurrentProcessId());
            if (!updated && !restored && !running.empty() && !launched.empty() && _wcsicmp(running.c_str(), launched.c_str()) != 0) {
                const auto ini = JoinPath(JoinPath(KnownFolder(FOLDERID_LocalAppData), LegacyProfile), L"settings.ini");
                const auto language = GetPrivateProfileIntW(LegacyProfile, L"Language", 0, ini.c_str());
                if (language <= 2) UiLanguage = static_cast<Language>(language);
                const auto text = std::wstring(Tr(L"Another copy of Vyriz is already running. Exit it from the tray before opening this copy.")) +
                    L"\n\n" + running;
                MessageBoxW(nullptr, text.c_str(), (std::wstring(Title) + L" " + VyrizVersion).c_str(), MB_OK | MB_ICONINFORMATION);
            }
            PostMessageW(window, WM_APP + 3, 0, 0);
        }
        CloseHandle(single);
        return updated ? 1 : 0;
    }
    if (!updated && !restored && (AnotherVyrizUpdateIsRunning() || RecoverVyrizUpdate(status))) {
        CloseHandle(single);
        return status;
    }
    App app;
    if (app.initialize(instance)) {
        if (updated || restored)
            app.updateLaunched(updated ? FinishVyrizUpdate(updateSignal.c_str()) : std::wstring{}, restored);
        status = app.run();
    } else MessageBoxW(nullptr, Tr(L"Could not start the application."), Title, MB_OK | MB_ICONERROR);
    CloseHandle(single);
    return status;
}
