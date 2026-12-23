#include "tray_menu.h"
#include <algorithm>

TrayMenu::TrayMenu(const Appearance& appearance) : root_(CreatePopupMenu()), palette_(UsePalette(appearance)) {
    HIGHCONTRASTW contrast{sizeof(contrast), 0, nullptr};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON)) return;
    background_ = CreateSolidBrush(palette_.panel);
    if (HDC dc = GetDC(nullptr)) {
        dpi_ = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(nullptr, dc);
    }
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
        ApplyFontFace(metrics.lfMenuFont, appearance.trayFont, fontResource_);
        font_ = CreateFontIndirectW(&metrics.lfMenuFont);
    }
    MENUINFO info{sizeof(info), MIM_BACKGROUND, 0, 0, background_, 0, 0};
    if (root_ && background_) SetMenuInfo(root_, &info);
}

TrayMenu::~TrayMenu() {
    if (root_) DestroyMenu(root_);
    if (background_) DeleteObject(background_);
    if (font_) DeleteObject(font_);
}

void TrayMenu::insert(HMENU menu, UINT id, std::wstring title, bool enabled, HMENU child, bool separator) {
    if (!menu) return;
    const auto tab = title.find(L'\t');
    auto label = title.substr(0, tab);
    auto shortcut = tab == title.npos ? std::wstring{} : title.substr(tab + 1);
    items_.push_back({std::move(title), std::move(label), std::move(shortcut), child != nullptr, separator});
    auto& entry = items_.back();
    MENUITEMINFOW item{};
    item.cbSize = sizeof(item);
    item.fMask = MIIM_ID | MIIM_FTYPE | MIIM_STRING | MIIM_STATE;
    item.fState = enabled ? MFS_ENABLED : MFS_DISABLED;
    item.fType = (background_ ? MFT_OWNERDRAW : MFT_STRING) | (separator ? MFT_SEPARATOR : 0);
    item.wID = id;
    item.dwTypeData = entry.title.data();
    if (background_) {
        item.fMask |= MIIM_DATA;
        item.dwItemData = reinterpret_cast<ULONG_PTR>(&entry);
    }
    if (child) {
        item.fMask |= MIIM_SUBMENU;
        item.hSubMenu = child;
    }
    if (!InsertMenuItemW(menu, static_cast<UINT>(GetMenuItemCount(menu)), TRUE, &item) && child) DestroyMenu(child);
}

HMENU TrayMenu::submenu(HMENU parent, const wchar_t* title) {
    if (!parent) return nullptr;
    HMENU child = CreatePopupMenu();
    if (!child) return nullptr;
    MENUINFO info{sizeof(info), MIM_BACKGROUND, 0, 0, background_, 0, 0};
    if (background_) SetMenuInfo(child, &info);
    insert(parent, 0, title, true, child);
    return IsMenu(child) ? child : nullptr;
}

void TrayMenu::add(HMENU menu, UINT id, std::wstring title, bool enabled) {
    insert(menu, id, std::move(title), enabled);
}

void TrayMenu::separator(HMENU menu) {
    insert(menu, 0, {}, false, nullptr, true);
}

bool TrayMenu::measure(MEASUREITEMSTRUCT& item) const {
    if (item.CtlType != ODT_MENU || !item.itemData) return false;
    const auto& entry = *reinterpret_cast<const Entry*>(item.itemData);
    if (entry.separator) {
        item.itemWidth = 0;
        item.itemHeight = scale(7);
        return true;
    }
    SIZE label{}, shortcut{};
    if (HDC dc = GetDC(nullptr)) {
        const HGDIOBJ font = font_ ? SelectObject(dc, font_) : nullptr;
        RECT text{};
        DrawTextW(dc, entry.label.c_str(), -1, &text, DT_CALCRECT | DT_SINGLELINE);
        label = {text.right, text.bottom};
        GetTextExtentPoint32W(dc, entry.shortcut.c_str(), static_cast<int>(entry.shortcut.size()), &shortcut);
        if (font) SelectObject(dc, font);
        ReleaseDC(nullptr, dc);
    }
    item.itemWidth = std::max<LONG>(scale(154), label.cx + shortcut.cx + scale(entry.shortcut.empty() ? 28 : 54));
    item.itemHeight = std::max<LONG>(scale(26), label.cy + scale(10));
    return true;
}

bool TrayMenu::draw(const DRAWITEMSTRUCT& item) const {
    if (item.CtlType != ODT_MENU || !item.itemData) return false;
    const auto& entry = *reinterpret_cast<const Entry*>(item.itemData);
    const HDC dc = item.hDC;
    const int saved = SaveDC(dc);
    RECT box = item.rcItem;
    const auto fill = [dc](const RECT& rect, COLORREF color) {
        SetDCBrushColor(dc, color);
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    fill(box, palette_.panel);
    if (entry.separator) {
        const int y = (box.top + box.bottom) / 2;
        fill({box.left + scale(10), y, box.right - scale(10), y + 1}, palette_.border);
    } else {
        const bool disabled = (item.itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
        const bool selected = (item.itemState & ODS_SELECTED) && !disabled;
        if (selected) {
            RECT hover = box;
            InflateRect(&hover, -scale(3), -1);
            SelectObject(dc, GetStockObject(NULL_PEN));
            SelectObject(dc, GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc, palette_.hover);
            RoundRect(dc, hover.left, hover.top, hover.right, hover.bottom, scale(9), scale(9));
        }
        if (font_) SelectObject(dc, font_);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, disabled ? palette_.disabled : palette_.text);
        box.left += scale(10);
        box.right -= scale(12);
        constexpr UINT flags = DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
        DrawTextW(dc, entry.label.c_str(), -1, &box, flags | ((item.itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
        if (!entry.shortcut.empty()) {
            SetTextColor(dc, disabled ? palette_.disabled : palette_.muted);
            DrawTextW(dc, entry.shortcut.c_str(), -1, &box, flags | DT_NOPREFIX | DT_RIGHT);
        }
        if (entry.submenu) {
            // Draw the chevron in the menu palette, at the trailing edge of the row.
            const int x = item.rcItem.right - scale(9), y = (item.rcItem.top + item.rcItem.bottom) / 2;
            SelectObject(dc, GetStockObject(DC_PEN));
            SetDCPenColor(dc, palette_.muted);
            MoveToEx(dc, x - scale(2), y - scale(3), nullptr);
            LineTo(dc, x + scale(1), y);
            LineTo(dc, x - scale(2), y + scale(3));
        }
    }
    if (saved) RestoreDC(dc, saved);
    return true;
}
