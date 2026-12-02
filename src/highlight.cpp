#include "highlight.h"
#include <algorithm>

namespace {
std::uint32_t Premultiply(COLORREF color, int opacity) {
    const unsigned alpha = MulDiv(opacity, 255, 100);
    const auto channel = [alpha](unsigned value) { return (value * alpha + 127) / 255; };
    return (alpha << 24) | (channel(GetRValue(color)) << 16) |
           (channel(GetGValue(color)) << 8) | channel(GetBValue(color));
}

void Blend(HDC dc, RECT area, const Image& image, int width, int height) {
    if (!image || IsRectEmpty(&area)) return;
    AlphaBlend(dc, area.left, area.top, Width(area), Height(area),
               image.dc, 0, 0, width, height, {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
}
} // namespace

void HighlightPainter::draw(HDC dc, RECT area) {
    if (IsRectEmpty(&area)) return;
    if (options_.fillOpacity) {
        if (!fill_) {
            fill_ = Image::Allocate(1, 1);
            if (fill_) *fill_.pixels = Premultiply(options_.fill, options_.fillOpacity);
        }
        RECT clip{}, visible{};
        if (GetClipBox(dc, &clip) > NULLREGION && IntersectRect(&visible, &area, &clip))
            Blend(dc, visible, fill_, 1, 1);
    }
    if (!options_.borderOpacity) return;
    const int width = Width(area), height = Height(area);
    const auto ink = Premultiply(options_.border, options_.borderOpacity);
    const auto alternate = Premultiply(options_.borderAlternate, options_.borderOpacity);
    const int edgeX = std::min(2, width), edgeY = std::min(2, height);
    if (horizontal_.width < width) {
        horizontal_ = Image::Allocate(std::max({width, 256, horizontal_.width * 2}), 2);
        if (horizontal_) {
            for (int x = 0; x < horizontal_.width; ++x)
                horizontal_.pixels[x] = horizontal_.pixels[x + horizontal_.width] = x % 12 < 7 ? ink : alternate;
        }
    }
    if (vertical_.height < height) {
        vertical_ = Image::Allocate(2, std::max({height, 256, vertical_.height * 2}));
        if (vertical_) {
            for (int y = 0; y < vertical_.height; ++y)
                vertical_.pixels[y * 2] = vertical_.pixels[y * 2 + 1] = y % 12 < 7 ? ink : alternate;
        }
    }
    Blend(dc, {area.left, area.top, area.right, area.top + edgeY}, horizontal_, width, edgeY);
    if (height > edgeY)
        Blend(dc, {area.left, std::max(area.top + edgeY, area.bottom - edgeY), area.right, area.bottom},
              horizontal_, width, edgeY);
    Blend(dc, {area.left, area.top + edgeY, area.left + edgeX, area.bottom - edgeY},
          vertical_, edgeX, std::max(1, height - edgeY * 2));
    if (width > edgeX)
        Blend(dc, {std::max(area.left + edgeX, area.right - edgeX), area.top + edgeY, area.right, area.bottom - edgeY},
              vertical_, edgeX, std::max(1, height - edgeY * 2));
}
