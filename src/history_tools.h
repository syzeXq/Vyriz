#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <map>
#include <vector>

struct CaptureStamp {
    FILETIME modified{}, created{};
    std::uint64_t bytes = 0;
    bool operator==(const CaptureStamp& other) const {
        return CompareFileTime(&modified, &other.modified) == 0 &&
               CompareFileTime(&created, &other.created) == 0 && bytes == other.bytes;
    }
};

struct CaptureEntry {
    std::wstring path;
    CaptureStamp stamp;
};

bool ReadCapture(const std::wstring& path, CaptureStamp& stamp);
std::wstring SearchText(std::wstring_view value);

class CaptureTextIndex {
public:
    void load(std::wstring path);
    bool flush();
    bool contains(const CaptureEntry& entry, std::wstring_view query) const;
    void remember(const CaptureEntry& entry, std::wstring_view text);
    void forget(const std::wstring& path);
    bool clear();
    bool canSave() const { return !path_.empty(); }
    bool empty() const { return entries_.empty(); }
private:
    struct Item {
        CaptureStamp stamp;
        std::wstring text;
        std::uint64_t sequence;
    };
    struct PathLess {
        bool operator()(const std::wstring& a, const std::wstring& b) const;
    };
    std::wstring path_;
    std::map<std::wstring, Item, PathLess> entries_;
    std::uint64_t sequence_ = 0;
    bool dirty_ = false;
};

bool CanRecycleCapture(const std::wstring& path);
std::vector<std::wstring> RecycleCaptures(HWND owner, const std::vector<CaptureEntry>& entries);
