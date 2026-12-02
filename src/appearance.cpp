#include "i18n.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <cwchar>
#include <iterator>
#include <windowsx.h>
#include "appearance.h"
#include "options.h"

#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <vector>

namespace {

COLORREF Mix(COLORREF base, COLORREF overlay, int amount) {
    const auto channel = [amount](int a, int b) { return (a * (100 - amount) + b * amount + 50) / 100; };
    return RGB(channel(GetRValue(base), GetRValue(overlay)), channel(GetGValue(base), GetGValue(overlay)),
               channel(GetBValue(base), GetBValue(overlay)));
}

double Luminance(COLORREF color) {
    const auto linear = [](int value) {
        const double v = value / 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(GetRValue(color)) + 0.7152 * linear(GetGValue(color)) + 0.0722 * linear(GetBValue(color));
}

double Contrast(COLORREF a, COLORREF b) {
    const double x = Luminance(a), y = Luminance(b);
    return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}

COLORREF Ink(COLORREF panel) {
    return Luminance(panel) > 0.179 ? RGB(0, 0, 0) : RGB(255, 255, 255);
}

bool WindowsUsesLightTheme() {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value != 0;
    }
    return Luminance(GetSysColor(COLOR_WINDOW)) > 0.179;
}

unsigned Be16(const unsigned char* p) { return (unsigned(p[0]) << 8) | p[1]; }
unsigned Be32(const unsigned char* p) { return (Be16(p) << 16) | Be16(p + 2); }

bool ReadAt(HANDLE handle, unsigned offset, void* buffer, DWORD size) {
    LARGE_INTEGER location{};
    location.QuadPart = offset;
    DWORD count = 0;
    return SetFilePointerEx(handle, location, nullptr, FILE_BEGIN) &&
           ReadFile(handle, buffer, size, &count, nullptr) && count == size;
}

std::wstring DecodeFamily(const std::vector<unsigned char>& table) {
    if (table.size() < 6 || Be16(table.data()) > 1) return {};
    const unsigned count = Be16(table.data() + 2), strings = Be16(table.data() + 4);
    if (6u + count * 12u > strings || strings > table.size()) return {};

    int best = -1;
    std::wstring family;
    for (unsigned index = 0; index < count; ++index) {
        const auto* record = table.data() + 6u + index * 12u;
        const unsigned platform = Be16(record), encoding = Be16(record + 2), lang = Be16(record + 4);
        const unsigned name = Be16(record + 6), length = Be16(record + 8), offset = Be16(record + 10);
        if ((name != 1 && name != 16) ||
            (platform != 0 && !(platform == 3 && (encoding == 1 || encoding == 10))) ||
            !length || length % 2 || length / 2 >= LF_FACESIZE || strings + offset + length > table.size()) continue;
        const int score = (name == 1 ? 10 : 0) + (platform == 3 ? 3 : 0) +
                          (lang == GetUserDefaultUILanguage() ? 2 : lang == 0x0409 ? 1 : 0);
        if (score <= best) continue;

        std::wstring candidate;
        const auto* text = table.data() + strings + offset;
        for (unsigned pos = 0; pos < length; pos += 2) {
            const auto ch = static_cast<wchar_t>(Be16(text + pos));
            if (ch < L' ') { candidate.clear(); break; }
            candidate.push_back(ch);
        }
        if (!candidate.empty()) {
            family = std::move(candidate);
            best = score;
        }
    }
    return family;
}

std::wstring ReadFontFamily(HANDLE handle) {
    LARGE_INTEGER size{};
    unsigned char header[12]{};
    if (!GetFileSizeEx(handle, &size) || size.QuadPart < 12 || !ReadAt(handle, 0, header, sizeof(header))) return {};

    const unsigned kind = Be32(header);
    if (kind != 0x00010000 && kind != 0x4f54544f && kind != 0x74727565) return {}; // TrueType, OTTO, true.
    const unsigned count = Be16(header + 4);
    if (!count || count > 4096 || 12 + count * 16 > size.QuadPart) return {};
    std::vector<unsigned char> directory(count * 16u);
    if (!ReadAt(handle, 12, directory.data(), static_cast<DWORD>(directory.size()))) return {};
    for (unsigned i = 0; i < count; ++i) {
        const auto* entry = directory.data() + i * 16u;
        if (std::memcmp(entry, "name", 4) != 0) continue;
        const unsigned offset = Be32(entry + 8), length = Be32(entry + 12);
        if (length < 6 || length > 1024 * 1024 || static_cast<unsigned long long>(offset) + length >
            static_cast<unsigned long long>(size.QuadPart)) return {};
        std::vector<unsigned char> names(length);
        return ReadAt(handle, offset, names.data(), length) ? DecodeFamily(names) : std::wstring{};
    }
    return {};
}

}  // namespace

