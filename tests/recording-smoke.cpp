#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <shellapi.h>
#include <oleacc.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>
#include <commdlg.h>
#include <commctrl.h>
#include <dlgs.h>
#include "../src/resource.h"
#include "../src/updater.h"

namespace {
constexpr wchar_t SettingsCaption[] = L"Settings · Vyriz " VYRIZ_CURRENT_VERSION;
HANDLE appProcess = nullptr, limitsJob = nullptr;
std::wstring configFile, previousConfig, historyFile, previousHistory;

bool RestoreFile(const std::wstring& path, const std::wstring& backup) {
    if (path.empty()) return true;
    if (!backup.empty()) return MoveFileExW(backup.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    return DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool RestoreSettings() {
    const bool index = RestoreFile(historyFile, previousHistory);
    return RestoreFile(configFile, previousConfig) && index;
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
void Shortcut(HWND owner, WORD key) {
    SetForegroundWindow(owner);
    INPUT keys[4]{};
    for (auto& event : keys) event.type = INPUT_KEYBOARD;
    keys[0].ki.wVk = keys[3].ki.wVk = VK_CONTROL;
    keys[1].ki.wVk = keys[2].ki.wVk = key;
    keys[2].ki.dwFlags = keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
    Check(SendInput(4, keys, sizeof(INPUT)) == 4, "key combination delivered");
    Pump(120);
}

std::wstring ControlText(HWND owner, int id) {
    wchar_t text[320]{};
    SendMessageW(GetDlgItem(owner, id), WM_GETTEXT, 320, reinterpret_cast<LPARAM>(text));
    return text;
}

COLORREF VisiblePixel(HWND window, int x, int y) {
    Pump(120);
    const auto canvas = GetDC(window);
    const auto color = GetPixel(canvas, x, y);
    ReleaseDC(window, canvas);
    return color;
}

bool ClipboardRegion(int width, int height, int x = -1, int y = -1, DWORD color = 0) {
    if (!OpenClipboard(nullptr)) return false;
    HGLOBAL data = GetClipboardData(CF_DIB);
    const auto* header = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
    bool matches = header && header->biWidth == width && header->biHeight == height && header->biBitCount == 32;
    if (matches && x >= 0 && y >= 0) {
        const auto* pixels = reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(header) + header->biSize);
        matches = (pixels[std::size_t(height - 1 - y) * width + x] & 0xffffff) == color;
    }
    if (header) GlobalUnlock(data);
    CloseClipboard();
    return matches;
}

void CreatePicture(const std::wstring& file, int width, int height) {
    FILE* output = _wfopen(file.c_str(), L"wb");
    Check(output != nullptr, "test image can be written");
    BITMAPFILEHEADER bmp{};
    bmp.bfType = 0x4d42;
    bmp.bfOffBits = sizeof(bmp) + sizeof(BITMAPINFOHEADER);
    bmp.bfSize = bmp.bfOffBits + width * height * 4;
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = height;
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::vector<DWORD> row(width, 0xffc2e4fa), horizontal(width, 0xffc1a327);
    std::fill(row.begin() + 300, row.begin() + 320, 0xff2873a5);
    fwrite(&bmp, sizeof(bmp), 1, output);
    fwrite(&info, sizeof(info), 1, output);
    for (int y = height - 1; y >= 0; --y) {
        const auto& pixels = y >= 400 && y < 420 ? horizontal : row;
        fwrite(pixels.data(), 4, pixels.size(), output);
    }
    Check(fclose(output) == 0, "2200×1400 picture created");
}

BOOL CALLBACK FindFileEdit(HWND child, LPARAM data) {
    wchar_t className[16]{};
    GetClassNameW(child, className, 16);
    if (wcscmp(className, L"Edit") || !IsWindowVisible(child)) return TRUE;
    *reinterpret_cast<HWND*>(data) = child;
    return FALSE;
}

void EnterFilePath(HWND tray, const std::wstring& file) {
    HWND window = nullptr;
    const auto deadline = GetTickCount64() + 8000;
    while (!window && GetTickCount64() < deadline) {
        for (HWND dialog = nullptr; (dialog = FindWindowExW(nullptr, dialog, L"#32770", nullptr));) {
            if (GetWindow(dialog, GW_OWNER) == tray && IsWindowVisible(dialog)) { window = dialog; break; }
        }
        Pump(30);
    }
    Check(window != nullptr, "file picker opens");
    HWND edit = nullptr;
    for (int i = 0; i < 40 && !edit; ++i) {
        edit = GetDlgItem(window, edt1);
        if (!edit) EnumChildWindows(window, FindFileEdit, reinterpret_cast<LPARAM>(&edit));
        if (!edit) Pump(30);
    }
    Check(edit != nullptr, "filename control found");
    SendMessageW(edit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(file.c_str()));
    PostMessageW(window, WM_COMMAND, IDOK, 0);
}

void OpenPictureDialog(HWND tray, const std::wstring& file) {
    PostMessageW(tray, WM_HOTKEY, 268, 0);
    EnterFilePath(tray, file);
}

void TestEditor(HWND tray, const std::wstring& folder, const std::wstring& config) {
    constexpr int width = 2200, height = 1400;
    const auto file = folder + L"\\canvas.bmp";
    CreatePicture(file, width, height);
    OpenPictureDialog(tray, file);
    const auto editor = Await(L"Kadr.Editor", L"Vyriz — canvas.bmp");
    Check(editor != nullptr && (GetWindowLongPtrW(editor, GWL_STYLE) & WS_THICKFRAME),
          "ordinary BMP opens as a resizable canvas with its filename");
    Check(VisiblePixel(editor, 310, 350) == RGB(0xc2, 0xe4, 0xfa),
          "large picture fits the editor window by default");
    Shortcut(editor, '0');
    SendMessageW(editor, WM_HSCROLL, SB_TOP, 0);
    SendMessageW(editor, WM_VSCROLL, SB_TOP, 0);
    Check(VisiblePixel(editor, 310, 350) == RGB(0x28, 0x73, 0xa5),
          "Ctrl+0 gives original pixel scale");
    POINT origin{};
    ClientToScreen(editor, &origin);
    SendMessageW(editor, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, WHEEL_DELTA), MAKELPARAM(origin.x, origin.y));
    Check(VisiblePixel(editor, 388, 350) == RGB(0x28, 0x73, 0xa5), "Ctrl+wheel zooms from 100% to 125%");
    SendMessageW(editor, WM_MBUTTONDOWN, MK_MBUTTON, MAKELPARAM(420,420));
    SendMessageW(editor, WM_MOUSEMOVE, MK_MBUTTON, MAKELPARAM(220,270));
    SendMessageW(editor, WM_MBUTTONUP, 0, MAKELPARAM(220,270));
    Check(VisiblePixel(editor, 188, 280) == RGB(0x28, 0x73, 0xa5) &&
          VisiblePixel(editor, 250, 362) == RGB(0xc1, 0xa3, 0x27), "middle drag pans both axes");
    Drag(editor, false, {200,300}, {400,300});
    Shortcut(editor, 'C');
    Check(ClipboardRegion(width, height, 350, 360, 0xff4840),
          "drawing while zoomed and panned writes the matching original image pixel");
    Check(ClipboardRegion(width, height, 50, 100, 0xc2e4fa),
          "copy preserves full resolution and original background pixels");
    Shortcut(editor, 'F');
    Check(VisiblePixel(editor, 310, 350) == RGB(0xc2, 0xe4, 0xfa), "Ctrl+F restores the fit");
    PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(200);
    Check(!IsWindow(editor), "image editor closes");

    PostMessageW(tray, WM_HOTKEY, 220, 0);
    auto exact = Await(nullptr, L"Exact region…");
    Check(exact != nullptr, "precise coordinate dialog opens");
    for (int tries = 0; tries < 30 && !GetDlgItem(exact, 106); ++tries) Pump(30);
    for (const auto& field : {std::pair{100, L"160"}, {101, L"240"}, {102, L"90"}, {103, L"100"}}) {
        const auto input = GetDlgItem(exact, field.first);
        const auto changed = input && SendMessageW(input, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(field.second));
        const auto value = ControlText(exact, field.first);
        if (!changed || value != field.second)
            std::wprintf(L"Field %d, control %p, changed %d, value [%ls] expected [%ls]\n",
                         field.first, input, changed, value.c_str(), field.second);
        Check(changed && value == field.second, "exact coordinate field set");
    }
    Check(SendDlgItemMessageW(exact, 104, CB_SETCURSEL, 4, 0) == 4, "square preset selected");
    SendDlgItemMessageW(exact, 105, CB_SETCURSEL, 1, 0);
    SendMessageW(GetDlgItem(exact, 106), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"Test & region"));
    PostMessageW(exact, WM_COMMAND, IDOK, 0);
    auto preview = Await(L"Kadr.Editor", nullptr);
    Check(preview != nullptr, "exact region has a preview before capture");
    Pump(180);
    SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
    PostMessageW(preview, WM_KEYDOWN, VK_RETURN, 0);
    for (int tries = 0; tries < 30 && !ClipboardRegion(90, 90); ++tries) Pump(55);
    if (!ClipboardRegion(90, 90) && OpenClipboard(nullptr)) {
        const auto data = GetClipboardData(CF_DIB);
        const auto* bitmap = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
        if (bitmap) {
            std::printf("Actual clipboard dimensions %ld by %ld\n", bitmap->biWidth, bitmap->biHeight);
            GlobalUnlock(data);
        }
        CloseClipboard();
    }
    Check(ClipboardRegion(90, 90), "square preset captures an exact 90×90 region");
    wchar_t coords[96]{};
    GetPrivateProfileStringW(L"Kadr", L"Region1Pixels", L"", coords, 96, config.c_str());
    Check(std::wstring(coords) == L"161,240,251,330", "arrow nudge and named region coordinates saved to disk");
    PostMessageW(tray, WM_HOTKEY, 232, 0);
    Pump(450);
    Check(ClipboardRegion(90, 90) && !FindWindowW(L"Kadr.Editor", nullptr),
          "saved region shortcut takes the same-sized capture directly");

    PostMessageW(tray, WM_APP + 3, 0, 0);
    const auto settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "settings dialog opens");
    PostMessageW(settings, WM_COMMAND, IDC_RECORD_SHORTCUT, 0);
    const auto recorder = Await(nullptr, L"Record shortcut…");
    Check(recorder != nullptr, "shortcut recorder opens");
    Shortcut(recorder, VK_F10);
    Check(ControlText(recorder, 101) == L"Ctrl+F10", "recorder receives a physical key combination");
    SendDlgItemMessageW(recorder, 102, CB_SETCURSEL, 1, 0);
    PostMessageW(recorder, WM_COMMAND, IDOK, 0);
    Pump(200);
    Check(ControlText(settings, IDC_INLINE) == L"Ctrl+Alt+F11, Ctrl+F10@2",
          "recorded binding is appended with the chosen profile");
    PostMessageW(settings, WM_COMMAND, IDOK, 0);
    Pump(360);
    wchar_t binding[128]{};
    GetPrivateProfileStringW(L"Kadr", L"Inline", L"", binding, 128, config.c_str());
    Check(std::wstring(binding) == L"Ctrl+Alt+F11, Ctrl+F10@2", "recorded binding persists");
    Shortcut(tray, VK_F10);
    const auto fromShortcut = Await(L"Kadr.Editor", nullptr, 4000);
    Check(fromShortcut != nullptr, "new global shortcut runs the capture action");
    PostMessageW(fromShortcut, WM_KEYDOWN, VK_ESCAPE, 0);
}

