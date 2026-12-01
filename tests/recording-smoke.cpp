#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>

namespace {
HANDLE appProcess = nullptr, limitsJob = nullptr;
std::wstring configFile, previousConfig;

bool RestoreSettings() {
    if (configFile.empty()) return true;
    if (!previousConfig.empty())
        return MoveFileExW(previousConfig.c_str(), configFile.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    return DeleteFileW(configFile.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

void Check(bool condition, const char* message) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", message);
    std::fflush(stdout);
    if (condition) return;
    if (appProcess) {
        TerminateProcess(appProcess, 1);
        WaitForSingleObject(appProcess, 5000);
    }
    RestoreSettings();
    if (limitsJob) CloseHandle(limitsJob);
    ExitProcess(1);
}

HWND Await(const wchar_t* className, const wchar_t* title, DWORD wait = 16000) {
    const auto deadline = GetTickCount64() + wait;
    do {
        if (auto window = FindWindowW(className, title)) return window;
        Sleep(25);
    } while (GetTickCount64() < deadline);
    return nullptr;
}

void Drag(HWND window, bool right, POINT start, POINT end) {
    SendMessageW(window, right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, right ? MK_RBUTTON : MK_LBUTTON,
                 MAKELPARAM(start.x, start.y));
    SendMessageW(window, WM_MOUSEMOVE, right ? MK_RBUTTON : MK_LBUTTON, MAKELPARAM(end.x, end.y));
    SendMessageW(window, right ? WM_RBUTTONUP : WM_LBUTTONUP, 0, MAKELPARAM(end.x, end.y));
}

void Pump(DWORD ms) {
    const auto deadline = GetTickCount64() + ms;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(12);
    } while (GetTickCount64() < deadline);
}

LRESULT CALLBACK Background(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_TIMER) {
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    if (message != WM_PAINT) return DefWindowProcW(window, message, wparam, lparam);
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window, &paint);
    FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    auto tick = std::to_wstring(GetTickCount64() % 1000000);
    TextOutW(dc, 180, 320, tick.c_str(), static_cast<int>(tick.size()));
    EndPaint(window, &paint);
    return 0;
}

std::wstring FirstVideo(const std::wstring& folder, const wchar_t* extension) {
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW((folder + L"\\*" + extension).c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return {};
    FindClose(search);
    return folder + L"\\" + entry.cFileName;
}

bool ImageCopied() {
    if (!OpenClipboard(nullptr)) return false;
    HGLOBAL data = GetClipboardData(CF_DIB);
    const auto* image = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
    bool marked = false;
    if (image && image->biBitCount == 32 && image->biSize >= sizeof(*image) &&
        image->biWidth > 0 && image->biHeight > 0) {
        const auto* pixels = reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(image) + image->biSize);
        for (std::size_t i = 0; i < std::size_t(image->biWidth) * image->biHeight; ++i) {
            if ((pixels[i] & 0xffffff) == 0xff4840) { marked = true; break; }
        }
    }
    if (image) GlobalUnlock(data);
    CloseClipboard();
    return marked;
}
}

