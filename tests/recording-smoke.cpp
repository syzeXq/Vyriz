#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>
#include <commdlg.h>
#include <dlgs.h>
#include "../src/resource.h"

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

void OpenPictureDialog(HWND tray, const std::wstring& file) {
    PostMessageW(tray, WM_HOTKEY, 268, 0);
    HWND window = nullptr;
    const auto deadline = GetTickCount64() + 8000;
    while (!window && GetTickCount64() < deadline) {
        for (HWND dialog = nullptr; (dialog = FindWindowExW(nullptr, dialog, L"#32770", nullptr));) {
            if (GetWindow(dialog, GW_OWNER) == tray && IsWindowVisible(dialog)) { window = dialog; break; }
        }
        Pump(30);
    }
    Check(window != nullptr, "ordinary image file picker opens from its configured shortcut");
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

void TestEditor(HWND tray, const std::wstring& folder, const std::wstring& config) {
    constexpr int width = 2200, height = 1400;
    const auto file = folder + L"\\canvas.bmp";
    CreatePicture(file, width, height);
    OpenPictureDialog(tray, file);
    const auto editor = Await(L"Kadr.Editor", L"Kadr — canvas.bmp");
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
    const auto settings = Await(nullptr, L"Settings · Kadr");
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
                          L"OpenImage=Ctrl+Alt+I\r\nExactRegion=Ctrl+Alt+F9\r\nSavedRegion1=Ctrl+Alt+F8\r\n"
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

    if (codec < 0) TestEditor(tray, folder, config);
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
