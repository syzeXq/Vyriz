#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include "../src/resource.h"
#include "../src/window_region.h"

namespace {
constexpr UINT TrayMessage = WM_APP + 1;
constexpr WPARAM SavedRegion = 232, BindRegion = 472, UploadLater = 484, TestRecording = 460;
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

HWND OwnedDialog(HWND owner, const wchar_t* title) {
    HWND match = nullptr;
    WaitFor([&] {
        for (HWND child = nullptr; (child = FindWindowExW(nullptr, child, L"#32770", title));) {
            if (IsWindowVisible(child) && GetWindow(child, GW_OWNER) == owner) {
                match = child;
                return true;
            }
        }
        return false;
    });
    return match;
}

std::wstring ClipboardText() {
    if (!OpenClipboard(nullptr)) return {};
    const auto data = GetClipboardData(CF_UNICODETEXT);
    const auto text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
    const std::wstring copy = text ? text : L"";
    if (text) GlobalUnlock(data);
    CloseClipboard();
    return copy;
}

void CheckDisplayGeometry() {
    const RECT primary{0, 0, 1920, 1080}, left{-1920, 180, 0, 1260};
    const std::vector<RECT> displays{primary, left};
    const auto relative = WindowRelativeRegion({260, 280, 500, 440}, {200, 200, 800, 600});
    // A 600 × 400 client at 100% becomes 900 × 600 physical pixels at 150%.
    const auto moved = WindowScreenRegion(relative, {-1600, 340, -700, 940});
    const RECT expected{-1510, 460, -1150, 700};
    Check(EqualRect(&moved, &expected) && DisplaysCoverRegion(moved, displays),
          "window-relative region survives 100 to 150 percent scaling on a negative-origin display");
    Check(DisplaysCoverRegion({-40, 220, 60, 340}, displays), "continuous region can span both displays");
    Check(!DisplaysCoverRegion({-40, 120, 60, 340}, displays), "reject the gap inside the virtual desktop");
    Check(!DisplaysCoverRegion({-1925, 460, -1150, 700}, displays), "reject a clipped edge on the left display");
    Check(DisplaysCoverRegion(moved, displays), "clipping does not modify the saved window-relative region");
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

BOOL CALLBACK FindDisplayToLeft(HMONITOR, HDC, LPRECT display, LPARAM data) {
    if (display->right > 0 || display->right - display->left < 520 || display->bottom - display->top < 420) return TRUE;
    *reinterpret_cast<RECT*>(data) = *display;
    return FALSE;
}

void CheckSecondDisplay(HWND target, HWND tray) {
    RECT left{};
    EnumDisplayMonitors(nullptr, nullptr, FindDisplayToLeft, reinterpret_cast<LPARAM>(&left));
    if (IsRectEmpty(&left)) {
        std::puts("SKIP moving the window to a separate display because this desktop has no display to the left");
        return;
    }
    SetWindowPos(target, HWND_TOPMOST, left.left + 95, left.top + 90, 390, 300, SWP_SHOWWINDOW);
    Check(Activate(target), "move the bound window to the left display");
    PostMessageW(tray, WM_HOTKEY, SavedRegion, 0);
    Check(WaitFor([&] { return ClipboardSize(121, 92) || ClipboardSize(122, 92); }), "capture on the display with negative X coordinates");
    SetWindowPos(target, HWND_TOPMOST, left.left - 100, left.top + 90, 390, 300, SWP_SHOWWINDOW);
    const auto sequence = GetClipboardSequenceNumber();
    SendMessageW(tray, WM_HOTKEY, SavedRegion, 0);
    Check(GetClipboardSequenceNumber() == sequence, "a partially off-screen region leaves the clipboard unchanged");
    SetWindowPos(target, HWND_TOPMOST, left.left + 95, left.top + 90, 260, 200, SWP_SHOWWINDOW);
    PostMessageW(tray, WM_HOTKEY, SavedRegion, 0);
    Check(WaitFor([&] { return ClipboardSize(81, 61); }), "the same slot works again when the whole region is visible");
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
    if (argc != 2 && argc != 3) return 2;
    const bool checkFocus = argc == 2 || std::wstring(argv[2]) != L"--without-window-focus";
    CheckDisplayGeometry();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "locate isolated settings");
    const std::wstring profile = std::wstring(local) + L"\\Kadr";
    CoTaskMemFree(local);
    CreateDirectoryW(profile.c_str(), nullptr);
    const auto ini = profile + L"\\settings.ini";
    const auto deferred = ini + L".deferred";
    constexpr wchar_t link[] = L"https://basepic.com/vyriz-smoke.png";
    constexpr wchar_t linkRow[] = L"https://basepic.com/vyriz-smoke.png\t\tfixture-id\tfixture-key\t\n";
    const auto uploadHistory = profile + L"\\uploads.tsv";
    const auto savedLink = _wfopen(uploadHistory.c_str(), L"wb");
    Check(savedLink != nullptr, "open fake upload history");
    Check(std::fwrite(linkRow, sizeof(wchar_t), std::size(linkRow) - 1, savedLink) == std::size(linkRow) - 1,
          "write a fake upload link");
    std::fclose(savedLink);
    const auto config = L"[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nUpdateCheck=0\r\nSave=0\r\nCopy=1\r\n"
                        L"Upload=0\r\nInline=Ctrl+Shift+F6\r\nRecordTrial=Ctrl+Shift+F8\r\nBindRegion=Ctrl+Shift+F9\r\nSavedRegion1=Ctrl+Shift+F10\r\nDeferShare=Ctrl+Shift+F11\r\n";
    const auto file = _wfopen(ini.c_str(), L"wb");
    Check(file != nullptr, "open isolated settings");
    for (const auto* ch = config; *ch; ++ch) std::fputc(char(*ch), file);
    std::fclose(file);
    Check(DeferredFile(deferred).empty(), "start with an empty deferred queue");

    auto tray = Launch(argv[1]);
    PostMessageW(tray, TrayMessage, 0, WM_LBUTTONDBLCLK);
    const auto settings = Await(L"#32770", L"Settings · Vyriz 4.14.1");
    Check(settings && IsWindowVisible(GetDlgItem(settings, IDC_HELP_RIGHT_DRAG)), "capture page has contextual help");
    PostMessageW(settings, WM_COMMAND, IDC_HELP_RIGHT_DRAG, 0);
    const auto help = Await(L"#32770", L"Right-drag to capture the region");
    Check(help && GetWindow(help, GW_OWNER) == settings, "help opens a dialog owned by Settings");
    PostMessageW(help, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(help); }), "close contextual help");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_UPLOAD, 0);
    Check(IsWindowVisible(GetDlgItem(settings, IDC_HELP_UPLOAD)) &&
          !IsWindowVisible(GetDlgItem(settings, IDC_HELP_RIGHT_DRAG)), "help follows the settings page");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_HOTKEYS, 0);
    const HWND quick = GetDlgItem(settings, IDC_QUICK);
    wchar_t previous[128]{};
    SendMessageW(quick, WM_GETTEXT, std::size(previous), reinterpret_cast<LPARAM>(previous));
    for (const auto* shortcut : {L"Ctrl+Shift+F6", L"Ctrl+Shift+F7"}) {
        const bool ownedByWindows = std::wstring(shortcut).back() == L'7';
        if (ownedByWindows)
            Check(RegisterHotKey(nullptr, 1, MOD_CONTROL | MOD_SHIFT, VK_F7), "reserve another application's shortcut");
        SendMessageW(quick, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(shortcut));
        PostMessageW(settings, WM_COMMAND, IDOK, 0);
        const auto warning = OwnedDialog(settings, L"Settings · Vyriz");
        Check(warning != nullptr, "show rejected shortcut details");
        if (!ownedByWindows) {
            const auto label = GetDlgItem(warning, 65535);
            wchar_t problem[400]{};
            SendMessageW(label, WM_GETTEXT, std::size(problem), reinterpret_cast<LPARAM>(problem));
            Check(std::wstring(problem).find(L"Region with editor") != std::wstring::npos &&
                  std::wstring(problem).find(L"Quick region") != std::wstring::npos,
                  "duplicate warning names both commands");
        }
        PostMessageW(warning, WM_CLOSE, 0, 0);
        Check(WaitFor([&] { return !IsWindow(warning) && HIWORD(SendMessageW(quick, EM_GETSEL, 0, 0)) > 0; }),
              "select the rejected shortcut in its settings field");
        if (ownedByWindows) UnregisterHotKey(nullptr, 1);
    }
    SendMessageW(quick, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(previous));
    PostMessageW(settings, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(settings); }), "close settings");

    HWND target = nullptr;
    if (checkFocus) {
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW klass{};
        klass.hInstance = instance;
        klass.lpfnWndProc = DefWindowProcW;
        klass.lpszClassName = L"Vyriz414.Target";
        klass.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        Check(RegisterClassW(&klass) != 0, "register target window");
        target = CreateWindowExW(WS_EX_TOPMOST, klass.lpszClassName, L"Test target", WS_POPUP | WS_VISIBLE,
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
        CheckSecondDisplay(target, tray);

    }

    PostMessageW(tray, WM_HOTKEY, UploadLater, 0);
    auto editor = Await(L"Kadr.Editor");
    Check(editor != nullptr, "open deferred capture");
    Drag(editor, {40, 320}, {180, 440});
    Check(WaitFor([&] { return IsPng(DeferredFile(deferred)); }), "deferred capture creates a valid local PNG");
    const auto path = DeferredFile(deferred);
    Stop(tray);
    tray = Launch(argv[1]);
    Sleep(700);
    Check(IsPng(path) && DeferredFile(deferred) == path, "unsent image remains in the queue after restart");
    if (checkFocus) {
        SetWindowPos(target, HWND_TOPMOST, 110, 130, 260, 200, SWP_SHOWWINDOW);
        Check(Activate(target), "activate the target window again");
        const auto sequence = GetClipboardSequenceNumber();
        PostMessageW(tray, WM_HOTKEY, SavedRegion, 0);
        Check(WaitFor([&] { return GetClipboardSequenceNumber() != sequence && ClipboardSize(81, 61); }),
              "saved window binding remains usable after restart");
    }
    PostMessageW(tray, TrayMessage, 0, WM_LBUTTONDBLCLK);
    const auto reopened = Await(L"#32770", L"Settings · Vyriz 4.14.1");
    Check(reopened != nullptr, "reopen settings after restart");
    SendMessageW(reopened, WM_COMMAND, IDC_PAGE_UPLOAD, 0);
    PostMessageW(reopened, WM_COMMAND, IDC_OPEN_UPLOAD_QUEUE, 0);
    const auto queue = Await(L"#32770", L"Upload queue");
    Check(queue && SendDlgItemMessageW(queue, IDC_QUEUE_LIST, LB_GETCOUNT, 0, 0) == 2,
          "show unsent and uploaded items in the queue");
    const auto send = GetDlgItem(queue, IDC_QUEUE_SEND);
    const auto remove = GetDlgItem(queue, IDC_QUEUE_REMOVE);
    const auto copy = GetDlgItem(queue, IDC_QUEUE_COPY);
    Check(IsWindowEnabled(send) && IsWindowEnabled(remove) && !IsWindowEnabled(copy),
          "saved uploads provide direct send and remove actions");
    PostMessageW(queue, WM_COMMAND, IDC_QUEUE_SEND, 0);
    const auto confirmation = OwnedDialog(queue, L"Upload queue");
    Check(confirmation != nullptr, "explicit send asks for confirmation");
    PostMessageW(confirmation, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(confirmation); }) && IsPng(path) && IsWindow(queue),
          "cancel keeps the local image and the queue open");
    SendMessageW(queue, WM_COMMAND, IDC_QUEUE_REMOVE, 0);
    Check(DeferredFile(deferred).empty() && IsWindow(queue) && IsWindowEnabled(copy) && !IsWindowEnabled(send),
          "remove the saved image and offer Copy link for the completed upload");
    SendMessageW(queue, WM_COMMAND, IDC_QUEUE_COPY, 0);
    Check(ClipboardText() == link, "copy a completed link without closing the queue");
    PostMessageW(queue, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(queue); }), "close the upload queue");
    PostMessageW(reopened, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(reopened); }), "close upload settings");

    PostMessageW(tray, WM_HOTKEY, TestRecording, 0);
    editor = Await(L"Kadr.Editor");
    Check(editor != nullptr, "open the recording test");
    Drag(editor, {40, 320}, {183, 443});
    HWND results = nullptr;
    Check(WaitFor([&] { results = FindWindowW(L"#32770", L"Recording test results"); return results != nullptr; }, 22000),
          "show the ten-second recording results");
    SendMessageW(results, WM_COMMAND, IDC_RECORD_TEST_COPY, 0);
    const auto report = ClipboardText();
    Check(report.find(L"MPEG-4") != report.npos && report.find(L"144 × 124") != report.npos &&
          report.find(L"Actual / configured FPS") != report.npos &&
          report.find(L"Estimated missing frames") != report.npos && IsWindow(results),
          "copy codec, resolution, FPS and missed frames without closing the result");
    PostMessageW(results, WM_CLOSE, 0, 0);
    Check(WaitFor([&] { return !IsWindow(results); }), "close the recording test results");
    Stop(tray);
    RemoveDirectoryW(deferred.c_str());
    return 0;
}
