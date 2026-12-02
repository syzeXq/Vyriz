#pragma once

#include "appearance.h"
#include <list>

class TrayMenu {
public:
    explicit TrayMenu(const Appearance& appearance);
    ~TrayMenu();
    TrayMenu(const TrayMenu&) = delete;
    TrayMenu& operator=(const TrayMenu&) = delete;

    HMENU root() const { return root_; }
    HMENU submenu(HMENU parent, const wchar_t* title);
    void add(HMENU menu, UINT id, std::wstring title, bool enabled = true);
    void separator(HMENU menu);
    bool measure(MEASUREITEMSTRUCT& item) const;
    bool draw(const DRAWITEMSTRUCT& item) const;

private:
    struct Entry {
        std::wstring title, label, shortcut;
        bool submenu, separator;
    };
    void insert(HMENU menu, UINT id, std::wstring title, bool enabled, HMENU child = nullptr, bool separator = false);
    int scale(int px) const { return MulDiv(px, dpi_, 96); }

    HMENU root_ = nullptr;
    HBRUSH background_ = nullptr;
    HFONT font_ = nullptr;
    PrivateFont fontResource_;
    Palette palette_{};
    int dpi_ = 96;
    std::list<Entry> items_;
};
