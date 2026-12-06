#include "i18n.h"
#include "editor.h"
#include "editor_icons.h"
#include "form.h"
#include "ocr_review.h"
#include "resource.h"

#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <process.h>
#include <unordered_set>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <optional>
#include <vector>

namespace {

constexpr wchar_t EditorClass[] = L"Kadr.Editor";
constexpr UINT_PTR MeasureTimer = 1;
constexpr UINT_PTR DraftTimer = 2;
constexpr UINT DraftDelayMs = 2600;
std::wstring editorDraftPath;
struct DraftFile {
    std::wstring path;
    ULONGLONG bytes;
    FILETIME modified;
};

std::vector<DraftFile> DraftFiles() {
    const auto separator = editorDraftPath.find_last_of(L"\\/");
    if (separator == editorDraftPath.npos) return {};
    const auto directory = editorDraftPath.substr(0, separator + 1);
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileW((directory + L"editor-draft*.vyriz").c_str(), &data);
    std::vector<DraftFile> files;
    if (search == INVALID_HANDLE_VALUE) return files;
    do {
        const std::wstring name(data.cFileName);
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        if (name != L"editor-draft.vyriz") {
            GUID id{};
            if (name.size() != 57 || name.compare(0, 13, L"editor-draft-") ||
                FAILED(CLSIDFromString(name.substr(13, 38).c_str(), &id))) continue;
        }
        files.push_back({directory + name, (ULONGLONG(data.nFileSizeHigh) << 32) | data.nFileSizeLow, data.ftLastWriteTime});
    } while (FindNextFileW(search, &data));
    FindClose(search);
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return CompareFileTime(&a.modified, &b.modified) > 0; });
    return files;
}

void PruneDraftFiles(const std::wstring& keep) {
    constexpr ULONGLONG limit = 128ull * 1024 * 1024;
    std::size_t count = 0;
    ULONGLONG total = 0;
    auto files = DraftFiles();
    for (const auto& file : files) if (file.path == keep) { total = file.bytes; ++count; }
    for (const auto& file : files) {
        if (file.path == keep) continue;
        if (count >= 5 || total > limit || file.bytes > limit - total) {
            if (DeleteFileW(file.path.c_str())) continue;
        }
        total += file.bytes;
        ++count;
    }
}

std::wstring NewDraftPath() {
    const auto separator = editorDraftPath.find_last_of(L"\\/");
    wchar_t guid[40]{};
    GUID value{};
    if (separator == editorDraftPath.npos || FAILED(CoCreateGuid(&value)) || !StringFromGUID2(value, guid, 40)) return {};
    return editorDraftPath.substr(0, separator + 1) + L"editor-draft-" + std::wstring(guid, 36 + 2) + L".vyriz";
}

constexpr int PixelGridZoom = 600;
std::vector<COLORREF> recentColors;

std::wstring HexColor(COLORREF color) {
    wchar_t hex[8]{};
    std::swprintf(hex, std::size(hex), L"#%02X%02X%02X", unsigned(GetRValue(color)),
                  unsigned(GetGValue(color)), unsigned(GetBValue(color)));
    return hex;
}

COLORREF ParseHexColor(const std::wstring& text) {
    const auto start = text.find_first_not_of(L" \t");
    if (start == text.npos) return CLR_INVALID;
    const auto first = start + (text[start] == L'#');
    if (text.find_last_not_of(L" \t") + 1 != first + 6) return CLR_INVALID;
    unsigned rgb = 0;
    for (std::size_t i = first; i < first + 6; ++i) {
        const wchar_t c = text[i];
        if (c >= L'0' && c <= L'9') rgb = rgb * 16 + c - L'0';
        else if (c >= L'A' && c <= L'F') rgb = rgb * 16 + c - L'A' + 10;
        else if (c >= L'a' && c <= L'f') rgb = rgb * 16 + c - L'a' + 10;
        else return CLR_INVALID;
    }
    return RGB(rgb >> 16, rgb >> 8, rgb);
}
struct Mark {
    Tool tool = Tool::Pen;
    POINT start{}, end{};
    COLORREF color = DefaultPenColor;
    int size = 4;
    int number = 0;
    std::vector<POINT> points;
    std::wstring text;
    int textSize = 0, textAlign = 0;
    bool textBold = true;
    COLORREF textColor = CLR_INVALID, textBackground = CLR_INVALID, textOutline = CLR_INVALID;
    int angle = 0;
    bool hidden = false, locked = false, flipX = false, flipY = false;
    std::shared_ptr<Image> image;
};

struct Button {
    Tool tool;
    const wchar_t* text;
    int group;
    int width = 32;
    RECT rect{};
};

constexpr Button Tools[] = {
    {Tool::Select, L"Select", 0}, {Tool::Region, L"Region", 0},
    {Tool::Pen, L"Pen", 1}, {Tool::Line, L"Line", 1}, {Tool::Arrow, L"Arrow", 1},
    {Tool::Rectangle, L"Rectangle", 1}, {Tool::Ellipse, L"Ellipse", 1}, {Tool::Text, L"Text", 1},
    {Tool::Callout, L"Callout", 1}, {Tool::Step, L"Step number", 1},
    {Tool::Highlight, L"Highlight", 2}, {Tool::Blur, L"Blur", 2}, {Tool::Pixelate, L"Pixelate", 2},
    {Tool::Eraser, L"Smart eraser", 2}, {Tool::Magnify, L"Magnify", 2}, {Tool::Crop, L"Crop", 2},
    {Tool::Insert, L"Insert image", 2}, {Tool::Redact, L"Opaque redaction", 2},
    {Tool::Color, L"Color", 3}, {Tool::Smaller, L"Thinner", 3}, {Tool::Larger, L"Thicker", 3},
    {Tool::Undo, L"Undo", 4}, {Tool::Redo, L"Redo", 4},
    {Tool::More, L"More actions", 5}, {Tool::Done, L"Done", 5, 77}, {Tool::Cancel, L"Close", 5},
};

const wchar_t* ToolName(Tool tool) {
    for (const auto& button : Tools) {
        if (button.tool == tool) return Tr(button.text);
    }
    return L"";
}

RECT Normalized(POINT start, POINT end) {
    return {std::min(start.x, end.x), std::min(start.y, end.y),
            std::max(start.x, end.x) + 1, std::max(start.y, end.y) + 1};
}

RECT Unite(RECT a, RECT b) {
    RECT result{};
    UnionRect(&result, &a, &b);
    return result;
}

using Layer = std::shared_ptr<const Mark>;

struct Revision {
    std::size_t position;
    Layer before;
    Layer after;
};
using Transaction = std::vector<Revision>;

constexpr std::size_t NoLayer = static_cast<std::size_t>(-1);

RECT MarkBounds(const Mark& mark) {
    RECT bounds = Normalized(mark.start, mark.end);
    if (mark.tool == Tool::Step) {
        const int radius = 10 + mark.size;
        return {mark.end.x - radius, mark.end.y - radius,
                mark.end.x + radius + 1, mark.end.y + radius + 1};
    }
    for (const auto& point : mark.points) {
        bounds.left = std::min(bounds.left, point.x);
        bounds.top = std::min(bounds.top, point.y);
        bounds.right = std::max(bounds.right, point.x + 1);
        bounds.bottom = std::max(bounds.bottom, point.y + 1);
    }
    return bounds;
}

bool HitsMark(const Mark& mark, POINT point) {
    const int tolerance = std::max(4, mark.size / 2 + 3);
    RECT bounds = MarkBounds(mark);
    InflateRect(&bounds, tolerance, tolerance);
    if (!PtInRect(&bounds, point)) return false;
    const auto nearLine = [&](POINT start, POINT end) {
        const double dx = end.x - start.x, dy = end.y - start.y;
        const double x = point.x - start.x, y = point.y - start.y;
        const double length = dx * dx + dy * dy;
        const double t = length ? std::clamp((x * dx + y * dy) / length, 0.0, 1.0) : 0.0;
        const double px = x - t * dx, py = y - t * dy;
        return px * px + py * py <= tolerance * tolerance;
    };
    switch (mark.tool) {
    case Tool::Pen:
        if (mark.points.size() <= 1) return nearLine(mark.start, mark.start);
        for (std::size_t index = 1; index < mark.points.size(); ++index)
            if (nearLine(mark.points[index - 1], mark.points[index])) return true;
        return false;
    case Tool::Line:
    case Tool::Arrow:
        return nearLine(mark.start, mark.end);
    case Tool::Crop:
        InflateRect(&bounds, -2 * tolerance, -2 * tolerance);
        return !PtInRect(&bounds, point);
    default:
        return true;
    }
}

Mark TransformMark(const Mark& mark, RECT before, RECT after, bool resize) {
    Mark result = mark;
    const auto transform = [&](POINT point) -> POINT {
        if (!resize) return {point.x + after.left - before.left, point.y + after.top - before.top};
        const int w = Width(before) - 1, h = Height(before) - 1;
        const int dstWidth = Width(after) - 1, dstHeight = Height(after) - 1;
        return {after.left + (w ? MulDiv(point.x - before.left, dstWidth, w) : dstWidth / 2),
                after.top + (h ? MulDiv(point.y - before.top, dstHeight, h) : dstHeight / 2)};
    };
    result.start = transform(result.start);
    result.end = transform(result.end);
    for (auto& point : result.points) point = transform(point);
    if (resize && mark.tool == Tool::Step)
        result.size = std::clamp((std::min(Width(after), Height(after)) - 1) / 2 - 10, 1, 28);
    return result;
}

void PaintRect(HDC dc, RECT rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void Frame(HDC dc, RECT rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FrameRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void PaintRounded(HDC dc, RECT rect, int diameter, COLORREF fill, COLORREF border) {
    const HGDIOBJ pen = SelectObject(dc, GetStockObject(DC_PEN));
    const HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(dc, border);
    SetDCBrushColor(dc, fill);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
    SelectObject(dc, brush);
    SelectObject(dc, pen);
}

std::uint32_t Pixel(COLORREF color) {
    return unsigned(GetBValue(color)) | (unsigned(GetGValue(color)) << 8) |
           (unsigned(GetRValue(color)) << 16);
}

struct Channels {
    int blue = 0, green = 0, red = 0;
    void add(std::uint32_t pixel, int sign = 1) {
        blue += sign * int(pixel & 255);
        green += sign * int((pixel >> 8) & 255);
        red += sign * int((pixel >> 16) & 255);
    }
    std::uint32_t average(int count) const {
        return unsigned(blue / count) | (unsigned(green / count) << 8) | (unsigned(red / count) << 16);
    }
};

std::uint32_t Blend(std::uint32_t first, std::uint32_t second, int step, int total) {
    const auto channel = [first, second, step, total](int shift) {
        const unsigned a = (first >> shift) & 255;
        const unsigned b = (second >> shift) & 255;
        return ((a * (total - step) + b * step) / total) << shift;
    };
    return channel(0) | channel(8) | channel(16);
}

void BlurLine(std::uint32_t* pixels, int count, int stride, int radius,
              std::vector<std::uint32_t>& buffer) {
    for (int i = 0; i < count; ++i) buffer[i] = pixels[std::size_t(i) * stride];
    Channels sum;
    const int initial = std::min(count - 1, radius);
    for (int i = 0; i <= initial; ++i) sum.add(buffer[i]);
    for (int i = 0; i < count; ++i) {
        const int start = std::max(0, i - radius);
        const int end = std::min(count - 1, i + radius);
        pixels[std::size_t(i) * stride] = sum.average(end - start + 1);
        if (i >= radius) sum.add(buffer[start], -1);
        if (end + 1 < count) sum.add(buffer[end + 1]);
    }
}

void ApplyEffect(Image& image, const Mark& mark, RECT r) {
    GdiFlush();
    const auto at = [&image](int x, int y) -> std::uint32_t& {
        return image.pixels[std::size_t(y) * image.width + x];
    };

    switch (mark.tool) {
    case Tool::Blur: {
        const int radius = 5 + mark.size * 2;
        std::vector<std::uint32_t> line(std::max(Width(r), Height(r)));
        for (int y = r.top; y < r.bottom; ++y) BlurLine(&at(r.left, y), Width(r), 1, radius, line);
        for (int x = r.left; x < r.right; ++x) BlurLine(&at(x, r.top), Height(r), image.width, radius, line);
        break;
    }
    case Tool::Pixelate: {
        const int side = 4 + mark.size * 2;
        for (int y = r.top; y < r.bottom; y += side) {
            for (int x = r.left; x < r.right; x += side) {
                const int right = std::min<int>(r.right, x + side);
                const int bottom = std::min<int>(r.bottom, y + side);
                Channels sum;
                for (int j = y; j < bottom; ++j)
                    for (int i = x; i < right; ++i) sum.add(at(i, j));
                const auto color = sum.average((right - x) * (bottom - y));
                for (int j = y; j < bottom; ++j) std::fill(&at(x, j), &at(x, j) + right - x, color);
            }
        }
        break;
    }
    case Tool::Highlight: {
        const auto color = Pixel(mark.color);
        for (int y = r.top; y < r.bottom; ++y)
            for (int x = r.left; x < r.right; ++x) at(x, y) = Blend(at(x, y), color, 1, 3);
        break;
    }
    case Tool::Eraser: {
        Channels top, bottom, left, right;
        const bool horizontal = r.left > 0 && r.right < image.width;
        const bool vertical = r.top > 0 && r.bottom < image.height;
        const int strideX = std::max(1, Width(r) / 64);
        const int strideY = std::max(1, Height(r) / 64);
        int countX = 0, countY = 0;
        for (int x = r.left; x < r.right; x += strideX, ++countX) {
            top.add(at(x, r.top > 0 ? r.top - 1 : std::min<int>(r.bottom, image.height - 1)));
            bottom.add(at(x, r.bottom < image.height ? r.bottom : std::max<int>(0, r.top - 1)));
        }
        for (int y = r.top; y < r.bottom; y += strideY, ++countY) {
            left.add(at(r.left > 0 ? r.left - 1 : std::min<int>(r.right, image.width - 1), y));
            right.add(at(r.right < image.width ? r.right : std::max<int>(0, r.left - 1), y));
        }
        const auto a = top.average(countX), b = bottom.average(countX);
        const auto c = left.average(countY), d = right.average(countY);
        const auto diff = [](unsigned p, unsigned q) {
            int distance = 0;
            for (int bit = 0; bit < 24; bit += 8)
                distance += std::abs(int((p >> bit) & 255) - int((q >> bit) & 255));
            return distance;
        };
        const bool useHorizontal = horizontal && (!vertical || diff(c, d) <= diff(a, b));
        if (useHorizontal) {
            for (int y = r.top; y < r.bottom; ++y)
                for (int x = r.left; x < r.right; ++x)
                    at(x, y) = Blend(c, d, x - r.left + 1, Width(r) + 1);
        } else {
            for (int y = r.top; y < r.bottom; ++y) {
                const auto color = Blend(a, b, y - r.top + 1, Height(r) + 1);
                std::fill(&at(r.left, y), &at(r.left, y) + Width(r), color);
            }
        }
        break;
    }
    case Tool::Magnify: {
        const int width = (Width(r) + 1) / 2;
        const int height = (Height(r) + 1) / 2;
        const int x = r.left + (Width(r) - width) / 2;
        const int y = r.top + (Height(r) - height) / 2;
        const Image lens = image.crop({x, y, x + width, y + height});
        if (lens) StretchBlt(image.dc, r.left, r.top, Width(r), Height(r),
                             lens.dc, 0, 0, width, height, SRCCOPY);
        Frame(image.dc, r, mark.color);
        break;
    }
    default: break;
    }
}

bool IsEffect(Tool tool) {
    return tool == Tool::Blur || tool == Tool::Pixelate || tool == Tool::Highlight ||
           tool == Tool::Eraser || tool == Tool::Magnify;
}

constexpr int MinTextPixels = 8;
constexpr int MaxTextPixels = 144;
constexpr UINT TextAlignments[]{DT_LEFT, DT_CENTER, DT_RIGHT};

bool IsLettering(Tool tool) { return tool == Tool::Text || tool == Tool::Callout; }

int TextPixels(const Mark& mark) {
    return mark.textSize ? mark.textSize : 12 + mark.size * (mark.tool == Tool::Callout ? 2 : 3);
}

COLORREF TextInk(const Mark& mark) {
    if (mark.textColor != CLR_INVALID) return mark.textColor;
    return mark.tool == Tool::Callout ? RGB(25, 31, 44) : mark.color;
}

void TextMark(HDC dc, RECT rect, const std::wstring& text, int size, COLORREF color, UINT format,
              const wchar_t* face, bool bold = true) {
    HFONT font = CreateFontW(-size, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH, face);
    HGDIOBJ previous = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format | DT_NOPREFIX);
    if (font) {
        SelectObject(dc, previous);
        DeleteObject(font);
    }
}

void PaintMark(HDC dc, const Mark& mark, const wchar_t* face, const Palette& palette, Image* image) {
    const RECT area = Normalized(mark.start, mark.end);
    if (IsEffect(mark.tool) || mark.tool == Tool::Crop || (mark.tool == Tool::Insert && !image)) {
        if (image && IsEffect(mark.tool)) {
            RECT clipped{};
            const RECT bounds = image->bounds();
            if (IntersectRect(&clipped, &area, &bounds)) ApplyEffect(*image, mark, clipped);
        } else {
            Frame(dc, area, palette.guide);
            RECT inner = area;
            InflateRect(&inner, -1, -1);
            Frame(dc, inner, palette.accent);
        }
        return;
    }
    if (mark.tool == Tool::Redact) { PaintRect(dc, area, RGB(0, 0, 0)); return; }
    if (mark.tool == Tool::Insert) {
        if (mark.image) {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            if (!mark.angle && !mark.flipX && !mark.flipY) {
                StretchBlt(dc, area.left, area.top, Width(area), Height(area), mark.image->dc,
                           0, 0, mark.image->width, mark.image->height, SRCCOPY);
            } else {
                const double angle = mark.angle * 0.0174532925199433;
                const double c = std::cos(angle), sn = std::sin(angle);
                const double w = Width(area) / 2.0, h = Height(area) / 2.0;
                const double centerX = area.left + w, centerY = area.top + h;
                const double spanX = std::abs(c) * w + std::abs(sn) * h;
                const double spanY = std::abs(sn) * w + std::abs(c) * h;
                const int left = std::max(0, int(std::floor(centerX - spanX)));
                const int top = std::max(0, int(std::floor(centerY - spanY)));
                const int right = std::min(image->width, int(std::ceil(centerX + spanX)));
                const int bottom = std::min(image->height, int(std::ceil(centerY + spanY)));
                const auto& source = *mark.image;
                GdiFlush();
                for (int y = top; y < bottom; ++y) {
                    const double py = y + 0.5 - centerY;
                    for (int x = left; x < right; ++x) {
                        const double px = x + 0.5 - centerX;
                        const double u = c * px + sn * py, v = -sn * px + c * py;
                        if (u < -w || u >= w || v < -h || v >= h) continue;
                        int sx = std::clamp(int((u + w) * source.width / (2 * w)), 0, source.width - 1);
                        int sy = std::clamp(int((v + h) * source.height / (2 * h)), 0, source.height - 1);
                        if (mark.flipX) sx = source.width - 1 - sx;
                        if (mark.flipY) sy = source.height - 1 - sy;
                        image->pixels[std::size_t(y) * image->width + x] = source.pixels[std::size_t(sy) * source.width + sx];
                    }
                }
            }
        }
        return;
    }

    const HPEN pen = CreatePen(PS_SOLID, mark.size, mark.color);
    HGDIOBJ oldPen = pen ? SelectObject(dc, pen) : nullptr;
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));

    switch (mark.tool) {
    case Tool::Pen:
        if (mark.points.size() > 1) Polyline(dc, mark.points.data(), static_cast<int>(mark.points.size()));
        else {
            SetDCBrushColor(dc, mark.color);
            SelectObject(dc, GetStockObject(DC_BRUSH));
            int radius = std::max(1, mark.size / 2);
            Ellipse(dc, mark.start.x - radius, mark.start.y - radius,
                    mark.start.x + radius + 1, mark.start.y + radius + 1);
        }
        break;
    case Tool::Arrow:
    case Tool::Line: {
        MoveToEx(dc, mark.start.x, mark.start.y, nullptr);
        LineTo(dc, mark.end.x, mark.end.y);
        if (mark.tool == Tool::Arrow && (mark.start.x != mark.end.x || mark.start.y != mark.end.y)) {
            const double angle = std::atan2(double(mark.end.y - mark.start.y), double(mark.end.x - mark.start.x));
            const double length = std::min(12.0 + mark.size * 2, std::hypot(double(mark.end.x - mark.start.x),
                                                                         double(mark.end.y - mark.start.y)));
            const auto tip = [&](double side) -> POINT {
                return {mark.end.x - LONG(std::lround(length * std::cos(angle + side))),
                        mark.end.y - LONG(std::lround(length * std::sin(angle + side)))};
            };
            POINT head[]{tip(0.46), mark.end, tip(-0.46)};
            Polyline(dc, head, 3);
        }
        break;
    }
    case Tool::Rectangle:
        Rectangle(dc, area.left, area.top, area.right, area.bottom);
        break;
    case Tool::Ellipse:
        Ellipse(dc, area.left, area.top, area.right, area.bottom);
        break;
    case Tool::Text:
        if (mark.text.empty()) Frame(dc, area, palette.accent);
        else {
            if (mark.textBackground != CLR_INVALID) PaintRect(dc, area, mark.textBackground);
            if (mark.textOutline != CLR_INVALID) {
                for (const POINT shift : {POINT{-1, 0}, POINT{1, 0}, POINT{0, -1}, POINT{0, 1}}) {
                    RECT adjacent = area;
                    OffsetRect(&adjacent, shift.x, shift.y);
                    TextMark(dc, adjacent, mark.text, TextPixels(mark), mark.textOutline,
                             DT_WORDBREAK | TextAlignments[mark.textAlign], face, mark.textBold);
                }
            }
            TextMark(dc, area, mark.text, TextPixels(mark), TextInk(mark),
                     DT_WORDBREAK | TextAlignments[mark.textAlign], face, mark.textBold);
        }
        break;
    case Tool::Step: {
        const int radius = 10 + mark.size;
        RECT circle{mark.end.x - radius, mark.end.y - radius, mark.end.x + radius + 1, mark.end.y + radius + 1};
        SetDCBrushColor(dc, mark.color);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        Ellipse(dc, circle.left, circle.top, circle.right, circle.bottom);
        TextMark(dc, circle, std::to_wstring(mark.number), radius + 1, RGB(255, 255, 255),
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE, face);
        break;
    }
    case Tool::Callout: {
        RECT box = area;
        box.bottom -= 10;
        SetDCBrushColor(dc, RGB(250, 253, 255));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        RoundRect(dc, box.left, box.top, box.right, box.bottom, 12, 12);
        const int x = box.left + std::min(18, Width(box) / 3);
        POINT tail[]{{x, box.bottom - 2}, {x + 6, area.bottom}, {x + 14, box.bottom - 2}};
        Polygon(dc, tail, 3);
        InflateRect(&box, -8, -5);
        TextMark(dc, box, mark.text, TextPixels(mark), TextInk(mark),
                 DT_WORDBREAK | TextAlignments[mark.textAlign], face, mark.textBold);
        break;
    }
    default: break;
    }

    SelectObject(dc, oldBrush);
    if (pen) {
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }
}

