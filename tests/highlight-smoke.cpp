#include "../src/highlight.h"

#include <cstdio>

int main() {
    const RECT area{5, 7, 61, 47};
    const auto shape = CreateSelectionShape(area);
    if (!shape) return 1;
    const bool rounded = !PtInRegion(shape, 5, 7) && !PtInRegion(shape, 60, 7) &&
        !PtInRegion(shape, 5, 46) && !PtInRegion(shape, 60, 46) &&
        PtInRegion(shape, 8, 7) && PtInRegion(shape, 5, 10) && PtInRegion(shape, 31, 25);
    DeleteObject(shape);
    if (!rounded) return 2;
    std::puts("PASS all four extreme corner pixels are clipped, and nearby border and interior stay intact");

    auto canvas = Image::Allocate(85, 65);
    if (!canvas) return 3;
    PatBlt(canvas.dc, 0, 0, canvas.width, canvas.height, BLACKNESS);
    SetViewportOrgEx(canvas.dc, 3, 2, nullptr);
    IntersectClipRect(canvas.dc, 0, 0, 40, 60);
    RECT initialClip{};
    if (GetClipBox(canvas.dc, &initialClip) <= NULLREGION) return 4;
    HighlightOptions options;
    options.border = options.fill = RGB(255, 0, 0);
    options.borderAlternate = RGB(0, 0, 255);
    options.fillOpacity = 60;
    HighlightPainter(options).draw(canvas.dc, area);

    RECT clip{};
    if (GetClipBox(canvas.dc, &clip) <= NULLREGION || !EqualRect(&clip, &initialClip) ||
        PtVisible(canvas.dc, 50, 25)) return 5;
    if (GetPixel(canvas.dc, 5, 7) != RGB(0, 0, 0) ||
        GetPixel(canvas.dc, 8, 7) != options.border ||
        GetPixel(canvas.dc, 13, 7) != options.borderAlternate ||
        GetPixel(canvas.dc, 21, 23) == RGB(0, 0, 0)) return 6;
    std::puts("PASS colors, fill, viewport position and the caller's clip survive rounding");
}
