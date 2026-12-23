#pragma once
#include <windows.h>
#include <utility>

inline constexpr std::pair<const wchar_t*, UINT> NamedHotkeys[]{
    {L"Print Screen", VK_SNAPSHOT}, {L"Insert", VK_INSERT}, {L"Home", VK_HOME}, {L"End", VK_END},
    {L"Delete", VK_DELETE}, {L"Page Up", VK_PRIOR}, {L"Page Down", VK_NEXT}, {L"Space", VK_SPACE},
    {L"Pause", VK_PAUSE}, {L"Up", VK_UP}, {L"Down", VK_DOWN}, {L"Left", VK_LEFT}, {L"Right", VK_RIGHT},
};

// WM_HOTKEY normally arrives before the matching WM_INPUT, but either can
// arrive first. Keep only Print Screen state, never other keystrokes.
struct PrintScreenFallback {
    bool held = false, pending = false, seenHotkey = false;
    DWORD lastHotkey = 0;

    bool recent(DWORD time) const {
        // A priority WM_HOTKEY may overtake an older raw packet in the queue.
        return seenHotkey && (time - lastHotkey < 180 || lastHotkey - time < 180);
    }

    bool input(const RAWKEYBOARD& key, DWORD time, bool modified) {
        if (key.VKey != VK_SNAPSHOT) return false;
        const bool wasHeld = held;
        held = !(key.Flags & RI_KEY_BREAK);
        // Some keyboards send only the break packet for Print Screen.
        if (wasHeld || modified || pending || recent(time)) return false;
        pending = true;
        return true;
    }

    void hotkey(DWORD time) {
        pending = false;
        seenHotkey = true;
        lastHotkey = time;
    }
};
