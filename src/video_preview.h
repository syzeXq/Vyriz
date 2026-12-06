#pragma once

#include "appearance.h"
#include "image.h"

enum class VideoFrameAction { None, Save, Copy, Edit };

struct VideoFrameSelection {
    VideoFrameAction action = VideoFrameAction::None;
    Image frame;
    std::wstring destination;
};

VideoFrameSelection PreviewVideoFrame(HWND owner, const Appearance& appearance, const std::wstring& source,
                                     int initialMs, std::size_t budget);