Palette UsePalette(const Appearance& settings) {
    const bool light = settings.theme == Theme::Light ||
                       (settings.theme == Theme::System && WindowsUsesLightTheme());
    const COLORREF panel = settings.panel != CLR_INVALID ? settings.panel
                         : light ? RGB(248, 251, 253) : RGB(23, 29, 38);
    const COLORREF ink = Ink(panel);
    const COLORREF accent = settings.accent;
    const COLORREF accentText = Contrast(panel, accent) >= 4.5 ? accent : Mix(ink, accent, 20);
    const COLORREF primaryInk = Ink(accent);
    const COLORREF accentHover = Mix(accent, Ink(primaryInk), 10);
    const COLORREF guide = Ink(accent);
    return {panel, Mix(panel, ink, 24), ink, Mix(panel, ink, 75), Mix(panel, ink, 44), Mix(panel, ink, 15),
            accent, accentText, primaryInk, Ink(accentHover) == primaryInk ? accentHover : accent,
            Mix(panel, accent, 24), Mix(panel, accent, 55), guide};
}

bool PickColor(HWND owner, COLORREF& color, COLORREF (&custom)[16]) {
    CHOOSECOLORW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.rgbResult = color;
    dialog.lpCustColors = custom;
    dialog.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&dialog)) return false;
    color = dialog.rgbResult;
    return true;
}

bool PickScreenFont(HWND owner, FontChoice& choice) {
    LOGFONTW face{};
    std::wcsncpy(face.lfFaceName, choice.face.c_str(), LF_FACESIZE - 1);
    face.lfHeight = -13;
    face.lfWeight = FW_NORMAL;
    face.lfCharSet = DEFAULT_CHARSET;
    CHOOSEFONTW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpLogFont = &face;
    dialog.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS |
                   CF_FORCEFONTEXIST | CF_NOSTYLESEL | CF_NOSIZESEL;
    if (!ChooseFontW(&dialog)) return false;
    choice = {face.lfFaceName, {}};
    return true;
}

bool PickFontFile(HWND owner, FontChoice& choice) {
    const auto path = PickPath(owner, false, Tr(L"TrueType and OpenType fonts (*.ttf;*.otf)\0*.ttf;*.otf\0"), nullptr);
    if (path.empty()) return false;

    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        auto face = ReadFontFamily(file);
        CloseHandle(file);
        PrivateFont verify;
        if (!face.empty() && verify.load(path)) {
            choice = {std::move(face), path};
            return true;
        }
    }
    MessageBoxW(owner, Tr(L"Could not load the font. Choose a TrueType (.ttf) or OpenType (.otf) file."),
                L"Vyriz", MB_OK | MB_ICONWARNING);
    return false;
}

PrivateFont::~PrivateFont() {
    if (!file_.empty()) RemoveFontResourceExW(file_.c_str(), FR_PRIVATE, nullptr);
}

bool PrivateFont::load(const std::wstring& file) {
    if (file_ == file) return true;
    if (!file_.empty()) RemoveFontResourceExW(file_.c_str(), FR_PRIVATE, nullptr);
    file_ = file;
    if (file_.empty() || AddFontResourceExW(file_.c_str(), FR_PRIVATE, nullptr)) return true;
    file_.clear();
    return false;
}

void ApplyFontFace(LOGFONTW& font, const FontChoice& choice, PrivateFont& resource) {
    if (resource.load(choice.file) && !choice.face.empty()) {
        std::wcsncpy(font.lfFaceName, choice.face.c_str(), LF_FACESIZE - 1);
        font.lfFaceName[LF_FACESIZE - 1] = L'\0';
    }
}

DialogTheme::~DialogTheme() { if (brush_) DeleteObject(brush_); }

