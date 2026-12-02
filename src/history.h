#pragma once

#include "appearance.h"
#include <atomic>
#include <vector>

struct CaptureEntry {
    std::wstring path;
    FILETIME time;
};

std::vector<CaptureEntry> CollectCaptureFiles(const std::vector<std::wstring>& folders,
    const std::vector<std::wstring>& known, std::size_t limit, const std::atomic<bool>* cancelled = nullptr);

class HistoryIndex {
public:
    void setPath(std::wstring path);
    void remember(const std::wstring& capture);
    bool flush();
    const std::vector<std::wstring>& saved();
    const std::vector<std::wstring>& favorites();
    bool isFavorite(const std::wstring& capture);
    bool toggleFavorite(const std::wstring& capture);
private:
    void load();
    std::wstring path_;
    std::vector<std::wstring> saved_, favorites_;
    bool loaded_ = false, dirty_ = false;
};

enum class HistoryAction { None, Open, Copy, Reveal };
struct HistorySelection {
    HistoryAction action = HistoryAction::None;
    std::wstring path;
};

HistorySelection ShowCaptureHistory(HWND owner, const Appearance& appearance, HistoryIndex& index,
    std::vector<std::wstring> folders, std::vector<std::wstring> recent);
