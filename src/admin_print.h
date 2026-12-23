#pragma once
#include "hotkey.h"
#include <shellapi.h>
#include <string>

namespace AdminPrint {
constexpr UINT Press = WM_APP + 14;
constexpr wchar_t Argument[] = L"--admin-print-screen";

inline std::wstring StopName(DWORD pid) {
    return L"Local\\Vyriz.PrintScreen.Stop." + std::to_wstring(pid);
}

inline bool Modified() {
    return (GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_SHIFT) |
        GetAsyncKeyState(VK_MENU) | GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000;
}

// The helper has no capture, settings, upload or command execution interface.
// Its only output is a fixed notification to the original tray window.
inline int Run(HWND tray, DWORD pid) {
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid);
    HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, StopName(pid).c_str());
    if (!parent || !stop) return 1;
    HANDLE handles[]{parent, stop};
    HWND input = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    RAWINPUTDEVICE keyboard{1, 6, RIDEV_INPUTSINK, input};
    if (!input || !RegisterRawInputDevices(&keyboard, 1, sizeof(keyboard))) return 1;
    PrintScreenFallback state;
    while (MsgWaitForMultipleObjectsEx(2, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 2) {
        MSG msg{};
        if (!PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) continue;
        if (msg.message == WM_QUIT) break;
        if (msg.message == WM_INPUT && msg.hwnd == input) {
            RAWINPUT packet{};
            UINT size = sizeof(packet);
            if (GetRawInputData(reinterpret_cast<HRAWINPUT>(msg.lParam), RID_INPUT, &packet, &size,
                                sizeof(RAWINPUTHEADER)) != UINT(-1) && packet.header.dwType == RIM_TYPEKEYBOARD &&
                packet.data.keyboard.VKey == VK_SNAPSHOT && state.input(packet.data.keyboard, msg.time, Modified())) {
                state.hotkey(msg.time);
                DWORD owner = 0;
                GetWindowThreadProcessId(tray, &owner);
                if (owner != pid) break;
                AllowSetForegroundWindow(pid);
                PostMessageW(tray, Press, GetCurrentProcessId(), msg.time);
            }
        }
        DispatchMessageW(&msg);
    }
    DestroyWindow(input);
    CloseHandle(stop);
    CloseHandle(parent);
    return 0;
}

class Session {
    HANDLE process = nullptr, stop = nullptr;
public:
    ~Session() { close(); }
    bool active() const { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }
    bool matches(WPARAM pid) const { return active() && pid == GetProcessId(process); }
    void close() {
        if (stop) SetEvent(stop);
        if (process) {
            WaitForSingleObject(process, 800);
            CloseHandle(process);
        }
        if (stop) CloseHandle(stop);
        process = stop = nullptr;
    }
    bool launch(HWND owner, const std::wstring& path) {
        close();
        stop = CreateEventW(nullptr, TRUE, FALSE, StopName(GetCurrentProcessId()).c_str());
        if (!stop || GetLastError() == ERROR_ALREADY_EXISTS) { close(); return false; }
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        info.hwnd = owner;
        info.lpVerb = L"runas";
        info.lpFile = path.c_str();
        info.lpParameters = Argument;
        info.nShow = SW_HIDE;
        if (!ShellExecuteExW(&info)) {
            const bool cancelled = GetLastError() == ERROR_CANCELLED;
            close();
            return cancelled;
        }
        process = info.hProcess;
        if (!process || WaitForSingleObject(process, 250) != WAIT_TIMEOUT) { close(); return false; }
        return true;
    }
};
}
