#pragma once

#include <windows.h>
#include <shellapi.h>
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

    static Image Allocate(int width, int height, bool transferable = false);
    static Image Capture(RECT screen, bool cursor = false);
    bool captureInto(RECT screen);
    Image crop(RECT rect) const;

private:
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previous_ = nullptr;
    void reset();
};

struct ImportSize {
    int megapixels;
    const wchar_t* name;
};

inline constexpr ImportSize ImportSizes[]{
    {2, L"Up to 2 MP"}, {4, L"Up to 4 MP"}, {8, L"Up to 8 MP"}, {16, L"Up to 16 MP"},
    {32, L"Up to 32 MP"}, {0, L"Original if it fits"},
};
inline constexpr int DefaultImportMegapixels = 8;

struct ImportedImage {
    Image image;
    bool scaled = false;
};

ImportedImage LoadPicture(const wchar_t* filename, int megapixels);
SIZE ReadPictureSize(const wchar_t* filename);
ImportedImage LoadPictureWithin(const wchar_t* filename, std::size_t bytes, bool transferable = false);
Image LoadThumbnail(const wchar_t* filename);
std::wstring DroppedPicture(HDROP drop, POINT* point = nullptr);

enum class ImageFormat { Png, Jpeg, Bmp, Tiff, Count };

struct ExportOptions {
    ImageFormat format = ImageFormat::Png;
    int jpegQuality = 100;
};

struct ImageFormatInfo {
    const wchar_t* name;
    const wchar_t* extension;
    const wchar_t* description;
};

inline constexpr ImageFormatInfo ImageFormats[] = {
    {L"PNG", L".png", L"Lossless. Best for text, interfaces and exact colors."},
    {L"JPEG", L".jpg", L"Lossy compression. Higher quality means larger files. JPEG quality tops out at 100."},
    {L"BMP", L".bmp", L"Lossless and uncompressed. Quick saves, larger files."},
    {L"TIFF", L".tiff", L"Lossless. Useful for editing and archiving."},
};

RECT DesktopBounds();
bool CopyImage(HWND owner, const Image& image);
bool EnsureFolder(const std::wstring& folder);
bool SaveImage(const Image& image, const std::wstring& folder, const std::wstring& name,
               ExportOptions options = {}, std::wstring* savedPath = nullptr);
std::wstring JoinPath(const std::wstring& folder, const std::wstring& name);