void DialogTheme::apply(HWND window, const Appearance& appearance, bool polished) {
    polished_ = polished;
    if (brush_) DeleteObject(brush_);
    brush_ = nullptr;
    palette_ = UsePalette(appearance);
    const bool dark = GetRValue(palette_.panel) + GetGValue(palette_.panel) + GetBValue(palette_.panel) < 330;
    BOOL darkCaption = dark;
    if (FAILED(DwmSetWindowAttribute(window, 20, &darkCaption, sizeof(darkCaption))))
        DwmSetWindowAttribute(window, 19, &darkCaption, sizeof(darkCaption));
    HIGHCONTRASTW contrast{sizeof(contrast), 0, nullptr};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON)) return;
    brush_ = CreateSolidBrush(palette_.panel);
    for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        wchar_t type[16]{};
        GetClassNameW(child, type, std::size(type));
        if (!std::wcscmp(type, L"Button"))
            SetWindowSubclass(child, ButtonProc, 1, reinterpret_cast<DWORD_PTR>(this));
        else if (polished_ && !std::wcscmp(type, L"ComboBox"))
            SetWindowSubclass(child, ComboProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

INT_PTR DialogTheme::handle(HWND window, UINT message, WPARAM dc, LPARAM control) const {
    if (!brush_) return FALSE;
    HDC target = reinterpret_cast<HDC>(dc);
    if (message == WM_ERASEBKGND) {
        RECT area{};
        GetClientRect(window, &area);
        FillRect(target, &area, brush_);
        return TRUE;
    }
    if (message != WM_CTLCOLORDLG && message != WM_CTLCOLORSTATIC && message != WM_CTLCOLOREDIT &&
        message != WM_CTLCOLORLISTBOX && message != WM_CTLCOLORBTN) return FALSE;
    SetTextColor(target, control && !IsWindowEnabled(reinterpret_cast<HWND>(control)) ? palette_.muted : palette_.text);
    SetBkColor(target, palette_.panel);
    return reinterpret_cast<INT_PTR>(brush_);
}

namespace {
std::wstring ComboLabel(HWND control, int row) {
    if (row < 0) return {};
    const auto length = SendMessageW(control, CB_GETLBTEXTLEN, row, 0);
    if (length < 0 || length > 512) return {};
    std::wstring text(length + 1, L'\0');
    if (SendMessageW(control, CB_GETLBTEXT, row, reinterpret_cast<LPARAM>(text.data())) == CB_ERR) return {};
    text.resize(length);
    return text;
}

void Surface(HDC dc, const RECT& area, COLORREF fill, COLORREF stroke, int radius) {
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, stroke);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, radius, radius);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}
} // namespace

bool DialogTheme::drawCombo(const DRAWITEMSTRUCT& item) const {
    if (item.CtlType != ODT_COMBOBOX) return false;
    RECT rect = item.rcItem;
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
    const COLORREF back = brush_ ? (selected ? palette_.selected : palette_.panel) :
                                   GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW);
    const COLORREF ink = brush_ ? (disabled ? palette_.disabled : palette_.text) :
                         GetSysColor(disabled ? COLOR_GRAYTEXT : selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
    SetDCBrushColor(item.hDC, back);
    FillRect(item.hDC, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    const auto font = reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
    const auto previous = font ? SelectObject(item.hDC, font) : nullptr;
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, ink);
    const auto label = ComboLabel(item.hwndItem, static_cast<int>(item.itemID));
    rect.left += std::max(6, Height(rect) / 4);
    DrawTextW(item.hDC, label.c_str(), -1, &rect, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (previous) SelectObject(item.hDC, previous);
    return true;
}

LRESULT CALLBACK DialogTheme::ComboProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                       UINT_PTR id, DWORD_PTR data) {
    const auto& theme = *reinterpret_cast<const DialogTheme*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, ComboProc, id);
    if (message == WM_PAINT && theme.brush_) {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        RECT box{};
        GetClientRect(window, &box);
        const auto& colors = theme.palette_;
        FillRect(dc, &box, theme.brush_);
        const bool focus = GetFocus() == window || SendMessageW(window, CB_GETDROPPEDSTATE, 0, 0);
        Surface(dc, box, colors.hover, focus ? colors.accent : colors.border, std::max(5, Height(box) / 3));
        const int inset = std::max(6, Height(box) / 4);
        RECT text{box.left + inset, box.top, box.right - (inset * 3), box.bottom};
        const auto font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
        const auto previous = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, IsWindowEnabled(window) ? colors.text : colors.disabled);
        const auto label = ComboLabel(window, int(SendMessageW(window, CB_GETCURSEL, 0, 0)));
        DrawTextW(dc, label.c_str(), -1, &text, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (previous) SelectObject(dc, previous);
        const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
        SetDCPenColor(dc, colors.muted);
        const int x = box.right - inset * 2, y = Height(box) / 2;
        MoveToEx(dc, x - 3, y - 2, nullptr);
        LineTo(dc, x, y + 1);
        LineTo(dc, x + 4, y - 3);
        SelectObject(dc, pen);
        EndPaint(window, &paint);
        return 0;
    }
    const auto result = DefSubclassProc(window, message, wparam, lparam);
    switch (message) {
    case CB_SETCURSEL: case CB_SHOWDROPDOWN: case WM_KEYDOWN: case WM_MOUSEWHEEL:
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case WM_LBUTTONDOWN: case WM_LBUTTONUP:
        InvalidateRect(window, nullptr, FALSE);
        break;
    default: break;
    }
    return result;
}

