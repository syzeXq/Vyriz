#pragma once

#include <windows.h>
#include <vector>

inline constexpr int WindowRegionUnits = 100000;

inline RECT WindowRelativeRegion(const RECT& region, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    return {MulDiv(region.left - client.left, WindowRegionUnits, width),
            MulDiv(region.top - client.top, WindowRegionUnits, height),
            MulDiv(region.right - client.left, WindowRegionUnits, width),
            MulDiv(region.bottom - client.top, WindowRegionUnits, height)};
}

inline RECT WindowScreenRegion(const RECT& region, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    return {client.left + MulDiv(region.left, width, WindowRegionUnits),
            client.top + MulDiv(region.top, height, WindowRegionUnits),
            client.left + MulDiv(region.right, width, WindowRegionUnits),
            client.top + MulDiv(region.bottom, height, WindowRegionUnits)};
}

inline bool DisplaysCoverRegion(const RECT& region, const std::vector<RECT>& displays) {
    if (IsRectEmpty(&region)) return false;
    const auto missing = CreateRectRgnIndirect(&region);
    const auto display = CreateRectRgn(0, 0, 0, 0);
    bool covered = false;
    if (missing && display) {
        for (const auto& bounds : displays) {
            if (!SetRectRgn(display, bounds.left, bounds.top, bounds.right, bounds.bottom)) break;
            const auto remaining = CombineRgn(missing, missing, display, RGN_DIFF);
            if (remaining == ERROR) break;
            if (remaining == NULLREGION) {
                covered = true;
                break;
            }
        }
    }
    if (display) DeleteObject(display);
    if (missing) DeleteObject(missing);
    return covered;
}
