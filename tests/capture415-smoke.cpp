#include <windows.h>
#include <commctrl.h>
#include <psapi.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include <algorithm>
#include <iterator>

#include "../src/resource.h"

namespace {
constexpr UINT TrayMessage = WM_APP + 1;
constexpr WPARAM Quick = 112, Light = 496, Ocr = 508, ReviewOcr = 280, VideoHistory = 520, Record = 208;
HANDLE app = nullptr;
COLORREF background = RGB(255, 255, 255);
bool showText = false, showTable = false;

void Check(bool passed, const char* action) {
    std::printf("%s %s\n", passed ? "PASS" : "FAIL", action);
    std::fflush(stdout);
    if (passed) return;
    if (app) TerminateProcess(app, 1);
    ExitProcess(1);
}

template<class Predicate>
bool Wait(Predicate ready, DWORD timeout = 8000) {
    const auto end = GetTickCount64() + timeout;
    do {
        MSG event{};
        while (PeekMessageW(&event, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&event);
        if (ready()) return true;
        Sleep(5);
    } while (GetTickCount64() < end);
    return false;
}

HWND Window(const wchar_t* type, const wchar_t* title = nullptr, bool visible = true) {
    HWND result = nullptr;
    return Wait([&] {
        result = FindWindowW(type, title);
        return result && (!visible || IsWindowVisible(result));
    }) ? result : nullptr;
}

void Write(const std::wstring& path, const std::wstring& text) {
    const auto file = _wfopen(path.c_str(), L"wb");
    Check(file != nullptr, "open fixture");
    Check(std::fwrite(text.data(), sizeof(wchar_t), text.size(), file) == text.size(), "write fixture");
    std::fclose(file);
}

HWND Launch(const wchar_t* executable) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    Check(CreateProcessW(executable, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process),
          "launch packaged app");
    CloseHandle(process.hThread);
    app = process.hProcess;
    const auto tray = Window(L"Kadr.Tray", nullptr, false);
    Check(tray != nullptr, "tray initializes");
    Sleep(250);
    return tray;
}

void CloseApp(HWND tray) {
    PostMessageW(tray, WM_CLOSE, 0, 0);
    Check(WaitForSingleObject(app, 5000) == WAIT_OBJECT_0, "app exits cleanly");
    CloseHandle(app);
    app = nullptr;
}

void CrashApp() {
    Check(TerminateProcess(app, 23) && WaitForSingleObject(app, 5000) == WAIT_OBJECT_0,
          "simulate a crash before closing the failed-save queue");
    CloseHandle(app);
    app = nullptr;
}

int CountFiles(const std::wstring& folder, const wchar_t* pattern) {
    WIN32_FIND_DATAW data{};
    const auto find = FindFirstFileW((folder + L"\\" + pattern).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return 0;
    int count = 0;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) ++count;
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return count;
}

SIZE_T PrivateBytes() {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    const auto read = GetProcessMemoryInfo(app, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters));
    return read ? (counters.PrivateUsage ? counters.PrivateUsage : counters.WorkingSetSize) : 0;
}

HWND Select(HWND tray, WPARAM command, const wchar_t* cls = L"Vyriz.LightCapture") {
    PostMessageW(tray, WM_HOTKEY, command, 0);
    const auto editor = Window(cls);
    Check(editor != nullptr, "open the requested capture selector");
    return editor;
}

void Drag(HWND editor, POINT start, POINT end) {
    RECT origin{};
    GetWindowRect(editor, &origin);
    const auto pt = [&](POINT p) { return MAKELPARAM(p.x - origin.left, p.y - origin.top); };
    SendMessageW(editor, WM_LBUTTONDOWN, MK_LBUTTON, pt(start));
    SendMessageW(editor, WM_MOUSEMOVE, MK_LBUTTON, pt(end));
    PostMessageW(editor, WM_LBUTTONUP, 0, pt(end));
}

void MouseDrag(POINT start, POINT end) {
    INPUT button{};
    button.type = INPUT_MOUSE;
    SetCursorPos(start.x, start.y);
    button.mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    Check(SendInput(1, &button, sizeof(button)) == 1, "deliver a left click through Windows");
    Sleep(50);
    SetCursorPos(end.x, end.y);
    Sleep(40);
    button.mi.dwFlags = MOUSEEVENTF_LEFTUP;
    Check(SendInput(1, &button, sizeof(button)) == 1, "release the pointer through Windows");
}

