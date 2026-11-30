#include "editor.h"
#include "editor_icons.h"
#include "resource.h"

#include <windowsx.h>
#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <vector>

namespace {

constexpr wchar_t EditorClass[] = L"Kadr.Editor";
constexpr UINT_PTR MeasureTimer = 1;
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
    COLORREF textColor = CLR_INVALID;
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
    {Tool::Select, L"Курсор", 0}, {Tool::Region, L"Область", 0},
    {Tool::Pen, L"Карандаш", 1}, {Tool::Line, L"Линия", 1}, {Tool::Arrow, L"Стрелка", 1},
    {Tool::Rectangle, L"Рамка", 1}, {Tool::Ellipse, L"Овал", 1}, {Tool::Text, L"Текст", 1},
    {Tool::Callout, L"Выноска", 1}, {Tool::Step, L"Номер", 1},
    {Tool::Highlight, L"Маркер", 2}, {Tool::Blur, L"Размытие", 2}, {Tool::Pixelate, L"Пикселизация", 2},
    {Tool::Eraser, L"Умная стиралка", 2}, {Tool::Magnify, L"Лупа", 2}, {Tool::Crop, L"Обрезка", 2},
    {Tool::Insert, L"Вставить картинку", 2},
    {Tool::Color, L"Цвет", 3}, {Tool::Smaller, L"Тоньше", 3}, {Tool::Larger, L"Толще", 3},
    {Tool::Undo, L"Отменить действие", 4}, {Tool::Redo, L"Повторить действие", 4},
    {Tool::Done, L"Готово", 5, 77}, {Tool::Cancel, L"Закрыть", 5},
};

