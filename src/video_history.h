#pragma once

#include "appearance.h"
#include <vector>

enum class VideoHistoryAction { None, Open, Reveal, Trim, Frame, Join, Marker };

struct VideoHistorySelection {
    VideoHistoryAction action = VideoHistoryAction::None;
    std::wstring path;
    std::vector<std::wstring> parts;
};

VideoHistorySelection ShowVideoHistory(HWND owner, const Appearance& appearance,
    const std::vector<std::wstring>& folders, const std::vector<std::wstring>& known, bool canProcess, const std::wstring& onlySession = {});
struct RecordingMarkerPosition {
    int sessionMs, partMs;
    std::wstring part;
};

std::vector<RecordingMarkerPosition> RecordingMarkers(const std::vector<std::wstring>& files);
