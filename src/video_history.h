#pragma once

#include "appearance.h"
#include <vector>

enum class VideoHistoryAction { None, Open, Reveal, Trim };

struct VideoHistorySelection {
    VideoHistoryAction action = VideoHistoryAction::None;
    std::wstring path;
};

VideoHistorySelection ShowVideoHistory(HWND owner, const Appearance& appearance,
    const std::vector<std::wstring>& folders, const std::vector<std::wstring>& known, bool canTrim);
