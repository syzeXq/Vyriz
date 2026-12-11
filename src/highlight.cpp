#include "highlight.h"
#include <algorithm>

namespace {
std::uint32_t DibColor(COLORREF color) {
    return (unsigned(GetRValue(color)) << 16) | (unsigned(GetGValue(color)) << 8) | GetBValue(color);
}

void Blend(HDC dc, RECT area, const Image& image, int width, int height, int opacity) {
    if (!image || IsRectEmpty(&area)) return;
    if (opacity == 100) {
        if (width == Width(area) && height == Height(area))
            BitBlt(dc, area.left, area.top, width, height, image.dc, 0, 0, SRCCOPY);
        else StretchBlt(dc, area.left, area.top, Width(area), Height(area),
                        image.dc, 0, 0, width, height, SRCCOPY);
    } else AlphaBlend(dc, area.left, area.top, Width(area), Height(area), image.dc, 0, 0, width, height,
                      {AC_SRC_OVER, 0, static_cast<BYTE>(MulDiv(opacity, 255, 100)), 0});
}
} // namespace

HRGN CreateSelectionShape(RECT pixels) {
    constexpr int diameter = 6;
    if (Width(pixels) < diameter || Height(pixels) < diameter)
        return CreateRectRgnIndirect(&pixels);
    return CreateRoundRectRgn(pixels.left, pixels.top, pixels.right, pixels.bottom, diameter, diameter);
}

void HighlightPainter::draw(HDC dc, RECT area) {
    if (IsRectEmpty(&area)) return;
    POINT corners[]{{area.left, area.top}, {area.right, area.bottom}};
    if (!LPtoDP(dc, corners, 2)) { drawClipped(dc, area); return; }
    const auto shape = CreateSelectionShape({corners[0].x, corners[0].y, corners[1].x, corners[1].y});
    const int saved = shape ? SaveDC(dc) : 0;
    if (saved) ExtSelectClipRgn(dc, shape, RGN_AND);
    if (shape) DeleteObject(shape);
    drawClipped(dc, area);
    if (saved) RestoreDC(dc, saved);
}

void HighlightPainter::drawClipped(HDC dc, RECT area) {
    if (options_.fillOpacity) {
        if (!fill_) {
            fill_ = Image::Allocate(1, 1);
            if (fill_) *fill_.pixels = DibColor(options_.fill);
        }
        RECT clip{}, visible{};
        if (GetClipBox(dc, &clip) > NULLREGION && IntersectRect(&visible, &area, &clip))
            Blend(dc, visible, fill_, 1, 1, options_.fillOpacity);
    }
    if (!options_.borderOpacity) return;
    const int width = Width(area), height = Height(area);
    const auto ink = DibColor(options_.border);
    const auto alternate = DibColor(options_.borderAlternate);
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
    Blend(dc, {area.left, area.top, area.right, area.top + edgeY}, horizontal_, width, edgeY, options_.borderOpacity);
    if (height > edgeY)
        Blend(dc, {area.left, std::max(area.top + edgeY, area.bottom - edgeY), area.right, area.bottom},
              horizontal_, width, edgeY, options_.borderOpacity);
    Blend(dc, {area.left, area.top + edgeY, area.left + edgeX, area.bottom - edgeY},
          vertical_, edgeX, std::max(1, height - edgeY * 2), options_.borderOpacity);
    if (width > edgeX)
        Blend(dc, {std::max(area.left + edgeX, area.right - edgeX), area.top + edgeY, area.right, area.bottom - edgeY},
              vertical_, edgeX, std::max(1, height - edgeY * 2), options_.borderOpacity);
}
