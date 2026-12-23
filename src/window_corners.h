#pragma once
#include <windows.h>
#include <dwmapi.h>

// Scoped to Vyriz's UI thread, including modal dialogs and native popup menus.
class WindowCorners {
    static void apply(HWND window, const WINDOWPOS& pos) {
        if ((pos.flags & SWP_NOSIZE) && !(pos.flags & (SWP_SHOWWINDOW | SWP_FRAMECHANGED))) return;
        const auto style = GetWindowLongPtrW(window, GWL_STYLE);
        if (style & WS_CHILD) return;
        const bool menu = GetClassLongPtrW(window, GCW_ATOM) == 0x8000; // #32768
        if (!menu && !(style & WS_CAPTION)) return; // leave full-screen capture overlays rectangular
        static thread_local bool applying = false;
        if (applying) return;
        applying = true;
        const DWORD round = 2; // DWMWCP_ROUND on Windows 11
        if (menu || FAILED(DwmSetWindowAttribute(window, 33, &round, sizeof(round)))) {
            RECT rect{};
            if (IsZoomed(window) || IsIconic(window)) {
                SetWindowRgn(window, nullptr, TRUE);
            } else if (GetWindowRect(window, &rect)) {
                const int diameter = MulDiv(menu ? 14 : 16, GetDpiForWindow(window), 96);
                const auto shape = CreateRoundRectRgn(0, 0, rect.right - rect.left + 1,
                    rect.bottom - rect.top + 1, diameter, diameter);
                if (shape && !SetWindowRgn(window, shape, TRUE)) DeleteObject(shape);
            }
        }
        applying = false;
    }
    static LRESULT CALLBACK onMessage(int code, WPARAM w, LPARAM l) {
        if (code == HC_ACTION) {
            const auto& msg = *reinterpret_cast<CWPSTRUCT*>(l);
            if (msg.message == WM_WINDOWPOSCHANGED && msg.lParam)
                apply(msg.hwnd, *reinterpret_cast<const WINDOWPOS*>(msg.lParam));
        }
        return CallNextHookEx(nullptr, code, w, l);
    }
    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, onMessage, nullptr, GetCurrentThreadId());
public:
    ~WindowCorners() { if (hook) UnhookWindowsHookEx(hook); }
};
