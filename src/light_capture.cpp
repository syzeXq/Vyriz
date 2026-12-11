#include "light_capture.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <array>

namespace {
constexpr wchar_t InputClass[] = L"Vyriz.LightCapture";
constexpr wchar_t EdgeClass[] = L"Vyriz.LightCapture.Edge";
constexpr int EscapeKey = 1;

struct Selection {
    HWND input = nullptr, previousForeground = nullptr;
    HHOOK mouse = nullptr;
    HCURSOR cross = nullptr;
    std::array<HWND, 4> edges{};
    RECT bounds{}, desktop{}, pending{};
    POINT anchor{};
    SIZE outlineSize{};
    bool dragging = false, includeCursor = false;
    HighlightOptions colors;
    EditorResult result = EditorResult::Captured;
    EditorCallback callback = nullptr;
};

std::unique_ptr<Selection> current;

void Finish(bool accepted, const RECT& area = {}) {
    auto selection = std::move(current);
    if (!selection) return;
    if (selection->mouse) UnhookWindowsHookEx(selection->mouse);
    if (selection->input) UnregisterHotKey(selection->input, EscapeKey);
    for (const auto edge : selection->edges)
        if (edge) DestroyWindow(edge);
    if (selection->input) DestroyWindow(selection->input);
    if (selection->previousForeground && IsWindow(selection->previousForeground))
        SetForegroundWindow(selection->previousForeground);
    const auto desktop = DesktopBounds();
    if (!accepted || !EqualRect(&selection->desktop, &desktop)) {
        selection->callback(EditorResult::Cancelled, {}, {});
        return;
    }
    // Wait for the selection windows to leave the composed desktop before sampling pixels.
    DwmFlush();
    if (selection->includeCursor) SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    auto image = Image::Capture(area, selection->includeCursor);
    const auto result = image ? selection->result : EditorResult::Failed;
    selection->callback(result, std::move(image), area);
}

POINT Pointer(const Selection& state, LPARAM position) {
    const LONG x = std::clamp<LONG>(state.bounds.left + GET_X_LPARAM(position), state.bounds.left, state.bounds.right - 1);
    const LONG y = std::clamp<LONG>(state.bounds.top + GET_Y_LPARAM(position), state.bounds.top, state.bounds.bottom - 1);
    return {x, y};
}

RECT RegionFromPointer(const Selection& state, LPARAM position) {
    const auto [x, y] = Pointer(state, position);
    return {std::min(x, state.anchor.x), std::min(y, state.anchor.y),
            std::max(x, state.anchor.x) + 1, std::max(y, state.anchor.y) + 1};
}

void ShowOutline(Selection& state, const RECT& region) {
    if (Width(region) <= 4 || Height(region) <= 4) {
        for (const auto edge : state.edges) ShowWindow(edge, SW_HIDE);
        return;
    }
    constexpr int line = 2;
    const RECT strips[]{
        {region.left, region.top, region.right, region.top + line},
        {region.left, region.bottom - line, region.right, region.bottom},
        {region.left, region.top + line, region.left + line, region.bottom - line},
        {region.right - line, region.top + line, region.right, region.bottom - line},
    };
    const SIZE size{Width(region), Height(region)};
    const bool resized = size.cx != state.outlineSize.cx || size.cy != state.outlineSize.cy;
    state.outlineSize = size;
    const auto stripBounds = resized ? CreateRectRgn(0, 0, 0, 0) : nullptr;
    for (std::size_t i = 0; i < state.edges.size(); ++i) {
        const auto& strip = strips[i];
        if (resized) {
            RECT relative = region;
            OffsetRect(&relative, -strip.left, -strip.top);
            auto shape = stripBounds ? CreateSelectionShape(relative) : nullptr;
            if (shape && (!SetRectRgn(stripBounds, 0, 0, Width(strip), Height(strip)) ||
                          CombineRgn(shape, shape, stripBounds, RGN_AND) == ERROR)) {
                DeleteObject(shape);
                shape = nullptr;
            }
            // Windows owns the region after a successful call.
            if (!SetWindowRgn(state.edges[i], shape, FALSE) && shape) DeleteObject(shape);
        }
        SetWindowPos(state.edges[i], HWND_TOPMOST, strip.left, strip.top, Width(strip), Height(strip),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(state.edges[i], nullptr, FALSE);
    }
    if (stripBounds) DeleteObject(stripBounds);
}

LRESULT CALLBACK EdgeProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        const auto& colors = current ? current->colors : HighlightOptions{};
        RECT strip{};
        GetClientRect(window, &strip);
        const bool horizontal = Width(strip) > Height(strip);
        const int length = horizontal ? Width(strip) : Height(strip);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        constexpr int dash = 6;
        for (int offset = 0; offset < length; offset += dash) {
            const LONG end = std::min(offset + dash, length);
            const RECT block = horizontal ? RECT{offset, 0, end, strip.bottom} : RECT{0, offset, strip.right, end};
            SetDCBrushColor(dc, (offset / dash) % 2 ? colors.borderAlternate : colors.border);
            FillRect(dc, &block, brush);
        }
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT CALLBACK SelectionMouse(int code, WPARAM wparam, LPARAM lparam) {
    if (code != HC_ACTION || !current || !current->input || !IsRectEmpty(&current->pending))
        return CallNextHookEx(nullptr, code, wparam, lparam);
    const auto& state = *current;
    const auto& mouse = *reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
    switch (wparam) {
    case WM_MOUSEMOVE:
        SetCursor(state.cross);
        if (!state.dragging) return CallNextHookEx(nullptr, code, wparam, lparam);
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        break;
    default:
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    const auto x = std::clamp<LONG>(mouse.pt.x, state.bounds.left, state.bounds.right - 1) - state.bounds.left;
    const auto y = std::clamp<LONG>(mouse.pt.y, state.bounds.top, state.bounds.bottom - 1) - state.bounds.top;
    PostMessageW(state.input, UINT(wparam), 0, MAKELPARAM(x, y));
    return 1;
}

LRESULT CALLBACK InputProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (!current || current->input != window) return DefWindowProcW(window, message, wparam, lparam);
    auto& state = *current;
    switch (message) {
    case WM_LBUTTONDOWN: {
        state.anchor = Pointer(state, lparam);
        state.dragging = true;
        return 0;
    }
    case WM_MOUSEMOVE:
        if (state.dragging) ShowOutline(state, RegionFromPointer(state, lparam));
        return 0;
    case WM_LBUTTONUP:
        if (state.dragging) {
            const auto area = RegionFromPointer(state, lparam);
            if (Width(area) <= 1 || Height(area) <= 1) {
                Finish(false);
                return 0;
            }
            state.dragging = false;
            state.pending = area;
            for (const auto edge : state.edges) ShowWindow(edge, SW_HIDE);
            ShowWindow(window, SW_HIDE);
            // Give the window manager a turn to expose the desktop before the capture.
            if (!SetTimer(window, 1, 24, nullptr)) Finish(true, area);
        }
        return 0;
    case WM_TIMER:
        if (wparam == 1 && !IsRectEmpty(&state.pending)) {
            const auto area = state.pending;
            Finish(true, area);
        }
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) Finish(false);
        return 0;
    case WM_HOTKEY:
        if (wparam == EscapeKey) Finish(false);
        return 0;
    case WM_RBUTTONUP:
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_CLOSE:
        Finish(false);
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}
}

bool OpenLightCapture(HINSTANCE instance, const RECT& bounds, const AdvancedOptions& options,
                      EditorResult result, EditorCallback callback) {
    if (current || IsRectEmpty(&bounds)) return false;
    WNDCLASSW type{};
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    type.lpfnWndProc = InputProc;
    type.lpszClassName = InputClass;
    RegisterClassW(&type);
    type.lpfnWndProc = EdgeProc;
    type.lpszClassName = EdgeClass;
    RegisterClassW(&type);

    current = std::make_unique<Selection>();
    auto& state = *current;
    state.cross = type.hCursor;
    state.desktop = DesktopBounds();
    state.bounds = bounds;
    state.colors = options.highlight;
    state.includeCursor = options.cursor;
    state.previousForeground = GetForegroundWindow();
    state.result = result;
    state.callback = callback;
    state.input = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, InputClass, L"Vyriz",
        WS_POPUP, bounds.left, bounds.top, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!state.input || !SetLayeredWindowAttributes(state.input, 0, 0, LWA_ALPHA)) {
        Finish(false);
        return false;
    }
    for (auto& edge : state.edges) {
        edge = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
            EdgeClass, nullptr, WS_POPUP, 0, 0, 1, 1, state.input, nullptr, instance, nullptr);
        if (!edge || !SetLayeredWindowAttributes(edge, 0, 255, LWA_ALPHA)) {
            Finish(false);
            return false;
        }
    }
    state.mouse = SetWindowsHookExW(WH_MOUSE_LL, SelectionMouse, instance, 0);
    if (!state.mouse) {
        Finish(false);
        return false;
    }
    RegisterHotKey(state.input, EscapeKey, MOD_NOREPEAT, VK_ESCAPE);
    ShowWindow(state.input, SW_SHOW);
    SetForegroundWindow(state.input);
    SetFocus(state.input);
    return true;
}

bool IsLightCaptureOpen() { return bool(current); }
void FocusLightCapture() { if (current) SetForegroundWindow(current->input); }
void CloseLightCapture() { Finish(false); }
