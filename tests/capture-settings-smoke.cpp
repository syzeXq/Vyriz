#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include "../src/resource.h"

namespace {
constexpr UINT TrayMessage = WM_APP + 1;
constexpr WPARAM SavedRegion = 232, BindRegion = 472, UploadLater = 484;
HANDLE app = nullptr;

void Check(bool passed, const char* message) {
    std::printf("%s %s\n", passed ? "PASS" : "FAIL", message);
    std::fflush(stdout);
    if (passed) return;
    if (app) TerminateProcess(app, 1);
    ExitProcess(1);
}

template<class Predicate>
bool WaitFor(Predicate ready, DWORD timeout = 8000) {
    const auto end = GetTickCount64() + timeout;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        if (ready()) return true;
        Sleep(25);
    } while (GetTickCount64() < end);
    return false;
}

HWND Await(const wchar_t* type, const wchar_t* title = nullptr) {
    HWND window = nullptr;
    WaitFor([&] {
        window = FindWindowW(type, title);
        return window && (!title || IsWindowVisible(window));
    });
    return window;
}

HWND Launch(const wchar_t* executable) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    Check(CreateProcessW(executable, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process),
          "launch packaged Vyriz");
    CloseHandle(process.hThread);
    app = process.hProcess;
    const auto tray = Await(L"Kadr.Tray");
    Check(tray != nullptr, "find tray");
    Sleep(300);
    return tray;
}

void Stop(HWND tray) {
    PostMessageW(tray, WM_CLOSE, 0, 0);
    Check(WaitForSingleObject(app, 5000) == WAIT_OBJECT_0, "Vyriz exits");
    CloseHandle(app);
    app = nullptr;
}

void Drag(HWND editor, POINT from, POINT to) {
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(from.x, from.y));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(to.x, to.y));
    PostMessageW(editor, WM_LBUTTONUP, 0, MAKELPARAM(to.x, to.y));
}

bool Activate(HWND window) {
    if (GetForegroundWindow() != window) {
        const auto owner = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        const auto current = GetCurrentThreadId();
        const bool attached = owner && owner != current && AttachThreadInput(current, owner, TRUE);
        SetForegroundWindow(window);
        if (attached) AttachThreadInput(current, owner, FALSE);
        if (GetForegroundWindow() != window) {
            INPUT input[2]{};
            input[0].type = input[1].type = INPUT_KEYBOARD;
            input[0].ki.wVk = input[1].ki.wVk = VK_MENU;
            input[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, input, sizeof(INPUT));
            SetForegroundWindow(window);
        }
    }
    return WaitFor([&] { return GetForegroundWindow() == window; }, 1500);
}

bool ClipboardSize(int width, int height) {
    if (!OpenClipboard(nullptr)) return false;
    const auto handle = GetClipboardData(CF_DIB);
    const auto header = handle ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(handle)) : nullptr;
    const bool match = header && header->biWidth == width && header->biHeight == height;
    if (header) GlobalUnlock(handle);
    CloseClipboard();
    return match;
}

std::wstring DeferredFile(const std::wstring& folder) {
    WIN32_FIND_DATAW data{};
    const auto files = FindFirstFileW((folder + L"\\*.png").c_str(), &data);
    if (files == INVALID_HANDLE_VALUE) return {};
    FindClose(files);
    return folder + L"\\" + data.cFileName;
}

