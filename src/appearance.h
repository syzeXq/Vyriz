#pragma once

#include <windows.h>
#include <string>

inline constexpr wchar_t DefaultFont[] = L"Segoe UI";
inline constexpr COLORREF DefaultAccent = RGB(119, 232, 205);
inline constexpr COLORREF DefaultPenColor = RGB(255, 72, 64);

enum class Theme { Dark, Light, System, Count };

struct FontChoice {
    std::wstring face = DefaultFont;
    std::wstring file;
};

struct Appearance {
    Theme theme = Theme::Dark;
    COLORREF accent = DefaultAccent;
    COLORREF panel = CLR_INVALID;
    COLORREF pen = DefaultPenColor;
    int penSize = 4;
    FontChoice toolbarFont;
    FontChoice textFont;
    FontChoice settingsFont;
    FontChoice trayFont{L"", L""};
};

struct Palette {
    COLORREF panel, border, text, muted, disabled, hover;
    COLORREF accent, accentText, onAccent, accentHover, selected, selectedBorder, guide;
};

Palette UsePalette(const Appearance& settings);
bool PickColor(HWND owner, COLORREF& color, COLORREF (&custom)[16]);
bool PickScreenFont(HWND owner, FontChoice& choice);
bool PickFontFile(HWND owner, FontChoice& choice);

class PrivateFont {
public:
    PrivateFont() = default;
    ~PrivateFont();
    PrivateFont(const PrivateFont&) = delete;
    PrivateFont& operator=(const PrivateFont&) = delete;
    bool load(const std::wstring& file);
private:
    std::wstring file_;
};

void ApplyFontFace(LOGFONTW& font, const FontChoice& choice, PrivateFont& resource);

class DialogTheme {
public:
    ~DialogTheme();
    void apply(HWND window, const Appearance& appearance, bool polished = false);
    bool drawCombo(const DRAWITEMSTRUCT& item) const;
    INT_PTR handle(HWND window, UINT message, WPARAM dc, LPARAM control) const;
    HBRUSH brush() const { return brush_; }
    bool active() const { return brush_ != nullptr; }
private:
    Palette palette_{};
    bool polished_ = false;
    HBRUSH brush_ = nullptr;
    static LRESULT CALLBACK ButtonProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR theme);
    static LRESULT CALLBACK ComboProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                       UINT_PTR id, DWORD_PTR theme);
};