std::wstring MonthFolder(const std::wstring& root) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t month[16]{};
    std::swprintf(month, std::size(month), L"\\%04u\\%02u", now.wYear, now.wMonth);
    return root + month;
}

void PressMenuKey(WORD key) {
    INPUT events[2]{};
    for (auto& event : events) { event.type = INPUT_KEYBOARD; event.ki.wVk = key; }
    events[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, events, sizeof(INPUT));
    Pump(45);
}

struct PopupTarget {
    std::wstring title;
    RECT box{};
};

BOOL CALLBACK FindPopupTarget(HWND window, LPARAM data) {
    wchar_t type[16]{};
    GetClassNameW(window, type, std::size(type));
    if (wcscmp(type, L"#32768") != 0 || !IsWindowVisible(window)) return TRUE;
    auto& target = *reinterpret_cast<PopupTarget*>(data);
    MENUBARINFO info{};
    info.cbSize = sizeof(info);
    GetMenuBarInfo(window, OBJID_CLIENT, 0, &info);
    const auto menu = IsMenu(info.hMenu) ? info.hMenu : reinterpret_cast<HMENU>(SendMessageW(window, 0x01e1, 0, 0));
    if (IsMenu(menu)) {
        for (int i = 0; i < GetMenuItemCount(menu); ++i) {
            wchar_t name[260]{};
            GetMenuStringW(menu, i, name, std::size(name), MF_BYPOSITION);
            const std::wstring text = name;
            if (target.title == text.substr(0, text.find(L'\t')) &&
                GetMenuItemRect(window, menu, i, &target.box)) return FALSE;
        }
    }
    IAccessible* accessible = nullptr;
    if (FAILED(AccessibleObjectFromWindow(window, OBJID_CLIENT, IID_IAccessible,
                                          reinterpret_cast<void**>(&accessible)))) return TRUE;
    LONG count = 0;
    accessible->get_accChildCount(&count);
    for (LONG i = 1; i <= count; ++i) {
        VARIANT child{};
        child.vt = VT_I4;
        child.lVal = i;
        BSTR name = nullptr;
        if (FAILED(accessible->get_accName(child, &name)) || !name) continue;
        const bool matched = target.title == name;
        SysFreeString(name);
        if (!matched) continue;
        LONG x = 0, y = 0, width = 0, height = 0;
        if (SUCCEEDED(accessible->accLocation(&x, &y, &width, &height, child)) && width > 0 && height > 0) {
            target.box = {x, y, x + width, y + height};
            break;
        }
    }
    accessible->Release();
    return IsRectEmpty(&target.box);
}

