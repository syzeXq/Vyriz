#include "appearance.h"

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
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = L"Шрифты TrueType и OpenType (*.ttf;*.otf)\0*.ttf;*.otf\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return false;

    const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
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
    MessageBoxW(owner, L"Не удалось загрузить шрифт. Выбери файл TrueType (.ttf) или OpenType (.otf).",
                L"Кадр", MB_OK | MB_ICONWARNING);
    return false;
}

PrivateFont::~PrivateFont() {
    if (!file_.empty()) RemoveFontResourceExW(file_.c_str(), FR_PRIVATE, nullptr);
}

bool PrivateFont::load(const std::wstring& file) {
    if (file.empty() || file_ == file) return true;
    if (!file_.empty()) RemoveFontResourceExW(file_.c_str(), FR_PRIVATE, nullptr);
    file_ = file;
    if (AddFontResourceExW(file_.c_str(), FR_PRIVATE, nullptr)) return true;
    file_.clear();
    return false;
}
