#pragma once
#include "image.h"

struct HighlightOptions {
    bool enabled = true, controls = true;
    COLORREF border = RGB(119, 232, 205), fill = RGB(119, 232, 205);
    int borderOpacity = 100, fillOpacity = 16;
};

class HighlightPainter {
public:
    explicit HighlightPainter(const HighlightOptions& options) : options_(options) {}
    void draw(HDC dc, RECT area);
private:
    HighlightOptions options_;
    Image fill_, horizontal_, vertical_;
};