void ChoosePopupItem(const std::wstring& title, WORD fallbackStart, WORD direction, int steps, WORD finish = VK_RETURN) {
    Check(Await(L"#32768", nullptr, 3500) != nullptr, "native popup menu opens");
    PopupTarget target{title};
    EnumWindows(FindPopupTarget, reinterpret_cast<LPARAM>(&target));
    if (!IsRectEmpty(&target.box)) {
        SetCursorPos((target.box.left + target.box.right) / 2, (target.box.top + target.box.bottom) / 2);
        Pump(120);
        INPUT mouse[2]{};
        for (auto& event : mouse) event.type = INPUT_MOUSE;
        mouse[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        mouse[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(2, mouse, sizeof(INPUT));
        Pump(220);
        return;
    }
    PressMenuKey(fallbackStart);
    for (int i = 0; i < steps; ++i) PressMenuKey(direction);
    PressMenuKey(finish);
    Pump(180);
}

void OpenTrayMenu(HWND tray) {
    SetCursorPos(260, 140);
    PostMessageW(tray, WM_APP + 1, 1, WM_RBUTTONUP);
}

void CheckTrayPalette(HWND tray, COLORREF expected) {
    OpenTrayMenu(tray);
    const auto popup = Await(L"#32768", nullptr, 3500);
    Check(popup != nullptr, "compact tray menu opens");
    Pump(140);
    RECT bounds{};
    GetWindowRect(popup, &bounds);
    Check(bounds.bottom - bounds.top < 390, "main tray menu fits into a short list");
    int matches = 0;
    const auto dc = GetDC(nullptr);
    for (int y = bounds.top + 8; y < bounds.bottom - 8; y += 4) {
        if (GetPixel(dc, bounds.left + 9, y) == expected) ++matches;
    }
    ReleaseDC(nullptr, dc);
    Check(matches >= 5, "menu background follows the selected appearance");
    PressMenuKey(VK_ESCAPE);
    Pump(180);
}

void CheckLegacyProject(HWND tray, const std::wstring& folder) {
    const auto legacy = folder + L"\\old-project.kadr";
    FILE* file = _wfopen(legacy.c_str(), L"wb");
    Check(file != nullptr, "legacy project fixture opens for writing");
    const char signature[]{'K', 'A', 'D', 'R', 4, 0, 0, 0};
    const DWORD header[]{0, 0, 0, 0, 0, 32, 32}; // Crop, layer count, width, height.
    std::vector<DWORD> pixels(32 * 32, 0xff2873a5);
    const bool written = std::fwrite(signature, sizeof(signature), 1, file) == 1 &&
        std::fwrite(header, sizeof(header), 1, file) == 1 &&
        std::fwrite(pixels.data(), sizeof(DWORD), pixels.size(), file) == pixels.size();
    Check(std::fclose(file) == 0 && written, "legacy project fixture written");
    OpenTrayMenu(tray);
    ChoosePopupItem(L"Tools", VK_HOME, VK_DOWN, 6, VK_RIGHT);
    ChoosePopupItem(L"Open editable project…", VK_HOME, VK_DOWN, 1);
    EnterFilePath(tray, legacy);
    const auto editor = Await(L"Kadr.Editor", L"Vyriz — editable project", 4500);
    Check(editor != nullptr, "Vyriz opens a .kadr project from the Tools submenu");
    if (OpenClipboard(nullptr)) { EmptyClipboard(); CloseClipboard(); }
    Shortcut(editor, 'C');
    Check(ClipboardRegion(32, 32, 20, 20, 0x2873a5), "legacy project preserves canvas dimensions and pixels");
    SendMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
}

void Test43(HWND tray, const std::wstring& folder, const std::wstring& config, HWND backdrop) {
    CheckTrayPalette(tray, RGB(23, 29, 38));
    const auto file = FirstVideo(MonthFolder(folder), L".png");
    Check(!file.empty(), "automatic file export creates year and month subfolders");
    const auto filename = file.substr(file.find_last_of(L'\\') + 1);
    Check(filename.rfind(L"Vyriz_", 0) == 0, "legacy default filename uses the new brand");
    PostMessageW(tray, WM_HOTKEY, 304, 0);
    auto editor = Await(L"Kadr.Editor", (L"Vyriz — " + filename).c_str(), 3500);
    Check(editor != nullptr, "last saved capture reopens in the editor");
    SendMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(200);

    for (const auto* command : {L"Copy path", L"Copy filename", L"Copy file"}) {
        OpenTrayMenu(tray);
        ChoosePopupItem(L"Recent captures…", VK_HOME, VK_DOWN, 5, VK_RIGHT);
        ChoosePopupItem(filename, VK_HOME, VK_DOWN, 0, VK_RIGHT);
        const int step = std::wcscmp(command, L"Copy path") == 0 ? 2
                       : std::wcscmp(command, L"Copy filename") == 0 ? 1 : 0;
        ChoosePopupItem(command, VK_END, VK_UP, step);
        Check(OpenClipboard(nullptr) != 0, "clipboard opens for the recent command");
        const bool isFile = std::wcscmp(command, L"Copy file") == 0;
        const auto data = GetClipboardData(isFile ? CF_HDROP : CF_UNICODETEXT);
        std::wstring content;
        if (isFile && data) {
            wchar_t path[MAX_PATH]{};
            if (DragQueryFileW(static_cast<HDROP>(data), 0xffffffff, nullptr, 0) == 1 &&
                DragQueryFileW(static_cast<HDROP>(data), 0, path, MAX_PATH))
                content = path;
        } else if (data) {
            if (const auto* text = static_cast<const wchar_t*>(GlobalLock(data))) {
                content = text;
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
        Check(content == (std::wcscmp(command, L"Copy filename") == 0 ? filename : file),
              "recent command copies the expected clipboard format and value");
    }

    PostMessageW(tray, WM_APP + 3, 0, 0);
    auto settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "settings are available for delayed copy-only capture");
    PostMessageW(settings, WM_COMMAND, IDC_ADVANCED, 0);
    const auto advanced = Await(nullptr, L"Advanced settings");
    Check(advanced != nullptr, "advanced capture settings open");
    Pump(200);
    Check(SendDlgItemMessageW(advanced, IDC_ADV_DATE_FOLDERS, CB_GETCURSEL, 0, 0) == 2,
          "dated folder option loads");
    SendDlgItemMessageW(advanced, IDC_ADV_KEEP_UNSAVED, BM_SETCHECK, BST_CHECKED, 0);
    Check(SendDlgItemMessageW(advanced, IDC_ADV_DELAY, CB_SETCURSEL, 1, 0) == 1, "two-second delay selected");
    SendMessageW(advanced, WM_COMMAND, IDOK, 0);
    SendDlgItemMessageW(settings, IDC_SAVE, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(settings, WM_COMMAND, IDOK, 0);
    Pump(200);
    Check(IsWindow(settings) && GetPrivateProfileIntW(L"Kadr", L"KeepUnsaved", 0, config.c_str()) == 1,
          "opt-in for unsaved captures persists");

    SetForegroundWindow(backdrop);
    PostMessageW(tray, WM_HOTKEY, 100, 0);
    auto countdown = Await(L"Static", L"Capture in 2 s", 1000);
    Check(countdown && IsWindowVisible(countdown) && GetForegroundWindow() == backdrop,
          "visible countdown leaves the foreground window active");
    OpenTrayMenu(tray);
    ChoosePopupItem(L"Cancel delayed capture", VK_HOME, VK_DOWN, 0);
    Pump(2050);
    Check(!IsWindow(countdown) && !FindWindowW(L"Kadr.Editor", nullptr), "tray cancellation prevents capture");

    SetForegroundWindow(backdrop);
    PostMessageW(tray, WM_HOTKEY, 100, 0);
    countdown = Await(L"Static", L"Capture in 2 s", 1000);
    Check(countdown != nullptr && Await(L"Static", L"Capture in 1 s", 1700) == countdown,
          "countdown updates once a second");
    editor = Await(L"Kadr.Editor", nullptr, 5000);
    if (!editor || IsWindow(countdown)) {
        wchar_t title[96]{};
        GetWindowTextW(GetForegroundWindow(), title, std::size(title));
        std::wprintf(L"Editor %p, countdown %p valid: %d, foreground [%ls]\n",
                     editor, countdown, IsWindow(countdown), title);
    }
    Check(editor && !Await(L"Static", L"Capture in 1 s", 25), "countdown disappears before the editor opens");
    Drag(editor, true, {160,260}, {330,390});
    Pump(250);
    Check(!IsWindow(editor) && ClipboardRegion(171, 131), "delayed copy-only capture completes");

    PostMessageW(tray, WM_HOTKEY, 304, 0);
    editor = Await(L"Kadr.Editor", L"Vyriz — last capture", 3500);
    Check(editor != nullptr, "opted-in unsaved capture reopens");
    if (OpenClipboard(nullptr)) { EmptyClipboard(); CloseClipboard(); }
    Shortcut(editor, 'C');
    Check(ClipboardRegion(171, 131, 95, 102, 0xffffff), "unsaved capture preserves its pixels");

    // Use a known source image for the original preview, grid and color sampling assertions.
    SendMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(200);
    const auto picture = folder + L"\\colors.bmp";
    CreatePicture(picture, 2200, 1400);
    OpenPictureDialog(tray, picture);
    editor = Await(L"Kadr.Editor", L"Vyriz — colors.bmp");
    Check(editor != nullptr, "color test image opens");
    Shortcut(editor, '0');
    SendMessageW(editor, WM_HSCROLL, SB_TOP, 0);
    SendMessageW(editor, WM_VSCROLL, SB_TOP, 0);

    SendMessageW(editor, WM_KEYDOWN, 'I', 0);
    Drag(editor, false, {310,350}, {310,350});
    Drag(editor, false, {175,310}, {200,310});
    Shortcut(editor, 'C');
    Check(ClipboardRegion(2200, 1400, 185, 310, 0x2873a5), "eyedropper samples the known source pixel");

    SetCursorPos(240, 160);
    PostMessageW(editor, WM_KEYDOWN, VK_F10, 0);
    ChoosePopupItem(L"Colors", VK_END, VK_UP, 1, VK_RIGHT); // Colors precedes Annotation style.
    ChoosePopupItem(L"Edit HEX color…", VK_HOME, VK_DOWN, 1);
    auto hex = Await(nullptr, L"Edit HEX color", 5000);
    Check(hex != nullptr && ControlText(hex, 100) == L"#2873A5", "HEX dialog opens with the sampled color");
    SendMessageW(GetDlgItem(hex, 100), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"#A102CC"));
    SendMessageW(hex, WM_COMMAND, IDOK, 0);
    Drag(editor, false, {175,330}, {200,330});
    Check(VisiblePixel(editor, 185, 330) == RGB(0xa1, 0x02, 0xcc), "hexadecimal input updates the pen color");
    SendMessageW(editor, WM_KEYDOWN, 'O', 0);
    Check(VisiblePixel(editor, 185, 330) == RGB(0xc2, 0xe4, 0xfa), "holding O shows original pixels");
    Shortcut(editor, 'C');
    Check(ClipboardRegion(2200, 1400, 185, 330, 0xa102cc), "copy during original preview exports the edits");
    SendMessageW(editor, WM_KEYUP, 'O', 0);
    Check(VisiblePixel(editor, 185, 330) == RGB(0xa1, 0x02, 0xcc), "releasing O restores the edited preview");

    SetCursorPos(240, 160);
    PostMessageW(editor, WM_KEYDOWN, VK_F10, 0);
    ChoosePopupItem(L"Colors", VK_END, VK_UP, 1, VK_RIGHT);
    ChoosePopupItem(L"#2873A5", VK_END, VK_UP, 0);
    Drag(editor, false, {175,350}, {200,350});
    Check(VisiblePixel(editor, 185, 350) == RGB(0x28, 0x73, 0xa5), "an earlier color is reusable from the menu");

    POINT origin{};
    ClientToScreen(editor, &origin);
    for (int i = 0; i < 6; ++i)
        SendMessageW(editor, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, WHEEL_DELTA), MAKELPARAM(origin.x, origin.y));
    const auto before = VisiblePixel(editor, 180, 300);
    Shortcut(editor, 'G');
    Check(VisiblePixel(editor, 180, 300) != before && VisiblePixel(editor, 180, 300) == RGB(112, 112, 112),
          "pixel grid is visible at 600 percent");
    Shortcut(editor, 'G');
    Check(VisiblePixel(editor, 180, 300) == before, "pixel grid is removed by the same shortcut");
    PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(200);
    PostMessageW(tray, WM_APP + 3, 0, 0);
    settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "Vyriz settings open again");
    Pump(140);
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_STYLE, 0);
    Check(SendDlgItemMessageW(settings, IDC_THEME, CB_SETCURSEL, 1, 0) == 1, "light theme selected");
    SendMessageW(settings, WM_COMMAND, IDOK, 0);
    Pump(200);
    Check(IsWindow(settings), "light theme applied without closing settings");
    SendMessageW(settings, WM_COMMAND, IDCANCEL, 0);
    CheckTrayPalette(tray, RGB(248, 251, 253));
    CheckLegacyProject(tray, folder);
    Pump(200);
    PostMessageW(tray, WM_APP + 3, 0, 0);
    settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "settings open for update preferences");
    PostMessageW(settings, WM_COMMAND, IDC_UPDATES_BUTTON, 0);
    auto updates = Await(nullptr, L"Update preferences", 5000);
    Check(updates != nullptr, "update preferences dialog opens");
    Pump(150);
    Check(SendDlgItemMessageW(updates, IDC_UPDATE_AUTO, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
          "automatic installation defaults to off");
    SendDlgItemMessageW(updates, IDC_UPDATE_NEWS, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(updates, WM_COMMAND, IDOK, 0);
    Pump(150);
    Check(GetPrivateProfileIntW(L"Kadr", L"UpdateNews", 1, config.c_str()) == 0,
          "What’s new can be disabled");
    SendMessageW(settings, WM_COMMAND, IDCANCEL, 0);

}


void PutClipboardImage(int width, int height, DWORD color) {
    const SIZE_T pixels = std::size_t(width) * height;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(BITMAPINFOHEADER) + pixels * sizeof(DWORD));
    auto* header = static_cast<BITMAPINFOHEADER*>(GlobalLock(memory));
    Check(header != nullptr, "clipboard pixel buffer allocated");
    header->biSize = sizeof(*header);
    header->biWidth = width;
    header->biHeight = height;
    header->biPlanes = 1;
    header->biBitCount = 32;
    std::fill_n(reinterpret_cast<DWORD*>(header + 1), pixels, color);
    GlobalUnlock(memory);
    const auto owner = FindWindowW(L"Kadr.SmokeBackdrop", nullptr);
    Check(owner && OpenClipboard(owner), "test clipboard opened");
    const bool placed = EmptyClipboard() && SetClipboardData(CF_DIB, memory);
    CloseClipboard();
    if (!placed) GlobalFree(memory);
    Check(placed, "test image on clipboard");
}

