// Run from an elevated Windows test session. The receiver lowers only its
// own integrity before it creates the tray stand-in. The sender stays high.
#include "../src/admin_print.h"
#include <cassert>
#include <cstdio>

int main(int argc, char** argv) {
    HANDLE token = nullptr;
    assert(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_DEFAULT, &token));
    if (argc == 2) {
        SID_IDENTIFIER_AUTHORITY authority = SECURITY_MANDATORY_LABEL_AUTHORITY;
        TOKEN_MANDATORY_LABEL label{};
        label.Label.Attributes = SE_GROUP_INTEGRITY;
        assert(AllocateAndInitializeSid(&authority, 1, SECURITY_MANDATORY_MEDIUM_RID,
            0, 0, 0, 0, 0, 0, 0, &label.Label.Sid));
        assert(SetTokenInformation(token, TokenIntegrityLevel, &label, sizeof(label) + GetLengthSid(label.Label.Sid)));
        FreeSid(label.Label.Sid);
        HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, AdminPrint::StopName(GetCurrentProcessId()).c_str());
        assert(stop);
        HWND tray = CreateWindowW(L"STATIC", L"Vyriz test receiver", WS_POPUP, 0, 0, 1, 1,
                                  nullptr, nullptr, nullptr, nullptr);
        assert(tray);
        MSG msg{};
        SetTimer(tray, 1, 10000, nullptr);
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_TIMER) return 2;
            if (msg.message == AdminPrint::Press && msg.wParam == std::stoul(argv[1])) {
                SetEvent(stop);
                return 0;
            }
            DispatchMessageW(&msg);
        }
        return 3;
    }
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[256]{};
    DWORD size = 0;
    assert(GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size));
    auto sid = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
    assert(*GetSidSubAuthority(sid, 0) >= SECURITY_MANDATORY_HIGH_RID);
    std::string cmd = std::string("\"") + argv[0] + "\" " + std::to_string(GetCurrentProcessId());
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    assert(CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi));
    HWND tray = nullptr;
    for (int i = 0; !tray && i < 100; ++i) {
        Sleep(25);
        tray = FindWindowW(L"STATIC", L"Vyriz test receiver");
    }
    assert(tray);
    HWND target = CreateWindowW(L"STATIC", L"High integrity test window", WS_POPUP | WS_VISIBLE,
                                 10, 10, 200, 120, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(target);
    assert(GetForegroundWindow() == target);
    HANDLE sender = CreateThread(nullptr, 0, [](LPVOID) WINAPI -> DWORD {
        Sleep(300);
        keybd_event(VK_SNAPSHOT, 55, KEYEVENTF_EXTENDEDKEY, 0);
        keybd_event(VK_SNAPSHOT, 55, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0);
        return 0;
    }, nullptr, 0, nullptr);
    assert(sender);
    assert(AdminPrint::Run(tray, pi.dwProcessId) == 0);
    DWORD exitCode = 1;
    assert(WaitForSingleObject(pi.hProcess, 3000) == WAIT_OBJECT_0);
    assert(GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode == 0);
    std::puts("PASS high integrity foreground and Print Screen helper to medium integrity receiver");
}