struct TextDraft {
    Mark& mark;
    Appearance appearance;
    DialogTheme theme;
    COLORREF color;
    COLORREF palette[16]{};
};

INT_PTR CALLBACK TextDialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        TranslateDialog(hwnd, IDD_TEXT);
        auto& draft = *reinterpret_cast<TextDraft*>(lparam);
        const auto& mark = draft.mark;
        SendDlgItemMessageW(hwnd, IDC_TEXT, EM_SETLIMITTEXT, 1024, 0);
        SendDlgItemMessageW(hwnd, IDC_TEXT_SIZE, EM_SETLIMITTEXT, 3, 0);
        SetDlgItemTextW(hwnd, IDC_TEXT, mark.text.c_str());
        SetDlgItemInt(hwnd, IDC_TEXT_SIZE, TextPixels(mark), FALSE);
        SetDlgItemTextW(hwnd, IDC_TEXT_BACKGROUND, Tr(L"Background…"));
        SetDlgItemTextW(hwnd, IDC_TEXT_OUTLINE, Tr(L"Outline…"));
        SetDlgItemTextW(hwnd, IDC_TEXT_CLEAR, Tr(L"Clear effects"));
        CheckDlgButton(hwnd, IDC_TEXT_BOLD, mark.textBold ? BST_CHECKED : BST_UNCHECKED);
        for (const auto* label : {Tr(L"Left"), Tr(L"Centered"), Tr(L"Right")})
            SendDlgItemMessageW(hwnd, IDC_TEXT_ALIGN, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(hwnd, IDC_TEXT_ALIGN, CB_SETCURSEL, mark.textAlign, 0);
        draft.theme.apply(hwnd, draft.appearance);
        return TRUE;
    }
    auto* data = reinterpret_cast<TextDraft*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!data) return FALSE;
    auto& draft = *data;
    if (message != WM_COMMAND) return draft.theme.handle(hwnd, message, wparam, lparam);
    switch (LOWORD(wparam)) {
    case IDC_TEXT_COLOR:
        PickColor(hwnd, draft.color, draft.palette);
        return TRUE;
    case IDC_TEXT_BACKGROUND:
    case IDC_TEXT_OUTLINE: {
        auto& color = LOWORD(wparam) == IDC_TEXT_BACKGROUND ? draft.mark.textBackground : draft.mark.textOutline;
        COLORREF sample = color == CLR_INVALID ? RGB(0, 0, 0) : color;
        if (PickColor(hwnd, sample, draft.palette)) color = sample;
        return TRUE;
    }
    case IDC_TEXT_CLEAR:
        draft.mark.textBackground = draft.mark.textOutline = CLR_INVALID;
        return TRUE;
    case IDOK: {
        BOOL valid = FALSE;
        const UINT size = GetDlgItemInt(hwnd, IDC_TEXT_SIZE, &valid, FALSE);
        if (!valid || size < MinTextPixels || size > MaxTextPixels) {
            MessageBoxW(hwnd, Tr(L"Text size must be 8 to 144 pixels."),
                        Tr(L"Screenshot text"), MB_OK | MB_ICONINFORMATION);
            SetFocus(GetDlgItem(hwnd, IDC_TEXT_SIZE));
            return TRUE;
        }
        wchar_t buffer[1025]{};
        GetDlgItemTextW(hwnd, IDC_TEXT, buffer, static_cast<int>(std::size(buffer)));
        if (!*buffer) {
            SetFocus(GetDlgItem(hwnd, IDC_TEXT));
            return TRUE;
        }
        const auto alignment = SendDlgItemMessageW(hwnd, IDC_TEXT_ALIGN, CB_GETCURSEL, 0, 0);
        draft.mark.text = buffer;
        draft.mark.textSize = static_cast<int>(size);
        draft.mark.textAlign = alignment >= 0 && alignment < 3 ? static_cast<int>(alignment) : 0;
        draft.mark.textBold = IsDlgButtonChecked(hwnd, IDC_TEXT_BOLD) == BST_CHECKED;
        if (draft.color != TextInk(draft.mark)) draft.mark.textColor = draft.color;
        EndDialog(hwnd, IDOK);
        return TRUE;
    }
    case IDCANCEL:
        EndDialog(hwnd, IDCANCEL);
        return TRUE;
    default:
        return FALSE;
    }
}

ImportedImage LoadInsertion(HWND owner, int megapixels) {
    wchar_t filename[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = Tr(L"Images (*.png;*.jpg;*.bmp;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0All files\0*.*\0");
    dialog.lpstrFile = filename;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog) || !IsWindow(owner)) return {};

    auto result = LoadPicture(filename, megapixels);
    if (!result.image)
        MessageBoxW(owner, Tr(L"Could not open the image. Check its format and available memory."),
                    L"Vyriz", MB_OK | MB_ICONWARNING);
    return result;
}

constexpr wchar_t Projects[] = L"Vyriz project (*.vyriz)\0*.vyriz\0";
constexpr char ProjectMagic[]{'K','A','D','R',4,0,0,0};

class ProjectFile {
    HANDLE handle_;
    bool writing_;
public:
    ProjectFile(const std::wstring& path, bool writing) : handle_(CreateFileW(path.c_str(),
        writing ? GENERIC_WRITE : GENERIC_READ, writing ? 0 : FILE_SHARE_READ, nullptr,
        writing ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)),
        writing_(writing) {}
    ~ProjectFile() { if (valid()) CloseHandle(handle_); }
    bool valid() const { return handle_ != INVALID_HANDLE_VALUE; }
    bool data(void* buffer, std::size_t size) const {
        DWORD bytes = 0;
        return !size || ((writing_ ? WriteFile(handle_, buffer, DWORD(size), &bytes, nullptr)
                                   : ReadFile(handle_, buffer, DWORD(size), &bytes, nullptr)) && bytes == size);
    }
    template<class T> bool field(T& value) const { return data(&value, sizeof(T)); }

    bool picture(Image& image, std::size_t& remaining) const {
        int width = image.width, height = image.height;
        if (!field(width) || !field(height)) return false;
        if (!width && !height) return true;
        if (width <= 0 || height <= 0 || std::uint64_t(width) * height > remaining / 4) return false;
        if (!writing_) image = Image::Allocate(width, height);
        if (!image) return false;
        remaining -= image.bytes();
        return data(image.pixels, image.bytes());
    }

    bool layer(Mark& mark, std::size_t& remaining) const {
        int tool = static_cast<int>(mark.tool);
        unsigned flags = (mark.textBold ? 1 : 0) | (mark.hidden ? 2 : 0) | (mark.locked ? 4 : 0) |
                         (mark.flipX ? 8 : 0) | (mark.flipY ? 16 : 0);
        if (!field(tool) || tool < 0 || tool > int(Tool::Redact) ||
            tool == int(Tool::Region) || tool == int(Tool::Select) ||
            (tool >= int(Tool::Color) && tool < int(Tool::Redact))) return false;
        if (!field(mark.start) || !field(mark.end) || !field(mark.color) || !field(mark.size) ||
            !field(mark.number) || !field(mark.textSize) || !field(mark.textAlign) || !field(mark.textColor) ||
            !field(mark.textBackground) || !field(mark.textOutline) || !field(mark.angle) || !field(flags)) return false;
        if (mark.size < 1 || mark.size > 28 || mark.textAlign < 0 || mark.textAlign > 2 ||
            mark.textSize < 0 || mark.textSize > 144 || mark.number < 0 || mark.number > 100000000 ||
            mark.angle < -360 || mark.angle > 360 || flags > 31) return false;
        const auto safePoint = [](POINT point) {
            return point.x >= -200000 && point.x <= 200000 && point.y >= -200000 && point.y <= 200000;
        };
        if (!safePoint(mark.start) || !safePoint(mark.end)) return false;
        mark.tool = static_cast<Tool>(tool);
        mark.textBold = flags & 1;
        mark.hidden = flags & 2;
        mark.locked = flags & 4;
        mark.flipX = flags & 8;
        mark.flipY = flags & 16;
        std::uint32_t points = static_cast<std::uint32_t>(mark.points.size()), chars = static_cast<std::uint32_t>(mark.text.size());
        if (!field(points) || !field(chars) || points > 100000 || chars > 1024 ||
            points * sizeof(POINT) + chars * sizeof(wchar_t) > remaining) return false;
        remaining -= points * sizeof(POINT) + chars * sizeof(wchar_t);
        if (!writing_) { mark.points.resize(points); mark.text.resize(chars); }
        if (!data(mark.points.data(), points * sizeof(POINT)) ||
            !data(mark.text.data(), chars * sizeof(wchar_t)) ||
            !std::all_of(mark.points.begin(), mark.points.end(), safePoint)) return false;
        if (writing_ && !mark.image) { Image empty; return picture(empty, remaining); }
        if (!mark.image) mark.image = std::make_shared<Image>();
        if (!picture(*mark.image, remaining)) return false;
        if (!*mark.image) mark.image.reset();
        return true;
    }
};

bool SaveProject(const std::wstring& path, Image& background, RECT crop, const std::vector<Layer>& layers) {
    const auto directory = path.substr(0, path.find_last_of(L"\\/") + 1);
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(directory.c_str(), L"Kpr", 0, temporary)) return false;
    bool saved = false;
    {
        ProjectFile file(temporary, true);
        auto count = static_cast<std::uint32_t>(layers.size());
        char magic[sizeof(ProjectMagic)]{};
        std::memcpy(magic, ProjectMagic, sizeof(magic));
        std::size_t remaining = 384u * 1024 * 1024;
        GdiFlush();
        saved = count <= 4096 && file.valid() && file.field(magic) && file.field(crop) &&
            file.field(count) && file.picture(background, remaining);
        for (const auto& layer : layers) {
            if (!saved) break;
            Mark mark = *layer;
            saved = file.layer(mark, remaining);
        }
    }
    if (saved && MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temporary);
    return false;
}

struct DraftSnapshot {
    std::wstring path;
    Image* original;
    RECT crop;
    std::vector<Layer> layers;
    bool saved = false;
};

unsigned __stdcall DraftWorker(void* data) {
    auto& draft = *static_cast<DraftSnapshot*>(data);
    draft.saved = SaveProject(draft.path, *draft.original, draft.crop, draft.layers);
    return 0;
}

bool ReadProject(const std::wstring& path, Image& background, RECT& crop, std::vector<Layer>& layers, int memoryMiB) {
    ProjectFile file(path, false);
    char magic[sizeof(ProjectMagic)]{};
    std::uint32_t count = 0;
    std::size_t remaining = std::size_t(memoryMiB) * 1024 * 1024 + 192u * 1024 * 1024;
    if (!file.valid() || !file.field(magic) || std::memcmp(magic, ProjectMagic, sizeof(magic)) ||
        !file.field(crop) || !file.field(count) || count > 4096 || !file.picture(background, remaining) ||
        !background) return false;
    const RECT bounds = background.bounds();
    if (!IsRectEmpty(&crop)) IntersectRect(&crop, &crop, &bounds);
    remaining = std::size_t(memoryMiB) * 1024 * 1024;
    for (std::uint32_t i = 0; i < count; ++i) {
        auto mark = std::make_shared<Mark>();
        if (!file.layer(*mark, remaining)) return false;
        layers.push_back(std::move(mark));
    }
    return true;
}