void CreateSolidPicture(const std::wstring& path, int width, int height, DWORD color) {
    FILE* file = _wfopen(path.c_str(), L"wb");
    Check(file != nullptr, "history fixture image opens for writing");
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = height;
    info.biPlanes = 1;
    info.biBitCount = 32;
    BITMAPFILEHEADER bmp{};
    bmp.bfType = 0x4d42;
    bmp.bfOffBits = sizeof(bmp) + sizeof(info);
    std::vector<DWORD> pixels(std::size_t(width) * height, color);
    bmp.bfSize = bmp.bfOffBits + DWORD(pixels.size() * sizeof(DWORD));
    const bool written = std::fwrite(&bmp, sizeof(bmp), 1, file) == 1 &&
        std::fwrite(&info, sizeof(info), 1, file) == 1 &&
        std::fwrite(pixels.data(), sizeof(DWORD), pixels.size(), file) == pixels.size();
    Check(std::fclose(file) == 0 && written, "history fixture image written");
}

class PictureDragSource : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** value) override {
        if (iid != IID_IUnknown && iid != IID_IDropSource) { *value = nullptr; return E_NOINTERFACE; }
        *value = static_cast<IDropSource*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references_); }
    ULONG STDMETHODCALLTYPE Release() override { return InterlockedDecrement(&references_); }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL esc, DWORD keys) override {
        if (esc) return DRAGDROP_S_CANCEL;
        return keys & MK_LBUTTON ? S_OK : DRAGDROP_S_DROP;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
private:
    LONG references_ = 1;
};

DWORD WINAPI MoveDropPointer(void* data) {
    const auto target = *static_cast<POINT*>(data);
    Sleep(180);
    SetCursorPos(target.x, target.y);
    Sleep(300);
    INPUT release{};
    release.type = INPUT_MOUSE;
    release.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(1, &release, sizeof(release));
    return 0;
}

