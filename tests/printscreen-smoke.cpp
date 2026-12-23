#include "../src/hotkey.h"
#include <cassert>

int main() {
    PrintScreenFallback fallback;
    RAWKEYBOARD key{};
    key.VKey = 'A';
    assert(!fallback.input(key, 10, false));
    key.VKey = VK_SNAPSHOT;
    assert(fallback.input(key, 20, false));
    assert(!fallback.input(key, 30, false));
    fallback.hotkey(35);
    assert(!fallback.pending);
    key.Flags = RI_KEY_BREAK;
    assert(!fallback.input(key, 40, false));
    fallback.hotkey(300);
    assert(!fallback.input(key, 299, false));
    assert(!fallback.input(key, 301, false));
    assert(fallback.input(key, 600, false));
    assert(fallback.pending);
    fallback = {};
    key.Flags = 0;
    assert(!fallback.input(key, 700, true));
    key.Flags = RI_KEY_BREAK;
    assert(!fallback.input(key, 800, false));
    fallback.hotkey(0xfffffff0);
    assert(!fallback.input(key, 5, false));
}