INT_PTR CALLBACK AngleDialog(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Rotate image"));
        SetDlgItemTextW(window, IDC_ANGLE_LABEL, Tr(L"Angle in degrees (−360 to 360)"));
        SetDlgItemTextW(window, IDOK, Tr(L"Apply"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Cancel"));
        SetDlgItemInt(window, IDC_ANGLE, *reinterpret_cast<int*>(lparam), TRUE);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
    if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
        BOOL valid = FALSE;
        const int degrees = int(GetDlgItemInt(window, IDC_ANGLE, &valid, TRUE));
        if (!valid || degrees < -360 || degrees > 360) return TRUE;
        *reinterpret_cast<int*>(GetWindowLongPtrW(window, DWLP_USER)) = degrees;
        EndDialog(window, IDOK);
        return TRUE;
    }
    return FALSE;
}

struct Editor {
    HWND hwnd = nullptr;
    HWND previousForeground = nullptr;
    HINSTANCE instance = nullptr;
    EditorCallback callback = nullptr;
    RECT screen{}, desktopAtOpen{}, monitor{}, panel{}, footer{}, crop{}, baseCrop{}, area{}, shownMeter{};
    Image original, rendered;
    AdvancedOptions options;
    Appearance appearance;
    struct WindowTarget { HWND window; RECT area; };
    std::vector<WindowTarget> windows;
    RECT windowHighlight{}, clickTarget{}, loupeBox{};
    POINT clickStart{};
    bool exceededClickSlop = false;
    std::optional<HighlightPainter> highlightPainter;
    POINT loupeSource{};
    bool project = false, windowed = false;
    POINT viewport{}, panAnchor{}, panOrigin{};
    int zoom = 100;
    bool panning = false;
    RECT exactRegion{};
    std::wstring documentTitle, outputLabel;
    bool previewShare = false, localOnly = false, pinResult = false, bindResult = false;
    bool pixelGrid = false, showingOriginal = false, holdingOriginal = false, pickingColor = false;
    Mode mode = Mode::Inline;
    Tool tool = Tool::Pen;
    COLORREF color = DefaultPenColor, defaultColor = DefaultPenColor;
    COLORREF customColors[16]{};
    int size = 4, defaultSize = 4, style = 0;
    int dpi = 96;
    HFONT font = nullptr;
    Palette palette{};
    FontChoice textFont;
    PrivateFont toolbarResource;
    PrivateFont textResource;
    const wchar_t* annotationFace = nullptr;
    std::vector<Button> buttons;
    std::vector<RECT> separators;
    int hover = -1;
    std::vector<Layer> layers;
    std::vector<Transaction> history;
    std::vector<std::size_t> selectedLayers;
    std::size_t selected = NoLayer;
    RECT selectedBounds{}, previewBounds{};
    POINT gestureStart{};
    int activeHandle = -1;
    bool manipulating = false, preferPickedLayer = false;
    std::size_t index = 0, historyBytes = 0;
    std::shared_ptr<Image> insertion;
    int importMegapixels = DefaultImportMegapixels;
    bool insertionScaled = false;
    bool finishing = false;
    bool rightButton = true, choosing = false, selecting = false, drawing = false, hidden = false;
    POINT anchor{};
    SIZE measured{};
    bool measurePending = false;
    Mark active{};
    std::optional<Mark> templateStyle;
    bool adjustingSelection = false, refineDrag = false;
    bool draftDirty = false, ownsDraft = false;
    std::wstring draftPath, ocrLanguage;
    HANDLE draftThread = nullptr;
    std::unique_ptr<DraftSnapshot> draftSnapshot;

    void scheduleDraft() {
        if (draftPath.empty() || (mode != Mode::Inline && mode != Mode::After)) return;
        draftDirty = true;
        SetTimer(hwnd, DraftTimer, DraftDelayMs, nullptr);
    }

    void completeDraft() {
        if (!draftThread) return;
        WaitForSingleObject(draftThread, INFINITE);
        CloseHandle(draftThread);
        draftThread = nullptr;
        if (draftSnapshot->saved) {
            ownsDraft = true;
            PruneDraftFiles(draftPath);
        }
        draftSnapshot.reset();
    }

    void saveDraft(bool exiting = false) {
        KillTimer(hwnd, DraftTimer);
        if (draftThread) {
            if (!exiting && WaitForSingleObject(draftThread, 0) == WAIT_TIMEOUT) {
                SetTimer(hwnd, DraftTimer, 500, nullptr);
                return;
            }
            completeDraft();
        }
        if (!draftDirty) return;
        draftDirty = false;
        const auto limit = std::min<std::size_t>(48, options.memoryMiB) * 1024 * 1024;
        if (original.bytes() > limit || trackedBytes(false) > limit - original.bytes()) return;
        GdiFlush();
        if (exiting) {
            if (SaveProject(draftPath, original, baseCrop, layers)) {
                ownsDraft = true;
                PruneDraftFiles(draftPath);
            }
            return;
        }
        auto draft = std::make_unique<DraftSnapshot>();
        draft->path = draftPath;
        // The source pixels are immutable while the editor is open. Wait before moving or freeing them.
        draft->original = &original;
        draft->crop = baseCrop;
        draft->layers = layers;
        draftThread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, DraftWorker, draft.get(), 0, nullptr));
        if (draftThread) {
            draftSnapshot = std::move(draft);
            SetTimer(hwnd, DraftTimer, 500, nullptr);
        } else draftDirty = true;
    }

    ~Editor() {
        completeDraft();
        if (font) DeleteObject(font);
    }
    int scale(int value) const { return MulDiv(value, dpi, 96); }

    void setDpi(UINT value) {
        dpi = std::clamp<int>(value, 96, 384);
        if (font) DeleteObject(font);
        const auto* face = toolbarResource.load(appearance.toolbarFont.file)
            ? appearance.toolbarFont.face.c_str() : DefaultFont;
        font = CreateFontW(-scale(13), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    }
    bool hasTools() const { return !choosing; }
    RECT outputArea() const { return IsRectEmpty(&crop) ? original.bounds() : crop; }
    const Image& image() const { return rendered ? rendered : original; }
    bool originalPreview() const { return showingOriginal || holdingOriginal; }

    void setGrid(bool enabled) {
        pixelGrid = enabled;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void toggleOriginal() {
        showingOriginal = !showingOriginal;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void holdOriginal(bool held) {
        if (held == holdingOriginal) return;
        holdingOriginal = held;
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void setColorPicker(bool enabled) {
        if (pickingColor == enabled) return;
        pickingColor = enabled;
        InvalidateRect(hwnd, &footer, FALSE);
        if (enabled) SetCursor(LoadCursorW(nullptr, IDC_CROSS));
    }

    void renderMark(HDC dc, const Mark& mark, Image* target = nullptr) {
        if (!annotationFace && (mark.tool == Tool::Step || (IsLettering(mark.tool) && !mark.text.empty()))) {
            annotationFace = textResource.load(textFont.file) ? textFont.face.c_str() : DefaultFont;
        }
        PaintMark(dc, mark, annotationFace ? annotationFace : DefaultFont, palette, target);
    }

    void layout() {
        buttons.clear();
        separators.clear();
        hover = -1;
        const int margin = scale(14), inset = scale(12), gap = scale(3);
        const int groupGap = scale(14), rowHeight = scale(34), rowGap = scale(5);
        const int desired = scale(hasTools() ? 1000 : 555);
        const int available = std::max(1, std::min(Width(monitor) - 2 * margin, desired));
        const int left = monitor.left + (Width(monitor) - available) / 2;
        const int top = monitor.top + margin;
        const int start = left + inset, end = left + available - inset;
        int x = start, y = top + inset;

        if (hasTools()) {
            std::vector<int> order;
            const auto& custom = options.toolbar;
            std::size_t startAt = 0;
            while (startAt < custom.size()) {
                const auto comma = custom.find(L',', startAt);
                const auto token = custom.substr(startAt, comma - startAt);
                wchar_t* end = nullptr;
                const long item = std::wcstol(token.c_str(), &end, 10);
                if (!token.empty() && !*end && item >= 0 && item < int(std::size(Tools)) &&
                    std::find(order.begin(), order.end(), item) == order.end()) order.push_back(int(item));
                if (comma == std::wstring::npos) break;
                startAt = comma + 1;
            }
            if (custom.empty()) for (int i = 0; i < int(std::size(Tools)); ++i) order.push_back(i);
            for (int i = int(std::size(Tools)) - 3; i < int(std::size(Tools)); ++i)
                if (std::find(order.begin(), order.end(), i) == order.end()) order.push_back(i);
            for (const int i : order) {
                auto button = Tools[i];
                if (button.tool == Tool::Region && (mode != Mode::Inline || previewShare)) continue;
                if (custom.empty() && i > 0 && button.group != Tools[i - 1].group && x > start) {
                    int groupWidth = 0;
                    for (int j = i; j < static_cast<int>(std::size(Tools)) && Tools[j].group == button.group; ++j)
                        groupWidth += scale(Tools[j].width) + gap;
                    if (x + groupGap + groupWidth - gap > end) {
                        x = start;
                        y += rowHeight + rowGap;
                    } else {
                        const int middle = x + (groupGap - gap) / 2;
                        separators.push_back({middle, y + scale(7), middle + 1, y + rowHeight - scale(7)});
                        x += groupGap;
                    }
                }
                if (previewShare && button.tool == Tool::Done) {
                    button.text = L"Send";
                    button.width = 110;
                }
                const int width = scale(button.width == 32 ? options.toolbarSize : button.width);
                if (x > start && x + width > end) {
                    x = start;
                    y += rowHeight + rowGap;
                }
                button.rect = {x, y, x + width, y + rowHeight};
                buttons.push_back(button);
                x += width + gap;
            }
            y += rowHeight + scale(8);
        }

        const bool twoLines = !hasTools() || available < scale(640);
        const int footerHeight = scale(twoLines ? 44 : 29);
        footer = {start, y, end, y + footerHeight};
        panel = {left, top, left + available, footer.bottom + scale(5)};
        if (options.toolbarBottom) {
            const int shift = std::max(0, int(monitor.bottom - margin - panel.bottom));
            OffsetRect(&panel, 0, shift);
            OffsetRect(&footer, 0, shift);
            for (auto& button : buttons) OffsetRect(&button.rect, 0, shift);
            for (auto& separator : separators) OffsetRect(&separator, 0, shift);
        }
    }

    void paintToolbar(HDC dc) const {
        if (hidden || selecting || !RectVisible(dc, &panel)) return;
        PaintRounded(dc, panel, scale(18), palette.panel, palette.border);
        for (const auto& divider : separators)
            if (RectVisible(dc, &divider)) PaintRect(dc, divider, palette.border);

        HGDIOBJ previousFont = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        const COLORREF inks[]{palette.text, palette.accentText, palette.disabled, palette.onAccent};
        HPEN pens[std::size(inks)]{};
        const int stroke = std::max(1, scale(2));
        for (std::size_t i = 0; i < buttons.size(); ++i) {
            const auto& button = buttons[i];
            if (!RectVisible(dc, &button.rect)) continue;
            const bool chosenTool = tool == button.tool;
            const bool hovered = static_cast<int>(i) == hover;
            const bool primary = button.tool == Tool::Done;
            const bool disabled = (button.tool == Tool::Undo && !index) ||
                                  (button.tool == Tool::Redo && index == history.size());
            if (primary) {
                const COLORREF fill = hovered ? palette.accentHover : palette.accent;
                PaintRounded(dc, button.rect, scale(12), fill, fill);
            } else if (chosenTool || (hovered && !disabled)) {
                const COLORREF fill = chosenTool ? palette.selected : palette.hover;
                const COLORREF border = chosenTool ? palette.selectedBorder : fill;
                PaintRounded(dc, button.rect, scale(12), fill, border);
            }

            const int iconSize = scale(20);
            const int x = primary ? button.rect.left + scale(8)
                                  : button.rect.left + (Width(button.rect) - iconSize) / 2;
            const int y = button.rect.top + (Height(button.rect) - iconSize) / 2;
            const RECT icon{x, y, x + iconSize, y + iconSize};
            const std::size_t tone = primary ? 3 : chosenTool ? 1 : disabled ? 2 : 0;
            if (!pens[tone]) pens[tone] = CreatePen(PS_SOLID, stroke, inks[tone]);
            const COLORREF swatch = canEditText() ? TextInk(*layers[selected])
                                  : selected != NoLayer ? layers[selected]->color : color;
            PaintToolIcon(dc, button.tool, icon, pens[tone], stroke, inks[tone], swatch);
            if (primary) {
                RECT label = button.rect;
                label.left = icon.right + scale(3);
                SetTextColor(dc, inks[tone]);
                DrawTextW(dc, Tr(button.text), -1, &label, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
        }

        for (auto pen : pens) if (pen) DeleteObject(pen);
        if (RectVisible(dc, &footer)) paintCaption(dc);
        if (font) SelectObject(dc, previousFont);
    }

    RECT editButton() const {
        return {footer.left, footer.top + scale(4),
                std::min<LONG>(footer.right, footer.left + scale(149)), footer.top + scale(25)};
    }

    void paintCaption(HDC dc) const {
        constexpr UINT singleLine = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
        const bool twoLines = Height(footer) > scale(30);
        const wchar_t* title = nullptr;
        const wchar_t* hint = nullptr;
        wchar_t status[96]{};
        RECT label = footer, guide = footer;

        if (hasTools()) {
            PaintRect(dc, {footer.left, footer.top, footer.right, footer.top + 1}, palette.border);
            label.top += scale(4);
            guide.top += scale(4);
            const Tool described = hover >= 0 ? buttons[hover].tool : tool;
            const bool element = tool == Tool::Select && selected != NoLayer;
            const Tool selectedTool = element ? layers[selected]->tool : Tool::Select;
            const bool geometric = element && (selectedTool == Tool::Insert || selectedTool == Tool::Crop);
            const wchar_t* name = element && hover < 0 && selectedTool == Tool::Insert
                ? Tr(L"Image") : ToolName(element && hover < 0 ? selectedTool : described);
            if (tool == Tool::Insert && insertion && hover < 0) {
                std::swprintf(status, std::size(status), L"%d × %d%ls", insertion->width, insertion->height,
                              insertionScaled ? Tr(L" · fitted") : L" px");
                title = status;
            } else if (!geometric && (hover == -1 || described == Tool::Smaller || described == Tool::Larger)) {
                std::swprintf(status, std::size(status), L"%ls  ·  %d px", name,
                              canEditText() ? TextPixels(*layers[selected]) : element ? layers[selected]->size : size);
                title = status;
            } else {
                title = name;
            }
            if (tool == Tool::Select) {
                hint = selected == NoLayer ? Tr(L"Left-click to select   ·   Tab hide toolbar")
                                          : Tr(L"Drag the object or a corner   ·   Del delete");
            } else if (mode == Mode::Inline) {
                hint = rightButton ? Tr(L"Left-click draw   ·   Right-drag capture   ·   Tab hide toolbar")
                                   : Tr(L"Choose Region and left-drag to capture   ·   Tab hide toolbar");
            } else {
                hint = Tr(L"Enter finish   ·   Esc cancel   ·   Tab hide toolbar");
            }
        } else if (mode == Mode::Lens) {
            title = L"Google Lens";
            hint = Tr(L"Drag to search this region");
        } else if (mode == Mode::WindowPick) {
            title = Tr(L"Choose a window");
            hint = Tr(L"Move over a window to preview its bounds. Click to capture.");
        } else if (mode == Mode::Exact) {
            std::swprintf(status, std::size(status), L"%ld, %ld · %d × %d",
                          exactRegion.left + screen.left, exactRegion.top + screen.top,
                          Width(exactRegion), Height(exactRegion));
            title = status;
            hint = Tr(L"Arrows move · Shift ×10 · Enter captures · Esc cancels");
        } else if (mode == Mode::ReadText || mode == Mode::ReviewSensitive) {
            title = Tr(mode == Mode::ReadText ? L"Select text to recognize" : L"Select an area to review");
            hint = Tr(L"Left-drag and release. Esc cancels.");
        } else if (mode == Mode::Recording) {
            title = Tr(L"Select recording area");
            hint = Tr(L"Left-drag and release. Esc cancels.");
        } else if (mode == Mode::Scroll) {
            title = Tr(L"Select a scrolling region");
            hint = Tr(L"Exclude fixed panels. Press F8 when you finish scrolling.");
        } else if (mode == Mode::After) {
            title = Tr(L"Select a region to edit");
            hint = Tr(L"Left-drag to open the editor. Esc cancels.");
        } else {
            title = Tr(L"Select a region to capture");
            hint = Tr(L"Drag to capture · Hold Shift to refine");
        }

        if (previewShare && !choosing) hint = Tr(L"Send the edited image · Ctrl+Enter");
        if (pickingColor) hint = Tr(L"Click a pixel to pick its color · Esc cancels");
        else if (originalPreview()) hint = Tr(L"Original preview");
        else if (canHighlight() && !IsRectEmpty(&windowHighlight))
            hint = Tr(L"Right-click captures the highlighted area");
        if (twoLines) {
            label.bottom = label.top + scale(19);
            guide.top = label.bottom;
        } else {
            label.right = std::min<LONG>(label.left + scale(164), label.right);
            guide.left = label.right + scale(8);
        }
        if (canEditText()) {
            RECT edit = editButton();
            PaintRounded(dc, edit, scale(8), palette.selected, palette.selectedBorder);
            SetTextColor(dc, palette.accentText);
            DrawTextW(dc, Tr(L"Edit text · F2"), -1, &edit, singleLine | DT_CENTER);
        } else {
            SetTextColor(dc, hasTools() ? palette.accentText : palette.text);
            DrawTextW(dc, title, -1, &label, singleLine);
        }
        SetTextColor(dc, palette.muted);
        wchar_t caption[260]{};
        const bool showZoom = hasTools() && (windowed || zoom != 100);
        if (adjustingSelection) hint = Tr(L"Arrows move · Ctrl or Shift resizes edges · F2 sets coordinates · Enter confirms");
        else if (!outputLabel.empty()) {
            if (showZoom) std::swprintf(caption, std::size(caption), L"%ls  ·  %d%%  ·  %ls",
                                        outputLabel.c_str(), zoom, hint);
            else std::swprintf(caption, std::size(caption), L"%ls  ·  %ls", outputLabel.c_str(), hint);
            hint = caption;
        } else if (showZoom) {
            std::swprintf(caption, std::size(caption), L"%d%%  ·  %ls", zoom, hint);
            hint = caption;
        }
        DrawTextW(dc, hint, -1, &guide, singleLine | (twoLines || !outputLabel.empty() ? DT_LEFT : DT_RIGHT));
    }

    RECT meterRect() const {
        if (Width(area) < 2 || Height(area) < 2) return {};
        const int width = std::min(original.width, scale(229));
        const int height = std::min(original.height, scale(25));
        const int gap = scale(5);
        const int x = std::clamp<int>(anchor.x + gap, 0, original.width - width);
        const int above = anchor.y - gap - height;
        const int below = anchor.y + gap;
        const bool belowAnchor = area.top < anchor.y;
        const int ideal = belowAnchor || above < 0 ? below : above;
        const int y = std::clamp<int>(ideal, 0, original.height - height);
        return {x, y, x + width, y + height};
    }

    void updateMeasurement() {
        if (measurePending) {
            KillTimer(hwnd, MeasureTimer);
            measurePending = false;
        }
        const RECT next = selecting || adjustingSelection ? meterRect() : RECT{};
        const RECT dirty = Unite(shownMeter, next);
        shownMeter = next;
        measured = {Width(area), Height(area)};
        if (!IsRectEmpty(&dirty)) redrawCanvas(dirty);
    }

    bool canHighlight() const {
        return mode == Mode::Inline && !project && !windowed && options.highlight.enabled;
    }

    RECT windowAt(POINT point, bool controls) const {
        const auto found = std::find_if(windows.begin(), windows.end(), [point](const auto& item) {
            return PtInRect(&item.area, point);
        });
        if (found == windows.end()) return {};
        RECT result = found->area;
        if (!controls) return result;
        HWND target = found->window;
        const POINT desktop{point.x + screen.left, point.y + screen.top};
        for (int depth = 0; depth < 8; ++depth) {
            POINT local = desktop;
            if (!ScreenToClient(target, &local)) break;
            const HWND child = ChildWindowFromPointEx(target, local, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
            if (!child || child == target) break;
            RECT region{}, clipped{};
            if (!GetWindowRect(child, &region)) break;
            OffsetRect(&region, -screen.left, -screen.top);
            if (!IntersectRect(&clipped, &result, &region) || Width(clipped) < 5 || Height(clipped) < 5 ||
                !PtInRect(&clipped, point)) break;
            result = clipped;
            target = child;
        }
        return result;
    }

    void setWindowHighlight(RECT next) {
        if (EqualRect(&windowHighlight, &next)) return;
        const auto old = windowHighlight;
        windowHighlight = next;
        redrawCanvas(old);
        redrawCanvas(next);
        InvalidateRect(hwnd, &footer, FALSE);
        if (!IsRectEmpty(&next)) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
        }
    }



    void paintMeasurement(HDC dc, const RECT& invalid) const {
        if ((!selecting && !adjustingSelection) || IsRectEmpty(&shownMeter) ||
            invalid.left >= shownMeter.right || invalid.right <= shownMeter.left ||
            invalid.top >= shownMeter.bottom || invalid.bottom <= shownMeter.top) return;
        const RECT& meter = shownMeter;
        wchar_t measurement[96]{};
        const int length = std::swprintf(measurement, std::size(measurement), L"%d × %d   ·   X %d   Y %d",
                                         int(measured.cx), int(measured.cy),
                                         int(area.left + (project ? 0 : screen.left)), int(area.top + (project ? 0 : screen.top)));
        HGDIOBJ previousFont = font ? SelectObject(dc, font) : nullptr;
        const UINT previousAlignment = SetTextAlign(dc, TA_CENTER | TA_TOP | TA_NOUPDATECP);
        SetBkColor(dc, palette.panel);
        SetTextColor(dc, palette.text);
        ExtTextOutW(dc, meter.left + Width(meter) / 2, meter.top + scale(4),
                    ETO_OPAQUE | ETO_CLIPPED, &meter, measurement, std::max(0, length), nullptr);
        SetTextAlign(dc, previousAlignment);
        if (font) SelectObject(dc, previousFont);
    }

    void setHover(int next) {
        if (next == hover) return;
        if (hover >= 0) InvalidateRect(hwnd, &buttons[hover].rect, FALSE);
        if (next >= 0) {
            InvalidateRect(hwnd, &buttons[next].rect, FALSE);
            if (hover < 0) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
            }
        }
        hover = next;
        InvalidateRect(hwnd, &footer, FALSE);
    }

    POINT canvasPoint(POINT point) const {
        return {LONG(std::int64_t(point.x + viewport.x) * 100 / zoom),
                LONG(std::int64_t(point.y + viewport.y) * 100 / zoom)};
    }

    int scaledExtent(int length) const { return std::max(1, MulDiv(length, zoom, 100)); }

    void redrawCanvas(RECT box) const {
        if (IsRectEmpty(&box)) return;
        if (zoom != 100) {
            box = {MulDiv(box.left, zoom, 100) - 2, MulDiv(box.top, zoom, 100) - 2,
                   MulDiv(box.right, zoom, 100) + 2, MulDiv(box.bottom, zoom, 100) + 2};
        }
        OffsetRect(&box, -viewport.x, -viewport.y);
        InvalidateRect(hwnd, &box, FALSE);
    }

    void updateViewport() {
        RECT client{};
        GetClientRect(hwnd, &client);
        const auto adjust = [&](int bar, LONG& offset, int extent, int visible) {
            if (visible <= 0) return;
            offset = std::clamp<LONG>(offset, 0, std::max(0, extent - visible));
            if (windowed) {
                SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL,
                                0, extent - 1, static_cast<UINT>(visible), offset, 0};
                SetScrollInfo(hwnd, bar, &info, TRUE);
            }
        };
        adjust(SB_HORZ, viewport.x, scaledExtent(original.width), Width(client));
        adjust(SB_VERT, viewport.y, scaledExtent(original.height), Height(client));
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void resizeViewport() {
        if (windowed) {
            GetClientRect(hwnd, &monitor);
            layout();
        }
        updateViewport();
    }

    bool canNavigate() const { return hasTools() && !selecting && !manipulating && !drawing; }

    void setZoom(int percent, POINT pivot) {
        if (!canNavigate() || panning) return;
        percent = std::clamp(percent, 1, 1600);
        if (percent == zoom) return;
        viewport = {MulDiv(pivot.x + viewport.x, percent, zoom) - pivot.x,
                    MulDiv(pivot.y + viewport.y, percent, zoom) - pivot.y};
        zoom = percent;
        updateViewport();
    }

    void stepZoom(bool closer, POINT pivot) {
        constexpr int steps[]{1, 2, 5, 10, 25, 33, 50, 67, 80, 100, 125, 150, 200, 300, 400, 600, 800, 1200, 1600};
        const auto found = closer ? std::upper_bound(std::begin(steps), std::end(steps), zoom)
                                  : std::lower_bound(std::begin(steps), std::end(steps), zoom);
        if (closer && found != std::end(steps)) setZoom(*found, pivot);
        if (!closer && found != std::begin(steps)) setZoom(*(found - 1), pivot);
    }

    POINT center() const { return {monitor.left + Width(monitor) / 2, monitor.top + Height(monitor) / 2}; }

    void fitCanvas() {
        if (!canNavigate() || panning) return;
        RECT client{};
        GetClientRect(hwnd, &client);
        const int width = windowed ? Width(client) : Width(monitor);
        const int height = windowed ? Height(client) : Height(monitor);
        zoom = std::clamp(int(std::min(std::int64_t(width) * 100 / original.width,
                                      std::int64_t(height) * 100 / original.height)), 1, 100);
        viewport = {};
        updateViewport();
    }

    void beginPan(POINT point) {
        if (!canNavigate() || panning) return;
        panning = true;
        panAnchor = point;
        panOrigin = viewport;
        SetCapture(hwnd);
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
    }

    void finishPan() {
        if (!panning) return;
        panning = false;
        if (GetCapture() == hwnd) ReleaseCapture();
    }

    void scrollViewport(int bar, int action, int wheel = 0) {
        if (!canNavigate() || panning) return;
        RECT client{};
        GetClientRect(hwnd, &client);
        auto& offset = bar == SB_HORZ ? viewport.x : viewport.y;
        const int page = bar == SB_HORZ ? Width(client) : Height(client);
        SCROLLINFO info{sizeof(info), SIF_TRACKPOS, 0, 0, 0, 0, 0};
        switch (action) {
        case SB_LINEUP: offset -= 32; break;
        case SB_LINEDOWN: offset += 32; break;
        case SB_PAGEUP: offset -= page; break;
        case SB_PAGEDOWN: offset += page; break;
        case SB_TOP: offset = 0; break;
        case SB_BOTTOM: offset = scaledExtent(bar == SB_HORZ ? original.width : original.height); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            if (GetScrollInfo(hwnd, bar, &info)) offset = info.nTrackPos;
            break;
        case -1: offset -= wheel / 2; break;
        default: return;
        }
        updateViewport();
    }

    void moveExact(WPARAM key) {
        const int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 10 : 1;
        const RECT old = exactRegion;
        const int dx = key == VK_LEFT ? -step : key == VK_RIGHT ? step : 0;
        const int dy = key == VK_UP ? -step : key == VK_DOWN ? step : 0;
        OffsetRect(&exactRegion, std::clamp<LONG>(dx, -old.left, original.width - old.right),
                   std::clamp<LONG>(dy, -old.top, original.height - old.bottom));
        if (!EqualRect(&old, &exactRegion)) {
            redrawCanvas(old);
            redrawCanvas(exactRegion);
            InvalidateRect(hwnd, &footer, FALSE);
        }
    }

    void positionDocumentWindow(const wchar_t* title) {
        MONITORINFO monitorInfo{sizeof(monitorInfo), {}, {}, 0};
        const auto display = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        const RECT work = GetMonitorInfoW(display, &monitorInfo) ? monitorInfo.rcWork : screen;
        SetWindowTextW(hwnd, title);
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_HSCROLL | WS_VSCROLL |
                          (IsWindowVisible(hwnd) ? WS_VISIBLE : 0));
        SetWindowPos(hwnd, HWND_NOTOPMOST, work.left, work.top, std::min(1100, Width(work)),
                     std::min(820, Height(work)), SWP_FRAMECHANGED | SWP_NOACTIVATE);
        resizeViewport();
    }

    void displayChanged() {
        const RECT current = DesktopBounds();
        if (windowed && EqualRect(&desktopAtOpen, &current)) return;
        if (!project && (choosing || (mode != Mode::After && layers.empty() && !drawing))) {
            finish(EditorResult::Cancelled);
            return;
        }
        if (drawing) {
            drawing = false;
            if (!IsLettering(active.tool)) commit();
        }
        selecting = adjustingSelection = false;
        area = {};
        loupeBox = {};
        updateMeasurement();
        cancelManipulation();
        if (GetCapture() == hwnd) ReleaseCapture();
        panning = false;
        project = windowed = true;
        screen = desktopAtOpen = current;
        positionDocumentWindow(documentTitle.empty() ? Tr(L"Vyriz — preserved capture") : documentTitle.c_str());
    }

    void paintGrid(HDC dc, RECT dirty) const {
        if (!pixelGrid || zoom < PixelGridZoom) return;
        const RECT canvas{-viewport.x, -viewport.y, scaledExtent(original.width) - viewport.x,
                          scaledExtent(original.height) - viewport.y};
        if (!IntersectRect(&dirty, &dirty, &canvas)) return;
        const auto first = canvasPoint({dirty.left, dirty.top});
        const auto last = canvasPoint({dirty.right - 1, dirty.bottom - 1});
        const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
        const auto previous = SetDCPenColor(dc, RGB(112, 112, 112));
        for (int x = std::max<LONG>(1, first.x); x <= last.x; ++x) {
            const int line = MulDiv(x, zoom, 100) - viewport.x;
            if (line < dirty.left) continue;
            MoveToEx(dc, line, dirty.top, nullptr);
            LineTo(dc, line, dirty.bottom);
        }
        for (int y = std::max<LONG>(1, first.y); y <= last.y; ++y) {
            const int line = MulDiv(y, zoom, 100) - viewport.y;
            if (line < dirty.top) continue;
            MoveToEx(dc, dirty.left, line, nullptr);
            LineTo(dc, dirty.right, line);
        }
        SetDCPenColor(dc, previous);
        SelectObject(dc, pen);
    }

    void paint() {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT invalid = ps.rcPaint;
        const auto& display = originalPreview() ? original : image();
        const bool transformed = windowed || zoom != 100 || viewport.x || viewport.y;
        int saved = 0;
        if (transformed) {
            PaintRect(dc, invalid, palette.panel);
            saved = SaveDC(dc);
        }
        if (saved && zoom != 100) {
            SetMapMode(dc, MM_ANISOTROPIC);
            SetWindowExtEx(dc, 100, 100, nullptr);
            SetViewportExtEx(dc, zoom, zoom, nullptr);
            SetViewportOrgEx(dc, -viewport.x, -viewport.y, nullptr);
            // GDI clips to the invalid client area. The full image stays in its original DIB.
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchBlt(dc, 0, 0, original.width, original.height, display.dc,
                       0, 0, original.width, original.height, SRCCOPY);
            invalid = {canvasPoint({invalid.left, invalid.top}).x, canvasPoint({invalid.left, invalid.top}).y,
                       canvasPoint({invalid.right, invalid.bottom}).x + 1, canvasPoint({invalid.right, invalid.bottom}).y + 1};
        } else if (saved) {
            SetViewportOrgEx(dc, -viewport.x, -viewport.y, nullptr);
            OffsetRect(&invalid, viewport.x, viewport.y);
            const RECT bounds = display.bounds();
            RECT dirty{};
            if (IntersectRect(&dirty, &bounds, &invalid))
                BitBlt(dc, dirty.left, dirty.top, Width(dirty), Height(dirty), display.dc,
                       dirty.left, dirty.top, SRCCOPY);
        } else BitBlt(dc, invalid.left, invalid.top, Width(invalid), Height(invalid), display.dc,
                     invalid.left, invalid.top, SRCCOPY);

        if (drawing) renderMark(dc, active);
        RECT guide = mode == Mode::Exact ? exactRegion : mode == Mode::WindowPick ? windowHighlight
                                         : selecting || adjustingSelection ? area : crop;
        if (canHighlight() && !IsRectEmpty(&windowHighlight) &&
            !selecting && !adjustingSelection && !drawing && !manipulating && !panning && !originalPreview() && !pickingColor)
            guide = windowHighlight;
        if (!IsRectEmpty(&guide)) {
            if (!highlightPainter) highlightPainter.emplace(options.highlight);
            highlightPainter->draw(dc, guide);
        }
        if (selecting && options.loupe && !IsRectEmpty(&loupeBox)) {
            StretchBlt(dc, loupeBox.left, loupeBox.top, Width(loupeBox), Height(loupeBox),
                       display.dc, loupeSource.x, loupeSource.y, 24, 20, SRCCOPY);
            Frame(dc, loupeBox, palette.accent);
        }
        if (!originalPreview()) paintElement(dc, invalid);
        paintMeasurement(dc, invalid);
        if (saved) RestoreDC(dc, saved);
        paintGrid(dc, ps.rcPaint);
        paintToolbar(dc);
        EndPaint(hwnd, &ps);
    }

    void finish(EditorResult result, RECT box = {}) {
        if (!hwnd || finishing) return;
        finishing = true;
        completeDraft();
        const RECT desktop = DesktopBounds();
        if (!project && !EqualRect(&desktop, &desktopAtOpen)) result = EditorResult::Cancelled;
        Image output;
        RECT screenBox = box;
        if (result == EditorResult::Captured || result == EditorResult::Ocr || result == EditorResult::ReviewSensitive || result == EditorResult::Lens || result == EditorResult::SharePreview || result == EditorResult::DeferShare ||
            result == EditorResult::Share || result == EditorResult::LocalCapture || result == EditorResult::Pin) {
            const RECT full = original.bounds();
            if (EqualRect(&box, &full)) {
                output = rendered ? std::move(rendered) : std::move(original);
            } else {
                output = image().crop(box);
            }
            GdiFlush();
            if (!output) result = EditorResult::Failed;
        }
        if (result == EditorResult::Record || result == EditorResult::Scroll || result == EditorResult::BindRegion || (result == EditorResult::Captured && !project))
            OffsetRect(&screenBox, screen.left, screen.top);
        else if (project) screenBox = {};
        if (result == EditorResult::Cancelled || result == EditorResult::Failed) saveDraft(true);
        else {
            KillTimer(hwnd, DraftTimer);
            if (ownsDraft) DeleteFileW(draftPath.c_str());
        }
        auto complete = callback;
        HWND previous = previousForeground;
        DestroyWindow(hwnd);
        if (previous && IsWindow(previous)) SetForegroundWindow(previous);
        complete(result, std::move(output), screenBox);
    }

    void applyRevision(const Revision& revision, bool forward) {
        const auto& from = forward ? revision.before : revision.after;
        const auto& to = forward ? revision.after : revision.before;
        const auto at = layers.begin() + revision.position;
        if (!to) layers.erase(at);
        else if (!from) layers.insert(at, to);
        else *at = to;
    }

    void applyTransaction(const Transaction& transaction, bool forward) {
        if (forward) for (const auto& revision : transaction) applyRevision(revision, true);
        else for (auto it = transaction.rbegin(); it != transaction.rend(); ++it) applyRevision(*it, false);
    }

    std::size_t trackedBytes(bool includeHistory) const {
        std::unordered_set<const Mark*> marks;
        std::unordered_set<const Image*> images;
        std::size_t bytes = 0;
        const auto account = [&](const Layer& layer) {
            if (!layer || !marks.insert(layer.get()).second) return;
            bytes += sizeof(Mark) + layer->points.size() * sizeof(POINT) + layer->text.size() * sizeof(wchar_t);
            if (layer->image && images.insert(layer->image.get()).second) bytes += layer->image->bytes();
        };
        for (const auto& layer : layers) account(layer);
        if (includeHistory) {
            for (const auto& transaction : history)
                for (const auto& revision : transaction) { account(revision.before); account(revision.after); }
        }
        return bytes;
    }

    void recordChanges(Transaction changes) {
        history.resize(index);
        applyTransaction(changes, true);
        scheduleDraft();
        for (const auto& change : changes) {
            const auto& mark = change.after;
            if (!mark) continue;
            historyBytes += sizeof(Mark) + sizeof(Revision) + mark->points.size() * sizeof(POINT) +
                mark->text.size() * sizeof(wchar_t) + (mark->image ? mark->image->bytes() : 0);
        }
        history.push_back(std::move(changes));
        ++index;
        const auto limit = std::size_t(options.memoryMiB) * 1024 * 1024;
        if (historyBytes <= limit && history.size() < 2048) return;
        historyBytes = trackedBytes(true);
        if (history.size() >= 2048) {
            history.erase(history.begin(), history.begin() + 512);
            index = history.size();
            historyBytes = trackedBytes(true);
        }
        if (historyBytes > limit) {
            // A capture can stay on screen while its oldest undo states are discarded.
            while (history.size() > 1 && trackedBytes(true) > limit) {
                history.erase(history.begin(), history.begin() + (history.size() + 1) / 2);
            }
            if (trackedBytes(true) > limit) history.clear();
            index = history.size();
            historyBytes = trackedBytes(true);
        }
    }

    void record(Revision revision) { recordChanges(Transaction{std::move(revision)}); }

    void rebuild() {
        crop = baseCrop;
        if (rendered)
            BitBlt(rendered.dc, 0, 0, original.width, original.height, original.dc, 0, 0, SRCCOPY);
        for (const auto& layer : layers) {
            if (layer->hidden) continue;
            if (layer->tool == Tool::Crop) crop = Normalized(layer->start, layer->end);
            else if (rendered) renderMark(rendered.dc, *layer, &rendered);
        }
    }

    void commit() {
        if (active.tool == Tool::Crop && (Width(Normalized(active.start, active.end)) < 2 ||
                                         Height(Normalized(active.start, active.end)) < 2)) return;
        if (layers.size() >= 4096) return;
        if (active.image) {
            const auto limit = std::size_t(options.memoryMiB) * 1024 * 1024;
            const bool used = std::any_of(layers.begin(), layers.end(), [&](const Layer& layer) {
                return layer->image == active.image;
            });
            if (!used && trackedBytes(false) + active.image->bytes() > limit) {
                MessageBoxW(hwnd, Tr(L"Imported images reach the editor memory limit."), L"Vyriz", MB_OK | MB_ICONWARNING);
                return;
            }
        }
        if (!rendered && active.tool != Tool::Crop) {
            rendered = original.crop(original.bounds());
            if (!rendered) {
                MessageBoxW(hwnd, Tr(L"Not enough memory to edit the screenshot."), L"Vyriz", MB_ICONWARNING);
                return;
            }
        }
        const auto layer = std::make_shared<Mark>(std::move(active));
        record({layers.size(), {}, layer});
        if (layer->tool == Tool::Crop) crop = Normalized(layer->start, layer->end);
        else renderMark(rendered.dc, *layer, &rendered);
        if (IsLettering(layer->tool) || layer->tool == Tool::Insert) {
            tool = Tool::Select;
            selectLayer(layers.size() - 1);
        }
    }

    static POINT Corner(RECT rect, int handle) {
        return {handle & 1 ? rect.right - 1 : rect.left, handle & 2 ? rect.bottom - 1 : rect.top};
    }

    RECT outline(RECT box) const {
        InflateRect(&box, scale(4), scale(4));
        return box;
    }

    RECT handleBox(RECT box, int handle) const {
        const auto point = Corner(outline(box), handle);
        const int radius = scale(4);
        return {point.x - radius, point.y - radius, point.x + radius + 1, point.y + radius + 1};
    }

    int handleAt(POINT point) const {
        if (!editable() || selectedLayers.size() > 1) return -1;
        for (int handle = 0; handle < 4; ++handle) {
            const auto hit = handleBox(selectedBounds, handle);
            if (PtInRect(&hit, point)) return handle;
        }
        return -1;
    }

    void invalidateElement(RECT box) const {
        InflateRect(&box, scale(10), scale(10));
        redrawCanvas(box);
    }

    void selectLayer(std::size_t layer, bool toggle = false) {
        preferPickedLayer = false;
        if (selected != NoLayer) invalidateElement(selectedBounds);
        if (!toggle) selectedLayers.clear();
        if (layer != NoLayer) {
            auto found = std::find(selectedLayers.begin(), selectedLayers.end(), layer);
            if (found == selectedLayers.end()) selectedLayers.push_back(layer);
            else if (toggle) selectedLayers.erase(found);
        }
        selected = selectedLayers.empty() ? NoLayer : selectedLayers.back();
        selectedBounds = {};
        for (const auto item : selectedLayers) selectedBounds = Unite(selectedBounds, MarkBounds(*layers[item]));
        if (selected != NoLayer) invalidateElement(selectedBounds);
        InvalidateRect(hwnd, &panel, FALSE);
    }

    bool editable() const {
        return selected != NoLayer && !layers[selected]->locked && !layers[selected]->hidden;
    }

    void paintElement(HDC dc, const RECT& invalid) const {
        if (tool != Tool::Select || selected == NoLayer || selecting) return;
        const RECT box = manipulating ? previewBounds : selectedBounds;
        RECT guide = outline(box), update = guide;
        InflateRect(&update, scale(5), scale(5));
        if (invalid.left >= update.right || invalid.right <= update.left ||
            invalid.top >= update.bottom || invalid.bottom <= update.top) return;
        Frame(dc, guide, palette.guide);
        InflateRect(&guide, -1, -1);
        Frame(dc, guide, palette.accent);
        if (!editable() || selectedLayers.size() > 1) return;
        for (int handle = 0; handle < 4; ++handle) {
            RECT knob = handleBox(box, handle);
            PaintRect(dc, knob, palette.accent);
            Frame(dc, knob, palette.guide);
        }
    }

    void cycleLayer(POINT point) {
        std::vector<std::size_t> hits;
        for (std::size_t i = layers.size(); i > 0; --i)
            if (!layers[i - 1]->hidden && HitsMark(*layers[i - 1], point)) hits.push_back(i - 1);
        if (hits.empty()) return;
        const auto current = std::find(hits.begin(), hits.end(), selected);
        selectLayer(current != hits.end() && current + 1 != hits.end() ? *(current + 1) : hits.front());
        preferPickedLayer = true;
    }

    void startManipulation(POINT point) {
        if (GetKeyState(VK_MENU) & 0x8000) {
            cycleLayer(point);
            return;
        }
        activeHandle = handleAt(point);
        if (activeHandle == -1) {
            std::size_t target = NoLayer;
            for (std::size_t index = layers.size(); index > 0; --index) {
                const auto& layer = *layers[index - 1];
                if (!layer.hidden && !layer.locked && HitsMark(layer, point)) { target = index - 1; break; }
            }
            const bool toggle = (GetKeyState(VK_SHIFT) & 0x8000) || (GetKeyState(VK_CONTROL) & 0x8000);
            if (preferPickedLayer && !toggle && selected != NoLayer && HitsMark(*layers[selected], point))
                target = selected;
            if (toggle || std::find(selectedLayers.begin(), selectedLayers.end(), target) == selectedLayers.end())
                selectLayer(target, toggle);
            if (toggle) return;
        }
        if (!editable()) return;
        manipulating = true;
        gestureStart = limit(point, true);
        previewBounds = selectedBounds;
        SetCapture(hwnd);
    }

    void previewManipulation(POINT point) {
        point = limit(point, true);
        const LONG dx = point.x - gestureStart.x, dy = point.y - gestureStart.y;
        RECT next = selectedBounds;
        if (activeHandle == -1) {
            OffsetRect(&next, dx, dy);
            if (options.snap && !((GetKeyState(VK_MENU) & 0x8000))) {
                int bestX = 7, bestY = 7;
                const auto compare = [](LONG x, LONG y, int& best) {
                    const int difference = y - x;
                    if (std::abs(difference) < std::abs(best)) best = difference;
                };
                const auto snapTo = [&](RECT target) {
                    for (const LONG x : {next.left, next.right, (next.left + next.right) / 2})
                        for (const LONG other : {target.left, target.right, (target.left + target.right) / 2})
                            compare(x, other, bestX);
                    for (const LONG y : {next.top, next.bottom, (next.top + next.bottom) / 2})
                        for (const LONG other : {target.top, target.bottom, (target.top + target.bottom) / 2})
                            compare(y, other, bestY);
                };
                snapTo(outputArea());
                for (std::size_t i = 0; i < layers.size(); ++i)
                    if (!layers[i]->hidden && std::find(selectedLayers.begin(), selectedLayers.end(), i) == selectedLayers.end())
                        snapTo(MarkBounds(*layers[i]));
                OffsetRect(&next, bestX == 7 ? 0 : bestX, bestY == 7 ? 0 : bestY);
            }
        } else {
            if (activeHandle & 1) next.right = std::max(next.left + 1, next.right + dx);
            else next.left = std::min(next.right - 1, next.left + dx);
            if (activeHandle & 2) next.bottom = std::max(next.top + 1, next.bottom + dy);
            else next.top = std::min(next.bottom - 1, next.top + dy);
            if ((GetKeyState(VK_SHIFT) & 0x8000) && Width(selectedBounds) > 1 && Height(selectedBounds) > 1) {
                const LONG h = std::max(1, MulDiv(Width(next), Height(selectedBounds), Width(selectedBounds)));
                if (activeHandle & 2) next.bottom = next.top + h;
                else next.top = next.bottom - h;
            }
        }
        if (!EqualRect(&next, &previewBounds)) {
            const RECT dirty = Unite(next, previewBounds);
            previewBounds = next;
            invalidateElement(dirty);
        }
    }

    void cancelManipulation() {
        if (!manipulating) return;
        manipulating = false;
        invalidateElement(Unite(selectedBounds, previewBounds));
    }

    void replaceSelected(Mark replacement) {
        record({selected, layers[selected], std::make_shared<Mark>(std::move(replacement))});
        selectedBounds = MarkBounds(*layers[selected]);
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void finishManipulation(POINT point) {
        previewManipulation(point);
        manipulating = false;
        ReleaseCapture();
        if (!EqualRect(&selectedBounds, &previewBounds)) transformSelection(previewBounds, activeHandle >= 0);
    }

    void transformSelection(RECT next, bool resize) {
        Transaction changes;
        for (const auto i : selectedLayers) {
            if (layers[i]->hidden || layers[i]->locked) continue;
            changes.push_back({i, layers[i], std::make_shared<Mark>(TransformMark(*layers[i], selectedBounds, next, resize))});
        }
        if (changes.empty()) return;
        recordChanges(std::move(changes));
        selectedBounds = {};
        for (const auto i : selectedLayers) selectedBounds = Unite(selectedBounds, MarkBounds(*layers[i]));
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void removeSelected() {
        if (!editable()) return;
        Transaction changes;
        auto positions = selectedLayers;
        std::sort(positions.rbegin(), positions.rend());
        for (const auto i : positions)
            if (!layers[i]->locked && !layers[i]->hidden) changes.push_back({i, layers[i], {}});
        if (changes.empty()) return;
        recordChanges(std::move(changes));
        selectLayer(NoLayer);
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool canEditText() const { return editable() && selectedLayers.size() == 1 && IsLettering(layers[selected]->tool); }

    bool showTextDialog(Mark& mark) {
        TextDraft draft{mark, appearance, {}, TextInk(mark), {}};
        return DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_TEXT), hwnd, TextDialog,
                               reinterpret_cast<LPARAM>(&draft)) == IDOK && hwnd;
    }

    void editSelectedText() {
        if (!canEditText()) return;
        const auto old = layers[selected];
        Mark update = *old;
        if (!showTextDialog(update) || selected == NoLayer || layers[selected] != old) return;
        if (update.text != old->text || TextPixels(update) != TextPixels(*old) ||
            update.textAlign != old->textAlign || update.textBold != old->textBold ||
            update.textColor != old->textColor || update.textBackground != old->textBackground ||
            update.textOutline != old->textOutline) replaceSelected(std::move(update));
    }

    bool editText(POINT point) {
        if (tool != Tool::Select || selecting || drawing || !canEditText() ||
            !HitsMark(*layers[selected], point)) return false;
        editSelectedText();
        return true;
    }

    void copyProject() {
        auto path = PickPath(hwnd, true, Projects, L"vyriz");
        if (hwnd && !path.empty() && !SaveProject(path, original, baseCrop, layers))
            MessageBoxW(hwnd, Tr(L"Could not save the project."), L"Vyriz", MB_ICONWARNING);
    }

    void deliver(EditorResult result) {
        if (!hwnd) return;
        auto snapshot = image().crop(outputArea());
        if (!snapshot) {
            MessageBoxW(hwnd, Tr(L"Could not create an image from the current selection."), L"Vyriz", MB_ICONWARNING);
            return;
        }
        callback(result, std::move(snapshot), {});
    }

    void insertImage(Image image, const POINT* position = nullptr) {
        const auto area = outputArea();
        const auto factor = std::min({1.0, Width(area) * 0.65 / image.width, Height(area) * 0.65 / image.height});
        const int width = std::max(1, int(image.width * factor)), height = std::max(1, int(image.height * factor));
        active = Mark{};
        active.tool = Tool::Insert;
        active.start = {area.left + (Width(area) - width) / 2, area.top + (Height(area) - height) / 2};
        if (position) {
            active.start.x = std::clamp<LONG>(position->x - width / 2, area.left, area.right - width);
            active.start.y = std::clamp<LONG>(position->y - height / 2, area.top, area.bottom - height);
        }
        active.end = {active.start.x + width - 1, active.start.y + height - 1};
        active.image = std::make_shared<Image>(std::move(image));
        commit();
        active = Mark{};
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void paste() {
        auto image = ClipboardImage(hwnd, importMegapixels);
        if (image) insertImage(std::move(image));
        else MessageBoxW(hwnd, Tr(L"The clipboard does not contain a supported image."), L"Vyriz", MB_ICONINFORMATION);
    }

    void dropFile(HDROP drop) {
        if (!canNavigate() || panning || originalPreview()) { DragFinish(drop); return; }
        POINT point{};
        const auto path = DroppedPicture(drop, &point);
        auto imported = path.empty() ? ImportedImage{} : LoadPicture(path.c_str(), importMegapixels);
        if (!imported.image) {
            MessageBoxW(hwnd, Tr(L"Could not open the dropped image."), L"Vyriz", MB_OK | MB_ICONINFORMATION);
            return;
        }
        const auto target = canvasPoint(point);
        insertImage(std::move(imported.image), point.x >= 0 && point.y >= 0 ? &target : nullptr);
    }

    void duplicate() {
        if (!editable() || layers.size() + selectedLayers.size() > 4096) return;
        Transaction changes;
        std::vector<std::size_t> newSelection;
        auto next = selectedBounds;
        OffsetRect(&next, 12, 12);
        for (const auto i : selectedLayers) {
            if (layers[i]->hidden || layers[i]->locked) continue;
            const auto position = layers.size() + changes.size();
            changes.push_back({position, {}, std::make_shared<Mark>(TransformMark(*layers[i], selectedBounds, next, false))});
            newSelection.push_back(position);
        }
        recordChanges(std::move(changes));
        selectLayer(NoLayer);
        for (const auto i : newSelection) selectLayer(i, true);
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void reorder(int direction) {
        if (!editable() || selectedLayers.size() != 1) return;
        if ((direction < 0 && !selected) || (direction > 0 && selected + 1 == layers.size())) return;
        const auto destination = static_cast<std::size_t>(int(selected) + direction);
        recordChanges({{selected, layers[selected], layers[destination]},
                       {destination, layers[destination], layers[selected]}});
        selectLayer(destination);
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void reorderToEdge(bool front) {
        if (!editable() || selectedLayers.size() != 1) return;
        const auto target = front ? layers.size() - 1 : 0;
        if (selected == target) return;
        Transaction changes;
        const int step = front ? 1 : -1;
        for (auto i = selected; i != target;) {
            const auto next = std::size_t(int(i) + step);
            changes.push_back({i, layers[i], layers[next]});
            i = next;
        }
        changes.push_back({target, layers[target], layers[selected]});
        recordChanges(std::move(changes));
        selectLayer(target);
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void lockSelected() {
        if (selected == NoLayer || selectedLayers.size() != 1) return;
        Mark mark = *layers[selected];
        mark.locked = !mark.locked;
        replaceSelected(std::move(mark));
    }

    void reviewBeforeSharing() {
        if (!previewShare || !hwnd) return;
        const auto bounds = outputArea();
        const auto budget = std::size_t(options.memoryMiB) * 1024 * 1024;
        if (std::uint64_t(Width(bounds)) * Height(bounds) * 4 > budget) {
            MessageBoxW(hwnd, Tr(L"Could not prepare the review within the memory limit."), L"Vyriz", MB_ICONWARNING);
            return;
        }
        auto snapshot = image().crop(bounds);
        if (!snapshot) return;
        const auto result = ShowOcrReview(hwnd, appearance, std::move(snapshot), ocrLanguage, true, true);
        if (!hwnd || result.redactions.empty()) return;
        if (result.redactions.size() > 4096 - layers.size()) {
            MessageBoxW(hwnd, Tr(L"Too many layers to apply these redactions."), L"Vyriz", MB_ICONWARNING);
            return;
        }
        Transaction changes;
        for (const auto& box : result.redactions) {
            auto mark = std::make_shared<Mark>();
            mark->tool = Tool::Redact;
            mark->start = {bounds.left + box.left, bounds.top + box.top};
            mark->end = {bounds.left + box.right - 1, bounds.top + box.bottom - 1};
            changes.push_back({layers.size() + changes.size(), {}, std::move(mark)});
        }
        recordChanges(std::move(changes));
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void copyFramed() {
        const auto area = outputArea();
        if (IsRectEmpty(&area)) return;
        constexpr int padding = 24;
        const int width = Width(area) + 2 * padding, height = Height(area) + 2 * padding;
        const auto budget = std::size_t(options.memoryMiB) * 1024 * 1024;
        if (std::uint64_t(width) * height * 4 > budget) {
            MessageBoxW(hwnd, Tr(L"Could not add a frame within the memory limit."), L"Vyriz", MB_ICONWARNING);
            return;
        }
        auto framed = Image::Allocate(width, height);
        if (!framed) return;
        PaintRect(framed.dc, framed.bounds(), palette.panel);
        Frame(framed.dc, {padding - 1, padding - 1, width - padding + 1, height - padding + 1}, palette.accent);
        if (!BitBlt(framed.dc, padding, padding, Width(area), Height(area), image().dc, area.left, area.top, SRCCOPY)) return;
        GdiFlush();
        callback(EditorResult::Copy, std::move(framed), {});
    }

    void renumber() {
        Transaction changes;
        int number = 0;
        for (std::size_t i = 0; i < layers.size(); ++i) {
            if (layers[i]->tool != Tool::Step || layers[i]->hidden) continue;
            ++number;
            if (layers[i]->number == number || layers[i]->locked) continue;
            auto mark = std::make_shared<Mark>(*layers[i]);
            mark->number = number;
            changes.push_back({i, layers[i], std::move(mark)});
        }
        if (!changes.empty()) recordChanges(std::move(changes));
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void handleArrow(WPARAM key) {
        if (!editable()) return;
        const int amount = (GetKeyState(VK_SHIFT) & 0x8000) ? 10 : 1;
        auto box = selectedBounds;
        OffsetRect(&box, key == VK_LEFT ? -amount : key == VK_RIGHT ? amount : 0,
                         key == VK_UP ? -amount : key == VK_DOWN ? amount : 0);
        transformSelection(box, false);
    }

    void mirrorOrTurn(int command) {
        if (!editable() || selectedLayers.size() != 1 || layers[selected]->tool != Tool::Insert) return;
        auto mark = *layers[selected];
        if (command == 1) mark.flipX = !mark.flipX;
        else if (command == 2) mark.flipY = !mark.flipY;
        else {
            if (command == 3) mark.angle = (mark.angle + 90) % 360;
            if (command == 4) mark.angle = (mark.angle - 90) % 360;
            if (command == 5) {
                int angle = mark.angle;
                if (DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_ANGLE), hwnd, AngleDialog,
                                    reinterpret_cast<LPARAM>(&angle)) != IDOK || !hwnd) return;
                mark.angle = angle;
            }
        }
        replaceSelected(std::move(mark));
    }

    void layerManager() {
        HMENU list = CreatePopupMenu();
        if (!list) return;
        std::vector<std::size_t> positions;
        for (std::size_t i = layers.size(); i > 0; --i) {
            HMENU commands = CreatePopupMenu();
            if (!commands) break;
            const auto& mark = *layers[i - 1];
            const UINT id = static_cast<UINT>(positions.size()) * 3 + 1;
            AppendMenuW(commands, MF_STRING, id, Tr(L"Select"));
            AppendMenuW(commands, MF_STRING, id + 1, mark.hidden ? Tr(L"Show layer") : Tr(L"Hide layer"));
            AppendMenuW(commands, MF_STRING, id + 2, mark.locked ? Tr(L"Unlock layer") : Tr(L"Lock layer"));
            auto name = std::to_wstring(i) + L" · " + ToolName(mark.tool);
            if (mark.hidden) name += L" (" + std::wstring(Tr(L"Hidden")) + L")";
            if (mark.locked) name += L" (" + std::wstring(Tr(L"Locked")) + L")";
            AppendMenuW(list, MF_POPUP, reinterpret_cast<UINT_PTR>(commands), name.c_str());
            positions.push_back(i - 1);
        }
        POINT mouse{};
        GetCursorPos(&mouse);
        const UINT choice = TrackPopupMenu(list, TPM_RETURNCMD | TPM_NONOTIFY, mouse.x, mouse.y, 0, hwnd, nullptr);
        DestroyMenu(list);
        if (!hwnd || !choice) return;
        const unsigned item = (choice - 1) / 3, action = (choice - 1) % 3;
        if (item >= positions.size()) return;
        tool = Tool::Select;
        selectLayer(positions[item]);
        if (action) {
            Mark mark = *layers[selected];
            if (action == 1) mark.hidden = !mark.hidden;
            else mark.locked = !mark.locked;
            replaceSelected(std::move(mark));
        }
    }

    bool canRecolorSelection() const {
        return editable() && layers[selected]->tool != Tool::Insert && layers[selected]->tool != Tool::Crop;
    }

    COLORREF currentColor() const {
        if (!canRecolorSelection()) return color;
        const auto& mark = *layers[selected];
        return IsLettering(mark.tool) ? TextInk(mark) : mark.color;
    }

    void applyColor(COLORREF choice) {
        if (!hwnd || choice == CLR_INVALID) return;
        if (canRecolorSelection()) {
            Mark update = *layers[selected];
            if (IsLettering(update.tool)) update.textColor = choice;
            else update.color = choice;
            if (choice != currentColor()) replaceSelected(std::move(update));
        } else color = choice;
        recentColors.erase(std::remove(recentColors.begin(), recentColors.end(), choice), recentColors.end());
        recentColors.insert(recentColors.begin(), choice);
        if (recentColors.size() > 8) recentColors.pop_back();
        InvalidateRect(hwnd, &panel, FALSE);
    }

    void editHexColor() {
        std::vector<InputField> fields{{L"HEX color (#RRGGBB)", HexColor(currentColor()), {}}};
        while (hwnd && EditFields(hwnd, appearance, L"Edit HEX color", fields)) {
            if (!hwnd) return;
            const auto choice = ParseHexColor(fields.front().value);
            if (choice != CLR_INVALID) {
                applyColor(choice);
                return;
            }
            MessageBoxW(hwnd, Tr(L"Enter six hexadecimal digits, for example #00A5FF."), L"Vyriz", MB_ICONINFORMATION);
        }
    }

    Mark currentAnnotationStyle() const {
        if (selected != NoLayer) {
            const auto& source = *layers[selected];
            Mark mark;
            mark.tool = source.tool;
            mark.color = source.color;
            mark.size = source.size;
            mark.textSize = source.textSize;
            mark.textAlign = source.textAlign;
            mark.textBold = source.textBold;
            mark.textColor = source.textColor;
            mark.textBackground = source.textBackground;
            mark.textOutline = source.textOutline;
            return mark;
        }
        Mark mark;
        mark.tool = tool;
        mark.color = color;
        mark.size = size;
        applyTextStyle(mark);
        return mark;
    }

    void applyTextStyle(Mark& mark) const {
        if (!IsLettering(mark.tool)) return;
        if (templateStyle) {
            mark.textSize = templateStyle->textSize;
            mark.textAlign = templateStyle->textAlign;
            mark.textBold = templateStyle->textBold;
            mark.textColor = templateStyle->textColor;
            mark.textBackground = templateStyle->textBackground;
            mark.textOutline = templateStyle->textOutline;
        } else if (style == 1) {
            mark.textColor = RGB(255, 255, 255);
            mark.textBackground = RGB(29, 36, 51);
        } else if (style == 2) {
            mark.textColor = RGB(10, 12, 18);
            mark.textOutline = RGB(255, 255, 255);
        }
    }

    void editAnnotationTemplate(bool save) {
        if (editorDraftPath.empty()) return;
        const auto directory = editorDraftPath.substr(0, editorDraftPath.find_last_of(L"\\/") + 1);
        const auto file = directory + L"annotation-templates.ini";
        std::vector<InputField> fields{{L"Template", L"0", {L"Template 1", L"Template 2", L"Template 3"}}};
        if (!EditFields(hwnd, appearance, save ? L"Save annotation template…" : L"Apply annotation template…", fields) || !hwnd)
            return;
        const auto key = L"Slot" + std::to_wstring(FieldNumber(fields.front().value, 0, 2, 0) + 1);
        if (save) {
            const auto mark = currentAnnotationStyle();
            wchar_t data[160]{};
            std::swprintf(data, std::size(data), L"%d,%lu,%d,%d,%d,%d,%lu,%lu,%lu",
                int(mark.tool), mark.color, mark.size, mark.textSize, mark.textAlign, int(mark.textBold),
                mark.textColor, mark.textBackground, mark.textOutline);
            if (!WritePrivateProfileStringW(L"Annotation", key.c_str(), data, file.c_str()))
                MessageBoxW(hwnd, Tr(L"Could not save the annotation template."), L"Vyriz", MB_OK | MB_ICONWARNING);
            return;
        }
        wchar_t data[160]{};
        Mark mark;
        int presetTool = 0, bold = 0;
        GetPrivateProfileStringW(L"Annotation", key.c_str(), L"", data, std::size(data), file.c_str());
        if (std::swscanf(data, L"%d,%lu,%d,%d,%d,%d,%lu,%lu,%lu", &presetTool, &mark.color, &mark.size,
            &mark.textSize, &mark.textAlign, &bold, &mark.textColor, &mark.textBackground, &mark.textOutline) != 9 ||
            mark.size < 1 || mark.size > 28 || mark.textSize < 0 || mark.textSize > 144 ||
            mark.textAlign < 0 || mark.textAlign > 2 || mark.color > 0xffffffu) {
            MessageBoxW(hwnd, Tr(L"No annotation template in this slot."), L"Vyriz", MB_OK | MB_ICONINFORMATION);
            return;
        }
        mark.textBold = bold != 0;
        templateStyle = mark;
        color = mark.color;
        size = mark.size;
        style = 0;
        constexpr Tool drawingTools[]{Tool::Pen, Tool::Line, Tool::Arrow, Tool::Rectangle, Tool::Ellipse, Tool::Text,
                                      Tool::Callout, Tool::Step, Tool::Highlight};
        for (const auto drawingTool : drawingTools)
            if (int(drawingTool) == presetTool) { tool = drawingTool; selectLayer(NoLayer); break; }
        InvalidateRect(hwnd, &panel, FALSE);
    }

    void more() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        enum Item {
            Copy = 1, Save, As, SaveWork, Paste, Pin, Ocr, ReviewData, Redact, Layers, Duplicate,
            Above, Below, Steps, MirrorX, MirrorY, Right, Left, Angle, Default, Guide, Contrast,
            ZoomIn, ZoomOut, ActualSize, Fit, Grid, Original, Eyedropper, Hex, ApplyTemplate, SaveTemplate, Front, Back, Lock, Cycle, Privacy, FrameCopy, FirstRecentColor
        };
        const auto add = [](HMENU menu, unsigned command, const wchar_t* name, bool enabled = true) {
            AppendMenuW(menu, MF_STRING | (enabled ? 0 : MF_GRAYED), command, Tr(name));
        };
        const auto section = [menu](const wchar_t* title) {
            HMENU sub = CreatePopupMenu();
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), Tr(title));
            return sub;
        };
        add(menu, Copy, L"Copy image\tCtrl+C");
        add(menu, FrameCopy, L"Copy with frame\tCtrl+Shift+C");
        if (previewShare) add(menu, Privacy, L"Check for sensitive data before upload…");
        add(menu, Save, L"Save image\tCtrl+S");
        add(menu, As, L"Save image as…\tCtrl+Shift+S");
        add(menu, SaveWork, L"Save editable project…");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        add(menu, Paste, L"Paste image\tCtrl+V");
        add(menu, Pin, L"Pin above other windows");
        add(menu, Ocr, L"Recognize text (OCR)");
        add(menu, ReviewData, L"Review sensitive data…");
        add(menu, Redact, L"Opaque redaction");
        add(menu, Layers, L"Layers…", !layers.empty());
        add(menu, Duplicate, L"Duplicate selection\tCtrl+D", editable());
        add(menu, Above, L"Move layer up", editable() && selectedLayers.size() == 1);
        add(menu, Below, L"Move layer down", editable() && selectedLayers.size() == 1);
        add(menu, Front, L"Bring layer to front", editable() && selectedLayers.size() == 1);
        add(menu, Back, L"Send layer to back", editable() && selectedLayers.size() == 1);
        const bool oneLayer = selected != NoLayer && selectedLayers.size() == 1;
        add(menu, Lock, oneLayer && layers[selected]->locked ? L"Unlock layer" : L"Lock layer", oneLayer);
        add(menu, Cycle, L"Select next layer under pointer\tAlt+Click", !layers.empty());
        add(menu, Steps, L"Renumber steps in layer order", !layers.empty());
        if (editable() && selectedLayers.size() == 1 && layers[selected]->tool == Tool::Insert) {
            HMENU transforms = section(L"Image transform");
            add(transforms, MirrorX, L"Flip horizontally");
            add(transforms, MirrorY, L"Flip vertically");
            add(transforms, Right, L"Rotate 90° clockwise");
            add(transforms, Left, L"Rotate 90° counterclockwise");
            add(transforms, Angle, L"Rotate by angle…");
        }
        HMENU view = section(L"View");
        add(view, ZoomIn, L"Zoom in");
        add(view, ZoomOut, L"Zoom out");
        add(view, ActualSize, L"Actual size\tCtrl+0");
        add(view, Fit, L"Fit canvas\tCtrl+F");
        add(view, Grid, L"Pixel grid at 600% and above\tCtrl+G");
        add(view, Original, L"Show original\tHold O");
        if (pixelGrid) CheckMenuItem(view, Grid, MF_CHECKED);
        if (originalPreview()) CheckMenuItem(view, Original, MF_CHECKED);
        HMENU colors = section(L"Colors");
        add(colors, Eyedropper, L"Pick color from canvas\tI");
        add(colors, Hex, L"Edit HEX color…");
        if (!recentColors.empty()) {
            AppendMenuW(colors, MF_SEPARATOR, 0, nullptr);
            add(colors, 0, L"Recent colors", false);
            for (std::size_t i = 0; i < recentColors.size(); ++i)
                AppendMenuW(colors, MF_STRING, FirstRecentColor + i, HexColor(recentColors[i]).c_str());
        }
        HMENU styles = section(L"Annotation style");
        add(styles, Default, L"Default");
        add(styles, Guide, L"Instructions");
        add(styles, Contrast, L"High contrast");
        add(styles, ApplyTemplate, L"Apply annotation template…", !editorDraftPath.empty());
        add(styles, SaveTemplate, L"Save annotation template…", !editorDraftPath.empty());
        POINT mouse{};
        GetCursorPos(&mouse);
        const UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, mouse.x, mouse.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        if (!hwnd) return;
        switch (choice) {
        case Copy: deliver(EditorResult::Copy); break;
        case FrameCopy: copyFramed(); break;
        case Privacy: reviewBeforeSharing(); break;
        case Front: reorderToEdge(true); break;
        case Back: reorderToEdge(false); break;
        case Lock: lockSelected(); break;
        case Cycle:
            ScreenToClient(hwnd, &mouse);
            tool = Tool::Select;
            cycleLayer(canvasPoint(mouse));
            break;
        case Save: deliver(EditorResult::Save); break;
        case As: deliver(EditorResult::SaveAs); break;
        case SaveWork: copyProject(); break;
        case Paste: paste(); break;
        case Pin: deliver(EditorResult::Pin); break;
        case Ocr: deliver(EditorResult::Ocr); break;
        case ReviewData: deliver(EditorResult::ReviewSensitive); break;
        case Redact: click(Tool::Redact); break;
        case Layers: layerManager(); break;
        case Duplicate: duplicate(); break;
        case ZoomIn: stepZoom(true, center()); break;
        case ZoomOut: stepZoom(false, center()); break;
        case ActualSize: setZoom(100, center()); break;
        case Fit: fitCanvas(); break;
        case Grid: setGrid(!pixelGrid); break;
        case Original: toggleOriginal(); break;
        case Eyedropper: setColorPicker(!pickingColor); break;
        case Hex: editHexColor(); break;
        case Above: reorder(1); break;
        case Below: reorder(-1); break;
        case Steps: renumber(); break;
        case MirrorX: case MirrorY: case Right: case Left: case Angle: mirrorOrTurn(choice - MirrorX + 1); break;
        case ApplyTemplate: case SaveTemplate: editAnnotationTemplate(choice == SaveTemplate); break;
        case Default: case Guide: case Contrast:
            templateStyle.reset();
            style = choice - Default;
            color = style == 1 ? RGB(0, 113, 240) : style == 2 ? RGB(8, 10, 15) : defaultColor;
            size = style == 1 ? 4 : style == 2 ? 6 : defaultSize;
            InvalidateRect(hwnd, &panel, FALSE);
            break;
        default:
            if (choice >= FirstRecentColor && choice - FirstRecentColor < recentColors.size())
                applyColor(recentColors[choice - FirstRecentColor]);
            break;
        }
    }

    void click(Tool action) {
        setColorPicker(false);
        switch (action) {
        case Tool::More: more(); return;
        case Tool::Done:
            finish(previewShare ? EditorResult::Share : localOnly ? EditorResult::LocalCapture : EditorResult::Captured,
                   outputArea());
            return;
        case Tool::Cancel:
            finish(EditorResult::Cancelled);
            return;
        case Tool::Color: {
            auto choice = currentColor();
            if (PickColor(hwnd, choice, customColors)) applyColor(choice);
            break;
        }
        case Tool::Smaller:
        case Tool::Larger: {
            const int step = action == Tool::Larger ? 1 : -1;
            if (editable() && layers[selected]->tool != Tool::Insert && layers[selected]->tool != Tool::Crop) {
                Mark update = *layers[selected];
                if (IsLettering(update.tool)) {
                    update.textSize = std::clamp(TextPixels(update) + step, MinTextPixels, MaxTextPixels);
                    if (update.textSize != TextPixels(*layers[selected])) replaceSelected(std::move(update));
                } else {
                    update.size = std::clamp(update.size + step, 1, 28);
                    if (update.size != layers[selected]->size) replaceSelected(std::move(update));
                }
            } else size = std::clamp(size + step, 1, 28);
            break;
        }
        case Tool::Undo:
            if (index) {
                selectLayer(NoLayer);
                applyTransaction(history[--index], false);
                scheduleDraft();
                rebuild();
            }
            break;
        case Tool::Redo:
            if (index < history.size()) {
                selectLayer(NoLayer);
                applyTransaction(history[index++], true);
                scheduleDraft();
                rebuild();
            }
            break;
        case Tool::Insert: {
            auto loaded = LoadInsertion(hwnd, importMegapixels);
            if (hwnd && loaded.image) {
                selectLayer(NoLayer);
                insertionScaled = loaded.scaled;
                insertion = std::make_shared<Image>(std::move(loaded.image));
                tool = action;
            }
            break;
        }
        default:
            if (action != Tool::Select) selectLayer(NoLayer);
            tool = action;
            break;
        }
        if (!hwnd) return;
        const bool redrawImage = action == Tool::Undo || action == Tool::Redo;
        InvalidateRect(hwnd, redrawImage ? nullptr : &panel, FALSE);
    }

    POINT limit(POINT p, bool toSelection = false) const {
        const RECT bounds = toSelection && !IsRectEmpty(&baseCrop) ? baseCrop : original.bounds();
        return {std::clamp(p.x, bounds.left, bounds.right - 1),
                std::clamp(p.y, bounds.top, bounds.bottom - 1)};
    }

    void down(POINT point, bool right, bool shift) {
        if (panning || selecting || drawing || manipulating || mode == Mode::Exact) return;
        if (adjustingSelection) clearAdjustingSelection();
        if (!right && (GetKeyState(VK_SPACE) & 0x8000)) {
            beginPan(point);
            return;
        }
        if (!right && !hidden && PtInRect(&panel, point)) {
            const RECT edit = editButton();
            if (canEditText() && PtInRect(&edit, point)) {
                editSelectedText();
                return;
            }
            const auto it = std::find_if(buttons.begin(), buttons.end(),
                                         [&point](const Button& b) { return PtInRect(&b.rect, point); });
            if (it != buttons.end()) click(it->tool);
            return;
        }
        if (pickingColor) {
            if (!right) {
                const RECT visible{-viewport.x, -viewport.y, scaledExtent(original.width) - viewport.x,
                                   scaledExtent(original.height) - viewport.y};
                if (PtInRect(&visible, point)) {
                    const auto pixel = limit(canvasPoint(point));
                    const auto& source = originalPreview() ? original : image();
                    applyColor(GetPixel(source.dc, pixel.x, pixel.y));
                    setColorPicker(false);
                }
            }
            return;
        }
        if (originalPreview()) return;
        const auto pointer = point;
        const bool overPanel = !hidden && PtInRect(&panel, pointer);
        point = canvasPoint(point);
        if (mode == Mode::WindowPick && !right) {
            const auto target = windowAt(point, false);
            if (!IsRectEmpty(&target)) finish(EditorResult::Captured, target);
            return;
        }
        clickTarget = right && canHighlight() && !overPanel ? windowAt(point, options.highlight.controls) : RECT{};
        clickStart = pointer;
        exceededClickSlop = false;
        if (canHighlight()) setWindowHighlight({});
        const bool chooseWithEditor = mode == Mode::Inline &&
            ((right && (rightButton || !IsRectEmpty(&clickTarget))) || (!right && tool == Tool::Region));
        if ((!right && choosing) || chooseWithEditor) {
            if (!IsRectEmpty(&crop)) redrawCanvas(crop);
            if (selected != NoLayer) invalidateElement(selectedBounds);
            selecting = true;
            selectingWithRight = right;
            refineDrag = shift;
            anchor = limit(point);
            area = Normalized(anchor, anchor);
            SetCapture(hwnd);
            InvalidateRect(hwnd, &panel, FALSE);
        } else if (!right && hasTools() && tool == Tool::Select) {
            startManipulation(point);
        } else if (!right && hasTools()) {
            drawing = true;
            point = limit(point, true);
            active = Mark{};
            active.start = active.end = point;
            active.tool = tool;
            active.color = color;
            active.size = size;
            applyTextStyle(active);
            if (tool == Tool::Pen) active.points.push_back(point);
            if (tool == Tool::Step) {
                active.number = 1;
                for (const auto& layer : layers)
                    if (layer->tool == Tool::Step) active.number = std::max(active.number, layer->number + 1);
            }
            if (tool == Tool::Insert) active.image = insertion;
            SetCapture(hwnd);
            RECT dirty = Normalized(point, point);
            InflateRect(&dirty, 16 + size, 16 + size);
            redrawCanvas(dirty);
        }
    }

    void move(POINT point) {
        if (adjustingSelection) return;
        if (panning) {
            viewport = {panOrigin.x + panAnchor.x - point.x, panOrigin.y + panAnchor.y - point.y};
            updateViewport();
            return;
        }
        if (selecting && selectingWithRight && canHighlight()) {
            exceededClickSlop = exceededClickSlop || std::abs(point.x - clickStart.x) >= std::max(2, GetSystemMetrics(SM_CXDRAG)) ||
                                                  std::abs(point.y - clickStart.y) >= std::max(2, GetSystemMetrics(SM_CYDRAG));
            if (!rightButton) return;
        }
        if (selecting || drawing || manipulating) point = canvasPoint(point);
        if (mode == Mode::WindowPick) {
            setWindowHighlight(windowAt(canvasPoint(point), false));
        } else if (manipulating) {
            previewManipulation(point);
        } else if (selecting) {
            const RECT before = area;
            point = limit(point);
            area = Normalized(anchor, point);
            if (options.loupe && original.width >= 24 && original.height >= 20) {
                redrawCanvas(loupeBox);
                loupeSource = {std::clamp<LONG>(point.x - 12, 0, original.width - 24),
                               std::clamp<LONG>(point.y - 10, 0, original.height - 20)};
                const LONG x = std::clamp<LONG>(point.x + 18, 0, std::max(0, original.width - 120));
                const LONG y = std::clamp<LONG>(point.y - 112, 0, std::max(0, original.height - 100));
                loupeBox = {x, y, x + 120, y + 100};
                redrawCanvas(loupeBox);
            }
            if (!EqualRect(&before, &area)) {
                const RECT span = Unite(before, area);
                // A moving origin changes the phase of the dashes on the opposite edges.
                if (before.left != area.left || before.top != area.top)
                    redrawCanvas(span);
                if (before.left != area.left || before.right != area.right) {
                    RECT vertical = span;
                    if (before.left == area.left)
                        vertical.left = std::max(span.left, std::min(before.right, area.right) - 2);
                    if (before.right == area.right)
                        vertical.right = std::min(span.right, std::max(before.left, area.left) + 2);
                    redrawCanvas(vertical);
                }
                if (before.top != area.top || before.bottom != area.bottom) {
                    RECT horizontal = span;
                    if (before.top == area.top)
                        horizontal.top = std::max(span.top, std::min(before.bottom, area.bottom) - 2);
                    if (before.bottom == area.bottom)
                        horizontal.bottom = std::min(span.bottom, std::max(before.top, area.top) + 2);
                    redrawCanvas(horizontal);
                }
                // Coalesce fast mouse input into one small label repaint per display frame.
                if (!measurePending) {
                    measurePending = SetTimer(hwnd, MeasureTimer, 24, nullptr) != 0;
                    if (!measurePending) updateMeasurement();
                }
            }
        } else if (drawing) {
            point = limit(point, true);
            RECT before = Normalized(active.start, active.end);
            const POINT old = active.end;
            active.end = point;
            if (active.tool == Tool::Pen) {
                if (active.points.size() < 100000 && (old.x != point.x || old.y != point.y)) active.points.push_back(point);
                before = Normalized(old, point);
            }
            RECT dirty = active.tool == Tool::Pen ? before : Unite(before, Normalized(active.start, point));
            InflateRect(&dirty, 18 + size * 2, 18 + size * 2);
            redrawCanvas(dirty);
        } else {
            if (canHighlight()) {
                const bool overPanel = !hidden && PtInRect(&panel, point);
                setWindowHighlight(overPanel || originalPreview() || pickingColor ? RECT{} :
                                   windowAt(canvasPoint(point), options.highlight.controls));
            }
            if (!hidden && !buttons.empty()) {
                const auto it = std::find_if(buttons.begin(), buttons.end(),
                                             [&point](const Button& button) { return PtInRect(&button.rect, point); });
                setHover(it == buttons.end() ? -1 : static_cast<int>(it - buttons.begin()));
            }
        }
    }

    void clearAdjustingSelection() {
        adjustingSelection = false;
        redrawCanvas(area);
        area = {};
        updateMeasurement();
        InvalidateRect(hwnd, &footer, FALSE);
    }

    void adjustRegion(WPARAM key) {
        const bool resize = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool startEdge = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const RECT before = area;
        const LONG dx = key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : 0;
        const LONG dy = key == VK_UP ? -1 : key == VK_DOWN ? 1 : 0;
        if (startEdge) {
            area.left = std::clamp<LONG>(area.left + dx, 0, area.right - 2);
            area.top = std::clamp<LONG>(area.top + dy, 0, area.bottom - 2);
        } else if (resize) {
            area.right = std::clamp<LONG>(area.right + dx, area.left + 2, original.width);
            area.bottom = std::clamp<LONG>(area.bottom + dy, area.top + 2, original.height);
        } else OffsetRect(&area, std::clamp<LONG>(dx, -area.left, original.width - area.right),
                          std::clamp<LONG>(dy, -area.top, original.height - area.bottom));
        if (EqualRect(&before, &area)) return;
        anchor = {area.left, area.top};
        redrawCanvas(Unite(before, area));
        updateMeasurement();
    }

    void editSelectionSize() {
        std::vector<InputField> fields{
            {L"Width", std::to_wstring(Width(area)), {}},
            {L"Height", std::to_wstring(Height(area)), {}},
            {L"Left (X)", std::to_wstring(area.left + (project ? 0 : screen.left)), {}},
            {L"Top (Y)", std::to_wstring(area.top + (project ? 0 : screen.top)), {}},
        };
        if (!EditFields(hwnd, appearance, L"Selection size", fields) || !hwnd || !adjustingSelection) return;
        const RECT before = area;
        const LONG x = project ? 0 : screen.left, y = project ? 0 : screen.top;
        const int width = FieldNumber(fields[0].value, 2, original.width, Width(before));
        const int height = FieldNumber(fields[1].value, 2, original.height, Height(before));
        area.left = FieldNumber(fields[2].value, x, x + original.width - width, std::min<LONG>(before.left, original.width - width) + x) - x;
        area.top = FieldNumber(fields[3].value, y, y + original.height - height, std::min<LONG>(before.top, original.height - height) + y) - y;
        area.right = area.left + width;
        area.bottom = area.top + height;
        anchor = {area.left, area.top};
        redrawCanvas(Unite(before, area));
        updateMeasurement();
    }

    void acceptRegion(RECT chosen) {
        if (mode == Mode::After && choosing) {
            crop = baseCrop = chosen;
            choosing = false;
            tool = Tool::Pen;
            scheduleDraft();
            layout();
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (mode == Mode::Scroll && (Width(chosen) < 64 || Height(chosen) < 64)) {
            MessageBoxW(hwnd, Tr(L"Select a region of at least 64 × 64 pixels for scrolling capture."), L"Vyriz",
                        MB_OK | MB_ICONINFORMATION);
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        finish(mode == Mode::Scroll ? EditorResult::Scroll : mode == Mode::Recording ? EditorResult::Record
               : mode == Mode::ReadText ? EditorResult::Ocr : mode == Mode::ReviewSensitive ? EditorResult::ReviewSensitive
               : mode == Mode::Lens ? EditorResult::Lens : mode == Mode::DeferShare ? EditorResult::DeferShare : previewShare ? EditorResult::SharePreview
               : bindResult ? EditorResult::BindRegion : pinResult ? EditorResult::Pin : localOnly ? EditorResult::LocalCapture : EditorResult::Captured, chosen);
    }

    void up(POINT point, bool right, bool shift) {
        if (panning) {
            if (!right) {
                move(point);
                finishPan();
            }
            return;
        }
        if (manipulating && !right) {
            finishManipulation(canvasPoint(point));
        } else if (selecting && right == selectingWithRight) {
            move(point);
            selecting = false;
            redrawCanvas(loupeBox);
            loupeBox = {};
            updateMeasurement();
            ReleaseCapture();
            const bool click = right && !exceededClickSlop && !IsRectEmpty(&clickTarget);
            const RECT chosen = click ? clickTarget : area;
            clickTarget = {};
            if ((right && !rightButton && !click) || Width(chosen) < 2 || Height(chosen) < 2) {
                area = {};
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (!click && (refineDrag || shift)) {
                adjustingSelection = true;
                updateMeasurement();
                InvalidateRect(hwnd, &footer, FALSE);
                return;
            }
            area = {};
            acceptRegion(chosen);
        } else if (drawing && !right) {
            move(point);
            drawing = false;
            ReleaseCapture();
            if (active.tool == Tool::Text || active.tool == Tool::Callout) {
                if (Width(Normalized(active.start, active.end)) < 30)
                    active.end.x = std::min<LONG>(original.width - 1, active.start.x + 275);
                if (Height(Normalized(active.start, active.end)) < 22)
                    active.end.y = std::min<LONG>(original.height - 1, active.start.y + 90);
                if (!showTextDialog(active)) {
                    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
                    return;
                }
            }
            if (active.tool == Tool::Insert && active.image && (GetKeyState(VK_SHIFT) & 0x8000)) {
                const int dx = active.end.x - active.start.x;
                const int dy = std::max(1, MulDiv(std::abs(dx), active.image->height, active.image->width));
                active.end = limit({active.end.x, active.start.y + (active.end.y < active.start.y ? -dy : dy)}, true);
            }
            if (active.tool == Tool::Insert && active.image &&
                Width(Normalized(active.start, active.end)) < 4 && Height(Normalized(active.start, active.end)) < 4) {
                const RECT bounds = IsRectEmpty(&baseCrop) ? original.bounds() : baseCrop;
                const double factor = std::min({1.0, double(bounds.right - active.start.x) / active.image->width,
                                                double(bounds.bottom - active.start.y) / active.image->height});
                active.end.x = active.start.x + std::max(1, int(active.image->width * factor)) - 1;
                active.end.y = active.start.y + std::max(1, int(active.image->height * factor)) - 1;
            }
            commit();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    bool selectingWithRight = false;
};

BOOL CALLBACK CollectWindow(HWND window, LPARAM data) {
    auto& state = *reinterpret_cast<Editor*>(data);
    if (!IsWindowVisible(window) || IsIconic(window) || window == GetShellWindow() ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return TRUE;
    RECT region{}, visible{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &region, sizeof(region))) ||
        IsRectEmpty(&region)) GetWindowRect(window, &region);
    if (!IntersectRect(&visible, &region, &state.screen) || Width(visible) <= 4 || Height(visible) <= 4)
        return TRUE;
    OffsetRect(&visible, -state.screen.left, -state.screen.top);
    state.windows.push_back({window, visible});
    return TRUE;
}

std::shared_ptr<Editor> editor;

LRESULT CALLBACK EditorProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* window = reinterpret_cast<CREATESTRUCTW*>(lparam);
        auto* state = static_cast<Editor*>(window->lpCreateParams);
        state->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return TRUE;
    }
    auto* state = reinterpret_cast<Editor*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!state) return DefWindowProcW(hwnd, message, wparam, lparam);
    // Common dialogs have their own message loop. A display broadcast can close the overlay
    // before the dialog call returns, so keep the Editor and its dialog data alive.
    const auto keepAlive = editor.get() == state ? editor : nullptr;
    const POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    switch (message) {
    case WM_SIZE: if (state->windowed) state->resizeViewport(); return 0;
    case WM_DPICHANGED:
        if (state->windowed) {
            const auto& placement = *reinterpret_cast<const RECT*>(lparam);
            state->setDpi(HIWORD(wparam));
            SetWindowPos(hwnd, nullptr, placement.left, placement.top, Width(placement), Height(placement),
                         SWP_NOZORDER | SWP_NOACTIVATE);
            state->resizeViewport();
        }
        return 0;
    case WM_HSCROLL: state->scrollViewport(SB_HORZ, LOWORD(wparam)); return 0;
    case WM_VSCROLL: state->scrollViewport(SB_VERT, LOWORD(wparam)); return 0;
    case WM_MOUSEWHEEL:
        if (GET_KEYSTATE_WPARAM(wparam) & MK_CONTROL) {
            POINT pivot = point;
            ScreenToClient(hwnd, &pivot);
            state->stepZoom(GET_WHEEL_DELTA_WPARAM(wparam) > 0, pivot);
        } else state->scrollViewport((GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) ? SB_HORZ : SB_VERT, -1,
                                     GET_WHEEL_DELTA_WPARAM(wparam));
        return 0;
    case WM_MOUSEHWHEEL: state->scrollViewport(SB_HORZ, -1, -GET_WHEEL_DELTA_WPARAM(wparam)); return 0;
    case WM_MBUTTONDOWN: state->beginPan(point); return 0;
    case WM_MBUTTONUP: if (state->panning) { state->move(point); state->finishPan(); } return 0;
    case WM_DROPFILES: state->dropFile(reinterpret_cast<HDROP>(wparam)); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: state->paint(); return 0;
    case WM_MOUSELEAVE: state->setHover(-1); state->setWindowHighlight({}); return 0;
    case WM_MOUSEMOVE: state->move(point); return 0;
    case WM_TIMER:
        if (wparam == MeasureTimer) { state->updateMeasurement(); return 0; }
        if (wparam == DraftTimer) { state->saveDraft(); return 0; }
        break;
    case WM_LBUTTONDBLCLK:
        if (!state->originalPreview() && !state->pickingColor && state->editText(state->canvasPoint(point))) return 0;
        [[fallthrough]];
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        state->down(point, message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK, (wparam & MK_SHIFT) != 0);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: state->up(point, message == WM_RBUTTONUP, (wparam & MK_SHIFT) != 0); return 0;
    case WM_CAPTURECHANGED:
        state->panning = false;
        state->cancelManipulation();
        if (state->drawing || state->selecting) {
            state->drawing = state->selecting = false;
            state->updateMeasurement();
            state->area = {};
            state->loupeBox = {};
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            if (state->panning) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
            if (state->pickingColor) { SetCursor(LoadCursorW(nullptr, IDC_CROSS)); return TRUE; }
            POINT cursor{};
            GetCursorPos(&cursor);
            ScreenToClient(hwnd, &cursor);
            const bool arrow = !state->hidden && !state->selecting && PtInRect(&state->panel, cursor);
            cursor = state->canvasPoint(cursor);
            const auto handle = state->manipulating ? state->activeHandle
                              : !arrow && state->tool == Tool::Select ? state->handleAt(cursor) : -1;
            const bool canMove = state->manipulating || (!arrow && state->tool == Tool::Select &&
                state->selected != NoLayer && PtInRect(&state->selectedBounds, cursor));
            const auto shape = handle >= 0 ? ((handle == 0 || handle == 3) ? IDC_SIZENWSE : IDC_SIZENESW)
                             : canMove ? IDC_SIZEALL : arrow || state->tool == Tool::Select ? IDC_ARROW : IDC_CROSS;
            SetCursor(LoadCursorW(nullptr, shape));
            return TRUE;
        }
        break;
    case WM_KILLFOCUS:
        state->holdOriginal(false);
        break;
    case WM_KEYUP:
        if (wparam == 'O') { state->holdOriginal(false); return 0; }
        break;
    case WM_KEYDOWN:
        if (state->adjustingSelection) {
            if (wparam >= VK_LEFT && wparam <= VK_DOWN) state->adjustRegion(wparam);
            if (wparam == VK_ESCAPE) state->clearAdjustingSelection();
            if (wparam == VK_F2) state->editSelectionSize();
            if (wparam == VK_RETURN) {
                const auto chosen = state->area;
                state->clearAdjustingSelection();
                state->acceptRegion(chosen);
            }
            return 0;
        }
        if (wparam == VK_ESCAPE) {
            if (state->pickingColor) { state->setColorPicker(false); return 0; }
            if (state->showingOriginal) { state->toggleOriginal(); return 0; }
            if (state->panning) {
                state->viewport = state->panOrigin;
                state->finishPan();
                state->updateViewport();
            } else if (state->manipulating) {
                state->cancelManipulation();
                ReleaseCapture();
            } else state->finish(EditorResult::Cancelled);
            return 0;
        }
        if (wparam == VK_TAB) {
            state->hidden = !state->hidden;
            InvalidateRect(hwnd, &state->panel, FALSE);
            return 0;
        }
        if (state->mode == Mode::Exact) {
            if (wparam >= VK_LEFT && wparam <= VK_DOWN) state->moveExact(wparam);
            if (wparam == VK_RETURN) state->finish(EditorResult::Captured, state->exactRegion);
            return 0;
        }
        if (!state->canNavigate() || state->panning) break;
        if (wparam == VK_RETURN) {
            if (!state->previewShare || (GetKeyState(VK_CONTROL) & 0x8000)) state->click(Tool::Done);
            return 0;
        }
        if ((GetKeyState(VK_CONTROL) & 0x8000) && (wparam == 'Z' || wparam == 'Y')) {
            state->click(wparam == 'Z' ? Tool::Undo : Tool::Redo);
            return 0;
        }
        if (GetKeyState(VK_CONTROL) & 0x8000) {
            switch (wparam) {
            case '0': case VK_NUMPAD0: state->setZoom(100, state->center()); return 0;
            case 'F': state->fitCanvas(); return 0;
            case VK_ADD: case VK_OEM_PLUS: state->stepZoom(true, state->center()); return 0;
            case VK_SUBTRACT: case VK_OEM_MINUS: state->stepZoom(false, state->center()); return 0;
            case 'C':
                if (GetKeyState(VK_SHIFT) & 0x8000) state->copyFramed();
                else state->deliver(EditorResult::Copy);
                return 0;
            case 'S': state->deliver((GetKeyState(VK_SHIFT) & 0x8000) ? EditorResult::SaveAs : EditorResult::Save); return 0;
            case 'V': state->paste(); return 0;
            case 'D': state->duplicate(); return 0;
            case 'G': state->setGrid(!state->pixelGrid); return 0;
            default: break;
            }
        }
        if (wparam >= VK_LEFT && wparam <= VK_DOWN && state->tool == Tool::Select) {
            state->handleArrow(wparam);
            return 0;
        }
        if (wparam == VK_APPS || wparam == VK_F10) { state->more(); return 0; }
        if (wparam == VK_F2 && state->canEditText()) { state->editSelectedText(); return 0; }
        if (wparam == VK_DELETE && state->tool == Tool::Select) { state->removeSelected(); return 0; }
        if (wparam == 'O' && !(GetKeyState(VK_CONTROL) & 0x8000)) {
            state->holdOriginal(true);
            return 0;
        }
        if (wparam == 'I' && !(GetKeyState(VK_CONTROL) & 0x8000)) {
            if (!(lparam & (1L << 30))) state->setColorPicker(!state->pickingColor);
            return 0;
        }
        if (wparam == 'S') { state->click(Tool::Select); return 0; }
        if (wparam == 'V' && state->mode == Mode::Inline) { state->click(Tool::Region); return 0; }
        if (wparam == 'B') { state->click(Tool::Blur); return 0; }
        if (wparam == 'P') { state->click(Tool::Pen); return 0; }
        break;
    case WM_DISPLAYCHANGE:
        if (keepAlive) state->displayChanged();
        return 0;
    case WM_CLOSE: state->finish(EditorResult::Cancelled); return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        state->hwnd = nullptr;
        if (editor.get() == state) editor.reset();
        break;
    default: break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

void OpenEditor(HINSTANCE instance, Mode mode, bool rightButton, const Appearance& appearance, int importMegapixels,
                const AdvancedOptions& options, EditorCallback callback, const EditorInput& input, Image document) {
    if (editor) { FocusEditor(); return; }
    auto state = std::make_shared<Editor>();
    state->previousForeground = GetForegroundWindow();
    state->screen = state->desktopAtOpen = DesktopBounds();
    RECT bounded{};
    if (IntersectRect(&bounded, &state->desktopAtOpen, &input.captureBounds)) state->screen = bounded;
    state->options = options;
    state->appearance = appearance;
    state->project = !input.file.empty() || bool(document);
    if (!input.file.empty()) {
        const auto drafts = DraftFiles();
        state->ownsDraft = std::any_of(drafts.begin(), drafts.end(), [&](const auto& item) { return item.path == input.file; });
    }
    state->draftPath = state->ownsDraft ? input.file : NewDraftPath();
    state->ocrLanguage = input.ocrLanguage;
    state->outputLabel = input.outputLabel;
    state->previewShare = input.previewShare;
    state->localOnly = input.localOnly;
    state->pinResult = input.pinResult;
    state->bindResult = input.bindResult;
    if (document) {
        state->original = std::move(document);
        state->documentTitle = Tr(input.previewShare ? L"Vyriz — share preview" : input.localOnly ? L"Vyriz — combined capture"
                                  : input.picture ? L"Vyriz — clipboard image" : L"Vyriz — last capture");
    } else if (input.picture) {
        auto picture = LoadPicture(input.file.c_str(), 0);
        state->original = std::move(picture.image);
        if (!state->original) {
            MessageBoxW(nullptr, Tr(L"Could not open the image. Check its format and available memory."),
                        L"Vyriz", MB_OK | MB_ICONWARNING);
            return;
        }
        const auto nameStart = input.file.find_last_of(L"\\/");
        state->documentTitle = L"Vyriz — " + input.file.substr(nameStart == input.file.npos ? 0 : nameStart + 1);
        if (picture.scaled) state->documentTitle += Tr(L" (scaled to fit memory)");
    } else if (state->project) {
        if (!ReadProject(input.file, state->original, state->baseCrop, state->layers, options.memoryMiB)) {
            MessageBoxW(nullptr, Tr(L"Could not open the project within the editor memory limit."), L"Vyriz", MB_OK | MB_ICONWARNING);
            return;
        }
        if (!state->layers.empty()) {
            state->rendered = state->original.crop(state->original.bounds());
            if (!state->rendered) { callback(EditorResult::Failed, {}, {}); return; }
        }
        state->documentTitle = Tr(L"Vyriz — editable project");
    } else state->original = Image::Capture(state->screen, options.cursor && mode != Mode::Scroll &&
        mode != Mode::Recording && mode != Mode::ReadText && mode != Mode::ReviewSensitive && mode != Mode::Lens);
    if (!state->original) { callback(EditorResult::Failed, {}, {}); return; }
    state->mode = mode;
    state->palette = UsePalette(appearance);
    state->color = state->defaultColor = appearance.pen;
    state->size = state->defaultSize = appearance.penSize;
    state->importMegapixels = importMegapixels;
    if (mode == Mode::Inline || mode == Mode::After) state->textFont = appearance.textFont;
    state->choosing = mode != Mode::Inline;
    state->tool = rightButton || state->project ? Tool::Pen : Tool::Region;
    state->rightButton = rightButton;
    state->instance = instance;
    state->callback = callback;
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    auto toolbarMonitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(toolbarMonitor, &monitor))
        state->monitor = monitor.rcMonitor;
    else
        state->monitor = state->screen;
    if (!IntersectRect(&state->monitor, &state->monitor, &state->screen)) {
        state->monitor = state->screen;
        toolbarMonitor = MonitorFromRect(&state->screen, MONITOR_DEFAULTTONEAREST);
    }
    OffsetRect(&state->monitor, -state->screen.left, -state->screen.top);
    if (state->project) {
        RECT bounds = state->original.bounds();
        IntersectRect(&state->monitor, &state->monitor, &bounds);
        if (IsRectEmpty(&state->monitor)) state->monitor = bounds;
        state->rebuild();
    }
    if (mode == Mode::Exact) {
        state->exactRegion = input.screenRegion;
        OffsetRect(&state->exactRegion, -state->screen.left, -state->screen.top);
        const RECT bounds = state->original.bounds();
        RECT inside{};
        if (!IntersectRect(&inside, &state->exactRegion, &bounds) || !EqualRect(&inside, &state->exactRegion)) {
            callback(EditorResult::Failed, {}, {});
            return;
        }
    }
    if (mode == Mode::WindowPick || state->canHighlight())
        EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(state.get()));

    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = EditorProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    type.lpszClassName = EditorClass;
    RegisterClassExW(&type);
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, EditorClass, Tr(L"Vyriz — capture"),
                                WS_POPUP, state->screen.left, state->screen.top,
                                std::min(state->original.width, Width(state->screen)),
                                std::min(state->original.height, Height(state->screen)),
                                nullptr, nullptr, instance, state.get());
    if (!hwnd) { callback(EditorResult::Failed, {}, {}); return; }
    editor = state;
    if (mode == Mode::Inline || mode == Mode::After) DragAcceptFiles(hwnd, TRUE);
    const RECT desktop = DesktopBounds();
    if (!EqualRect(&desktop, &state->desktopAtOpen)) {
        state->finish(EditorResult::Cancelled);
        return;
    }
    using WindowDpi = UINT (WINAPI*)(HWND);
    auto address = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    WindowDpi windowDpi = nullptr;
    static_assert(sizeof(address) == sizeof(windowDpi));
    std::memcpy(&windowDpi, &address, sizeof(address));
    UINT dpi = windowDpi ? windowDpi(hwnd) : 96;
    if (!state->project && toolbarMonitor != MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)) {
        using MonitorDpi = HRESULT (WINAPI*)(HMONITOR, int, UINT*, UINT*);
        if (const auto library = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            auto address = GetProcAddress(library, "GetDpiForMonitor");
            MonitorDpi monitorDpi = nullptr;
            static_assert(sizeof(address) == sizeof(monitorDpi));
            std::memcpy(&monitorDpi, &address, sizeof(address));
            UINT horizontal = dpi, vertical = dpi;
            if (monitorDpi && SUCCEEDED(monitorDpi(toolbarMonitor, 0, &horizontal, &vertical))) dpi = horizontal;
            FreeLibrary(library);
        }
    }
    state->setDpi(state->project ? dpi : std::min(dpi, 192u));
    if (state->project) {
        state->windowed = true;
        state->positionDocumentWindow(state->documentTitle.c_str());
        state->fitCanvas();
    } else state->layout();
    if (state->windowed) ShowWindow(hwnd, SW_SHOW);
    else {
        // Raise the capture overlay above other topmost windows, even if Windows denies activation.
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    if (!state->hwnd) return;
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    if (state->canHighlight() || mode == Mode::WindowPick) {
        POINT pointer{};
        if (GetCursorPos(&pointer) && ScreenToClient(hwnd, &pointer)) state->move(pointer);
    }
    UpdateWindow(hwnd);
}

std::vector<std::wstring> EditorDraftFiles() {
    std::vector<std::wstring> files;
    for (auto& entry : DraftFiles()) files.push_back(std::move(entry.path));
    return files;
}

void SetEditorDraftPath(const std::wstring& path) { editorDraftPath = path; }

void CloseEditor() {
    if (auto state = editor) {
        state->saveDraft(true);
        if (state->hwnd) DestroyWindow(state->hwnd);
    }
}

void RefreshEditorDisplay() {
    if (auto state = editor) state->displayChanged();
}

void FocusEditor() {
    if (!editor || !editor->hwnd) return;
    if (IsIconic(editor->hwnd)) ShowWindow(editor->hwnd, SW_RESTORE);
    SetForegroundWindow(editor->hwnd);
}

bool IsEditorOpen() { return editor != nullptr; }

HWND GetEditorWindow() { return editor ? editor->hwnd : nullptr; }

const wchar_t* ToolbarLabel(int index) {
    return index >= 0 && index < ConfigurableTools() ? Tr(Tools[index].text) : L"";
}

int ConfigurableTools() { return int(std::size(Tools)) - 3; }