void DropPicture(HWND window, const std::wstring& file, POINT point) {
    const auto ole = OleInitialize(nullptr);
    Check(SUCCEEDED(ole), "OLE drag source initialized");
    const auto absolute = ILCreateFromPathW(file.c_str());
    IShellFolder* folder = nullptr;
    PCUITEMID_CHILD child = nullptr;
    Check(absolute && SUCCEEDED(SHBindToParent(absolute, IID_IShellFolder,
          reinterpret_cast<void**>(&folder), &child)), "shell file identifier resolved");
    IDataObject* files = nullptr;
    Check(SUCCEEDED(folder->GetUIObjectOf(nullptr, 1, &child, IID_IDataObject, nullptr,
          reinterpret_cast<void**>(&files))), "shell file drag data created");
    folder->Release();
    ILFree(absolute);

    const auto origin = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"Static", nullptr,
        WS_POPUP | WS_VISIBLE, 1, 1, 24, 24, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(origin != nullptr && ClientToScreen(window, &point), "drag source and canvas positions ready");
    SetCursorPos(10, 10);
    INPUT press{};
    press.type = INPUT_MOUSE;
    press.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    Check(SendInput(1, &press, sizeof(press)) == 1, "drag started by mouse input");
    Pump(60);
    const auto move = CreateThread(nullptr, 0, MoveDropPointer, &point, 0, nullptr);
    Check(move != nullptr, "pointer movement scheduled");
    PictureDragSource source;
    DWORD effect = DROPEFFECT_NONE;
    const auto result = DoDragDrop(files, &source, DROPEFFECT_COPY, &effect);
    WaitForSingleObject(move, 3000);
    CloseHandle(move);
    DestroyWindow(origin);
    files->Release();
    OleUninitialize();
    Check(result == DRAGDROP_S_DROP && effect == DROPEFFECT_COPY, "shell dropped the image");
}

void Test46(HWND tray, const std::wstring& folder, const std::wstring& config) {
    const auto picture = folder + L"\\Searchable-Archive.bmp";
    const auto other = folder + L"\\Other-Archive.bmp";
    constexpr DWORD green = 0x0033ab55, blue = 0x0029549a;
    CreateSolidPicture(picture, 48, 48, green);
    CreateSolidPicture(other, 48, 48, blue);

    PutClipboardImage(620, 420, blue);
    PostMessageW(tray, WM_HOTKEY, 316, 0);
    auto editor = Await(L"Kadr.Editor", L"Vyriz — clipboard image");
    Check(editor != nullptr, "clipboard shortcut opens a new image document");
    Shortcut(editor, '0');
    SendMessageW(editor, WM_HSCROLL, SB_TOP, 0);
    SendMessageW(editor, WM_VSCROLL, SB_TOP, 0);
    Check((GetWindowLongPtrW(editor, GWL_EXSTYLE) & WS_EX_ACCEPTFILES) != 0, "editor accepts Explorer file drops");
    DropPicture(editor, picture, {410, 302});
    Pump(280);
    Shortcut(editor, 'C');
    Check(ClipboardRegion(620, 420, 410, 302, green), "dropped image became a layer at the canvas position");
    Shortcut(editor, 'Z');
    Shortcut(editor, 'C');
    Check(ClipboardRegion(620, 420, 410, 302, blue), "dropped layer can be undone without changing the canvas");
    PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(200);

    PostMessageW(tray, WM_HOTKEY, 328, 0);
    const auto drop = Await(nullptr, L"Open image", 4500);
    Check(drop && (GetWindowLongPtrW(drop, GWL_EXSTYLE) & WS_EX_ACCEPTFILES), "empty image drop window opens");
    DropPicture(drop, picture, {80, 70});
    editor = Await(L"Kadr.Editor", L"Vyriz — Searchable-Archive.bmp", 4500);
    Check(editor != nullptr, "dropping into the empty window opens the image as a canvas");
    PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(220);

    PostMessageW(tray, WM_HOTKEY, 340, 0);
    auto history = Await(nullptr, L"Capture history", 4500);
    Check(history != nullptr, "capture history opens");
    const auto count = [history] { return SendDlgItemMessageW(history, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0); };
    for (int i = 0; i < 25 && count() < 2; ++i) Pump(60);
    Check(count() >= 2, "history reads captures and image files in the configured folder");
    SendDlgItemMessageW(history, IDC_HISTORY_SEARCH, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"SEARCHABLE"));
    Check(count() == 1 && ControlText(history, IDC_HISTORY_PATH) == picture, "case-insensitive history search selects the correct file");
    SendMessageW(history, WM_COMMAND, IDC_HISTORY_PIN, 0);
    Check(ControlText(history, IDC_HISTORY_PIN) == L"Remove from favorites", "history item can be added to favorites");
    Check(GetFileAttributesW((config + L".history").c_str()) != INVALID_FILE_ATTRIBUTES, "favorite index was saved");
    SendDlgItemMessageW(history, IDC_HISTORY_SEARCH, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
    SendDlgItemMessageW(history, IDC_HISTORY_ONLY, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(history, WM_COMMAND, IDC_HISTORY_ONLY, 0);
    Check(count() == 1 && ControlText(history, IDC_HISTORY_PATH) == picture, "favorites-only filter selects the pinned capture");
    PostMessageW(history, WM_COMMAND, IDOK, 0);
    editor = Await(L"Kadr.Editor", L"Vyriz — Searchable-Archive.bmp", 4500);
    Check(editor != nullptr, "history opens the selected capture for editing");
    PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(200);

    PostMessageW(tray, WM_APP + 3, 0, 0);
    auto settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "settings open for tray customization");
    Pump(140);
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_STYLE, 0);
    PostMessageW(settings, WM_COMMAND, IDC_TRAY_COMMANDS, 0);
    const auto commands = Await(nullptr, L"Tray commands", 4500);
    Check(commands != nullptr, "tray commands dialog opens");
    Pump(160);
    Check(SendDlgItemMessageW(commands, 100, CB_SETCURSEL, 19, 0) == 19, "clipboard image selected for the first tray slot");
    SendMessageW(commands, WM_COMMAND, IDOK, 0);
    SendMessageW(settings, WM_COMMAND, IDOK, 0);
    Pump(200);
    wchar_t chosen[48]{};
    GetPrivateProfileStringW(L"Kadr", L"TrayCommand1", L"", chosen, 48, config.c_str());
    Check(std::wstring(chosen) == L"OpenClipboard", "custom tray command persists when settings are saved");
    SendMessageW(settings, WM_COMMAND, IDCANCEL, 0);
    PutClipboardImage(620, 420, blue);
    OpenTrayMenu(tray);
    ChoosePopupItem(L"Open clipboard image", VK_HOME, VK_DOWN, 0);
    editor = Await(L"Kadr.Editor", L"Vyriz — clipboard image", 4500);
    Check(editor != nullptr, "custom first tray action starts the assigned command");
    PostMessageW(editor, WM_KEYDOWN, VK_ESCAPE, 0);
}

void RightClick(HWND window, POINT point) {
    SendMessageW(window, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(point.x, point.y));
    SendMessageW(window, WM_RBUTTONUP, 0, MAKELPARAM(point.x, point.y));
}

HWND StartTestCapture(HWND tray) {
    PostMessageW(tray, WM_HOTKEY, 100, 0);
    const auto editor = Await(L"Kadr.Editor", nullptr, 4500);
    Check(editor != nullptr, "Print Screen opens the capture overlay");
    Pump(120);
    return editor;
}

POINT ToCanvas(POINT screen) {
    return {screen.x - GetSystemMetrics(SM_XVIRTUALSCREEN), screen.y - GetSystemMetrics(SM_YVIRTUALSCREEN)};
}

