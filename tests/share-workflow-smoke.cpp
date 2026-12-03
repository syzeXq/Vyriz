#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#include "../src/resource.h"

namespace {
constexpr WPARAM HistoryHotkey = 340, ShareHotkey = 364;
constexpr wchar_t Link[] = L"https://basepic.com/test-id/screenshot.png";
HANDLE app = nullptr;
std::wstring profile, folder;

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

template<class Predicate>
bool WaitFor(Predicate ready) {
    const auto deadline = GetTickCount64() + 6500;
    do {
        if (ready()) return true;
        Sleep(25);
    } while (GetTickCount64() < deadline);
    return false;
}

HWND Await(const wchar_t* cls, const wchar_t* title = nullptr, bool visible = true) {
    HWND window = nullptr;
    WaitFor([&] { window = FindWindowW(cls, title); return window && (!visible || IsWindowVisible(window)); });
    return window;
}

void Write(const std::wstring& path, const void* bytes, DWORD size, DWORD disposition = CREATE_ALWAYS) {
    const DWORD access = disposition == OPEN_EXISTING ? FILE_APPEND_DATA : GENERIC_WRITE;
    const auto file = CreateFileW(path.c_str(), access, 0, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool saved = file != INVALID_HANDLE_VALUE && WriteFile(file, bytes, size, &written, nullptr) && written == size;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    Check(saved, "write isolated test fixture");
}

void Bitmap(const wchar_t* filename, int w, int h, std::uint32_t pixel) {
    BITMAPFILEHEADER file{0x4d42, static_cast<DWORD>(sizeof(file) + sizeof(BITMAPINFOHEADER) + w * h * 4), 0, 0,
                        sizeof(file) + sizeof(BITMAPINFOHEADER)};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = w;
    info.biHeight = h;
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = w * h * 4;
    std::vector<std::uint32_t> pixels(std::size_t(w) * h, pixel);
    const auto path = folder + filename;
    Write(path, &file, sizeof(file));
    Write(path, &info, sizeof(info), OPEN_EXISTING);
    Write(path, pixels.data(), info.biSizeImage, OPEN_EXISTING);
}

void SeedLink(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA file{};
    Check(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file), "read fixture identity");
    const auto key = std::to_wstring(file.ftLastWriteTime.dwHighDateTime) + L"." +
        std::to_wstring(file.ftLastWriteTime.dwLowDateTime) + L"." + std::to_wstring(file.nFileSizeHigh) +
        L"." + std::to_wstring(file.nFileSizeLow) + L"|" + path;
    auto data = std::wstring(Link) + L"\t\ttest-id\ttest-delete-key\t" + key + L"\n";
    Write(profile + L"uploads.tsv", data.data(), static_cast<DWORD>(data.size() * sizeof(wchar_t)));
}

bool ClipboardText() {
    if (!OpenClipboard(nullptr)) return false;
    const auto data = GetClipboardData(CF_UNICODETEXT);
    auto value = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
    const bool match = value && std::wstring(value) == Link;
    if (value) GlobalUnlock(data);
    CloseClipboard();
    return match;
}

bool ClipboardPixel(int w, int h, int x, int y, std::uint32_t pixel) {
    if (!OpenClipboard(nullptr)) return false;
    const auto data = GetClipboardData(CF_DIB);
    const auto* header = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
    bool match = header && header->biWidth == w && header->biHeight == h && header->biBitCount == 32;
    if (match) {
        const auto* pixels = reinterpret_cast<const std::uint32_t*>(reinterpret_cast<const BYTE*>(header) + header->biSize);
        match = (pixels[std::size_t(h - y - 1) * w + x] & 0xffffffu) == pixel;
    }
    if (header) GlobalUnlock(data);
    CloseClipboard();
    return match;
}

HWND Start(const wchar_t* executable) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    Check(CreateProcessW(executable, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process),
          "launch packaged app");
    CloseHandle(process.hThread);
    app = process.hProcess;
    const auto tray = Await(L"Kadr.Tray", nullptr, false);
    Check(tray != nullptr, "tray window exists");
    Sleep(250);
    return tray;
}

