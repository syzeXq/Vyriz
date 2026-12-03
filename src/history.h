#pragma once

#include "appearance.h"
#include "image.h"
#include "history_tools.h"
#include <functional>
#include <atomic>
#include <vector>

std::vector<CaptureEntry> CollectCaptureFiles(const std::vector<std::wstring>& folders,
    const std::vector<std::wstring>& known, std::size_t limit, const std::atomic<bool>* cancelled = nullptr);

class HistoryIndex {
public:
    void setPath(std::wstring path);
    std::wstring textPath() const { return path_.empty() ? std::wstring{} : path_ + L".ocr"; }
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

enum class HistoryAction { None, Open, Reveal, Share, Batch, Report };
struct HistorySelection {
    HistoryAction action = HistoryAction::None;
    std::wstring path;
    Image combined;
    std::vector<std::wstring> selected;
};

using HistoryLink = std::function<std::wstring(const std::wstring&)>;
using HistoryCopy = std::function<bool(const std::wstring&)>;
HistorySelection ShowCaptureHistory(HWND owner, const Appearance& appearance, HistoryIndex& index,
    std::vector<std::wstring> folders, std::vector<std::wstring> recent, const HistoryLink& link,
    const HistoryCopy& copy, const HistoryCopy& copyLink, int memoryMiB, const std::wstring& language);
