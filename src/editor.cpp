#include "editor.h"
#include "editor_icons.h"
#include "resource.h"

#include <windowsx.h>
#include <commdlg.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <vector>

namespace {

constexpr wchar_t EditorClass[] = L"Kadr.Editor";
constexpr UINT_PTR MeasureTimer = 1;
constexpr COLORREF Accent = RGB(119, 232, 205);
constexpr COLORREF Panel = RGB(23, 29, 38);
constexpr COLORREF PanelBorder = RGB(64, 77, 91);
constexpr COLORREF White = RGB(236, 242, 248);
constexpr COLORREF Muted = RGB(172, 186, 199);

struct Mark {
    Tool tool = Tool::Pen;
    POINT start{}, end{};
    COLORREF color = RGB(255, 72, 64);
    int size = 4;
    int number = 0;
    std::vector<POINT> points;
    std::wstring text;
    std::shared_ptr<Image> image;
};

struct Button {
    Tool tool;
    const wchar_t* text;
    int group;
    int width = 33;
    RECT rect{};
};

constexpr Button Tools[] = {
    {Tool::Region, L"Область", 0},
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

void TextMark(HDC dc, RECT rect, const std::wstring& text, int size, COLORREF color, UINT format) {
    HFONT font = CreateFontW(-size, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                             DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ previous = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, format | DT_NOPREFIX);
    if (font) {
        SelectObject(dc, previous);
        DeleteObject(font);
    }
}

void PaintMark(HDC dc, const Mark& mark, Image* image = nullptr) {
    const RECT area = Normalized(mark.start, mark.end);
    if (IsEffect(mark.tool) || mark.tool == Tool::Crop || (mark.tool == Tool::Insert && !image)) {
        if (image && IsEffect(mark.tool)) {
            RECT clipped{};
            const RECT bounds = image->bounds();
            if (IntersectRect(&clipped, &area, &bounds)) ApplyEffect(*image, mark, clipped);
        } else {
            Frame(dc, area, RGB(16, 24, 37));
            RECT inner = area;
            InflateRect(&inner, -1, -1);
            Frame(dc, inner, Accent);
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
        if (mark.text.empty()) Frame(dc, area, Accent);
        else TextMark(dc, area, mark.text, 12 + mark.size * 3, mark.color, DT_WORDBREAK);
        break;
    case Tool::Step: {
        const int radius = 10 + mark.size;
        RECT circle{mark.end.x - radius, mark.end.y - radius, mark.end.x + radius + 1, mark.end.y + radius + 1};
        SetDCBrushColor(dc, mark.color);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        Ellipse(dc, circle.left, circle.top, circle.right, circle.bottom);
        TextMark(dc, circle, std::to_wstring(mark.number), radius + 1, RGB(255, 255, 255),
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE);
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
        TextMark(dc, box, mark.text, 12 + mark.size * 2, RGB(25, 31, 44), DT_WORDBREAK);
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

INT_PTR CALLBACK TextDialog(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, lparam);
        SendDlgItemMessageW(hwnd, IDC_TEXT, EM_SETLIMITTEXT, 1024, 0);
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL)) {
        if (LOWORD(wparam) == IDOK) {
            auto* text = reinterpret_cast<std::wstring*>(GetWindowLongPtrW(hwnd, DWLP_USER));
            wchar_t buffer[1025]{};
            GetDlgItemTextW(hwnd, IDC_TEXT, buffer, 1025);
            *text = buffer;
        }
        EndDialog(hwnd, LOWORD(wparam));
        return TRUE;
    }
    return FALSE;
}

std::shared_ptr<Image> LoadInsertion(HWND owner) {
    wchar_t filename[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = L"Изображения (*.png;*.jpg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0Все файлы\0*.*\0";
    dialog.lpstrFile = filename;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return {};

    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    auto result = std::make_shared<Image>();
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), reinterpret_cast<void**>(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromFilename(filename, nullptr, GENERIC_READ,
                                                               WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&converter);
    if (SUCCEEDED(hr)) hr = converter->Initialize(frame, GUID_WICPixelFormat32bppBGR,
                                                  WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    UINT width = 0, height = 0;
    if (SUCCEEDED(hr)) hr = converter->GetSize(&width, &height);
    if (SUCCEEDED(hr) && width && height && std::uint64_t(width) * height <= 8u * 1024 * 1024) {
        *result = Image::Allocate(width, height);
        hr = *result ? converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(result->bytes()),
                                             reinterpret_cast<BYTE*>(result->pixels)) : E_OUTOFMEMORY;
    } else if (SUCCEEDED(hr)) {
        hr = E_OUTOFMEMORY;
    }
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (SUCCEEDED(initialized)) CoUninitialize();
    if (FAILED(hr)) {
        MessageBoxW(owner, L"Не удалось открыть картинку. Максимальный размер — 8 мегапикселей.",
                    L"Кадр", MB_OK | MB_ICONWARNING);
        return {};
    }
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
    COLORREF color = RGB(255, 72, 64);
    COLORREF customColors[16]{};
    int size = 4;
    int dpi = 96;
    HFONT font = nullptr;
    std::vector<Button> buttons;
    std::vector<RECT> separators;
    int hover = -1;
    std::vector<Mark> history;
    std::size_t index = 0;
    std::shared_ptr<Image> insertion;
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

    void layout() {
        buttons.clear();
        separators.clear();
        hover = -1;
        const int margin = scale(14), inset = scale(12), gap = scale(3);
        const int groupGap = scale(14), rowHeight = scale(34), rowGap = scale(5);
        const int desired = scale(hasTools() ? 980 : 555);
        const int available = std::max(1, std::min(Width(monitor) - 2 * margin, desired));
        const int left = monitor.left + (Width(monitor) - available) / 2;
        const int top = monitor.top + margin;
        const int start = left + inset, end = left + available - inset;
        int x = start, y = top + inset;

        if (hasTools()) {
            const int first = mode == Mode::Inline ? 0 : 1;
            for (int i = first; i < static_cast<int>(std::size(Tools)); ++i) {
                auto button = Tools[i];
                if (i > first && button.group != Tools[i - 1].group && x > start) {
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
        PaintRounded(dc, panel, scale(18), Panel, PanelBorder);
        for (const auto& divider : separators)
            if (RectVisible(dc, &divider)) PaintRect(dc, divider, PanelBorder);

        HGDIOBJ previousFont = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        constexpr COLORREF inks[]{White, Accent, RGB(110, 123, 138), RGB(12, 39, 34)};
        HPEN pens[std::size(inks)]{};
        const int stroke = std::max(1, scale(2));
        for (std::size_t i = 0; i < buttons.size(); ++i) {
            const auto& button = buttons[i];
            if (!RectVisible(dc, &button.rect)) continue;
            const bool selected = tool == button.tool;
            const bool hovered = static_cast<int>(i) == hover;
            const bool primary = button.tool == Tool::Done;
            const bool disabled = (button.tool == Tool::Undo && !index) ||
                                  (button.tool == Tool::Redo && index == history.size());
            if (primary) {
                const COLORREF fill = hovered ? RGB(170, 251, 230) : Accent;
                PaintRounded(dc, button.rect, scale(12), fill, fill);
            } else if (selected || (hovered && !disabled)) {
                const COLORREF fill = selected ? RGB(30, 66, 63) : RGB(43, 54, 67);
                const COLORREF border = selected ? RGB(64, 116, 107) : fill;
                PaintRounded(dc, button.rect, scale(12), fill, border);
            }

            const int iconSize = scale(20);
            const int x = primary ? button.rect.left + scale(8)
                                  : button.rect.left + (Width(button.rect) - iconSize) / 2;
            const int y = button.rect.top + (Height(button.rect) - iconSize) / 2;
            const RECT icon{x, y, x + iconSize, y + iconSize};
            const std::size_t tone = primary ? 3 : selected ? 1 : disabled ? 2 : 0;
            if (!pens[tone]) pens[tone] = CreatePen(PS_SOLID, stroke, inks[tone]);
            PaintToolIcon(dc, button.tool, icon, pens[tone], stroke, inks[tone], color);
            if (primary) {
                RECT label = button.rect;
                label.left = icon.right + scale(3);
                SetTextColor(dc, inks[tone]);
                DrawTextW(dc, button.text, -1, &label, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }

        for (auto pen : pens) if (pen) DeleteObject(pen);
        if (RectVisible(dc, &footer)) paintCaption(dc);
        if (font) SelectObject(dc, previousFont);
    }

    void paintCaption(HDC dc) const {
        constexpr UINT singleLine = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
        const bool twoLines = Height(footer) > scale(30);
        const wchar_t* title = nullptr;
        const wchar_t* hint = nullptr;
        wchar_t status[96]{};
        RECT label = footer, guide = footer;

        if (hasTools()) {
            PaintRect(dc, {footer.left, footer.top, footer.right, footer.top + 1}, PanelBorder);
            label.top += scale(4);
            guide.top += scale(4);
            const Tool described = hover >= 0 ? buttons[hover].tool : tool;
            const wchar_t* name = ToolName(described);
            if (hover == -1 || described == Tool::Smaller || described == Tool::Larger) {
                std::swprintf(status, std::size(status), L"%ls  ·  %d px", name, size);
                title = status;
            } else {
                title = name;
            }
            if (mode == Mode::Inline) {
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
        SetTextColor(dc, hasTools() ? Accent : White);
        DrawTextW(dc, title, -1, &label, singleLine);
        SetTextColor(dc, Muted);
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
        Frame(dc, selection, RGB(10, 20, 29));
        InflateRect(&selection, -1, -1);
        Frame(dc, selection, Accent);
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
        SetBkColor(dc, Panel);
        SetTextColor(dc, White);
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

        if (drawing) PaintMark(dc, active);
        paintSelection(dc, selecting ? area : crop);
        paintMeasurement(dc, invalid);
        paintToolbar(dc);
        EndPaint(hwnd, &ps);
    }

    void finish(EditorResult result, RECT box = {}) {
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

    void rebuild() {
        crop = baseCrop;
        if (rendered)
            BitBlt(rendered.dc, 0, 0, original.width, original.height, original.dc, 0, 0, SRCCOPY);
        for (std::size_t i = 0; i < index; ++i) {
            if (history[i].tool == Tool::Crop) crop = Normalized(history[i].start, history[i].end);
            else if (rendered) PaintMark(rendered.dc, history[i], &rendered);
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
        history.resize(index);
        history.push_back(std::move(active));
        ++index;
        const auto& mark = history.back();
        if (mark.tool == Tool::Crop) crop = Normalized(mark.start, mark.end);
        else PaintMark(rendered.dc, mark, &rendered);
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
            CHOOSECOLORW picker{};
            picker.lStructSize = sizeof(picker);
            picker.hwndOwner = hwnd;
            picker.rgbResult = color;
            picker.lpCustColors = customColors;
            picker.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (ChooseColorW(&picker)) color = picker.rgbResult;
            break;
        }
        case Tool::Smaller: size = std::max(1, size - 1); break;
        case Tool::Larger: size = std::min(28, size + 1); break;
        case Tool::Undo:
            if (index) {
                --index;
                rebuild();
            }
            break;
        case Tool::Redo:
            if (index < history.size()) {
                ++index;
                rebuild();
            }
            break;
        case Tool::Insert: {
            auto loaded = LoadInsertion(hwnd);
            if (loaded) {
                insertion = std::move(loaded);
                tool = action;
            }
            break;
        }
        default: tool = action; break;
        }
        const bool redrawImage = action == Tool::Undo || action == Tool::Redo;
        InvalidateRect(hwnd, redrawImage ? nullptr : &panel, FALSE);
    }

    POINT limit(POINT p, bool toSelection = false) const {
        const RECT bounds = toSelection && !IsRectEmpty(&baseCrop) ? baseCrop : original.bounds();
        return {std::clamp(p.x, bounds.left, bounds.right - 1),
                std::clamp(p.y, bounds.top, bounds.bottom - 1)};
    }

    void down(POINT point, bool right) {
        if (selecting || drawing) return;
        if (!right && !hidden && PtInRect(&panel, point)) {
            const auto it = std::find_if(buttons.begin(), buttons.end(),
                                         [&point](const Button& b) { return PtInRect(&b.rect, point); });
            if (it != buttons.end()) click(it->tool);
            return;
        }
        const bool chooseWithEditor = mode == Mode::Inline &&
            ((right && rightButton) || (!right && tool == Tool::Region));
        if ((!right && choosing) || chooseWithEditor) {
            if (!IsRectEmpty(&crop)) InvalidateRect(hwnd, &crop, FALSE);
            selecting = true;
            selectingWithRight = right;
            anchor = limit(point);
            area = Normalized(anchor, anchor);
            SetCapture(hwnd);
            InvalidateRect(hwnd, &panel, FALSE);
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
                active.number = 1 + static_cast<int>(std::count_if(history.begin(), history.begin() + index,
                                                    [](const Mark& mark) { return mark.tool == Tool::Step; }));
            }
            if (tool == Tool::Insert) active.image = insertion;
            SetCapture(hwnd);
            RECT dirty = Normalized(point, point);
            InflateRect(&dirty, 16 + size, 16 + size);
            InvalidateRect(hwnd, &dirty, FALSE);
        }
    }

    void move(POINT point) {
        if (selecting) {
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
        if (selecting && right == selectingWithRight) {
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
                InvalidateRect(hwnd, nullptr, FALSE);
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
                DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_TEXT), hwnd, TextDialog,
                                reinterpret_cast<LPARAM>(&active.text));
                if (active.text.empty()) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return;
                }
            }
            if (active.tool == Tool::Insert && active.image &&
                Width(Normalized(active.start, active.end)) < 4 && Height(Normalized(active.start, active.end)) < 4) {
                active.end.x = std::min<LONG>(original.width - 1, active.start.x + active.image->width - 1);
                active.end.y = std::min<LONG>(original.height - 1, active.start.y + active.image->height - 1);
            }
            commit();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    bool selectingWithRight = false;
};

Editor* editor = nullptr;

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
    const POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: state->paint(); return 0;
    case WM_MOUSELEAVE: state->setHover(-1); return 0;
    case WM_MOUSEMOVE: state->move(point); return 0;
    case WM_TIMER:
        if (wparam == MeasureTimer) { state->updateMeasurement(); return 0; }
        break;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
        state->down(point, message == WM_RBUTTONDOWN);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: state->up(point, message == WM_RBUTTONUP); return 0;
    case WM_CAPTURECHANGED:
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
            SetCursor(LoadCursorW(nullptr, arrow ? IDC_ARROW : IDC_CROSS));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) { state->finish(EditorResult::Cancelled); return 0; }
        if (wparam == VK_TAB) {
            state->hidden = !state->hidden;
            InvalidateRect(hwnd, &state->panel, FALSE);
            return 0;
        }
        if (!state->hasTools() || state->drawing || state->selecting) break;
        if (wparam == VK_RETURN) { state->click(Tool::Done); return 0; }
        if ((GetKeyState(VK_CONTROL) & 0x8000) && (wparam == 'Z' || wparam == 'Y')) {
            state->click(wparam == 'Z' ? Tool::Undo : Tool::Redo);
            return 0;
        }
        if (wparam == 'V' && state->mode == Mode::Inline) { state->click(Tool::Region); return 0; }
        if (wparam == 'B') { state->click(Tool::Blur); return 0; }
        if (wparam == 'P') { state->click(Tool::Pen); return 0; }
        break;
    case WM_CLOSE: state->finish(EditorResult::Cancelled); return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (editor == state) {
            editor = nullptr;
            delete state;
        }
        break;
    default: break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

void OpenEditor(HINSTANCE instance, Mode mode, bool rightButton, EditorCallback callback) {
    if (editor) {
        SetForegroundWindow(editor->hwnd);
        return;
    }
    auto state = std::make_unique<Editor>();
    state->previousForeground = GetForegroundWindow();
    state->screen = DesktopBounds();
    state->original = Image::Capture(state->screen);
    if (!state->original) { callback(EditorResult::Failed, {}, {}); return; }
    state->mode = mode;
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
    type.lpfnWndProc = EditorProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    type.lpszClassName = EditorClass;
    RegisterClassExW(&type);
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, EditorClass, L"Кадр — захват",
                                WS_POPUP, state->screen.left, state->screen.top,
                                state->original.width, state->original.height, nullptr, nullptr, instance, state.get());
    if (!hwnd) { callback(EditorResult::Failed, {}, {}); return; }
    editor = state.release();
    using DpiFunction = UINT (WINAPI*)(HWND);
    FARPROC findDpi = GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    DpiFunction dpiForWindow = nullptr;
    static_assert(sizeof(findDpi) == sizeof(dpiForWindow));
    std::memcpy(&dpiForWindow, &findDpi, sizeof(findDpi));
    if (dpiForWindow) {
        editor->dpi = std::clamp<int>(dpiForWindow(hwnd), 96, 192);
    } else if (HDC dc = GetDC(hwnd)) {
        editor->dpi = std::clamp(GetDeviceCaps(dc, LOGPIXELSX), 96, 192);
        ReleaseDC(hwnd, dc);
    }
    editor->font = CreateFontW(-editor->scale(13), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    editor->layout();
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    UpdateWindow(hwnd);
}

void CloseEditor() {
    if (editor) DestroyWindow(editor->hwnd);
}

bool IsEditorOpen() { return editor != nullptr; }