HWND History(HWND tray) {
    PostMessageW(tray, WM_HOTKEY, HistoryHotkey, 0);
    const auto history = Await(L"#32770", L"Capture history");
    Check(history && WaitFor([&] { return SendDlgItemMessageW(history, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0) == 3; }),
          "history scans all three fixtures");
    return history;
}

void Select(HWND history, const wchar_t* name) {
    const auto list = GetDlgItem(history, IDC_HISTORY_LIST);
    int selected = -1;
    for (int row = 0; row < 3; ++row) {
        wchar_t title[256]{};
        SendMessageW(list, LB_GETTEXT, row, reinterpret_cast<LPARAM>(title));
        if (std::wstring(title).find(name) != std::wstring::npos) selected = row;
    }
    Check(selected >= 0, "find named capture row");
    SendMessageW(list, LB_SETSEL, FALSE, -1);
    SendMessageW(list, LB_SETSEL, TRUE, selected);
    SendMessageW(list, LB_SETCARETINDEX, selected, 0);
    SendMessageW(history, WM_COMMAND, MAKEWPARAM(IDC_HISTORY_LIST, LBN_SELCHANGE), 0);
}

void Stop(HWND tray) {
    PostMessageW(tray, WM_CLOSE, 0, 0);
    Check(WaitForSingleObject(app, 5000) == WAIT_OBJECT_0, "app exits");
    CloseHandle(app);
    app = nullptr;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "locate isolated test profile");
    profile = std::wstring(local) + L"\\Kadr\\";
    CoTaskMemFree(local);
    folder = std::wstring(argv[2]) + L"\\";
    CreateDirectoryW(profile.c_str(), nullptr);
    CreateDirectoryW(folder.c_str(), nullptr);
    const auto settings = std::wstring(L"\ufeff[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nUpdateCheck=0\r\n") +
        L"Save=0\r\nCopy=1\r\nShareWithPreview=1\r\nHistory=Ctrl+Alt+F11\r\nFolder=" + folder + L"\r\n";
    Write(profile + L"settings.ini", settings.data(), static_cast<DWORD>(settings.size() * sizeof(wchar_t)));
    Bitmap(L"a.bmp", 32, 18, 0xff0000u);
    Bitmap(L"b.bmp", 24, 22, 0x00ff00u);
    Bitmap(L"c.bmp", 12, 13, 0x0000ffu);
    SeedLink(folder + L"a.bmp");

    auto tray = Start(argv[1]);
    PostMessageW(tray, WM_HOTKEY, ShareHotkey, 0);
    auto editor = Await(L"Kadr.Editor");
    Check(editor != nullptr, "share shortcut starts region selection");
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(100, 300));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(219, 379));
    SendMessageW(editor, WM_LBUTTONUP, 0, MAKELPARAM(219, 379));
    editor = Await(L"Kadr.Editor", L"Vyriz — share preview");
    Check(editor != nullptr, "selection opens an editable preview before any upload");
    SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
    Check(IsWindow(editor), "plain Enter cannot publish the preview");
    SendMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Check(WaitFor([&] { return !FindWindowW(L"Kadr.Editor", nullptr); }), "Escape closes preview");

    auto history = History(tray);
    Select(history, L"a.bmp");
    Check(IsWindowEnabled(GetDlgItem(history, IDC_HISTORY_LINK)) &&
          !IsWindowEnabled(GetDlgItem(history, IDC_HISTORY_SHARE)), "saved link replaces the duplicate upload action");
    SendMessageW(history, WM_COMMAND, IDC_HISTORY_LINK, 0);
    Check(IsWindow(history) && WaitFor(ClipboardText), "copy the stored link without closing history");
    SendMessageW(history, WM_COMMAND, IDC_HISTORY_COPY, 0);
    Check(IsWindow(history) && WaitFor([] { return ClipboardPixel(32, 18, 1, 1, 0xff0000u); }),
          "copy the screenshot pixels without closing history");
    Select(history, L"b.bmp");
    Check(!IsWindowEnabled(GetDlgItem(history, IDC_HISTORY_LINK)) &&
          IsWindowEnabled(GetDlgItem(history, IDC_HISTORY_SHARE)), "an unshared capture has the share action");

    const auto list = GetDlgItem(history, IDC_HISTORY_LIST);
    SendMessageW(list, LB_SETSEL, TRUE, -1);
    SendMessageW(history, WM_COMMAND, MAKEWPARAM(IDC_HISTORY_LIST, LBN_SELCHANGE), 0);
    PostMessageW(history, WM_COMMAND, IDC_HISTORY_COMBINE, 0);
    const auto order = Await(L"#32770", L"Combine captures");
    Check(order && SendDlgItemMessageW(order, IDC_COMBINE_ORDER, LB_GETCOUNT, 0, 0) == 3,
          "compose a layout from the selected images");
    const auto orderList = GetDlgItem(order, IDC_COMBINE_ORDER);
    wchar_t middle[64]{};
    SendMessageW(orderList, LB_GETTEXT, 1, reinterpret_cast<LPARAM>(middle));
    SendMessageW(orderList, LB_SETCURSEL, 1, 0);
    SendMessageW(order, WM_COMMAND, IDC_COMBINE_UP, 0);
    wchar_t first[64]{};
    SendMessageW(orderList, LB_GETTEXT, 0, reinterpret_cast<LPARAM>(first));
    Check(std::wstring(middle) == first, "move a capture to the first position");
    wchar_t second[64]{}, third[64]{};
    SendMessageW(orderList, LB_GETTEXT, 1, reinterpret_cast<LPARAM>(second));
    SendMessageW(orderList, LB_GETTEXT, 2, reinterpret_cast<LPARAM>(third));
    SendDlgItemMessageW(order, IDC_COMBINE_LAYOUT, CB_SETCURSEL, 2, 0);
    PostMessageW(order, WM_COMMAND, IDOK, 0);
    editor = Await(L"Kadr.Editor", L"Vyriz — combined capture");
    Check(editor != nullptr, "combined grid opens as one editable image");
    SendMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
    const auto color = std::wstring(first) == L"a.bmp" ? 0xff0000u : std::wstring(first) == L"b.bmp" ? 0x00ff00u : 0x0000ffu;
    auto size = [](wchar_t name) { return name == L'a' ? SIZE{32, 18} : name == L'b' ? SIZE{24, 22} : SIZE{12, 13}; };
    const auto left = size(first[0]), right = size(second[0]), bottom = size(third[0]);
    const int column = (left.cx > bottom.cx ? left.cx : bottom.cx);
    const int top = (left.cy > right.cy ? left.cy : right.cy);
    const int width = column + right.cx, height = top + bottom.cy;
    Check(WaitFor([&] {
        return ClipboardPixel(width, height, 0, 0, color) &&
               ClipboardPixel(width, height, width - 1, height - 1, 0xffffffu);
    }), "grid copies full-resolution pixels and leaves blank cells white");
    const auto changed = CreateFileW((folder + L"a.bmp").c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    FILETIME modified{};
    GetSystemTimeAsFileTime(&modified);
    modified.dwHighDateTime -= 1;
    Check(changed != INVALID_HANDLE_VALUE && SetFileTime(changed, nullptr, nullptr, &modified),
          "change the saved file identity");
    CloseHandle(changed);
    history = History(tray);
    Select(history, L"a.bmp");
    Check(!IsWindowEnabled(GetDlgItem(history, IDC_HISTORY_LINK)) &&
          IsWindowEnabled(GetDlgItem(history, IDC_HISTORY_SHARE)), "a changed file never reuses its old link");
    PostMessageW(history, WM_COMMAND, IDC_HISTORY_SHARE, 0);
    const auto consent = Await(L"#32770", L"Vyriz");
    Check(consent != nullptr, "sharing a saved file asks for confirmation");
    PostMessageW(consent, WM_COMMAND, IDCANCEL, 0);
    Check(WaitFor([&] { return !IsWindow(consent); }), "cancel the saved-file upload");
    Stop(tray);
    return 0;
}