void Test47(HWND tray, const std::wstring& folder, const std::wstring& config) {
    PostMessageW(tray, WM_APP + 3, 0, 0);
    auto settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "redesigned settings are open");
    Pump(200);
    Check(IsWindowVisible(settings) != 0, "settings are visible on the desktop");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_HOTKEYS, 0);
    Check(IsWindowVisible(GetDlgItem(settings, IDC_LENS_HOTKEY)) &&
          ControlText(settings, IDC_LENS_HOTKEY) == L"Ctrl+Alt+G", "Lens hotkey is shown with its default");
    SendDlgItemMessageW(settings, IDC_LENS_HOTKEY, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"Ctrl+Alt+L"));
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_IMAGE, 0);
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_HOTKEYS, 0);
    Check(ControlText(settings, IDC_LENS_HOTKEY) == L"Ctrl+Alt+L",
          "editing a shortcut survives switching between settings sections");
    SendMessageW(settings, WM_COMMAND, IDOK, 0);
    wchar_t lensKey[48]{};
    GetPrivateProfileStringW(L"Kadr", L"Lens", L"", lensKey, std::size(lensKey), config.c_str());
    Check(std::wstring(lensKey) == L"Ctrl+Alt+L" && IsWindow(settings), "Lens hotkey persists and saving keeps settings open");
    SendDlgItemMessageW(settings, IDC_SETTINGS_AUTOSAVE, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_CAPTURE, 0);
    Check(GetPrivateProfileIntW(L"Kadr", L"AutosaveSettings", 0, config.c_str()) == 1,
          "autosave commits changes as the user leaves a section");

    const HWND upload = GetDlgItem(settings, IDC_PAGE_UPLOAD);
    Check(IsWindowVisible(upload), "Upload navigation is visible in the real settings dialog");
    SendMessageW(upload, BM_CLICK, 0, 0);
    Check(IsWindowVisible(GetDlgItem(settings, IDC_UPLOAD)) &&
          IsDlgButtonChecked(settings, IDC_UPLOAD) == BST_UNCHECKED, "Upload opens by mouse and starts disabled");
    Check(IsWindowVisible(GetDlgItem(settings, IDC_UPLOAD_PROVIDER)) &&
          SendDlgItemMessageW(settings, IDC_UPLOAD_PROVIDER, CB_GETCOUNT, 0, 0) == 2 &&
          SendDlgItemMessageW(settings, IDC_UPLOAD_PROVIDER, CB_GETCURSEL, 0, 0) == 0,
          "Upload shows two hosts with BasePic selected by default");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_CAPTURE, 0);
    RECT bounds{};
    GetWindowRect(settings, &bounds);
    const POINT origin = ToCanvas({bounds.left + 230, bounds.top + 165});
    auto editor = StartTestCapture(tray);
    Drag(editor, true, origin, {origin.x + 79, origin.y + 52});
    Pump(220);
    Check(ClipboardRegion(80, 53) && IsWindowVisible(settings),
          "capture succeeds while the settings window stays open");

    SendMessageW(settings, WM_COMMAND, IDC_PAGE_FONTS, 0);
    Pump(120);
    Check(IsWindowVisible(GetDlgItem(settings, IDC_SETTINGS_FONT_FILE)) &&
          IsWindowVisible(GetDlgItem(settings, IDC_TRAY_FONT_FILE)) &&
          !IsWindowVisible(GetDlgItem(settings, IDC_COPY)), "sidebar switches to separate settings and tray font controls");
    const auto firstFont = ControlText(settings, IDC_SETTINGS_FONT_FACE);
    wchar_t windows[MAX_PATH]{};
    Check(GetWindowsDirectoryW(windows, std::size(windows)) > 0, "Windows fonts directory available");
    std::wstring font;
    for (const auto* name : {L"consola.ttf", L"cour.ttf", L"arial.ttf", L"tahoma.ttf"}) {
        font = std::wstring(windows) + L"\\Fonts\\" + name;
        if (GetFileAttributesW(font.c_str()) != INVALID_FILE_ATTRIBUTES) break;
    }
    Check(GetFileAttributesW(font.c_str()) != INVALID_FILE_ATTRIBUTES, "installed TrueType file exists");
    const auto fixture = folder + L"\\chosen-test-font.ttf";
    Check(CopyFileW(font.c_str(), fixture.c_str(), TRUE) != 0, "local font fixture available outside Windows Fonts");
    font = fixture;
    PostMessageW(settings, WM_COMMAND, IDC_SETTINGS_FONT_FILE, 0);
    EnterFilePath(settings, font);
    for (int i = 0; i < 35 && ControlText(settings, IDC_SETTINGS_FONT_FACE) == firstFont; ++i)
        Pump(70);
    Check(ControlText(settings, IDC_SETTINGS_FONT_FACE) != firstFont,
          "settings font applies live after choosing a file");
    const auto firstTrayFont = ControlText(settings, IDC_TRAY_FONT_FACE);
    PostMessageW(settings, WM_COMMAND, IDC_TRAY_FONT_FILE, 0);
    EnterFilePath(settings, font);
    for (int i = 0; i < 90 && ControlText(settings, IDC_TRAY_FONT_FACE) == firstTrayFont; ++i)
        Pump(70);
    Check(ControlText(settings, IDC_TRAY_FONT_FACE) != firstTrayFont, "tray font picker completes before saving");
    SendMessageW(settings, WM_COMMAND, IDOK, 0);
    Check(IsWindow(settings) && ControlText(settings, IDC_SETTINGS_STATUS) == L"Settings saved",
          "saving settings leaves the dialog open and confirms the save");
    SendMessageW(settings, WM_COMMAND, IDCANCEL, 0);
    wchar_t value[MAX_PATH]{};
    GetPrivateProfileStringW(L"Kadr", L"SettingsFontFile", L"", value, std::size(value), config.c_str());
    Check(std::wstring(value) == font, "settings font choice is saved");
    GetPrivateProfileStringW(L"Kadr", L"TrayFontFile", L"", value, std::size(value), config.c_str());
    Check(std::wstring(value) == font, "tray font choice is saved independently");

    const auto instance = GetModuleHandleW(nullptr);
    HWND target = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP | WS_VISIBLE | SS_WHITERECT,
                                  180, 285, 330, 220, nullptr, nullptr, instance, nullptr);
    HWND control = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_WHITERECT,
                                   65, 50, 133, 70, target, nullptr, instance, nullptr);
    Check(target && control, "native window and child control created");
    SetForegroundWindow(target);
    UpdateWindow(target);
    UpdateWindow(control);
    Pump(190);
    RECT native{};
    GetWindowRect(control, &native);
    POINT corner = ToCanvas({native.left, native.top});
    const POINT inside{corner.x + 54, corner.y + 29};
    SetCursorPos(native.left + 54, native.top + 29);
    editor = StartTestCapture(tray);
    SendMessageW(editor, WM_MOUSEMOVE, 0, MAKELPARAM(inside.x, inside.y));
    Check(VisiblePixel(editor, corner.x + 3, corner.y) == RGB(255, 0, 0) &&
          VisiblePixel(editor, corner.x + 9, corner.y) == RGB(0, 0, 255),
          "custom outline is dashed");
    const auto tinted = VisiblePixel(editor, inside.x, inside.y);
    Check(GetGValue(tinted) > GetRValue(tinted) && GetRValue(tinted) > 0,
          "custom green fill is translucent");
    RightClick(editor, inside);
    Pump(200);
    Check(!IsWindow(editor) && ClipboardRegion(133, 70, 54, 29, 0xffffff),
          "one right-click captures the exact child control without overlay pixels");

    editor = StartTestCapture(tray);
    const POINT dragStart{corner.x + 12, corner.y + 12};
    const POINT dragEnd{dragStart.x + 80, dragStart.y + 40};
    SendMessageW(editor, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(dragStart.x, dragStart.y));
    SendMessageW(editor, WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(dragEnd.x, dragEnd.y));
    Check(VisiblePixel(editor, dragStart.x + 3, dragStart.y) == RGB(255, 0, 0) &&
          VisiblePixel(editor, dragStart.x + 9, dragStart.y) == RGB(0, 0, 255),
          "manual selection uses the same dashed outline");
    SendMessageW(editor, WM_RBUTTONUP, 0, MAKELPARAM(dragEnd.x, dragEnd.y));
    Pump(200);
    Check(ClipboardRegion(81, 41, 40, 20, 0xffffff), "manual selection guide stays out of the captured image");

    PostMessageW(tray, WM_APP + 3, 0, 0);
    settings = Await(nullptr, SettingsCaption);
    Check(settings != nullptr, "settings reopened to disable the highlight");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_STYLE, 0);
    Pump(120);
    Check(SendDlgItemMessageW(settings, IDC_PALETTE_PRESET, CB_GETCOUNT, 0, 0) >= 21,
          "appearance offers a large palette collection");
    const auto choosePalette = [&](int index) {
        Check(SendDlgItemMessageW(settings, IDC_PALETTE_PRESET, CB_SETCURSEL, index, 0) == index,
              "palette selected");
        SendMessageW(settings, WM_COMMAND, MAKEWPARAM(IDC_PALETTE_PRESET, CBN_SELCHANGE), 0);
    };
    choosePalette(2);
    Check(ControlText(settings, IDC_PANEL_COLOR) == L"Panel #F5F5F2",
          "Minimal instantly previews its light surface");
    choosePalette(1);
    Check(ControlText(settings, IDC_PANEL_COLOR) == L"Panel #000000" &&
          ControlText(settings, IDC_ACCENT) == L"Accent #FFFFFF",
          "black-and-white palette uses a pure black surface and white accent");
    SendMessageW(settings, WM_COMMAND, IDC_PAGE_HIGHLIGHT, 0);
    Pump(120);
    SendDlgItemMessageW(settings, IDC_HIGHLIGHT_FILL_OPACITY, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"27"));
    SendDlgItemMessageW(settings, IDC_HIGHLIGHT_ENABLED, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(settings, WM_COMMAND, IDC_HIGHLIGHT_ENABLED, 0);
    SendMessageW(settings, WM_COMMAND, IDOK, 0);
    Pump(230);
    Check(GetPrivateProfileIntW(L"Kadr", L"CaptureHighlight", 1, config.c_str()) == 0 &&
          GetPrivateProfileIntW(L"Kadr", L"HighlightFillOpacity", 0, config.c_str()) == 27,
          "highlight switch and opacity persist");
    Check(GetPrivateProfileIntW(L"Kadr", L"PanelColor", 1, config.c_str()) == 0 &&
          GetPrivateProfileIntW(L"Kadr", L"Accent", 0, config.c_str()) == 0xffffff,
          "chosen palette is saved");
    SendMessageW(settings, WM_COMMAND, IDCANCEL, 0);
    CheckTrayPalette(tray, RGB(0, 0, 0));

    editor = StartTestCapture(tray);
    RightClick(editor, inside);
    Pump(170);
    Check(IsWindow(editor), "a right-click no longer snaps when the highlight is disabled");
    Drag(editor, true, inside, {inside.x + 32, inside.y + 22});
    Pump(170);
    Check(!IsWindow(editor) && ClipboardRegion(33, 23), "manual right-drag still captures a custom region");
    DestroyWindow(target);
}