LRESULT CALLBACK TargetProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message != WM_PAINT) return DefWindowProcW(window, message, wparam, lparam);
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(window, &paint);
    SetDCBrushColor(dc, background);
    RECT rect{};
    GetClientRect(window, &rect);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    if (showText) {
        const auto font = CreateFontW(showTable ? -31 : -65, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, L"Arial");
        const auto previous = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, 0);
        if (showTable) {
            TextOutW(dc, 31, 25, L"NAME", 4);
            TextOutW(dc, 230, 25, L"COUNT", 5);
            TextOutW(dc, 31, 65, L"ALICE", 5);
            TextOutW(dc, 230, 65, L"42", 2);
        } else TextOutW(dc, 30, 35, L"PROJECT NOTES", 13);
        SelectObject(dc, previous);
        DeleteObject(font);
    }
    EndPaint(window, &paint);
    return 0;
}

bool ClipboardPixel(int width, int height, DWORD expected) {
    if (!OpenClipboard(nullptr)) return false;
    const auto data = GetClipboardData(CF_DIB);
    const auto header = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
    const bool match = header && header->biWidth == width && header->biHeight == height &&
        (*reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(header) + header->biSize) & 0xffffff) == expected;
    if (header) {
        if (!match) {
            static bool printed = false;
            if (!printed) {
                std::printf("Actual clipboard bitmap %ld × %ld pixel %06lx\n", header->biWidth, header->biHeight,
                    static_cast<unsigned long>(*reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(header) + header->biSize) & 0xffffff));
                if (header->biWidth >= 138 && header->biHeight >= 69) {
                    const auto starts = reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(header) + header->biSize);
                    std::printf("Actual center bitmap pixel %06lx\n", static_cast<unsigned long>(starts[34 * header->biWidth + 69] & 0xffffff));
                }
                printed = true;
            }
        }
        GlobalUnlock(data);
    }
    CloseClipboard();
    return match;
}

bool RecognizedText() {
    if (!OpenClipboard(nullptr)) return false;
    const auto data = GetClipboardData(CF_UNICODETEXT);
    const auto text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
    const bool found = text && wcsstr(text, L"PROJECT NOTES");
    if (text) GlobalUnlock(data);
    CloseClipboard();
    return found;
}

