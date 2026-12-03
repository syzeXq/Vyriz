#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../src/resource.h"

namespace {
constexpr WPARAM HistoryHotkey = 340;
HANDLE app = nullptr;

void Check(bool ok, const char* text) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", text);
    std::fflush(stdout);
    if (ok) return;
    if (app) {
        TerminateProcess(app, 1);
        WaitForSingleObject(app, 3000);
    }
    ExitProcess(1);
}

template<class Predicate>
bool WaitFor(Predicate ready, DWORD timeout = 8000) {
    const auto end = GetTickCount64() + timeout;
    do {
        if (ready()) return true;
        Sleep(25);
    } while (GetTickCount64() < end);
    return false;
}

HWND Await(const wchar_t* cls, const wchar_t* title = nullptr, bool visible = true) {
    HWND window = nullptr;
    return WaitFor([&] {
        window = FindWindowW(cls, title);
        return window && (!visible || IsWindowVisible(window));
    }) ? window : nullptr;
}

bool Exists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

void Write(const std::wstring& path, const void* data, DWORD size) {
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool success = file != INVALID_HANDLE_VALUE && WriteFile(file, data, size, &written, nullptr) && written == size;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    Check(success, "write isolated fixture");
}

void MakeScreenshot(const std::wstring& path, const wchar_t* words) {
    constexpr int width = 700, height = 140;
    BITMAPFILEHEADER header{0x4d42, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + width * height * 4,
                            0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)};
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    const auto dc = CreateCompatibleDC(nullptr);
    void* buffer = nullptr;
    const auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &buffer, nullptr, 0);
    Check(dc && bitmap && buffer, "allocate the fixture bitmap");
    const auto previous = SelectObject(dc, bitmap);
    const auto font = CreateFontW(-66, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
    const auto oldFont = SelectObject(dc, font);
    RECT rect{0, 0, width, height};
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0, 0, 0));
    TextOutW(dc, 26, 25, words, static_cast<int>(wcslen(words)));
    GdiFlush();
    std::vector<BYTE> file(header.bfSize);
    memcpy(file.data(), &header, sizeof(header));
    memcpy(file.data() + sizeof(header), &info.bmiHeader, sizeof(info.bmiHeader));
    memcpy(file.data() + header.bfOffBits, buffer, width * height * 4);
    Write(path, file.data(), static_cast<DWORD>(file.size()));
    SelectObject(dc, oldFont);
    SelectObject(dc, previous);
    DeleteObject(font);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

HWND Launch(const wchar_t* executable) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    Check(CreateProcessW(executable, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process),
          "launch packaged Vyriz");
    CloseHandle(process.hThread);
    app = process.hProcess;
    const auto tray = Await(L"Kadr.Tray", nullptr, false);
    Check(tray != nullptr, "tray opens");
    Sleep(250);
    return tray;
}

void Stop(HWND tray) {
    PostMessageW(tray, WM_CLOSE, 0, 0);
    Check(WaitForSingleObject(app, 5000) == WAIT_OBJECT_0, "app exits");
    CloseHandle(app);
    app = nullptr;
}

HWND OpenHistory(HWND tray) {
    PostMessageW(tray, WM_HOTKEY, HistoryHotkey, 0);
    const auto history = Await(L"#32770", L"Capture history");
    Check(history && WaitFor([&] { return SendDlgItemMessageW(history, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0) == 2; }),
          "history reads both captures");
    return history;
}

std::wstring Line(HWND list, int row) {
    const auto len = SendMessageW(list, LB_GETTEXTLEN, row, 0);
    if (len < 0 || len > 4000) return {};
    std::wstring buffer(len + 1, L'\0');
    SendMessageW(list, LB_GETTEXT, row, reinterpret_cast<LPARAM>(buffer.data()));
    buffer.resize(len);
    return buffer;
}

void Select(HWND history, const wchar_t* name) {
    const auto list = GetDlgItem(history, IDC_HISTORY_LIST);
    int row = 0;
    for (; row < 2; ++row)
        if (Line(list, row).find(name) != std::wstring::npos) break;
    Check(row < 2, "find the expected list row");
    SendMessageW(list, LB_SETSEL, FALSE, -1);
    SendMessageW(list, LB_SETSEL, TRUE, row);
    SendMessageW(history, WM_COMMAND, MAKEWPARAM(IDC_HISTORY_LIST, LBN_SELCHANGE), 0);
}

void Search(HWND history, const wchar_t* query, int count) {
    SendDlgItemMessageW(history, IDC_HISTORY_SEARCH, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(query));
    Check(WaitFor([&] { return SendDlgItemMessageW(history, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0) == count; }),
          "search returns the expected number of captures");
}

void Filter(HWND history, int id, int row, int count) {
    SendDlgItemMessageW(history, id, CB_SETCURSEL, row, 0);
    SendMessageW(history, WM_COMMAND, MAKEWPARAM(id, CBN_SELCHANGE), 0);
    Check(WaitFor([&] { return SendDlgItemMessageW(history, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0) == count; }),
          "filter returns the expected number of captures");
}

