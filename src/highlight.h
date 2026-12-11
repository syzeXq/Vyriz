#pragma once
#include "image.h"

struct HighlightOptions {
    bool enabled = true, controls = true;
    COLORREF border = RGB(119, 232, 205), fill = RGB(119, 232, 205);
    COLORREF borderAlternate = RGB(12, 18, 22);
    int borderOpacity = 100, fillOpacity = 16;
};

// A three-pixel radius keeps the capture outline subtle at any display scale.
HRGN CreateSelectionShape(RECT pixels);

class HighlightPainter {
public:
    explicit HighlightPainter(const HighlightOptions& options) : options_(options) {}
    void draw(HDC dc, RECT area);
private:
    void drawClipped(HDC dc, RECT area);
    HighlightOptions options_;
    Image fill_, horizontal_, vertical_;
};