LRESULT CALLBACK OcrBackdrop(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message != WM_PAINT) return DefWindowProcW(window, message, wparam, lparam);
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(window, &paint);
    FillRect(dc, &paint.rcPaint, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    HFONT font = CreateFontW(-34, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    const auto old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0, 0, 0));
    int y = 238;
    for (const auto* line : {L"CHECK 7029", L"owner@example.org", L"+1 (202) 555-0104", L"198.51.100.17"}) {
        TextOutW(dc, 175, y, line, int(wcslen(line)));
        y += 46;
    }
    SelectObject(dc, old);
    DeleteObject(font);
    EndPaint(window, &paint);
    return 0;
}

bool WaitForReview(HWND dialog) {
    const auto deadline = GetTickCount64() + 25000;
    while (IsWindow(dialog) && GetTickCount64() < deadline) {
        if (ControlText(dialog, IDC_OCR_STATUS).find(L"Recognized language") == 0) return true;
        Pump(80);
    }
    std::wprintf(L"OCR review status: %ls\n", ControlText(dialog, IDC_OCR_STATUS).c_str());
    return false;
}

std::wstring ClipboardText() {
    if (!OpenClipboard(nullptr)) return {};
    HGLOBAL data = GetClipboardData(CF_UNICODETEXT);
    const auto* text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
    auto value = text ? std::wstring(text) : L"";
    if (text) GlobalUnlock(data);
    CloseClipboard();
    return value;
}

bool RedactionRows() {
    if (!OpenClipboard(nullptr)) return false;
    HGLOBAL data = GetClipboardData(CF_DIB);
    const auto* bmp = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
    bool ok = false;
    if (bmp && bmp->biBitCount == 32 && bmp->biWidth == 484 && bmp->biHeight == 240) {
        const auto* pixels = reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(bmp) + bmp->biSize);
        const auto longestRun = [&](int first, int limit) {
            int longest = 0;
            for (int y = first; y < limit; ++y) {
                const auto* row = pixels + std::size_t(bmp->biHeight - 1 - y) * bmp->biWidth;
                int run = 0;
                for (int x = 0; x < bmp->biWidth; ++x) {
                    run = (row[x] & 0xffffff) == 0 ? run + 1 : 0;
                    longest = std::max(longest, run);
                }
            }
            return longest;
        };
        ok = longestRun(65, 116) >= 100 && longestRun(116, 162) < 50 && longestRun(162, 208) < 50;
    }
    if (bmp) GlobalUnlock(data);
    CloseClipboard();
    return ok;
}

HWND WaitOwnedPicker(HWND owner) {
    const auto deadline = GetTickCount64() + 8000;
    do {
        for (HWND dialog = nullptr; (dialog = FindWindowExW(nullptr, dialog, L"#32770", nullptr));) {
            if (GetWindow(dialog, GW_OWNER) == owner && IsWindowVisible(dialog)) return dialog;
        }
        Pump(30);
    } while (GetTickCount64() < deadline);
    return nullptr;
}

