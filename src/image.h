#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

inline int Width(RECT rect) { return rect.right - rect.left; }
inline int Height(RECT rect) { return rect.bottom - rect.top; }

class Image {
public:
    HDC dc = nullptr;
    std::uint32_t* pixels = nullptr;
    int width = 0;
    int height = 0;

    Image() = default;
    ~Image();
    Image(Image&& other) noexcept;
    Image& operator=(Image&& other) noexcept;

    explicit operator bool() const { return pixels != nullptr; }
    std::size_t bytes() const { return std::size_t(width) * height * 4; }
    RECT bounds() const { return {0, 0, width, height}; }

    static Image Allocate(int width, int height);
    static Image Capture(RECT screen);
    bool captureInto(RECT screen);
    Image crop(RECT rect) const;

private:
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previous_ = nullptr;
    void reset();
};

RECT DesktopBounds();
bool CopyImage(HWND owner, const Image& image);
bool EnsureFolder(const std::wstring& folder);
bool SavePng(const Image& image, const std::wstring& folder, const std::wstring& name);
std::wstring JoinPath(const std::wstring& folder, const std::wstring& name);