int wmain(int argc, wchar_t** argv) {
    Check(!FindWindowW(L"Kadr.Tray", nullptr), "test starts without an existing Kadr process");
    Check(argc == 4, "arguments are app path, output folder and codec number");
    auto executable = std::wstring(argv[1]);
    auto folder = std::wstring(argv[2]);
    const int codec = int(std::wcstol(argv[3], nullptr, 10));
    Check(GetFileAttributesW(executable.c_str()) != INVALID_FILE_ATTRIBUTES, "release executable present");
    Check(CreateDirectoryW(folder.c_str(), nullptr) != 0, "fresh output folder created");
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "Windows profile available");
    const std::wstring profile = std::wstring(local) + L"\\Kadr";
    CoTaskMemFree(local);
    CreateDirectoryW(profile.c_str(), nullptr);
    const auto config = profile + L"\\settings.ini";
    if (GetFileAttributesW(config.c_str()) != INVALID_FILE_ATTRIBUTES) {
        previousConfig = config + L".smoke-backup";
        Check(MoveFileW(config.c_str(), previousConfig.c_str()) != 0, "existing preferences backed up");
    }
    configFile = config;
    const auto contents = L"\ufeff[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nInline=Ctrl+Alt+F11\r\n"
                          L"Copy=1\r\nSave=1\r\nFolder=" + folder + L"\r\nVideoWidth=320\r\nVideoHeight=180\r\n"
                          L"VideoFPS=10\r\nVideoBitrate=600\r\nVideoEncoder=" + std::to_wstring(codec) + L"\r\n";
    HANDLE file = CreateFileW(config.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD written = 0;
    Check(file != INVALID_HANDLE_VALUE &&
          WriteFile(file, contents.data(), DWORD(contents.size() * sizeof(wchar_t)), &written, nullptr),
          "test configuration saved");
    CloseHandle(file);

    limitsJob = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    limits.JobMemoryLimit = SIZE_T(2) * 1024 * 1024 * 1024;
    Check(limitsJob && SetInformationJobObject(limitsJob, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
          "2 GiB Windows job limit configured");

    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION launched{};
    Check(CreateProcessW(executable.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                         nullptr, &startup, &launched), "app process created");
    appProcess = launched.hProcess;
    DWORD_PTR usable = 0, system = 0;
    Check(GetProcessAffinityMask(appProcess, &usable, &system) != 0, "CPU affinity read");
    DWORD_PTR selectedCpus = 0;
    for (int i = 0; i < 2 && usable; ++i) {
        const auto bit = usable & (~usable + 1);
        selectedCpus |= bit;
        usable ^= bit;
    }
    Check(SetProcessAffinityMask(appProcess, selectedCpus) != 0 &&
          AssignProcessToJobObject(limitsJob, appProcess), "app constrained to two CPUs and 2 GiB");
    ResumeThread(launched.hThread);
    CloseHandle(launched.hThread);

    HWND tray = Await(L"Kadr.Tray", nullptr);
    Check(tray != nullptr, "app started");
    const int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    Check(width >= 640 && height >= 480, "desktop available");
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = Background;
    type.lpszClassName = L"Kadr.SmokeBackdrop";
    RegisterClassW(&type);
    auto backdrop = CreateWindowExW(0, type.lpszClassName, L"Kadr test image", WS_POPUP | WS_VISIBLE,
                                    0, 0, width, height, nullptr, nullptr, type.hInstance, nullptr);
    Check(backdrop != nullptr, "backdrop drawn");
    SetForegroundWindow(backdrop);
    UpdateWindow(backdrop);
    Pump(250);

    PostMessageW(tray, WM_HOTKEY, 100, 0);
    auto editor = Await(L"Kadr.Editor", nullptr);
    Check(editor != nullptr, "snapshot editor opens");
    Drag(editor, false, {170, 260}, {330, 330});
    PostMessageW(tray, WM_DISPLAYCHANGE, 32, MAKELPARAM(width, height));
    Check(editor == Await(L"Kadr.Editor", L"Kadr — preserved capture"), "same editor survives display change");
    PostMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
    Pump(500);
    Check(!IsWindow(editor) && ImageCopied(), "copy after display change includes original annotation");
    Check(!FirstVideo(folder, L".png").empty(), "save after display change produces a PNG");

    SetForegroundWindow(backdrop);
    SetTimer(backdrop, 1, 100, nullptr);
    PostMessageW(tray, WM_HOTKEY, 208, 0);
    auto videoDialog = Await(nullptr, L"Start screen recording");
    Check(videoDialog != nullptr, "recording source and profile open");
    PostMessageW(videoDialog, WM_COMMAND, IDOK, 0);
    editor = Await(L"Kadr.Editor", nullptr);
    Check(editor != nullptr, "recording region selector opens");
    Drag(editor, false, {160, 180}, {639, 449});
    Pump(3600);
    PostMessageW(tray, WM_HOTKEY, 208, 0);
    const auto deadline = GetTickCount64() + 10500;
    std::wstring movie;
    do {
        Pump(60);
        movie = FirstVideo(folder, codec == 1 ? L".mov" : L".mp4");
    } while (movie.empty() && GetTickCount64() < deadline);
    const bool videoSaved = !movie.empty() && movie.find(L".partial.") == movie.npos;
    if (!videoSaved) {
        for (const wchar_t* title : {L"Recording", L"Start screen recording"}) {
            auto dialog = FindWindowW(nullptr, title);
            if (dialog) {
                wchar_t info[2048]{};
                auto label = FindWindowExW(dialog, nullptr, L"Static", nullptr);
                if (label) GetWindowTextW(label, info, 2048);
                std::wprintf(L"Dialog %ls, text [%ls]\n", title, info);
            }
        }
    }
    Check(videoSaved, "recording finalized after stop shortcut");

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION peak{};
    Check(QueryInformationJobObject(limitsJob, JobObjectExtendedLimitInformation, &peak, sizeof(peak), nullptr),
          "job memory statistics available");
    std::printf("Peak recording and app memory: %llu bytes\n", static_cast<unsigned long long>(peak.PeakJobMemoryUsed));
    std::wprintf(L"Video: %ls\n", movie.c_str());
    PostMessageW(tray, WM_CLOSE, 0, 0);
    DWORD exitCode = 1;
    Check(WaitForSingleObject(appProcess, 10000) == WAIT_OBJECT_0 &&
          GetExitCodeProcess(appProcess, &exitCode) && exitCode == 0, "app exits cleanly");
    Check(RestoreSettings(), "initial preferences restored");
    configFile.clear();
    CloseHandle(appProcess);
    CloseHandle(limitsJob);
    return 0;
}
