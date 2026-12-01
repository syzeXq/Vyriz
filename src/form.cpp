#include "form.h"
#include "i18n.h"
#include "hotkey.h"
#include <commctrl.h>
#include <cwchar>
#include <cstddef>

namespace {
struct Form {
    const Appearance& appearance;
    const wchar_t* title;
    std::vector<InputField>& fields;
    DialogTheme theme;
};

LRESULT CALLBACK ShortcutInput(HWND field, UINT message, WPARAM key, LPARAM flags,
                               UINT_PTR id, DWORD_PTR) {
    constexpr wchar_t snapshotDown[] = L"Kadr.Shortcut.SnapshotDown";
    if (message == WM_KILLFOCUS) RemovePropW(field, snapshotDown);
    if (message == WM_NCDESTROY) {
        RemovePropW(field, snapshotDown);
        RemoveWindowSubclass(field, ShortcutInput, id);
    }
    if (message == WM_CHAR || message == WM_SYSCHAR) return 0;
    if (message == WM_GETDLGCODE) {
        const auto* event = reinterpret_cast<const MSG*>(flags);
        if (event && (event->message == WM_KEYDOWN || event->message == WM_SYSKEYDOWN) &&
            key != VK_TAB && key != VK_ESCAPE && key != VK_RETURN) return DLGC_WANTMESSAGE;
    }
    if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN || (message == WM_KEYUP && key == VK_SNAPSHOT)) {
        if (key == VK_ESCAPE || key == VK_TAB || key == VK_RETURN)
            return DefSubclassProc(field, message, key, flags);
        if (key == VK_BACK) { SetWindowTextW(field, L""); return 0; }

        std::wstring chord;
        if (GetKeyState(VK_CONTROL) & 0x8000) chord += L"Ctrl+";
        if (GetKeyState(VK_SHIFT) & 0x8000) chord += L"Shift+";
        if ((GetKeyState(VK_MENU) & 0x8000) || (flags & (1L << 29))) chord += L"Alt+";
        if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) chord += L"Win+";

        if (key >= VK_F1 && key <= VK_F24) chord += L"F" + std::to_wstring(key - VK_F1 + 1);
        else if (((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) && !chord.empty())
            chord += static_cast<wchar_t>(key);
        else {
            for (const auto& [name, code] : NamedHotkeys) {
                if (key != code || (chord.empty() && key != VK_SNAPSHOT && key != VK_PAUSE)) continue;
                // Print Screen can arrive as a key-up alone. If key-down was handled, keep its modifiers.
                if (key == VK_SNAPSHOT) {
                    if (message == WM_KEYUP && RemovePropW(field, snapshotDown)) return 0;
                    if (message != WM_KEYUP) SetPropW(field, snapshotDown, reinterpret_cast<HANDLE>(1));
                }
                chord += name;
                break;
            }
            if (chord.empty() || chord.back() == L'+') return 0;
        }
        SetWindowTextW(field, chord.c_str());
        SendMessageW(field, EM_SETSEL, 0, -1);
        return 0;
    }
    return DefSubclassProc(field, message, key, flags);
}

INT_PTR CALLBACK FormProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& form = *reinterpret_cast<Form*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(form.title));
        const auto control = [&](const wchar_t* cls, const wchar_t* label, DWORD style,
                                 int x, int y, int width, int height, int id) {
            RECT bounds{x, y, x + width, y + height};
            MapDialogRect(window, &bounds);
            const auto child = CreateWindowExW(0, cls, label, WS_CHILD | WS_VISIBLE | style, bounds.left,
                bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                window, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(child, WM_SETFONT, SendMessageW(window, WM_GETFONT, 0, 0), TRUE);
            return child;
        };
        int y = 10;
        for (std::size_t i = 0; i < form.fields.size(); ++i) {
            const auto& field = form.fields[i];
            const int id = 100 + static_cast<int>(i);
            control(L"STATIC", Tr(field.label.c_str()), SS_LEFT, 10, y + 2, 152, 14, -1);
            if (field.choices.empty()) {
                const auto edit = control(L"EDIT", field.value.c_str(), WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL | (field.recordShortcut ? ES_READONLY : 0),
                                          166, y, 165, 15, id);
                SendMessageW(edit, EM_SETLIMITTEXT, MAX_PATH - 40, 0);
                if (field.recordShortcut) {
                    SetWindowSubclass(edit, ShortcutInput, 1, 0);
                    SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(Tr(L"Press the combination")));
                    SetFocus(edit);
                }
            } else {
                HWND combo = control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                     166, y, 165, 120, id);
                for (const auto& choice : field.choices)
                    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(choice.c_str())));
                SendMessageW(combo, CB_SETCURSEL, FieldNumber(field.value, 0, int(field.choices.size()) - 1, 0), 0);
            }
            y += 20;
        }
        control(L"BUTTON", Tr(L"Apply"), BS_DEFPUSHBUTTON | WS_TABSTOP, 190, y + 2, 67, 16, IDOK);
        control(L"BUTTON", Tr(L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, 264, y + 2, 67, 16, IDCANCEL);
        SendMessageW(window, DM_SETDEFID, IDOK, 0);
        form.theme.apply(window, form.appearance);
        for (std::size_t i = 0; i < form.fields.size(); ++i) {
            if (!form.fields[i].recordShortcut) continue;
            SetFocus(GetDlgItem(window, 100 + static_cast<int>(i)));
            return FALSE;
        }
        return TRUE;
    }
    auto* form = reinterpret_cast<Form*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!form) return FALSE;
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        for (std::size_t i = 0; i < form->fields.size(); ++i) {
            auto& field = form->fields[i];
            const HWND control = GetDlgItem(window, 100 + static_cast<int>(i));
            if (field.choices.empty()) {
                std::vector<wchar_t> text(GetWindowTextLengthW(control) + 1);
                GetWindowTextW(control, text.data(), int(text.size()));
                field.value.assign(text.data());
            } else {
                field.value = std::to_wstring(SendMessageW(control, CB_GETCURSEL, 0, 0));
            }
        }
        EndDialog(window, IDOK);
        return TRUE;
    }
    if ((message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) || message == WM_CLOSE) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    return form->theme.handle(window, message, wparam, lparam);
}
}

bool EditFields(HWND owner, const Appearance& appearance, const wchar_t* title, std::vector<InputField>& fields) {
    struct alignas(DWORD) Template {
        DLGTEMPLATE dialog;
        WORD menu, windowClass, caption, fontSize;
        wchar_t font[9];
    };
    static_assert(offsetof(Template, font) == sizeof(DLGTEMPLATE) + 4 * sizeof(WORD));
    const Template layout{{WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | DS_SETFONT,
                           0, 0, 0, 0, 341, short(40 + fields.size() * 20)}, 0, 0, 0, 9, L"Segoe UI"};
    Form form{appearance, title, fields, {}};
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, owner, FormProc,
                                  reinterpret_cast<LPARAM>(&form)) == IDOK;
}

int FieldNumber(const std::wstring& value, int low, int high, int fallback) {
    wchar_t* end = nullptr;
    const long number = std::wcstol(value.c_str(), &end, 10);
    return end != value.c_str() && !*end && number >= low && number <= high ? int(number) : fallback;
}