bool IsPng(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BYTE data[8]{};
    DWORD copied = 0;
    const bool read = ReadFile(file, data, sizeof(data), &copied, nullptr) && copied == sizeof(data);
    CloseHandle(file);
    return read && data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G';
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "locate isolated settings");
    const std::wstring profile = std::wstring(local) + L"\\Kadr";
    CoTaskMemFree(local);
    CreateDirectoryW(profile.c_str(), nullptr);
    const auto ini = profile + L"\\settings.ini";
    const auto deferred = ini + L".deferred";
    const auto config = L"[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nUpdateCheck=0\r\nSave=0\r\nCopy=1\r\n"
                        L"Upload=0\r\nBindRegion=Ctrl+Shift+F9\r\nSavedRegion1=Ctrl+Shift+F10\r\nDeferShare=Ctrl+Shift+F11\r\n";
    const auto file = _wfopen(ini.c_str(), L"wb");
    Check(file != nullptr, "open isolated settings");
    for (const auto* ch = config; *ch; ++ch) std::fputc(char(*ch), file);
    std::fclose(file);
    Check(DeferredFile(deferred).empty(), "start with an empty deferred queue");

    auto tray = Launch(argv[1]);
    PostMessageW(tray, TrayMessage, 0, WM_LBUTTONDBLCLK);
    const auto settings = Await(L"#32770", L"Settings · Vyriz 4.14.0");
    Check(settings && IsWindowVisible(GetDlgItem(settings, IDC_HELP_RIGHT_DRAG)), "capture page has contextual help");
    PostMessageW(settings, WM_COMMAND, IDC_HELP_RIGHT_DRAG, 0);
    const auto help = Await(L"#32770", L"Right-drag to capture the region");
    Check(help && GetWindow(help, GW_OWNER) == settings, "help opens a dialog owned by Settings");
    PostMessageW(help, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(help); }), "close contextual help");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_UPLOAD, 0);
    Check(IsWindowVisible(GetDlgItem(settings, IDC_HELP_UPLOAD)) &&
          !IsWindowVisible(GetDlgItem(settings, IDC_HELP_RIGHT_DRAG)), "help follows the settings page");
    PostMessageW(settings, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(settings); }), "close settings");

    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW klass{};
    klass.hInstance = instance;
    klass.lpfnWndProc = DefWindowProcW;
    klass.lpszClassName = L"Vyriz414.Target";
    klass.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    Check(RegisterClassW(&klass) != 0, "register target window");
    const auto target = CreateWindowExW(WS_EX_TOPMOST, klass.lpszClassName, L"Test target", WS_POPUP | WS_VISIBLE,
        110, 130, 260, 200, nullptr, nullptr, instance, nullptr);
    Check(target && Activate(target), "activate window to bind");
    PostMessageW(tray, WM_HOTKEY, BindRegion, 0);
    auto editor = Await(L"Kadr.Editor");
    RECT bounds{}, client{};
    const bool same = editor && GetWindowRect(editor, &bounds) && GetWindowRect(target, &client) && EqualRect(&bounds, &client);
    if (!same) std::printf("Overlay %p (%ld,%ld)-(%ld,%ld), target (%ld,%ld)-(%ld,%ld)\n",
        static_cast<void*>(editor), bounds.left, bounds.top, bounds.right, bounds.bottom,
        client.left, client.top, client.right, client.bottom);
    Check(same,
          "region picker is constrained to the target client");
    Drag(editor, {30, 80}, {110, 140});
    const auto bind = Await(L"#32770", L"Bind region to active window…");
    Check(bind != nullptr, "show saved slots for window binding");
    PostMessageW(bind, WM_COMMAND, IDOK, 0);
    Check(WaitFor([&] { return !IsWindow(bind); }), "save a window binding");

    SetWindowPos(target, HWND_TOPMOST, 260, 170, 520, 400, SWP_SHOWWINDOW);
    Check(Activate(target), "activate the target window again");
    PostMessageW(tray, WM_HOTKEY, SavedRegion, 0);
    Check(WaitFor([&] { return ClipboardSize(162, 122); }), "capture the proportional region after moving and resizing");

    PostMessageW(tray, WM_HOTKEY, UploadLater, 0);
    editor = Await(L"Kadr.Editor");
    Check(editor != nullptr, "open deferred capture");
    Drag(editor, {40, 320}, {180, 440});
    Check(WaitFor([&] { return IsPng(DeferredFile(deferred)); }), "deferred capture creates a valid local PNG");
    const auto path = DeferredFile(deferred);
    Stop(tray);
    tray = Launch(argv[1]);
    Sleep(700);
    Check(IsPng(path) && DeferredFile(deferred) == path, "unsent image remains in the queue after restart");
    SetWindowPos(target, HWND_TOPMOST, 110, 130, 260, 200, SWP_SHOWWINDOW);
    Check(Activate(target), "activate the target window again");
    PostMessageW(tray, WM_HOTKEY, SavedRegion, 0);
    Check(WaitFor([&] { return ClipboardSize(81, 61); }), "saved window binding remains usable after restart");
    PostMessageW(tray, TrayMessage, 0, WM_LBUTTONDBLCLK);
    const auto reopened = Await(L"#32770", L"Settings · Vyriz 4.14.0");
    Check(reopened != nullptr, "reopen settings after restart");
    SendMessageW(reopened, WM_COMMAND, IDC_PAGE_UPLOAD, 0);
    PostMessageW(reopened, WM_COMMAND, IDC_OPEN_UPLOAD_QUEUE, 0);
    auto queue = Await(L"#32770", L"Upload queue");
    Check(queue && SendDlgItemMessageW(queue, 100, CB_GETCOUNT, 0, 0) >= 1, "show restored uploads in the queue");
    wchar_t row[300]{};
    SendDlgItemMessageW(queue, 100, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(row));
    Check(std::wstring(row).find(L"Saved for later") != std::wstring::npos, "reopen deferred upload as unsent");
    SendDlgItemMessageW(queue, 101, CB_SETCURSEL, 5, 0);
    PostMessageW(queue, WM_COMMAND, IDOK, 0);
    Check(WaitFor([&] { queue = FindWindowW(L"#32770", L"Upload queue");
                       return queue && GetDlgItem(queue, IDCANCEL) && !GetDlgItem(queue, 100); }),
          "explicit send asks for confirmation");
    PostMessageW(queue, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(queue); }) && IsPng(path), "cancel leaves the deferred image on disk");
    PostMessageW(reopened, WM_COMMAND, IDC_OPEN_UPLOAD_QUEUE, 0);
    queue = Await(L"#32770", L"Upload queue");
    Check(queue != nullptr, "reopen deferred queue to remove a saved image");
    SendDlgItemMessageW(queue, 101, CB_SETCURSEL, 6, 0);
    PostMessageW(queue, WM_COMMAND, IDOK, 0);
    Check(WaitFor([&] { return DeferredFile(deferred).empty(); }), "removing the selected item deletes its local copy");
    PostMessageW(reopened, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(reopened); }), "close upload settings");
    Stop(tray);
    RemoveDirectoryW(deferred.c_str());
    return 0;
}
