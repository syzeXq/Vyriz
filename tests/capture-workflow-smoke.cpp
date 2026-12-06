#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
constexpr WPARAM InlineHotkey = 100, QuickHotkey = 112, RecoverHotkey = 376;
HANDLE app = nullptr;

void Check(bool success, const char* description) {
    std::printf("%s %s\n", success ? "PASS" : "FAIL", description);
    std::fflush(stdout);
    if (success) return;
    if (app) {
        TerminateProcess(app, 1);
        WaitForSingleObject(app, 3000);
    }
    ExitProcess(1);
}

HWND WaitForWindow(const wchar_t* type, const wchar_t* title = nullptr, bool visible = false) {
    const auto deadline = GetTickCount64() + 5000;
    do {
        const auto window = FindWindowW(type, title);
        if (window && (!visible || IsWindowVisible(window))) return window;
        Sleep(20);
    } while (GetTickCount64() < deadline);
    return nullptr;
}

HWND Start(const wchar_t* exe) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    Check(CreateProcessW(exe, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process),
          "launch packaged app");
    CloseHandle(process.hThread);
    app = process.hProcess;
    const auto tray = WaitForWindow(L"Kadr.Tray");
    Check(tray != nullptr, "tray initialized");
    Sleep(250);
    return tray;
}

HWND Capture(HWND tray, WPARAM hotkey) {
    PostMessageW(tray, WM_HOTKEY, hotkey, 0);
    const auto editor = WaitForWindow(L"Kadr.Editor", nullptr, true);
    Check(editor != nullptr, "capture opens from registered action");
    return editor;
}

void Drag(HWND window, bool right, bool shift, POINT from, POINT to) {
    const WPARAM button = right ? MK_RBUTTON : MK_LBUTTON;
    const WPARAM modifier = shift ? MK_SHIFT : 0;
    SendMessageW(window, right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, button | modifier, MAKELPARAM(from.x, from.y));
    SendMessageW(window, WM_MOUSEMOVE, button | modifier, MAKELPARAM(to.x, to.y));
    SendMessageW(window, right ? WM_RBUTTONUP : WM_LBUTTONUP, modifier, MAKELPARAM(to.x, to.y));
}

bool ClipboardSize(int w, int h) {
    int actualWidth = 0, actualHeight = 0;
    const auto deadline = GetTickCount64() + 3000;
    do {
        if (OpenClipboard(nullptr)) {
            auto bitmap = GetClipboardData(CF_DIB);
            auto header = bitmap ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(bitmap)) : nullptr;
            const bool expected = header && header->biWidth == w && header->biHeight == h;
            if (header) {
                actualWidth = header->biWidth;
                actualHeight = header->biHeight;
                GlobalUnlock(bitmap);
            }
            CloseClipboard();
            if (expected) return true;
        }
        Sleep(20);
    } while (GetTickCount64() < deadline);
    std::printf("Clipboard dimensions: %d × %d (expected %d × %d)\n", actualWidth, actualHeight, w, h);
    return false;
}