void TestOcr(HWND tray, const std::wstring& folder, const std::wstring& config, SIZE desktop) {
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = OcrBackdrop;
    type.lpszClassName = L"Kadr.OcrTestBackdrop";
    RegisterClassW(&type);
    const auto backdrop = CreateWindowExW(WS_EX_TOPMOST, type.lpszClassName, L"OCR test image", WS_POPUP | WS_VISIBLE,
                                          0, 0, desktop.cx, desktop.cy, nullptr, nullptr, type.hInstance, nullptr);
    Check(backdrop != nullptr, "OCR test image shown on the desktop");
    SetForegroundWindow(backdrop);
    UpdateWindow(backdrop);
    Pump(220);

    INPUT keys[6]{};
    for (auto& key : keys) key.type = INPUT_KEYBOARD;
    constexpr WORD hotkey[]{VK_CONTROL, VK_MENU, 'T'};
    for (int i = 0; i < 3; ++i) {
        keys[i].ki.wVk = keys[5 - i].ki.wVk = hotkey[i];
        keys[5 - i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    Check(SendInput(6, keys, sizeof(INPUT)) == 6, "Ctrl+Alt+T pressed");
    auto editor = Await(L"Kadr.Editor", nullptr, 5000);
    Check(editor != nullptr, "real OCR hotkey opens region selection");
    Pump(220);
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(155, 215));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(638, 454));
    PostMessageW(editor, WM_LBUTTONUP, 0, MAKELPARAM(638, 454));
    auto dialog = Await(nullptr, L"OCR · Vyriz");
    Check(dialog != nullptr, "OCR result dialog opens");
    ShowWindow(backdrop, SW_HIDE);
    Check(WaitForReview(dialog), "Windows OCR completed");
    const auto original = ControlText(dialog, IDC_OCR_TEXT);
    Check(original.find(L"7029") != original.npos && original.find(L"\r\n") != original.npos,
          "recognized text preserves line breaks");

    const auto languages = SendDlgItemMessageW(dialog, IDC_OCR_LANGUAGE, CB_GETCOUNT, 0, 0);
    Check(languages > 1, "installed OCR languages listed alongside automatic mode");
    int english = -1;
    for (LRESULT i = 1; i < languages; ++i) {
        wchar_t label[256]{};
        SendDlgItemMessageW(dialog, IDC_OCR_LANGUAGE, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(label));
        if (std::wstring(label).find(L"(en-US)") != std::wstring::npos) { english = int(i); break; }
    }
    Check(english > 0, "English language pack available for the test");
    SendDlgItemMessageW(dialog, IDC_OCR_LANGUAGE, CB_SETCURSEL, english, 0);
    SendMessageW(dialog, WM_COMMAND, IDC_OCR_AGAIN, 0);
    Check(WaitForReview(dialog) && ControlText(dialog, IDC_OCR_TEXT).find(L"7029") != original.npos,
          "explicit language recognizes the same frozen region");
    SendMessageW(dialog, WM_COMMAND, IDC_OCR_JOIN, 0);
    Check(ControlText(dialog, IDC_OCR_TEXT).find(L"\r\n") == original.npos, "join lines produces one paragraph");
    const std::wstring edited = L"Edited OCR 7029";
    const auto textEntry = GetDlgItem(dialog, IDC_OCR_TEXT);
    SendMessageW(textEntry, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(edited.c_str()));
    SendMessageW(dialog, WM_COMMAND, IDOK, 0);
    Check(ClipboardText() == edited, "copy uses the edited text");

    SendMessageW(dialog, WM_COMMAND, IDC_OCR_SWITCH, 0);
    const auto list = GetDlgItem(dialog, IDC_OCR_FRAGMENTS);
    Check(IsWindowVisible(list) && SendMessageW(list, LVM_GETITEMCOUNT, 0, 0) == 3,
          "email, phone and IPv4 each have a review item");
    Check(!IsWindowEnabled(GetDlgItem(dialog, IDOK)) && !IsWindowEnabled(GetDlgItem(dialog, IDC_OCR_SAVE)),
          "redacted output requires explicit selection");
    SendMessageW(dialog, WM_COMMAND, IDOK, 0);
    Check(ClipboardText() == edited, "unchecked results leave the clipboard untouched");

    // The first item is selected by Kadr. Space toggles its check box.
    SendMessageW(list, WM_KEYDOWN, VK_SPACE, 0);
    SendMessageW(list, WM_KEYUP, VK_SPACE, 0);
    Pump(100);
    Check(IsWindowEnabled(GetDlgItem(dialog, IDOK)), "confirming email enables output");
    SendMessageW(dialog, WM_COMMAND, IDOK, 0);
    Check(RedactionRows(), "copy covers the confirmed email while preserving phone and IPv4 pixels");

    PostMessageW(dialog, WM_COMMAND, IDC_OCR_SAVE, 0);
    const auto picker = WaitOwnedPicker(dialog);
    Check(picker != nullptr, "redacted PNG save dialog opens");
    HWND filename = nullptr;
    for (int i = 0; i < 30 && !filename; ++i) {
        filename = GetDlgItem(picker, edt1);
        if (!filename) EnumChildWindows(picker, FindFileEdit, reinterpret_cast<LPARAM>(&filename));
        if (!filename) Pump(30);
    }
    Check(filename != nullptr, "PNG save dialog has a filename input");
    const auto path = folder + L"\\redacted.png";
    SendMessageW(filename, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(path.c_str()));
    PostMessageW(picker, WM_COMMAND, IDOK, 0);
    for (int i = 0; i < 36 && ControlText(dialog, IDC_OCR_STATUS) != L"Redacted PNG saved."; ++i) Pump(55);
    FILE* file = _wfopen(path.c_str(), L"rb");
    unsigned char header[8]{};
    const bool png = file && fread(header, 1, sizeof(header), file) == sizeof(header) &&
        header[0] == 0x89 && header[1] == 'P' && header[2] == 'N' && header[3] == 'G';
    if (file) fclose(file);
    Check(png, "confirmed redaction saves as PNG");
    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    Pump(220);
    wchar_t savedLanguage[88]{};
    GetPrivateProfileStringW(L"Kadr", L"OcrLanguage", L"", savedLanguage, 88, config.c_str());
    Check(std::wstring(savedLanguage) == L"en-US", "chosen OCR language persists");
    DestroyWindow(backdrop);
    Check(IsWindow(tray), "tray stays alive after review");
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
    if (codec == -3 || codec == -4) {
        const auto history = config + L".history";
        if (GetFileAttributesW(history.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const auto backup = history + L".smoke-backup";
            Check(MoveFileW(history.c_str(), backup.c_str()) != 0, "existing history backed up");
            previousHistory = backup;
        }
        historyFile = history;
    }
    auto contents = L"\ufeff[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nUpdateCheck=0\r\nInline=Ctrl+Alt+F11\r\n"
                          L"OpenImage=Ctrl+Alt+I\r\nExactRegion=Ctrl+Alt+F9\r\nSavedRegion1=Ctrl+Alt+F8\r\n"
                          L"Copy=1\r\nSave=1\r\nFolder=" + folder + L"\r\nVideoWidth=320\r\nVideoHeight=180\r\n"
                          L"VideoFPS=10\r\nVideoBitrate=600\r\nVideoEncoder=" + std::to_wstring(codec) + L"\r\n";
    if (codec == -3 || codec == -4) contents += L"DateFolders=1\r\nEditLast=Ctrl+Alt+F7\r\nFilename=Kadr_{date}_{time}\r\n"
                                L"OpenClipboard=Ctrl+Alt+V\r\nDropImage=Ctrl+Alt+D\r\nHistory=Ctrl+Alt+H\r\n";
    if (codec != -3 && codec != -4) contents += L"FolderLayout=0\r\n";
    if (codec == -5) contents += L"CaptureHighlight=1\r\nHighlightControls=1\r\nHighlightBorder=255\r\n"
                                L"HighlightFill=65280\r\nHighlightBorderAlternate=16711680\r\nHighlightBorderOpacity=100\r\nHighlightFillOpacity=34\r\n";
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
    Check(editor == Await(L"Kadr.Editor", L"Vyriz — preserved capture"), "same editor survives display change");
    PostMessageW(editor, WM_KEYDOWN, VK_RETURN, 0);
    Pump(500);
    Check(!IsWindow(editor) && ImageCopied(), "copy after display change includes original annotation");
    Check(!FirstVideo(codec == -3 || codec == -4 ? MonthFolder(folder) : folder, L".png").empty(),
          "save after display change produces a PNG");

    if (codec == -3 || codec == -4) {
        const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (codec == -3) Test43(tray, folder, config, backdrop);
        else Test46(tray, folder, config);
        if (SUCCEEDED(com)) CoUninitialize();
    }
    else if (codec == -5) Test47(tray, folder, config);
    else if (codec == -2) TestOcr(tray, folder, config, {width, height});
    else if (codec < 0) TestEditor(tray, folder, config);
    else {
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
        std::wprintf(L"Video: %ls\n", movie.c_str());
    }

    JOBOBJECT_EXTENDED_LIMIT_INFORMATION peak{};
    Check(QueryInformationJobObject(limitsJob, JobObjectExtendedLimitInformation, &peak, sizeof(peak), nullptr),
          "job memory statistics available");
    std::printf("Peak app and child memory: %llu bytes\n", static_cast<unsigned long long>(peak.PeakJobMemoryUsed));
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
