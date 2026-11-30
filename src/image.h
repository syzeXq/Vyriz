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
    {L"PNG", L".png", L"Без потерь. Подходит для текста, интерфейсов и точной передачи цветов."},
    {L"JPEG", L".jpg", L"Сжатие с потерями. Чем выше качество, тем больше файл. 100 — максимум для JPEG."},
    {L"BMP", L".bmp", L"Без потерь и без сжатия. Быстрая запись, крупные файлы."},
    {L"TIFF", L".tiff", L"Без потерь. Подходит для дальнейшей обработки и архивирования."},
};

RECT DesktopBounds();
bool CopyImage(HWND owner, const Image& image);
bool EnsureFolder(const std::wstring& folder);
bool SaveImage(const Image& image, const std::wstring& folder, const std::wstring& name,
               ExportOptions options = {});
std::wstring JoinPath(const std::wstring& folder, const std::wstring& name);