void CompareSelectors(HWND tray) {
    // Warm both paths once before timing, then compare their process memory use.
    for (const auto command : {Quick, Light}) {
        const auto selection = Select(tray, command, command == Light ? L"Vyriz.LightCapture" : L"Kadr.Editor");
        SendMessageW(selection, WM_KEYDOWN, VK_ESCAPE, 0);
    }
    ULONGLONG elapsed[2]{};
    SIZE_T peak[2]{};
    for (int run = 0; run < 3; ++run) {
        for (int kind = 0; kind < 2; ++kind) {
            Sleep(30);
            const auto baseline = PrivateBytes();
            const auto start = GetTickCount64();
            const auto selection = Select(tray, kind ? Light : Quick, kind ? L"Vyriz.LightCapture" : L"Kadr.Editor");
            elapsed[kind] += GetTickCount64() - start;
            const auto allocated = PrivateBytes();
            if (allocated > baseline) peak[kind] = (std::max)(peak[kind], allocated - baseline);
            SendMessageW(selection, WM_KEYDOWN, VK_ESCAPE, 0);
        }
    }
    std::printf("SELECTOR %ld × %ld | frozen %llu ms, %llu KiB | live %llu ms, %llu KiB\n",
        GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN),
        elapsed[0] / 3, static_cast<ULONGLONG>(peak[0] / 1024), elapsed[1] / 3,
        static_cast<ULONGLONG>(peak[1] / 1024));
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 && argc != 5) return 2;
    const bool ocr = argc == 4;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "locate application profile");
    const std::wstring profile = std::wstring(local) + L"\\Kadr";
    CoTaskMemFree(local);
    CreateDirectoryW(profile.c_str(), nullptr);
    const std::wstring folder = argv[2];
    CreateDirectoryW(folder.c_str(), nullptr);
    const auto broken = folder + L"\\blocked";
    Write(broken, L"blocked");
    const auto stored = folder + L"\\Vyriz_Recorded-test.mp4";
    Check(CopyFileW(argv[3], stored.c_str(), FALSE), "create an existing recording fixture");
    const auto ini = profile + L"\\settings.ini";
    const auto recovery = profile + L"\\SaveRecovery";
    const auto config = std::wstring(L"\ufeff[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nUpdateCheck=0\r\nCopy=1\r\n") +
        L"Notify=0\r\nUpload=0\r\nFolderLayout=0\r\nSave=0\r\nLightRegion=Ctrl+Shift+F3\r\nReadTextCopy=Ctrl+Shift+F4\r\n"
        L"Quick=Ctrl+Shift+F5\r\nVideoHistory=Ctrl+Shift+F6\r\nOcrLanguage=en-US\r\nVideoFolder=" + folder + L"\r\n";
    Write(ini, config);
    auto tray = Launch(argv[1]);
    CompareSelectors(tray);

    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = TargetProc;
    type.lpszClassName = L"Vyriz415.TestTarget";
    RegisterClassW(&type);
    const auto target = CreateWindowExW(WS_EX_TOPMOST, type.lpszClassName, nullptr, WS_POPUP | WS_VISIBLE,
        120, 180, 600, 155, nullptr, nullptr, type.hInstance, nullptr);
    Check(target != nullptr, "open live target");
    UpdateWindow(target);
    Sleep(150);
    auto selector = Select(tray, Light);
    RECT input{};
    GetWindowRect(selector, &input);
    SendMessageW(selector, WM_LBUTTONDOWN, 0, MAKELPARAM(188 - input.left, 222 - input.top));
    SendMessageW(selector, WM_MOUSEMOVE, 0, MAKELPARAM(325 - input.left, 290 - input.top));
    struct OutlineProbe { HWND owner; int visible = 0; bool roundedTop = false; } outline{selector};
    EnumWindows([](HWND edge, LPARAM payload) -> BOOL {
        auto& probe = *reinterpret_cast<OutlineProbe*>(payload);
        wchar_t name[64]{};
        if (GetWindow(edge, GW_OWNER) != probe.owner || !IsWindowVisible(edge) ||
            !GetClassNameW(edge, name, int(std::size(name))) || wcscmp(name, L"Vyriz.LightCapture.Edge")) return TRUE;
        ++probe.visible;
        RECT bounds{};
        GetWindowRect(edge, &bounds);
        if (bounds.top == 222) {
            const auto region = CreateRectRgn(0, 0, 0, 0);
            if (region) {
                probe.roundedTop = GetWindowRgn(edge, region) > NULLREGION &&
                    !PtInRegion(region, 0, 0) && PtInRegion(region, 3, 0) &&
                    !PtInRegion(region, bounds.right - bounds.left - 1, 0);
                DeleteObject(region);
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&outline));
    Check(outline.visible == 4 && outline.roundedTop, "round the live capture outline while preserving its four strips");
    SendMessageW(selector, WM_KEYDOWN, VK_ESCAPE, 0);
    Check(Wait([&] { return !IsWindow(selector); }), "close the outline test selection");
    selector = Select(tray, Light);
    const auto sequence = GetClipboardSequenceNumber();
    background = RGB(255, 0, 0);
    RedrawWindow(target, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    Sleep(150);
    const auto screen = GetDC(nullptr);
    std::printf("Before release desktop pixel %06lx\n", static_cast<unsigned long>(GetPixel(screen, 220, 256)));
    ReleaseDC(nullptr, screen);
    MouseDrag({188, 222}, {325, 290});
    const auto copied = Wait([&] { return GetClipboardSequenceNumber() != sequence && ClipboardPixel(138, 69, 0xff0000); });
    if (!copied) {
        const auto dc = GetDC(nullptr);
        std::printf("After release: selector visible %d, sequence %lu → %lu, desktop pixel %06lx\n",
            IsWindow(selector), static_cast<unsigned long>(sequence), static_cast<unsigned long>(GetClipboardSequenceNumber()),
            static_cast<unsigned long>(GetPixel(dc, 188, 290)));
        ReleaseDC(nullptr, dc);
    }
    Check(copied,
          "capture the live color change without including the outline");

    if (ocr) {
        background = RGB(255, 255, 255);
        showText = true;
        RedrawWindow(target, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        selector = Select(tray, Ocr);
        Drag(selector, {125, 190}, {703, 318});
        Check(Wait(RecognizedText, 55000), "Windows OCR copies recognized text without an editor");
        showTable = true;
        RedrawWindow(target, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        selector = Select(tray, ReviewOcr, L"Kadr.Editor");
        Drag(selector, {125, 193}, {675, 300});
        const auto review = Window(L"#32770", L"OCR · Vyriz");
        Check(review && Wait([&] { return IsWindowEnabled(GetDlgItem(review, IDC_OCR_TABLE)); }, 55000),
              "offer table extraction for Windows OCR results");
        PostMessageW(review, WM_COMMAND, IDC_OCR_TABLE, 0);
        const auto table = Window(L"#32770", L"OCR table");
        Check(table && SendDlgItemMessageW(table, IDC_TABLE_GRID, LVM_GETITEMCOUNT, 0, 0) == 2 &&
              SendDlgItemMessageW(table, IDC_TABLE_COLUMN, CB_GETCOUNT, 0, 0) == 2,
              "recognize two rows and two columns from an actual screenshot");
        SendDlgItemMessageW(table, IDC_TABLE_CELL, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L"ITEM"));
        const auto beforeTable = GetClipboardSequenceNumber();
        PostMessageW(table, WM_COMMAND, IDOK, 0);
        Check(Wait([&] {
            if (GetClipboardSequenceNumber() == beforeTable || !OpenClipboard(nullptr)) return false;
            const auto data = GetClipboardData(CF_UNICODETEXT);
            const auto text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
            const bool valid = text && wcsstr(text, L"ITEM\tCOUNT\r\nALICE\t42");
            if (text) GlobalUnlock(data);
            CloseClipboard();
            return valid;
        }), "copy the edited OCR table as tab-separated cells");
        for (const auto dialog : {table, review}) {
            PostMessageW(dialog, WM_CLOSE, 0, 0);
            Check(Wait([&] { return !IsWindow(dialog); }), "close OCR review");
        }
    }
    DestroyWindow(target);

    const auto session = folder + L"\\Vyriz_Segmented-test";
    for (int part = 1; part <= 3; ++part)
        Check(CopyFileW(argv[3], (session + L"-part-000" + std::to_wstring(part) + L".mp4").c_str(), FALSE),
              "create a split recording part fixture");
    // Only two complete entries were written before the third part was interrupted.
    FILE* list = _wfopen((session + L".parts").c_str(), L"wb");
    Check(list != nullptr, "create the completed part index");
    std::fputs("Vyriz_Segmented-test-part-0001.mp4,0.000000,2.000000\n"
               "Vyriz_Segmented-test-part-0002.mp4,2.000000,4.000000\n", list);
    std::fclose(list);
    FILE* markers = _wfopen((session + L"-part-0001.mp4.markers.txt").c_str(), L"wb");
    Check(markers != nullptr, "create a recording marker across a part boundary");
    std::fputs("00:00:02.500  #1\r\n", markers);
    std::fclose(markers);
    PostMessageW(tray, WM_HOTKEY, VideoHistory, 0);
    const auto video = Window(L"#32770", L"Recording history");
    Check(video && SendDlgItemMessageW(video, IDC_VIDEO_HISTORY_LIST, LB_GETCOUNT, 0, 0) == 2,
          "group split parts into one row alongside an older video");
    SendDlgItemMessageW(video, IDC_VIDEO_HISTORY_LIST, LB_SETCURSEL, 1, 0);
    SendMessageW(video, WM_COMMAND, MAKEWPARAM(IDC_VIDEO_HISTORY_LIST, LBN_SELCHANGE), 0);
    if (SendDlgItemMessageW(video, IDC_VIDEO_HISTORY_PART, CB_GETCOUNT, 0, 0) != 2) {
        SendDlgItemMessageW(video, IDC_VIDEO_HISTORY_LIST, LB_SETCURSEL, 0, 0);
        SendMessageW(video, WM_COMMAND, MAKEWPARAM(IDC_VIDEO_HISTORY_LIST, LBN_SELCHANGE), 0);
    }
    Check(SendDlgItemMessageW(video, IDC_VIDEO_HISTORY_PART, CB_GETCOUNT, 0, 0) == 2,
          "list both completed parts and exclude the interrupted part");
    SendDlgItemMessageW(video, IDC_VIDEO_HISTORY_PART, CB_SETCURSEL, 1, 0);
    SendMessageW(video, WM_COMMAND, MAKEWPARAM(IDC_VIDEO_HISTORY_PART, CBN_SELCHANGE), 0);
    wchar_t listed[MAX_PATH]{};
    Check(GetDlgItemTextW(video, IDC_VIDEO_HISTORY_PATH, listed, MAX_PATH) &&
          std::wstring(listed) == session + L"-part-0002.mp4", "choose an individual part within a session");
    wchar_t details[512]{};
    GetDlgItemTextW(video, IDC_VIDEO_HISTORY_DETAILS, details, std::size(details));
    std::printf("VIDEO DETAILS %ls\n", details);
    PostMessageW(video, WM_COMMAND, IDC_VIDEO_HISTORY_TRIM, 0);
    const auto trim = Window(L"#32770", L"Trim recording…");
    Check(trim && GetDlgItem(trim, 100), "history trims the selected source directly");
    PostMessageW(trim, WM_CLOSE, 0, 0);
    Check(Wait([&] { return !IsWindow(trim); }), "close the trim dialog");
    PostMessageW(tray, WM_HOTKEY, VideoHistory, 0);
    const auto markerHistory = Window(L"#32770", L"Recording history");
    Check(markerHistory != nullptr, "reopen recording history");
    if (!IsWindowEnabled(GetDlgItem(markerHistory, IDC_VIDEO_HISTORY_MARKERS))) {
        SendDlgItemMessageW(markerHistory, IDC_VIDEO_HISTORY_LIST, LB_SETCURSEL, 1, 0);
        SendMessageW(markerHistory, WM_COMMAND, MAKEWPARAM(IDC_VIDEO_HISTORY_LIST, LBN_SELCHANGE), 0);
    }
    Check(IsWindowEnabled(GetDlgItem(markerHistory, IDC_VIDEO_HISTORY_MARKERS)) &&
          IsWindowEnabled(GetDlgItem(markerHistory, IDC_VIDEO_HISTORY_JOIN)), "show marker navigation and joining for the session");
    PostMessageW(markerHistory, WM_COMMAND, IDC_VIDEO_HISTORY_MARKERS, 0);
    const auto markerChoice = Window(L"#32770", L"Go to marker…");
    Check(markerChoice && SendDlgItemMessageW(markerChoice, 100, CB_GETCOUNT, 0, 0) == 1, "show the navigable marker");
    PostMessageW(markerChoice, WM_COMMAND, IDOK, 0);
    const auto frame = Window(L"#32770", L"Video frame");
    wchar_t time[16]{};
    const bool markerTime = frame && Wait([&] {
        return SendDlgItemMessageW(frame, IDC_FRAME_TIME, WM_GETTEXT, std::size(time),
            reinterpret_cast<LPARAM>(time)) && std::wstring(time) == L"0.500";
    });
    if (!markerTime) {
        wchar_t status[256]{};
        if (frame) SendDlgItemMessageW(frame, IDC_FRAME_STATUS, WM_GETTEXT, std::size(status), reinterpret_cast<LPARAM>(status));
        std::printf("Marker preview HWND=%p, input=%p, time=%ls, status=%ls\n", static_cast<void*>(frame),
                    static_cast<void*>(GetDlgItem(frame, IDC_FRAME_TIME)), time, status);
    }
    Check(markerTime, "translate the session marker into the time inside the second part");
    Check(Wait([&] { return IsWindowEnabled(GetDlgItem(frame, IDC_FRAME_COPY)); }), "decode the marked frame in the preview");
    const auto beforeFrame = GetClipboardSequenceNumber();
    PostMessageW(frame, WM_COMMAND, IDC_FRAME_COPY, 0);
    Check(Wait([&] {
        if (GetClipboardSequenceNumber() == beforeFrame || !OpenClipboard(nullptr)) return false;
        const auto data = GetClipboardData(CF_DIB);
        const auto header = data ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(data)) : nullptr;
        const bool ok = header && header->biWidth > 0 && header->biHeight > 0;
        if (header) GlobalUnlock(data);
        CloseClipboard();
        return ok;
    }), "copy the marked video frame as an image");
    PostMessageW(tray, TrayMessage, 0, WM_LBUTTONDBLCLK);
    const auto profilesSettings = Window(L"#32770", L"Settings · Vyriz 4.18.1");
    Check(profilesSettings != nullptr, "open settings to compare profiles");
    PostMessageW(profilesSettings, WM_COMMAND, IDC_ADVANCED, 0);
    const auto advanced = Window(L"#32770", L"Advanced settings");
    Check(advanced != nullptr, "open advanced settings");
    PostMessageW(advanced, WM_COMMAND, IDC_ADV_PROFILES, 0);
    const auto profiles = Window(L"#32770", L"Capture profiles");
    Check(profiles != nullptr, "open capture profiles");
    SendDlgItemMessageW(profiles, IDC_PROFILE_NUMBER, CB_SETCURSEL, 1, 0);
    SendMessageW(profiles, WM_COMMAND, MAKEWPARAM(IDC_PROFILE_NUMBER, CBN_SELCHANGE), 0);
    PostMessageW(profiles, WM_COMMAND, IDC_PROFILE_COMPARE, 0);
    const auto profileChoice = Window(L"#32770", L"Compare profiles…");
    Check(profileChoice != nullptr, "choose profiles to compare");
    PostMessageW(profileChoice, WM_COMMAND, IDOK, 0);
    const auto profileDiff = Window(L"#32770", L"Profile comparison");
    wchar_t differences[2048]{};
    Check(profileDiff && Wait([&] {
        return SendDlgItemMessageW(profileDiff, IDC_PROFILE_DIFF_TEXT, WM_GETTEXT,
            std::size(differences), reinterpret_cast<LPARAM>(differences)) &&
            wcsstr(differences, L"Copy to clipboard") && wcsstr(differences, L"JPEG");
    }), "show clipboard and file format changes");
    for (const auto dialog : {profileDiff, profiles, advanced, profilesSettings}) {
        PostMessageW(dialog, WM_CLOSE, 0, 0);
        Check(Wait([&] { return !IsWindow(dialog); }), "close a profile comparison window");
    }
    CloseApp(tray);

    Write(ini, config + L"Folder=" + broken + L"\r\n");
    // Set the existing entry so the test uses the same settings parser as the app.
    Check(WritePrivateProfileStringW(L"Kadr", L"Save", L"1", ini.c_str()), "enable saving to the blocked folder");
    tray = Launch(argv[1]);
    for (int i = 0; i < 2; ++i) {
        selector = Select(tray, Light);
        Drag(selector, {188, 222}, {325, 290});
        Check(Wait([&] { return !IsWindow(selector); }), "finish a screenshot with a failed destination");
        Sleep(180);
    }
    PostMessageW(tray, TrayMessage, 0, WM_USER + 5);  // NIN_BALLOONUSERCLICK
    const auto notice = Window(L"#32770", L"Retry saving screenshot");
    wchar_t name[256]{};
    Check(notice && GetDlgItemTextW(notice, IDC_RETRY_NAME, name, std::size(name)) &&
          std::wstring(name).find(L".png") != std::wstring::npos, "the save notification opens retry for the named image");
    PostMessageW(notice, WM_CLOSE, 0, 0);
    Check(Wait([&] { return !IsWindow(notice); }), "cancel the retry opened from the notification");
    Check(CountFiles(recovery, L"*.vsave") == 2, "publish both recovery copies before a crash");
    CrashApp();
    const auto incomplete = recovery + L"\\save-0123456789abcdef0123456789abcdef.vpart";
    Write(incomplete, L"interrupted save");
    tray = Launch(argv[1]);
    Check(CountFiles(recovery, L"*.vpart") == 0, "clean an unfinished recovery file at startup");
    PostMessageW(tray, TrayMessage, 0, WM_LBUTTONDBLCLK);
    const auto settings = Window(L"#32770", L"Settings · Vyriz 4.18.1");
    Check(settings != nullptr, "open settings");
    PostMessageW(settings, WM_COMMAND, IDC_OPEN_SAVE_QUEUE, 0);
    auto queue = Window(L"#32770", L"Unsaved screenshots");
    Check(queue && SendDlgItemMessageW(queue, IDC_SAVE_QUEUE_LIST, LB_GETCOUNT, 0, 0) == 2, "restore both failed screenshots after a crash");
    wchar_t error[256]{};
    GetDlgItemTextW(queue, IDC_SAVE_QUEUE_ERROR, error, std::size(error));
    Check(std::wstring(error) == L"The destination folder is unavailable.", "name the actual save failure");
    PostMessageW(queue, WM_COMMAND, IDC_SAVE_QUEUE_RETRY, 0);
    const auto picker = Window(L"#32770", L"Retry saving screenshot");
    Check(picker != nullptr, "open another folder from the failed queue entry");
    PostMessageW(picker, WM_CLOSE, 0, 0);
    Check(Wait([&] { return !IsWindow(picker); }), "cancel the replacement folder");
    PostMessageW(settings, WM_COMMAND, IDC_OPEN_SAVE_QUEUE, 0);
    queue = Window(L"#32770", L"Unsaved screenshots");
    Check(queue && SendDlgItemMessageW(queue, IDC_SAVE_QUEUE_LIST, LB_GETCOUNT, 0, 0) == 2, "cancelling retains both failed captures");
    PostMessageW(queue, WM_COMMAND, IDC_SAVE_QUEUE_RETRY, 0);
    const auto retry = Window(L"#32770", L"Retry saving screenshot");
    Check(retry && GetDlgItem(retry, IDC_RETRY_FOLDER) != nullptr, "open the replacement folder field");
    SendDlgItemMessageW(retry, IDC_RETRY_FOLDER, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(folder.c_str()));
    PostMessageW(retry, WM_COMMAND, IDOK, 0);
    const auto written = Wait([&] {
        WIN32_FIND_DATAW data{};
        const auto match = FindFirstFileW((folder + L"\\*.png").c_str(), &data);
        if (match == INVALID_HANDLE_VALUE) return false;
        FindClose(match);
        return CountFiles(recovery, L"*.vsave") == 1;
    });
    Check(written, "retry writes the screenshot to the replacement folder");
    PostMessageW(settings, WM_COMMAND, IDC_OPEN_SAVE_QUEUE, 0);
    queue = Window(L"#32770", L"Unsaved screenshots");
    Check(queue && SendDlgItemMessageW(queue, IDC_SAVE_QUEUE_LIST, LB_GETCOUNT, 0, 0) == 1,
          "retry removes only the recovered screenshot");
    PostMessageW(queue, WM_CLOSE, 0, 0);
    Check(Wait([&] { return !IsWindow(queue); }), "close the failed queue");
    CloseApp(tray);
    Check(CountFiles(recovery, L"*.vsave") == 1, "normal exit retains the remaining recovery file");
    Write(ini, config + L"VideoBitrate=100000\r\nVideoSeconds=86400\r\n");
    tray = Launch(argv[1]);
    PostMessageW(tray, WM_HOTKEY, Record, 0);
    auto source = Window(L"#32770", L"Start screen recording");
    Check(source != nullptr, "open recording source with a large disk-space requirement");
    PostMessageW(source, WM_COMMAND, IDOK, 0);
    selector = Window(L"Kadr.Editor");
    Check(selector != nullptr, "select a recording region");
    Drag(selector, {188, 222}, {351, 345});
    auto disk = Window(L"#32770", L"Recording disk space");
    Check(disk != nullptr, "warn about available space before starting the recorder");
    const auto decline = GetDlgItem(disk, IDNO);
    Check(decline != nullptr, "find the No button in the native disk-space warning");
    PostMessageW(decline, BM_CLICK, 0, 0);
    Check(Wait([&] { return !IsWindow(disk); }) && CountFiles(folder, L"*.recording") == 0,
          "cancel a low-space recording without creating a video");
    CloseApp(tray);

    Write(ini, config + L"VideoSeconds=1\r\nVideoSegmentSeconds=600\r\n");
    tray = Launch(argv[1]);
    PostMessageW(tray, WM_HOTKEY, Record, 0);
    source = Window(L"#32770", L"Start screen recording");
    Check(source != nullptr, "open a short recording source");
    PostMessageW(source, WM_COMMAND, IDOK, 0);
    selector = Window(L"Kadr.Editor");
    Check(selector != nullptr, "select a region for the short recording");
    Drag(selector, {188, 222}, {351, 345});
    Check(Wait([&] { return CountFiles(folder, L"*.mp4") == 5 && CountFiles(folder, L"*.parts") == 2; }, 14000),
          "start on a healthy disk and honor the saved splitting interval");
    CloseApp(tray);
    return 0;
}