HWND CleanupPreview(HWND history, const std::wstring& wanted) {
    PostMessageW(history, WM_COMMAND, IDC_HISTORY_CLEAN, 0);
    const auto confirmation = Await(L"#32770", L"Review files for the Recycle Bin");
    const auto list = GetDlgItem(confirmation, IDC_RECYCLE_LIST);
    Check(confirmation && WaitFor([&] { return SendMessageW(list, LB_GETCOUNT, 0, 0) == 1; }) && Line(list, 0) == wanted,
          "cleanup preview lists the exact file and excludes the favorite");
    return confirmation;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) return 2;
    const bool testOcr = argc == 3;
    const bool testRecycle = testOcr || !wcscmp(argv[3], L"--without-ocr");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    PWSTR local = nullptr;
    Check(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)), "locate isolated profile");
    const auto profile = std::wstring(local) + L"\\Kadr";
    CoTaskMemFree(local);
    const std::wstring folder = argv[2];
    CreateDirectoryW(profile.c_str(), nullptr);
    CreateDirectoryW(folder.c_str(), nullptr);
    const auto ocrPath = profile + L"\\settings.ini.history.ocr";
    DeleteFileW(ocrPath.c_str());
    DeleteFileW((profile + L"\\settings.ini.history").c_str());
    const auto settings = std::wstring(L"\ufeff[Kadr]\r\nOnboarded=1\r\nLanguage=0\r\nUpdateCheck=0\r\nHistory=Ctrl+Alt+F11\r\n") +
        L"OcrLanguage=en-US\r\nFolder=" + folder + L"\r\n";
    Write(profile + L"\\settings.ini", settings.data(), static_cast<DWORD>(settings.size() * sizeof(wchar_t)));
    const auto payload = folder + L"\\Vyriz413-Recycle-Fixture.bmp";
    const auto favorite = folder + L"\\Vyriz413-Keep-Favorite.bmp";
    MakeScreenshot(payload, L"MEETING NOTES");
    MakeScreenshot(favorite, L"DIFFERENT TEXT");

    const auto index = std::wstring(L"\ufeffA\tBrowser\t") + payload + L"\nA\tNotes\t" + favorite + L"\n";
    Write(profile + L"\\settings.ini.history", index.data(), static_cast<DWORD>(index.size() * sizeof(wchar_t)));
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER stamp{};
    stamp.LowPart = now.dwLowDateTime;
    stamp.HighPart = now.dwHighDateTime;
    stamp.QuadPart -= 14ULL * 86400 * 10000000;
    const FILETIME older{stamp.LowPart, stamp.HighPart};
    const auto old = CreateFileW(favorite.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(old != INVALID_HANDLE_VALUE && SetFileTime(old, nullptr, nullptr, &older), "age a history fixture");
    CloseHandle(old);

    auto tray = Launch(argv[1]);
    auto history = OpenHistory(tray);
    Check(SendDlgItemMessageW(history, IDC_HISTORY_APP, CB_GETCOUNT, 0, 0) == 4,
          "history lists both stored applications");
    Filter(history, IDC_HISTORY_APP, 3, 1);
    Filter(history, IDC_HISTORY_PERIOD, 2, 0);
    Filter(history, IDC_HISTORY_APP, 0, 1);
    Filter(history, IDC_HISTORY_PERIOD, 0, 2);
    Select(history, L"Keep-Favorite");
    SendMessageW(history, WM_COMMAND, IDC_HISTORY_PIN, 0);
    Select(history, L"Recycle-Fixture");
    if (testOcr) {
        SendMessageW(history, WM_COMMAND, IDC_HISTORY_OCR, 0);
        Check(WaitFor([&] { return Exists(ocrPath); }, 55000), "Windows OCR saves text to the local index");
        Search(history, L"MEETING", 1);
        PostMessageW(history, WM_CLOSE, 0, 0);
        Stop(tray);
        tray = Launch(argv[1]);
        history = OpenHistory(tray);
        Search(history, L"meeting", 1);
        Filter(history, IDC_HISTORY_APP, 3, 0);
        Filter(history, IDC_HISTORY_APP, 2, 1);
        Filter(history, IDC_HISTORY_APP, 0, 1);
        Search(history, L"irrelevant phrase", 0);
        Search(history, L"", 2);
    }
    auto review = CleanupPreview(history, payload);
    PostMessageW(review, WM_COMMAND, IDCANCEL, 0);
    Check(WaitFor([&] { return !IsWindow(review); }) && Exists(payload) && Exists(favorite),
          "cancelling the cleanup changes no files");
    review = CleanupPreview(history, payload);
    if (testRecycle) {
        PostMessageW(review, WM_COMMAND, IDOK, 0);
        Check(WaitFor([&] { return !Exists(payload); }, 12000) && Exists(favorite),
              "confirmed cleanup moves only the eligible file to the Windows Recycle Bin");
        Check(WaitFor([&] { return SendDlgItemMessageW(history, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0) == 1; }),
              "history refreshes after recycling");
        Search(history, L"meeting", 0);
    } else {
        PostMessageW(review, WM_COMMAND, IDCANCEL, 0);
        Check(WaitFor([&] { return !IsWindow(review); }), "close the second cleanup preview");
    }
    PostMessageW(history, WM_CLOSE, 0, 0);
    Stop(tray);
    return 0;
}