void CheckMonitorAndHover(HWND tray) {
    POINT pointer{};
    GetCursorPos(&pointer);
    MONITORINFO display{};
    display.cbSize = sizeof(display);
    Check(GetMonitorInfoW(MonitorFromPoint(pointer, MONITOR_DEFAULTTONEAREST), &display),
          "read the pointer monitor in physical pixels");
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpfnWndProc = DefWindowProcW;
    type.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    type.lpszClassName = L"Vyriz.Smoke.Target";
    RegisterClassW(&type);
    const int left = display.rcMonitor.left + 150, top = display.rcMonitor.top + 310;
    const auto target = CreateWindowExW(0, type.lpszClassName, L"Capture target",
        WS_POPUP | WS_VISIBLE, left, top, 250, 145, nullptr, nullptr, instance, nullptr);
    const auto child = CreateWindowExW(0, type.lpszClassName, L"", WS_CHILD | WS_VISIBLE,
        40, 22, 109, 66, target, nullptr, instance, nullptr);
    Check(target && child, "create a native window with a selectable child");
    SetWindowPos(target, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    UpdateWindow(target);
    UpdateWindow(child);
    RECT childRect{};
    GetWindowRect(child, &childRect);
    const POINT desktop{childRect.left + 25, childRect.top + 20};
    SetCursorPos(desktop.x, desktop.y);
    Sleep(200);
    const auto editor = Capture(tray, InlineHotkey);
    RECT editorRect{};
    GetWindowRect(editor, &editorRect);
    Check(EqualRect(&editorRect, &display.rcMonitor), "pointer-scoped capture matches its physical monitor bounds");
    const POINT inside{desktop.x - editorRect.left, desktop.y - editorRect.top};
    const POINT edge{childRect.left - editorRect.left, childRect.top - editorRect.top};
    SetCursorPos(desktop.x, desktop.y);
    SendMessageW(editor, WM_MOUSEMOVE, 0, MAKELPARAM(inside.x, inside.y));
    Sleep(200);
    RedrawWindow(editor, nullptr, nullptr, RDW_UPDATENOW);
    const auto dc = GetDC(editor);
    const auto first = GetPixel(dc, edge.x + 3, edge.y);
    const auto second = GetPixel(dc, edge.x + 9, edge.y);
    ReleaseDC(editor, dc);
    const auto windowAtPointer = WindowFromPoint(desktop);
    const bool occluded = windowAtPointer && windowAtPointer != editor &&
                          windowAtPointer != target && windowAtPointer != child;
    if (occluded) {
        wchar_t occluding[160]{};
        GetClassNameW(windowAtPointer, occluding, 160);
        std::printf("SKIP visible hover pixels because another window covers the overlay (%ls)\n", occluding);
    }
    SendMessageW(editor, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(inside.x, inside.y));
    SendMessageW(editor, WM_RBUTTONUP, 0, MAKELPARAM(inside.x, inside.y));
    Check(!IsWindow(editor) && ClipboardSize(109, 66), "right-click hover captures the native child bounds");
    if (!occluded)
        Check(first == RGB(255, 0, 0) && second == RGB(0, 0, 255), "hover uses both configured dashed outline colors");
    DestroyWindow(target);
    UnregisterClassW(type.lpszClassName, instance);
}

unsigned DraftLayers(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    struct Header { char magic[8]; RECT crop; unsigned layers; } header{};
    DWORD read = 0;
    const bool valid = ReadFile(file, &header, sizeof(header), &read, nullptr) &&
        read == sizeof(header) && std::memcmp(header.magic, "KADR\x04\0\0\0", 8) == 0;
    CloseHandle(file);
    return valid ? header.layers : 0;
}

std::wstring FindDraft(const std::wstring& folder, const std::wstring& except = {}) {
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileW((folder + L"\\editor-draft-*.vyriz").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) return {};
    std::wstring result;
    do {
        const auto path = folder + L"\\" + data.cFileName;
        if (path != except && DraftLayers(path) > 0) { result = path; break; }
    } while (FindNextFileW(search, &data));
    FindClose(search);
    return result;
}

void Reap() {
    Check(WaitForSingleObject(app, 5000) == WAIT_OBJECT_0, "app exits");
    CloseHandle(app);
    app = nullptr;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "find isolated app profile");
    const std::wstring folder = std::wstring(local) + L"\\Kadr";
    CoTaskMemFree(local);

    auto tray = Start(argv[1]);
    CheckMonitorAndHover(tray);
    auto editor = Capture(tray, QuickHotkey);
    Drag(editor, false, true, {40, 320}, {200, 440});
    Check(IsWindow(editor), "Shift drag holds the region before output");
    SendMessageW(editor, WM_KEYDOWN, VK_RIGHT, 0);
    PostMessageW(editor, WM_KEYDOWN, VK_F2, 0);
    const auto size = WaitForWindow(L"#32770", L"Selection size", true);
    Check(size != nullptr, "open numeric dimensions for the selected region");
    Check(SendDlgItemMessageW(size, 100, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"93")) &&
          SendDlgItemMessageW(size, 101, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"67")),
          "set both numeric values");
    SendMessageW(size, WM_COMMAND, IDOK, 0);
    const auto closeDeadline = GetTickCount64() + 2000;
    while (IsWindow(size) && GetTickCount64() < closeDeadline) Sleep(20);
    Check(!IsWindow(size), "numeric dimensions applied");
    SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
    Check(!IsWindow(editor), "Enter confirms the region");
    Check(ClipboardSize(93, 67), "named @4 profile copies the precisely resized capture");

    editor = Capture(tray, InlineHotkey);
    Drag(editor, false, false, {70, 330}, {223, 408});
    const auto deadline = GetTickCount64() + 8000;
    auto draft = FindDraft(folder);
    while (draft.empty() && GetTickCount64() < deadline) { Sleep(60); draft = FindDraft(folder); }
    Check(!draft.empty() && DraftLayers(draft) == 1, "editor checkpoints an editable layer before exit");
    Check(TerminateProcess(app, 0), "simulate interruption before the editor closes");
    Reap();

    tray = Start(argv[1]);
    editor = Capture(tray, InlineHotkey);
    Drag(editor, false, false, {115, 345}, {268, 429});
    SendMessageW(editor, WM_CLOSE, 0, 0);
    const auto second = FindDraft(folder, draft);
    Check(!second.empty() && DraftLayers(second) == 1, "closing a second editor preserves both independent drafts");
    PostMessageW(tray, WM_HOTKEY, RecoverHotkey, 0);
    const auto picker = WaitForWindow(L"#32770", L"Recover editor draft", true);
    Check(picker && SendDlgItemMessageW(picker, 100, CB_GETCOUNT, 0, 0) == 2, "both saved drafts can be chosen after restart");
    SendDlgItemMessageW(picker, 100, CB_SETCURSEL, 1, 0);
    PostMessageW(picker, WM_COMMAND, IDOK, 0);
    editor = WaitForWindow(L"Kadr.Editor", nullptr, true);
    Check(editor != nullptr, "open the older recovered editor");
    wchar_t title[100]{};
    GetWindowTextW(editor, title, 100);
    Check(std::wstring(title).find(L"editable project") != std::wstring::npos,
          "restore the local project after restarting");
    SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
    Check(!IsWindow(editor) && GetFileAttributesW(draft.c_str()) == INVALID_FILE_ATTRIBUTES,
          "finishing the recovered editor clears the selected draft");
    Check(GetFileAttributesW(second.c_str()) != INVALID_FILE_ATTRIBUTES, "finishing one draft keeps the other one");
    PostMessageW(tray, WM_CLOSE, 0, 0);
    Reap();
    return 0;
}