const wchar_t* ToolName(Tool tool) {
    for (const auto& button : Tools) {
        if (button.tool == tool) return button.text;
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
    if (mark.tool == Tool::Insert) {
        if (mark.image) {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, area.left, area.top, Width(area), Height(area), mark.image->dc, 0, 0,
                       mark.image->width, mark.image->height, SRCCOPY);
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
        else TextMark(dc, area, mark.text, TextPixels(mark), TextInk(mark),
                      DT_WORDBREAK | TextAlignments[mark.textAlign], face, mark.textBold);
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
    COLORREF color;
    COLORREF palette[16]{};
};

INT_PTR CALLBACK TextDialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        const auto& mark = reinterpret_cast<const TextDraft*>(lparam)->mark;
        SendDlgItemMessageW(hwnd, IDC_TEXT, EM_SETLIMITTEXT, 1024, 0);
        SendDlgItemMessageW(hwnd, IDC_TEXT_SIZE, EM_SETLIMITTEXT, 3, 0);
        SetDlgItemTextW(hwnd, IDC_TEXT, mark.text.c_str());
        SetDlgItemInt(hwnd, IDC_TEXT_SIZE, TextPixels(mark), FALSE);
        CheckDlgButton(hwnd, IDC_TEXT_BOLD, mark.textBold ? BST_CHECKED : BST_UNCHECKED);
        for (const auto* label : {L"Слева", L"По центру", L"Справа"})
            SendDlgItemMessageW(hwnd, IDC_TEXT_ALIGN, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(hwnd, IDC_TEXT_ALIGN, CB_SETCURSEL, mark.textAlign, 0);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    auto* data = reinterpret_cast<TextDraft*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!data) return FALSE;
    auto& draft = *data;
    switch (LOWORD(wparam)) {
    case IDC_TEXT_COLOR:
        PickColor(hwnd, draft.color, draft.palette);
        return TRUE;
    case IDOK: {
        BOOL valid = FALSE;
        const UINT size = GetDlgItemInt(hwnd, IDC_TEXT_SIZE, &valid, FALSE);
        if (!valid || size < MinTextPixels || size > MaxTextPixels) {
            MessageBoxW(hwnd, L"Размер текста должен быть от 8 до 144 пикселей.",
                        L"Текст на снимке", MB_OK | MB_ICONINFORMATION);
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
    dialog.lpstrFilter = L"Изображения (*.png;*.jpg;*.bmp;*.tiff)\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff\0Все файлы\0*.*\0";
    dialog.lpstrFile = filename;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog) || !IsWindow(owner)) return {};

    auto result = LoadPicture(filename, megapixels);
    if (!result.image)
        MessageBoxW(owner, L"Не удалось открыть картинку. Проверь формат и свободную память.",
                    L"Кадр", MB_OK | MB_ICONWARNING);
    return result;
}

struct Editor {
    HWND hwnd = nullptr;
    HWND previousForeground = nullptr;
    HINSTANCE instance = nullptr;
    EditorCallback callback = nullptr;
    RECT screen{}, monitor{}, panel{}, footer{}, crop{}, baseCrop{}, area{}, shownMeter{};
    Image original, rendered;
    Mode mode = Mode::Inline;
    Tool tool = Tool::Pen;
    COLORREF color = DefaultPenColor;
    COLORREF customColors[16]{};
    int size = 4;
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
    std::vector<Revision> history;
    std::size_t selected = NoLayer;
    RECT selectedBounds{}, previewBounds{};
    POINT gestureStart{};
    int activeHandle = -1;
    bool manipulating = false;
    std::size_t index = 0;
    std::shared_ptr<Image> insertion;
    int importMegapixels = DefaultImportMegapixels;
    bool insertionScaled = false;
    bool finishing = false;
    bool rightButton = true, choosing = false, selecting = false, drawing = false, hidden = false;
    POINT anchor{};
    SIZE measured{};
    bool measurePending = false;
    Mark active{};

    ~Editor() { if (font) DeleteObject(font); }
    int scale(int value) const { return MulDiv(value, dpi, 96); }
    bool hasTools() const { return !choosing; }
    RECT outputArea() const { return IsRectEmpty(&crop) ? original.bounds() : crop; }
    const Image& image() const { return rendered ? rendered : original; }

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
            for (int i = 0; i < static_cast<int>(std::size(Tools)); ++i) {
                auto button = Tools[i];
                if (button.tool == Tool::Region && mode != Mode::Inline) continue;
                if (i > 0 && button.group != Tools[i - 1].group && x > start) {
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
                const int width = scale(button.width);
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
                DrawTextW(dc, button.text, -1, &label, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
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
                ? L"Картинка" : ToolName(element && hover < 0 ? selectedTool : described);
            if (tool == Tool::Insert && insertion && hover < 0) {
                std::swprintf(status, std::size(status), L"%d × %d%ls", insertion->width, insertion->height,
                              insertionScaled ? L" · вписано" : L" px");
                title = status;
            } else if (!geometric && (hover == -1 || described == Tool::Smaller || described == Tool::Larger)) {
                std::swprintf(status, std::size(status), L"%ls  ·  %d px", name,
                              canEditText() ? TextPixels(*layers[selected]) : element ? layers[selected]->size : size);
                title = status;
            } else {
                title = name;
            }
            if (tool == Tool::Select) {
                hint = selected == NoLayer ? L"ЛКМ выбрать элемент   ·   Tab скрыть панель"
                                          : L"Перетащи элемент или угол   ·   Del удалить";
            } else if (mode == Mode::Inline) {
                hint = rightButton ? L"ЛКМ рисовать   ·   ПКМ выделить и снять   ·   Tab скрыть панель"
                                   : L"Область + ЛКМ снять   ·   Tab скрыть панель";
            } else {
                hint = L"Enter готово   ·   Esc отмена   ·   Tab скрыть панель";
            }
        } else if (mode == Mode::Scroll) {
            title = L"Выдели область для прокрутки";
            hint = L"Исключи неподвижные панели. После прокрутки нажми F8.";
        } else if (mode == Mode::After) {
            title = L"Выдели область для редактора";
            hint = L"Перетащи ЛКМ, чтобы открыть инструменты. Esc — отмена.";
        } else {
            title = L"Выдели область для снимка";
            hint = L"Перетащи и отпусти ЛКМ. Esc — отмена.";
        }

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
            DrawTextW(dc, L"Править текст · F2", -1, &edit, singleLine | DT_CENTER);
        } else {
            SetTextColor(dc, hasTools() ? palette.accentText : palette.text);
            DrawTextW(dc, title, -1, &label, singleLine);
        }
        SetTextColor(dc, palette.muted);
        DrawTextW(dc, hint, -1, &guide, singleLine | (twoLines ? DT_LEFT : DT_RIGHT));
    }

    RECT meterRect() const {
        if (Width(area) < 2 || Height(area) < 2) return {};
        const int width = std::min(original.width, scale(110));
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
        const RECT next = selecting ? meterRect() : RECT{};
        const RECT dirty = Unite(shownMeter, next);
        shownMeter = next;
        measured = {Width(area), Height(area)};
        if (!IsRectEmpty(&dirty)) InvalidateRect(hwnd, &dirty, FALSE);
    }

    void paintSelection(HDC dc, RECT selection) const {
        if (IsRectEmpty(&selection)) return;
        Frame(dc, selection, palette.guide);
        InflateRect(&selection, -1, -1);
        Frame(dc, selection, palette.accent);
    }

    void paintMeasurement(HDC dc, const RECT& invalid) const {
        if (!selecting || IsRectEmpty(&shownMeter) ||
            invalid.left >= shownMeter.right || invalid.right <= shownMeter.left ||
            invalid.top >= shownMeter.bottom || invalid.bottom <= shownMeter.top) return;
        const RECT& meter = shownMeter;
        wchar_t measurement[48]{};
        const int length = std::swprintf(measurement, std::size(measurement), L"%d × %d",
                                         int(measured.cx), int(measured.cy));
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

    void paint() {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        const RECT invalid = ps.rcPaint;
        BitBlt(dc, invalid.left, invalid.top, Width(invalid), Height(invalid), image().dc,
               invalid.left, invalid.top, SRCCOPY);

        if (drawing) renderMark(dc, active);
        paintSelection(dc, selecting ? area : crop);
        paintElement(dc, invalid);
        paintMeasurement(dc, invalid);
        paintToolbar(dc);
        EndPaint(hwnd, &ps);
    }

    void finish(EditorResult result, RECT box = {}) {
        if (!hwnd || finishing) return;
        finishing = true;
        const RECT desktop = DesktopBounds();
        if (!EqualRect(&desktop, &screen)) result = EditorResult::Cancelled;
        Image output;
        RECT screenBox = box;
        if (result == EditorResult::Captured) {
            const RECT full = original.bounds();
            if (EqualRect(&box, &full)) {
                output = rendered ? std::move(rendered) : std::move(original);
            } else {
                output = image().crop(box);
            }
            GdiFlush();
            if (!output) result = EditorResult::Failed;
        }
        if (result == EditorResult::Scroll) OffsetRect(&screenBox, screen.left, screen.top);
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

    void record(Revision revision) {
        history.resize(index);
        history.push_back(std::move(revision));
        applyRevision(history.back(), true);
        ++index;
    }

    void rebuild() {
        crop = baseCrop;
        if (rendered)
            BitBlt(rendered.dc, 0, 0, original.width, original.height, original.dc, 0, 0, SRCCOPY);
        for (const auto& layer : layers) {
            if (layer->tool == Tool::Crop) crop = Normalized(layer->start, layer->end);
            else if (rendered) renderMark(rendered.dc, *layer, &rendered);
        }
    }

    void commit() {
        if (active.tool == Tool::Crop && (Width(Normalized(active.start, active.end)) < 2 ||
                                         Height(Normalized(active.start, active.end)) < 2)) return;
        if (!rendered && active.tool != Tool::Crop) {
            rendered = original.crop(original.bounds());
            if (!rendered) {
                MessageBoxW(hwnd, L"Недостаточно памяти для редактирования снимка.", L"Кадр", MB_ICONWARNING);
                return;
            }
        }
        const auto layer = std::make_shared<Mark>(std::move(active));
        record({layers.size(), {}, layer});
        if (layer->tool == Tool::Crop) crop = Normalized(layer->start, layer->end);
        else renderMark(rendered.dc, *layer, &rendered);
        if (IsLettering(layer->tool)) {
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
        if (selected == NoLayer) return -1;
        for (int handle = 0; handle < 4; ++handle) {
            const auto hit = handleBox(selectedBounds, handle);
            if (PtInRect(&hit, point)) return handle;
        }
        return -1;
    }

    void invalidateElement(RECT box) const {
        InflateRect(&box, scale(10), scale(10));
        InvalidateRect(hwnd, &box, FALSE);
    }

    void selectLayer(std::size_t layer) {
        if (selected != NoLayer) invalidateElement(selectedBounds);
        selected = layer;
        if (selected != NoLayer) {
            selectedBounds = MarkBounds(*layers[selected]);
            invalidateElement(selectedBounds);
        }
        InvalidateRect(hwnd, &panel, FALSE);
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
        for (int handle = 0; handle < 4; ++handle) {
            RECT knob = handleBox(box, handle);
            PaintRect(dc, knob, palette.accent);
            Frame(dc, knob, palette.guide);
        }
    }

    void startManipulation(POINT point) {
        activeHandle = handleAt(point);
        if (activeHandle == -1) {
            std::size_t target = NoLayer;
            for (std::size_t index = layers.size(); index > 0; --index) {
                if (HitsMark(*layers[index - 1], point)) { target = index - 1; break; }
            }
            selectLayer(target);
        }
        if (selected == NoLayer) return;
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
        } else {
            if (activeHandle & 1) next.right = std::max(next.left + 1, next.right + dx);
            else next.left = std::min(next.right - 1, next.left + dx);
            if (activeHandle & 2) next.bottom = std::max(next.top + 1, next.bottom + dy);
            else next.top = std::min(next.bottom - 1, next.top + dy);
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
        if (!EqualRect(&selectedBounds, &previewBounds))
            replaceSelected(TransformMark(*layers[selected], selectedBounds, previewBounds, activeHandle >= 0));
    }

    void removeSelected() {
        if (selected == NoLayer) return;
        record({selected, layers[selected], {}});
        selectLayer(NoLayer);
        rebuild();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool canEditText() const {
        return selected != NoLayer && IsLettering(layers[selected]->tool);
    }

    bool showTextDialog(Mark& mark) {
        TextDraft draft{mark, TextInk(mark)};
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
            update.textColor != old->textColor) replaceSelected(std::move(update));
    }

    bool editText(POINT point) {
        if (tool != Tool::Select || selecting || drawing || !canEditText() ||
            !HitsMark(*layers[selected], point)) return false;
        editSelectedText();
        return true;
    }

    void click(Tool action) {
        switch (action) {
        case Tool::Done:
            finish(EditorResult::Captured, outputArea());
            return;
        case Tool::Cancel:
            finish(EditorResult::Cancelled);
            return;
        case Tool::Color: {
            if (selected != NoLayer && layers[selected]->tool != Tool::Insert && layers[selected]->tool != Tool::Crop) {
                Mark update = *layers[selected];
                if (IsLettering(update.tool)) {
                    auto color = TextInk(update);
                    if (PickColor(hwnd, color, customColors) && hwnd) {
                        update.textColor = color;
                        replaceSelected(std::move(update));
                    }
                } else if (PickColor(hwnd, update.color, customColors) && hwnd) replaceSelected(std::move(update));
            } else PickColor(hwnd, color, customColors);
            break;
        }
        case Tool::Smaller:
        case Tool::Larger: {
            const int step = action == Tool::Larger ? 1 : -1;
            if (selected != NoLayer && layers[selected]->tool != Tool::Insert && layers[selected]->tool != Tool::Crop) {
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
                applyRevision(history[--index], false);
                rebuild();
            }
            break;
        case Tool::Redo:
            if (index < history.size()) {
                selectLayer(NoLayer);
                applyRevision(history[index++], true);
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

    void down(POINT point, bool right) {
        if (selecting || drawing || manipulating) return;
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
        const bool chooseWithEditor = mode == Mode::Inline &&
            ((right && rightButton) || (!right && tool == Tool::Region));
        if ((!right && choosing) || chooseWithEditor) {
            if (!IsRectEmpty(&crop)) InvalidateRect(hwnd, &crop, FALSE);
            if (selected != NoLayer) invalidateElement(selectedBounds);
            selecting = true;
            selectingWithRight = right;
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
            InvalidateRect(hwnd, &dirty, FALSE);
        }
    }

    void move(POINT point) {
        if (manipulating) {
            previewManipulation(point);
        } else if (selecting) {
            const RECT before = area;
            area = Normalized(anchor, limit(point));
            if (!EqualRect(&before, &area)) {
                const RECT span = Unite(before, area);
                // The anchor is fixed. Only the moving edges and their old positions need repainting.
                if (before.left != area.left || before.right != area.right) {
                    RECT vertical = span;
                    if (before.left == area.left)
                        vertical.left = std::max(span.left, std::min(before.right, area.right) - 2);
                    if (before.right == area.right)
                        vertical.right = std::min(span.right, std::max(before.left, area.left) + 2);
                    InvalidateRect(hwnd, &vertical, FALSE);
                }
                if (before.top != area.top || before.bottom != area.bottom) {
                    RECT horizontal = span;
                    if (before.top == area.top)
                        horizontal.top = std::max(span.top, std::min(before.bottom, area.bottom) - 2);
                    if (before.bottom == area.bottom)
                        horizontal.bottom = std::min(span.bottom, std::max(before.top, area.top) + 2);
                    InvalidateRect(hwnd, &horizontal, FALSE);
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
                if (old.x != point.x || old.y != point.y) active.points.push_back(point);
                before = Normalized(old, point);
            }
            RECT dirty = active.tool == Tool::Pen ? before : Unite(before, Normalized(active.start, point));
            InflateRect(&dirty, 18 + size * 2, 18 + size * 2);
            InvalidateRect(hwnd, &dirty, FALSE);
        } else if (!hidden && !buttons.empty()) {
            const auto it = std::find_if(buttons.begin(), buttons.end(),
                                         [&point](const Button& button) { return PtInRect(&button.rect, point); });
            const int next = it == buttons.end() ? -1 : static_cast<int>(it - buttons.begin());
            setHover(next);
        }
    }

    void up(POINT point, bool right) {
        if (manipulating && !right) {
            finishManipulation(point);
        } else if (selecting && right == selectingWithRight) {
            move(point);
            selecting = false;
            updateMeasurement();
            ReleaseCapture();
            const RECT chosen = area;
            area = {};
            if (Width(chosen) < 2 || Height(chosen) < 2) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (mode == Mode::After && choosing) {
                crop = baseCrop = chosen;
                choosing = false;
                tool = Tool::Pen;
                layout();
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (mode == Mode::Scroll && (Width(chosen) < 64 || Height(chosen) < 64)) {
                MessageBoxW(hwnd, L"Для склейки выдели область размером хотя бы 64 × 64.", L"Кадр",
                            MB_OK | MB_ICONINFORMATION);
                if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            finish(mode == Mode::Scroll ? EditorResult::Scroll : EditorResult::Captured, chosen);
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
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: state->paint(); return 0;
    case WM_MOUSELEAVE: state->setHover(-1); return 0;
    case WM_MOUSEMOVE: state->move(point); return 0;
    case WM_TIMER:
        if (wparam == MeasureTimer) { state->updateMeasurement(); return 0; }
        break;
    case WM_LBUTTONDBLCLK:
        if (state->editText(point)) return 0;
        [[fallthrough]];
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        state->down(point, message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: state->up(point, message == WM_RBUTTONUP); return 0;
    case WM_CAPTURECHANGED:
        state->cancelManipulation();
        if (state->drawing || state->selecting) {
            state->drawing = state->selecting = false;
            state->updateMeasurement();
            state->area = {};
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            POINT cursor{};
            GetCursorPos(&cursor);
            ScreenToClient(hwnd, &cursor);
            const bool arrow = !state->hidden && !state->selecting && PtInRect(&state->panel, cursor);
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
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            if (state->manipulating) {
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
        if (!state->hasTools() || state->drawing || state->selecting || state->manipulating) break;
        if (wparam == VK_RETURN) { state->click(Tool::Done); return 0; }
        if ((GetKeyState(VK_CONTROL) & 0x8000) && (wparam == 'Z' || wparam == 'Y')) {
            state->click(wparam == 'Z' ? Tool::Undo : Tool::Redo);
            return 0;
        }
        if (wparam == VK_F2 && state->canEditText()) { state->editSelectedText(); return 0; }
        if (wparam == VK_DELETE && state->tool == Tool::Select) { state->removeSelected(); return 0; }
        if (wparam == 'S') { state->click(Tool::Select); return 0; }
        if (wparam == 'V' && state->mode == Mode::Inline) { state->click(Tool::Region); return 0; }
        if (wparam == 'B') { state->click(Tool::Blur); return 0; }
        if (wparam == 'P') { state->click(Tool::Pen); return 0; }
        break;
    case WM_DISPLAYCHANGE:
        if (keepAlive) state->finish(EditorResult::Cancelled);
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
                EditorCallback callback) {
    if (editor) {
        SetForegroundWindow(editor->hwnd);
        return;
    }
    auto state = std::make_shared<Editor>();
    state->previousForeground = GetForegroundWindow();
    state->screen = DesktopBounds();
    state->original = Image::Capture(state->screen);
    if (!state->original) { callback(EditorResult::Failed, {}, {}); return; }
    state->mode = mode;
    state->palette = UsePalette(appearance);
    state->color = appearance.pen;
    state->size = appearance.penSize;
    state->importMegapixels = importMegapixels;
    if (mode == Mode::Inline || mode == Mode::After) state->textFont = appearance.textFont;
    state->choosing = mode != Mode::Inline;
    state->tool = rightButton ? Tool::Pen : Tool::Region;
    state->rightButton = rightButton;
    state->instance = instance;
    state->callback = callback;
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor))
        state->monitor = monitor.rcMonitor;
    else
        state->monitor = state->screen;
    OffsetRect(&state->monitor, -state->screen.left, -state->screen.top);

    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = EditorProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    type.lpszClassName = EditorClass;
    RegisterClassExW(&type);
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, EditorClass, L"Кадр — захват",
                                WS_POPUP, state->screen.left, state->screen.top,
                                state->original.width, state->original.height, nullptr, nullptr, instance, state.get());
    if (!hwnd) { callback(EditorResult::Failed, {}, {}); return; }
    editor = state;
    const RECT desktop = DesktopBounds();
    if (!EqualRect(&desktop, &state->screen)) {
        state->finish(EditorResult::Cancelled);
        return;
    }
    using DpiFunction = UINT (WINAPI*)(HWND);
    FARPROC findDpi = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    DpiFunction dpiForWindow = nullptr;
    static_assert(sizeof(findDpi) == sizeof(dpiForWindow));
    std::memcpy(&dpiForWindow, &findDpi, sizeof(findDpi));
    if (dpiForWindow) {
        state->dpi = std::clamp<int>(dpiForWindow(hwnd), 96, 192);
    } else if (HDC dc = GetDC(hwnd)) {
        state->dpi = std::clamp(GetDeviceCaps(dc, LOGPIXELSX), 96, 192);
        ReleaseDC(hwnd, dc);
    }
    const auto* face = state->toolbarResource.load(appearance.toolbarFont.file)
        ? appearance.toolbarFont.face.c_str() : DefaultFont;
    state->font = CreateFontW(-state->scale(13), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    state->layout();
    ShowWindow(hwnd, SW_SHOW);
    if (!state->hwnd) return;
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    UpdateWindow(hwnd);
}

void CloseEditor() {
    if (auto state = editor) {
        if (state->hwnd) DestroyWindow(state->hwnd);
    }
}

bool IsEditorOpen() { return editor != nullptr; }