LRESULT CALLBACK DialogTheme::ButtonProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR data) {
    const auto& theme = *reinterpret_cast<const DialogTheme*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, ButtonProc, id);
    if (message != WM_PAINT || !theme.brush_) {
        const auto result = DefSubclassProc(window, message, wparam, lparam);
        switch (message) {
        case BM_SETCHECK: case BM_SETSTATE: case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE:
        case WM_SETTEXT: case WM_LBUTTONUP: case WM_LBUTTONDOWN:
            InvalidateRect(window, nullptr, FALSE);
            break;
        default: break;
        }
        return result;
    }
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window, &paint);
    RECT area{};
    GetClientRect(window, &area);
    const auto& colors = theme.palette_;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const bool pushlike = style & BS_PUSHLIKE;
    const auto type = style & BS_TYPEMASK;
    const bool checkbox = type == BS_AUTOCHECKBOX || type == BS_CHECKBOX;
    const bool navigation = theme.polished_ && pushlike && (type == BS_AUTORADIOBUTTON || type == BS_RADIOBUTTON);
    const bool check = SendMessageW(window, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool pushed = SendMessageW(window, BM_GETSTATE, 0, 0) & BST_PUSHED;
    const bool primary = type == BS_DEFPUSHBUTTON;
    const bool focus = GetFocus() == window;
    const auto fill = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    const auto back = primary ? colors.accent : pushed || (pushlike && check) ? colors.selected :
        checkbox || navigation ? colors.panel : colors.hover;
    if (theme.polished_ && !checkbox) {
        FillRect(dc, &area, theme.brush_);
        const auto outline = focus ? colors.accent : navigation ? back : colors.border;
        Surface(dc, area, back, outline, std::max(6, Height(area) / 3));
        if (navigation && check) {
            const LONG offset = std::max<LONG>(4, Height(area) / 4);
            RECT rail{area.left + 3, area.top + offset, area.left + 6, area.bottom - offset};
            SetDCBrushColor(dc, colors.accent);
            FillRect(dc, &rail, fill);
        }
        if (navigation) area.left += std::max(14, Height(area) / 2);
    } else if (!checkbox) {
        SetDCBrushColor(dc, back);
        FillRect(dc, &area, fill);
        SetDCBrushColor(dc, focus || (pushlike && check) ? colors.accent : colors.border);
        FrameRect(dc, &area, fill);
    } else {
        FillRect(dc, &area, theme.brush_);
        const LONG edge = std::max<LONG>(12, std::min<LONG>(16, area.bottom - 4));
        RECT box{1, (area.bottom - edge) / 2, edge + 1, (area.bottom + edge) / 2};
        SetDCBrushColor(dc, check ? colors.accent : colors.hover);
        FillRect(dc, &box, fill);
        SetDCBrushColor(dc, focus ? colors.accent : colors.border);
        FrameRect(dc, &box, fill);
        if (check) {
            HPEN pen = CreatePen(PS_SOLID, 2, colors.onAccent);
            HGDIOBJ previous = SelectObject(dc, pen);
            MoveToEx(dc, box.left + 3, box.top + edge / 2, nullptr);
            LineTo(dc, box.left + edge / 2 - 1, box.bottom - 4);
            LineTo(dc, box.right - 3, box.top + 4);
            SelectObject(dc, previous);
            DeleteObject(pen);
        }
        area.left += edge + 6;
    }
    wchar_t text[260]{};
    GetWindowTextW(window, text, std::size(text));
    const auto font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
    const auto oldFont = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, !IsWindowEnabled(window) ? colors.disabled : primary ? colors.onAccent : colors.text);
    DrawTextW(dc, text, -1, &area, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | (checkbox || navigation ? DT_LEFT : DT_CENTER));
    if (oldFont) SelectObject(dc, oldFont);
    EndPaint(window, &paint);
    return 0;
}
