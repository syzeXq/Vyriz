#pragma once

#include <windows.h>
#include <initializer_list>

enum class Tool {
    Select, Region, Pen, Line, Arrow, Rectangle, Ellipse, Text, Highlight, Step, Crop,
    Blur, Pixelate, Eraser, Callout, Magnify, Insert, Color, Smaller, Larger, Undo, Redo, Done, Cancel, Redact, More
};

inline void PaintToolIcon(HDC dc, Tool tool, const RECT& rect, HPEN pen, int stroke, COLORREF foreground, COLORREF swatch) {
    const int width = rect.right - rect.left;
    const auto x = [&](int v) { return rect.left + MulDiv(v, width, 20); };
    const auto y = [&](int v) { return rect.top + MulDiv(v, width, 20); };
    const auto path = [&](std::initializer_list<POINT> points) {
        POINT scaled[12];
        int count = 0;
        for (const auto& point : points) scaled[count++] = {x(point.x), y(point.y)};
        Polyline(dc, scaled, count);
    };
    const auto box = [&](int l, int t, int r, int b) { Rectangle(dc, x(l), y(t), x(r), y(b)); };
    const auto circle = [&](int l, int t, int r, int b) { Ellipse(dc, x(l), y(t), x(r), y(b)); };
    const auto dot = [&](int cx, int cy) {
        SetDCBrushColor(dc, foreground);
        RECT pixel{x(cx), y(cy), x(cx) + stroke, y(cy) + stroke};
        FillRect(dc, &pixel, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };

    HGDIOBJ previousPen = pen ? SelectObject(dc, pen) : nullptr;
    HGDIOBJ previousBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    switch (tool) {
    case Tool::Redact:
        for (int yy = 7; yy < 14; ++yy) path({{3, yy}, {17, yy}});
        break;
    case Tool::More:
        dot(4, 9); dot(9, 9); dot(14, 9);
        break;
    case Tool::Select:
        path({{4,2},{4,17},{8,13},{11,18},{13,17},{10,12},{16,11},{4,2}});
        break;
    case Tool::Region:
        path({{3,7},{3,3},{7,3}});
        path({{13,3},{17,3},{17,7}});
        path({{17,13},{17,17},{13,17}});
        path({{7,17},{3,17},{3,13}});
        path({{7,10},{13,10}});
        path({{10,7},{10,13}});
        break;
    case Tool::Pen:
        path({{3,17},{4,12},{13,3},{17,7},{8,16},{3,17}});
        path({{11,5},{15,9}});
        break;
    case Tool::Line:
        path({{4,16},{16,4}});
        dot(3, 16);
        dot(16, 3);
        break;
    case Tool::Arrow:
        path({{4,16},{16,4},{10,4}});
        path({{16,4},{16,10}});
        break;
    case Tool::Rectangle:
        box(3, 5, 17, 15);
        break;
    case Tool::Ellipse:
        circle(3, 5, 17, 15);
        break;
    case Tool::Text:
        path({{4,7},{4,4},{16,4},{16,7}});
        path({{10,4},{10,16}});
        path({{7,16},{13,16}});
        break;
    case Tool::Highlight:
        path({{4,13},{10,5},{15,5},{17,8},{11,15},{6,15},{4,13}});
        path({{4,13},{3,16},{6,16}});
        path({{3,18},{17,18}});
        break;
    case Tool::Step:
        circle(2, 2, 18, 18);
        path({{8,8},{10,6},{10,14}});
        path({{8,14},{12,14}});
        break;
    case Tool::Crop:
        path({{6,2},{6,14},{18,14}});
        path({{2,6},{14,6},{14,18}});
        break;
    case Tool::Blur:
        path({{10,2},{5,9},{4,12},{5,15},{7,17},{10,18},{13,17},{15,15},{16,12},{15,9},{10,2}});
        dot(7, 12);
        dot(10, 14);
        dot(12, 11);
        break;
    case Tool::Pixelate:
        for (int row = 4; row <= 14; row += 5)
            for (int col = 4; col <= 14; col += 5)
                if (row != 4 || col != 14) box(col, row, col + 3, row + 3);
        break;
    case Tool::Eraser:
        path({{3,12},{10,4},{13,4},{17,8},{10,16},{7,16},{3,12}});
        path({{7,8},{13,13}});
        path({{10,16},{17,16}});
        break;
    case Tool::Callout:
        path({{3,4},{17,4},{17,13},{10,13},{6,17},{6,13},{3,13},{3,4}});
        path({{6,7},{14,7}});
        path({{6,10},{12,10}});
        break;
    case Tool::Magnify:
        circle(3, 3, 13, 13);
        path({{12,12},{17,17}});
        path({{6,8},{10,8}});
        path({{8,6},{8,10}});
        break;
    case Tool::Insert:
        box(3, 4, 17, 16);
        circle(11, 6, 14, 9);
        path({{3,13},{7,9},{12,14},{14,12},{17,15}});
        break;
    case Tool::Color:
        SetDCBrushColor(dc, swatch);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        circle(4, 4, 16, 16);
        break;
    case Tool::Smaller:
        path({{5,10},{15,10}});
        break;
    case Tool::Larger:
        path({{5,10},{15,10}});
        path({{10,5},{10,15}});
        break;
    case Tool::Undo:
        path({{7,4},{3,8},{7,12}});
        path({{3,8},{13,8},{16,10},{17,13},{16,15},{12,16}});
        break;
    case Tool::Redo:
        path({{13,4},{17,8},{13,12}});
        path({{17,8},{7,8},{4,10},{3,13},{4,15},{8,16}});
        break;
    case Tool::Done:
        path({{4,10},{8,14},{16,6}});
        break;
    case Tool::Cancel:
        path({{5,5},{15,15}});
        path({{15,5},{5,15}});
        break;
    }

    SelectObject(dc, previousBrush);
    if (pen) SelectObject(dc, previousPen);
}
