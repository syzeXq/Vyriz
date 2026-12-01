#pragma once
#include <windows.h>
#include <utility>

inline constexpr std::pair<const wchar_t*, UINT> NamedHotkeys[]{
    {L"Print Screen", VK_SNAPSHOT}, {L"Insert", VK_INSERT}, {L"Home", VK_HOME}, {L"End", VK_END},
    {L"Delete", VK_DELETE}, {L"Page Up", VK_PRIOR}, {L"Page Down", VK_NEXT}, {L"Space", VK_SPACE},
    {L"Pause", VK_PAUSE}, {L"Up", VK_UP}, {L"Down", VK_DOWN}, {L"Left", VK_LEFT}, {L"Right", VK_RIGHT},
};
