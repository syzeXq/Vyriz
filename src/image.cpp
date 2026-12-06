#include "i18n.h"
#include <windowsx.h>
#include "options.h"
#include <commdlg.h>
#include <memory>

#include <shlobj.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

namespace {

constexpr std::uint64_t MaxImagePixels = 48ull * 1024 * 1024;

BITMAPINFO BitmapInfo(int width, int height) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    return info;
}

template <typename Interface>
class ComPtr {
public:
    ~ComPtr() { if (value_) value_->Release(); }
    Interface* operator->() const { return value_; }
    Interface* get() const { return value_; }
    Interface** put() { return &value_; }
private:
    Interface* value_ = nullptr;
};

const GUID* const Containers[]{
    &GUID_ContainerFormatPng, &GUID_ContainerFormatJpeg, &GUID_ContainerFormatBmp, &GUID_ContainerFormatTiff
};
static_assert(std::size(Containers) == std::size(ImageFormats));
static_assert(std::size(Containers) == static_cast<unsigned>(ImageFormat::Count));

HRESULT ConfigureFrame(IPropertyBag2* properties, ExportOptions options) {
    if (options.format != ImageFormat::Jpeg && options.format != ImageFormat::Tiff) return S_OK;
    if (!properties) return E_FAIL;

    PROPBAG2 setting{};
    VARIANT value{};
    if (options.format == ImageFormat::Jpeg) {
        setting.pstrName = const_cast<wchar_t*>(L"ImageQuality");
        value.vt = VT_R4;
        value.fltVal = std::clamp(options.jpegQuality, 1, 100) / 100.0f;
        const HRESULT quality = properties->Write(1, &setting, &value);
        if (FAILED(quality)) return quality;
        setting.pstrName = const_cast<wchar_t*>(L"JpegYCrCbSubsampling");
        value.vt = VT_UI1;
        value.bVal = WICJpegYCrCbSubsampling444;
        // Quality remains valid on codecs which only expose their default chroma sampling.
        properties->Write(1, &setting, &value);
        return S_OK;
    }

    setting.pstrName = const_cast<wchar_t*>(L"TiffCompressionMethod");
    value.vt = VT_UI1;
    value.bVal = WICTiffCompressionLZW;
    return properties->Write(1, &setting, &value);
}

HRESULT EncodeImage(const Image& image, const wchar_t* path, ExportOptions options) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICFormatConverter> converter;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), reinterpret_cast<void**>(factory.put()));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(stream.put());
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path, GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(*Containers[static_cast<int>(options.format)], nullptr, encoder.put());
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.get(), WICBitmapEncoderNoCache);
    const bool configurable = options.format == ImageFormat::Jpeg || options.format == ImageFormat::Tiff;
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(frame.put(), configurable ? properties.put() : nullptr);
    if (SUCCEEDED(hr)) hr = ConfigureFrame(properties.get(), options);
    if (SUCCEEDED(hr)) hr = frame->Initialize(properties.get());
    if (SUCCEEDED(hr)) hr = frame->SetSize(image.width, image.height);
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr)) {
        hr = factory->CreateBitmapFromMemory(image.width, image.height, GUID_WICPixelFormat32bppBGR,
                                             image.width * 4, static_cast<UINT>(image.bytes()),
                                             reinterpret_cast<BYTE*>(image.pixels), bitmap.put());
    }
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(converter.put());
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(bitmap.get(), format, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr)) hr = frame->WriteSource(converter.get(), nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    return hr;
}

struct Dimensions { UINT width, height; };

Dimensions FitPixels(UINT width, UINT height, std::uint64_t budget) {
    const std::uint64_t pixels = std::uint64_t(width) * height;
    if (pixels <= budget) return {width, height};
    const double scale = std::sqrt(static_cast<double>(budget) / static_cast<double>(pixels));
    const auto w = std::max<UINT>(1, static_cast<UINT>(width * scale));
    const auto h = std::max<UINT>(1, static_cast<UINT>(height * scale));
    if (std::uint64_t(w) * h <= budget) return {w, h};
    if (w > h) return {static_cast<UINT>(budget / h), h};
    return {w, static_cast<UINT>(budget / w)};
}

bool IsMemoryError(HRESULT error) {
    return error == E_OUTOFMEMORY || error == HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY) ||
           error == HRESULT_FROM_WIN32(ERROR_COMMITMENT_LIMIT);
}

HRESULT OpenPictureFrame(const wchar_t* filename, ComPtr<IWICImagingFactory>& factory,
                         ComPtr<IWICBitmapDecoder>& decoder, ComPtr<IWICBitmapFrameDecode>& frame,
                         UINT& width, UINT& height) {
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), reinterpret_cast<void**>(factory.put()));
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromFilename(filename, nullptr, GENERIC_READ,
                                                               WICDecodeMetadataCacheOnDemand, decoder.put());
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, frame.put());
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    return hr;
}

ImportedImage DecodePicture(const wchar_t* filename, std::uint64_t budget, bool transferable) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    HRESULT hr = OpenPictureFrame(filename, factory, decoder, frame, width, height);
    if (FAILED(hr) || !width || !height) return {};

    for (int attempt = 0; attempt < 4; ++attempt) {
        const Dimensions target = FitPixels(width, height, budget);
        const bool scaled = target.width != width || target.height != height;
        Image image = Image::Allocate(target.width, target.height, transferable);
        if (image) {
            ComPtr<IWICBitmapScaler> scaler;
            ComPtr<IWICFormatConverter> converter;
            IWICBitmapSource* source = frame.get();
            hr = S_OK;
            if (scaled) {
                hr = factory->CreateBitmapScaler(scaler.put());
                if (SUCCEEDED(hr)) hr = scaler->Initialize(source, target.width, target.height, WICBitmapInterpolationModeFant);
                if (SUCCEEDED(hr)) source = scaler.get();
            }
            if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(converter.put());
            if (SUCCEEDED(hr))
                hr = converter->Initialize(source, GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone,
                                           nullptr, 0, WICBitmapPaletteTypeCustom);
            if (SUCCEEDED(hr))
                hr = converter->CopyPixels(nullptr, target.width * 4, static_cast<UINT>(image.bytes()),
                                           reinterpret_cast<BYTE*>(image.pixels));
            if (SUCCEEDED(hr)) return {std::move(image), scaled};
            if (!IsMemoryError(hr)) break;
        }
        const auto pixels = std::uint64_t(target.width) * target.height;
        if (pixels <= 16384) break;
        budget = pixels / 4;
    }
    return {};
}

}  // namespace

Image::~Image() { reset(); }

Image::Image(Image&& other) noexcept { *this = std::move(other); }

Image& Image::operator=(Image&& other) noexcept {
    if (this == &other) return *this;
    reset();
    dc = std::exchange(other.dc, nullptr);
    pixels = std::exchange(other.pixels, nullptr);
    width = std::exchange(other.width, 0);
    height = std::exchange(other.height, 0);
    bitmap_ = std::exchange(other.bitmap_, nullptr);
    previous_ = std::exchange(other.previous_, nullptr);
    return *this;
}

void Image::reset() {
    if (previous_) SelectObject(dc, previous_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc) DeleteDC(dc);
    dc = nullptr;
    pixels = nullptr;
    bitmap_ = nullptr;
    previous_ = nullptr;
    width = height = 0;
}

Image Image::Allocate(int width, int height, bool transferable) {
    Image image;
    if (width <= 0 || height <= 0 || std::uint64_t(width) * height > MaxImagePixels) return image;

    // A DC created with a null reference is valid only as long as its creating thread lives.
    HDC reference = transferable ? GetDC(nullptr) : nullptr;
    if (transferable && !reference) return {};
    image.dc = CreateCompatibleDC(reference);
    if (reference) ReleaseDC(nullptr, reference);
    if (!image.dc) return {};
    BITMAPINFO info = BitmapInfo(width, height);
    void* pixels = nullptr;
    image.bitmap_ = CreateDIBSection(image.dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!image.bitmap_) return {};
    image.previous_ = SelectObject(image.dc, image.bitmap_);
    if (!image.previous_ || image.previous_ == HGDI_ERROR) {
        image.previous_ = nullptr;
        return {};
    }
    image.pixels = static_cast<std::uint32_t*>(pixels);
    image.width = width;
    image.height = height;
    return image;
}

Image Image::Capture(RECT screen, bool cursor) {
    Image image = Allocate(Width(screen), Height(screen));
    if (!image || !image.captureInto(screen)) return {};
    if (cursor) {
        CURSORINFO info{};
        info.cbSize = sizeof(info);
        ICONINFO icon{};
        if (GetCursorInfo(&info) && (info.flags & CURSOR_SHOWING) && GetIconInfo(info.hCursor, &icon)) {
            DrawIconEx(image.dc, info.ptScreenPos.x - screen.left - int(icon.xHotspot),
                       info.ptScreenPos.y - screen.top - int(icon.yHotspot), info.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
            if (icon.hbmMask) DeleteObject(icon.hbmMask);
            if (icon.hbmColor) DeleteObject(icon.hbmColor);
            GdiFlush();
        }
    }
    return image;
}

bool Image::captureInto(RECT screen) {
    if (Width(screen) != width || Height(screen) != height) return false;
    HDC desktop = GetDC(nullptr);
    if (!desktop) return false;
    BOOL ok = BitBlt(dc, 0, 0, width, height, desktop,
                     screen.left, screen.top, SRCCOPY | CAPTUREBLT);
    if (!ok) {
        ok = BitBlt(dc, 0, 0, width, height, desktop,
                    screen.left, screen.top, SRCCOPY);
    }
    ReleaseDC(nullptr, desktop);
    GdiFlush();
    return ok != FALSE;
}

Image Image::crop(RECT rect) const {
    RECT area{};
    const RECT source = bounds();
    if (!IntersectRect(&area, &rect, &source)) return {};
    Image result = Allocate(Width(area), Height(area));
    if (!result) return {};
    if (!BitBlt(result.dc, 0, 0, result.width, result.height, dc, area.left, area.top, SRCCOPY)) return {};
    GdiFlush();
    return result;
}

RECT DesktopBounds() {
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return {left, top, left + GetSystemMetrics(SM_CXVIRTUALSCREEN),
            top + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

bool CopyImage(HWND owner, const Image& image) {
    if (!OpenClipboard(owner)) return false;
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + image.bytes());
    if (!data) {
        CloseClipboard();
        return false;
    }
    void* memory = GlobalLock(data);
    if (!memory) {
        CloseClipboard();
        GlobalFree(data);
        return false;
    }

    // A bottom-up DIB also works in applications that expect traditional clipboard bitmaps.
    BITMAPINFO info = BitmapInfo(image.width, image.height);
    info.bmiHeader.biHeight = image.height;
    std::memcpy(memory, &info.bmiHeader, sizeof(BITMAPINFOHEADER));
    auto* rows = static_cast<std::uint32_t*>(static_cast<void*>(
        static_cast<unsigned char*>(memory) + sizeof(BITMAPINFOHEADER)));
    for (int y = 0; y < image.height; ++y) {
        std::memcpy(rows + std::size_t(y) * image.width,
                    image.pixels + std::size_t(image.height - y - 1) * image.width,
                    std::size_t(image.width) * 4);
    }
    GlobalUnlock(data);

    const bool ok = EmptyClipboard() && SetClipboardData(CF_DIB, data);
    CloseClipboard();
    if (!ok) GlobalFree(data);
    return ok;
}

bool EnsureFolder(const std::wstring& folder) {
    if (folder.empty()) {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return false;
    }
    DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const int result = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
        if (result == ERROR_SUCCESS) return true;
        if (result != ERROR_ALREADY_EXISTS && result != ERROR_FILE_EXISTS) {
            SetLastError(result);
            return false;
        }
        attributes = GetFileAttributesW(folder.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) return false;
    }
    if (attributes & FILE_ATTRIBUTE_DIRECTORY) return true;
    SetLastError(ERROR_DIRECTORY);
    return false;
}

std::wstring JoinPath(const std::wstring& folder, const std::wstring& name) {
    if (folder.empty() || folder.back() == L'\\' || folder.back() == L'/') return folder + name;
    return folder + L'\\' + name;
}

static ImportedImage ReadPicture(const wchar_t* filename, std::uint64_t pixels, bool transferable = false) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto result = (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE)
        ? DecodePicture(filename, pixels, transferable) : ImportedImage{};
    if (SUCCEEDED(initialized)) CoUninitialize();
    return result;
}

ImportedImage LoadPicture(const wchar_t* filename, int megapixels) {
    const auto pixels = megapixels > 0 ? std::min(MaxImagePixels, std::uint64_t(megapixels) * 1000000u)
                                      : MaxImagePixels;
    return ReadPicture(filename, pixels);
}

SIZE ReadPictureSize(const wchar_t* filename) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0, height = 0;
    if (FAILED(OpenPictureFrame(filename, factory, decoder, frame, width, height)) ||
        !width || !height || std::uint64_t(width) * height > MaxImagePixels) return {};
    return {static_cast<LONG>(width), static_cast<LONG>(height)};
}

ImportedImage LoadPictureWithin(const wchar_t* filename, std::size_t bytes, bool transferable) {
    return bytes >= 4 ? ReadPicture(filename, std::min(MaxImagePixels, std::uint64_t(bytes / 4)), transferable) : ImportedImage{};
}

Image LoadThumbnail(const wchar_t* filename) {
    return ReadPicture(filename, 48000).image;
}

std::wstring DroppedPicture(HDROP drop, POINT* point) {
    std::wstring result;
    if (point && !DragQueryPoint(drop, point)) *point = {-1, -1};
    const auto count = std::min(DragQueryFileW(drop, 0xffffffff, nullptr, 0), 256u);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        if (!length || length >= 32768) continue;
        std::wstring path(length + 1, L'\0');
        if (!DragQueryFileW(drop, i, path.data(), length + 1)) continue;
        path.resize(length);
        const auto ext = path.find_last_of(L'.');
        if (ext == path.npos) continue;
        const auto tail = path.c_str() + ext;
        if (_wcsicmp(tail, L".png") && _wcsicmp(tail, L".jpg") && _wcsicmp(tail, L".jpeg") &&
            _wcsicmp(tail, L".bmp") && _wcsicmp(tail, L".tif") && _wcsicmp(tail, L".tiff") &&
            _wcsicmp(tail, L".gif")) continue;
        const auto attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) continue;
        result = std::move(path);
        break;
    }
    DragFinish(drop);
    return result;
}

bool SaveImage(const Image& image, const std::wstring& folder, const std::wstring& name, ExportOptions options, std::wstring* savedPath) {
    const auto index = static_cast<unsigned>(options.format);
    if (!image || index >= std::size(ImageFormats)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return false;
    }
    if (!EnsureFolder(folder)) return false;
    const auto extension = ImageFormats[index].extension;
    wchar_t temp[MAX_PATH]{};
    if (!GetTempFileNameW(folder.c_str(), L"Kdr", 0, temp)) return false;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT saved = (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE)
        ? EncodeImage(image, temp, options) : initialized;
    if (SUCCEEDED(initialized)) CoUninitialize();

    DWORD failure = HRESULT_FACILITY(saved) == FACILITY_WIN32 ? HRESULT_CODE(saved) : ERROR_WRITE_FAULT;
    if (SUCCEEDED(saved)) {
        for (int index = 0; index < 100; ++index) {
            const std::wstring suffix = index ? L"-" + std::to_wstring(index) : L"";
            const std::wstring path = JoinPath(folder, name + suffix + extension);
            if (MoveFileExW(temp, path.c_str(), MOVEFILE_WRITE_THROUGH)) {
                if (savedPath) *savedPath = path;
                return true;
            }
            failure = GetLastError();
            if (failure != ERROR_ALREADY_EXISTS && failure != ERROR_FILE_EXISTS) break;
        }
    }
    DeleteFileW(temp);
    SetLastError(failure);
    return false;
}

std::wstring PickPath(HWND owner, bool save, const wchar_t* filter, const wchar_t* extension, DWORD* filterIndex) {
    wchar_t filename[MAX_PATH]{};
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = owner;
    picker.lpstrFilter = filter;
    picker.lpstrDefExt = extension;
    picker.nFilterIndex = filterIndex ? *filterIndex : 1;
    picker.lpstrFile = filename;
    picker.nMaxFile = std::size(filename);
    picker.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
        (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&picker) : GetOpenFileNameW(&picker))) return {};
    if (filterIndex) *filterIndex = picker.nFilterIndex;
    return filename;
}

Image ResizeImage(const Image& image, int width, int height) {
    auto resized = Image::Allocate(width, height);
    if (!image || !resized) return {};
    SetStretchBltMode(resized.dc, HALFTONE);
    SetBrushOrgEx(resized.dc, 0, 0, nullptr);
    if (!StretchBlt(resized.dc, 0, 0, width, height, image.dc, 0, 0, image.width, image.height, SRCCOPY))
        return {};
    GdiFlush();
    return resized;
}

Image ClipboardImage(HWND owner, int megapixels) {
    if (!OpenClipboard(owner)) return {};
    Image result;
    const auto bitmap = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
    BITMAP details{};
    if (bitmap && GetObjectW(bitmap, sizeof(details), &details) && details.bmWidth > 0 && details.bmHeight > 0) {
        const auto budget = megapixels ? std::uint64_t(megapixels) * 1000000 : MaxImagePixels;
        const auto size = FitPixels(details.bmWidth, details.bmHeight, budget);
        result = Image::Allocate(size.width, size.height);
        HDC source = CreateCompatibleDC(nullptr);
        HGDIOBJ previous = source ? SelectObject(source, bitmap) : nullptr;
        if (result && previous && previous != HGDI_ERROR) {
            SetStretchBltMode(result.dc, HALFTONE);
            SetBrushOrgEx(result.dc, 0, 0, nullptr);
            if (!StretchBlt(result.dc, 0, 0, size.width, size.height, source, 0, 0,
                            details.bmWidth, details.bmHeight, SRCCOPY)) result = {};
            SelectObject(source, previous);
        } else result = {};
        if (source) DeleteDC(source);
    }
    GdiFlush();
    CloseClipboard();
    return result;
}

bool CopyText(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    const auto bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool success = false;
    if (data) {
        if (void* memory = GlobalLock(data)) {
            std::memcpy(memory, text.c_str(), bytes);
            GlobalUnlock(data);
            success = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        }
        if (!success) GlobalFree(data);
    }
    CloseClipboard();
    return success;
}

bool SaveImageAs(const Image& image, const std::wstring& path, ExportOptions options) {
    if (!image || static_cast<unsigned>(options.format) >= std::size(ImageFormats)) return false;
    const auto separator = path.find_last_of(L"\\/");
    if (separator == std::wstring::npos) return false;
    const auto folder = path.substr(0, separator + 1);
    wchar_t temp[MAX_PATH]{};
    if (!GetTempFileNameW(folder.c_str(), L"Kdr", 0, temp)) return false;
    GdiFlush();
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT saved = (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE)
        ? EncodeImage(image, temp, options) : initialized;
    if (SUCCEEDED(initialized)) CoUninitialize();
    const bool replaced = SUCCEEDED(saved) &&
        MoveFileExW(temp, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!replaced) {
        const DWORD failure = SUCCEEDED(saved) ? GetLastError() :
            HRESULT_FACILITY(saved) == FACILITY_WIN32 ? HRESULT_CODE(saved) : ERROR_WRITE_FAULT;
        DeleteFileW(temp);
        SetLastError(failure);
    }
    return replaced;
}

namespace {
constexpr wchar_t PinClass[] = L"Kadr.Pin";
struct PinnedImage {
    Image before, after;
    int zoom, opacity = 100, divider = 50;
    bool through = false;
};

void ApplyPinStyle(HWND window, PinnedImage& pin) {
    auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    style = pin.through ? style | WS_EX_TRANSPARENT : style & ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(window, GWL_EXSTYLE, style);
    SetLayeredWindowAttributes(window, 0, static_cast<BYTE>(MulDiv(pin.opacity, 255, 100)), LWA_ALPHA);
}

LRESULT CALLBACK PinProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* pin = reinterpret_cast<PinnedImage*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(window, GWLP_USERDATA,
            reinterpret_cast<LPARAM>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams));
        return TRUE;
    }
    if (!pin) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const int width = std::max(pin->before.width, pin->after.width);
        const int height = std::max(pin->before.height, pin->after.height);
        const double scale = std::min(Width(client) / double(width), Height(client) / double(height));
        FillRect(dc, &paint.rcPaint, GetSysColorBrush(COLOR_WINDOW));
        SetStretchBltMode(dc, COLORONCOLOR);
        const auto draw = [&](const Image& image) {
            StretchBlt(dc, 0, 0, std::max(1, int(image.width * scale)), std::max(1, int(image.height * scale)),
                       image.dc, 0, 0, image.width, image.height, SRCCOPY);
        };
        if (pin->after) {
            const LONG divider = MulDiv(Width(client), pin->divider, 100);
            const int saved = SaveDC(dc);
            IntersectClipRect(dc, 0, 0, divider, client.bottom);
            draw(pin->before);
            RestoreDC(dc, saved);
            const int right = SaveDC(dc);
            IntersectClipRect(dc, divider, 0, client.right, client.bottom);
            draw(pin->after);
            RestoreDC(dc, right);
            const RECT bar{divider - 1, 0, divider + 1, client.bottom};
            FillRect(dc, &bar, GetSysColorBrush(COLOR_HIGHLIGHT));
        } else draw(pin->before);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && pin->after) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        if (!pin->after) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? 1 : -1;
            if (GET_KEYSTATE_WPARAM(wparam) & MK_SHIFT) {
                pin->opacity = std::clamp(pin->opacity + delta * 10, 20, 100);
                ApplyPinStyle(window, *pin);
            } else {
                pin->zoom = std::clamp(pin->zoom + delta * 10, 5, 400);
                MONITORINFO display{sizeof(display), {}, {}, 0};
                if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &display)) return 0;
                SetWindowPos(window, nullptr, 0, 0,
                    std::clamp(MulDiv(pin->before.width, pin->zoom, 100) + 2, 14, std::max(14, Width(display.rcWork))),
                    std::clamp(MulDiv(pin->before.height, pin->zoom, 100) + 2, 14, std::max(14, Height(display.rcWork))),
                    SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(window, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (!pin->after) {
            POINT mouse{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ClientToScreen(window, &mouse);
            SendMessageW(window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(mouse.x, mouse.y));
            return 0;
        }
        SetCapture(window);
        [[fallthrough]];
    case WM_MOUSEMOVE:
        if (pin->after && GetCapture() == window) {
            RECT client{};
            GetClientRect(window, &client);
            pin->divider = std::clamp(MulDiv(GET_X_LPARAM(lparam), 100, std::max(1, Width(client))), 0, 100);
            InvalidateRect(window, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == window) ReleaseCapture();
        return 0;
    case WM_RBUTTONUP:
        if (HMENU menu = CreatePopupMenu()) {
            if (!pin->after) AppendMenuW(menu, MF_STRING, 1, Tr(L"Pass clicks through"));
            AppendMenuW(menu, MF_STRING, 2, Tr(L"Close"));
            POINT point{};
            GetCursorPos(&point);
            const UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window, nullptr);
            DestroyMenu(menu);
            if (choice == 1 && IsWindow(window)) {
                pin->through = true;
                ApplyPinStyle(window, *pin);
            } else if (choice == 2) DestroyWindow(window);
        }
        return 0;
    case WM_SIZE: InvalidateRect(window, nullptr, FALSE); return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) { DestroyWindow(window); return 0; }
        if (pin->after && (wparam == VK_LEFT || wparam == VK_RIGHT)) {
            pin->divider = std::clamp(pin->divider + (wparam == VK_LEFT ? -2 : 2), 0, 100);
            InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        break;
    case WM_NCDESTROY:
        if (GetPropW(window, L"Kadr.PinOwned")) delete pin;
        RemovePropW(window, L"Kadr.PinOwned");
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
}

void PinImage(HINSTANCE instance, Image image, Image comparison) {
    if (!image) return;
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO monitor{sizeof(monitor), {}, {}, 0};
    if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const auto& work = monitor.rcWork;
    const int width = std::max(image.width, comparison.width), height = std::max(image.height, comparison.height);
    const double factor = std::min({1.0, double(Width(work) - 20) / width, double(Height(work) - 65) / height});
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpfnWndProc = PinProc;
    type.hCursor = LoadCursorW(nullptr, comparison ? IDC_SIZEWE : IDC_ARROW);
    type.lpszClassName = PinClass;
    RegisterClassW(&type);
    const DWORD style = comparison ? WS_OVERLAPPEDWINDOW : WS_POPUP | WS_BORDER;
    const DWORD extended = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | (comparison ? 0 : WS_EX_LAYERED);
    auto item = std::make_unique<PinnedImage>(PinnedImage{std::move(image), std::move(comparison), std::max(5, int(factor * 100))});
    RECT client{0, 0, std::max(1, int(width * factor)), std::max(1, int(height * factor))};
    AdjustWindowRectEx(&client, style, FALSE, extended);
    HWND window = CreateWindowExW(extended, PinClass, Tr(item->after ? L"Before / after" : L"Vyriz"),
        style, work.left + 10, work.top + 10, Width(client), Height(client), nullptr, nullptr, instance, item.get());
    if (!window) return;
    if (!SetPropW(window, L"Kadr.PinOwned", reinterpret_cast<HANDLE>(1))) { DestroyWindow(window); return; }
    SetWindowTextW(window, Tr(item->after ? L"Before / after" : L"Vyriz"));
    if (!item->after) ApplyPinStyle(window, *item);
    item.release();
    ShowWindow(window, SW_SHOWNORMAL);
}

namespace {
BOOL CALLBACK RestorePinnedWindow(HWND window, LPARAM) {
    if (GetPropW(window, L"Kadr.PinOwned")) {
        auto* pin = reinterpret_cast<PinnedImage*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (pin && pin->through) { pin->through = false; ApplyPinStyle(window, *pin); }
    }
    return TRUE;
}
}

void RestorePinnedClicks() { EnumThreadWindows(GetCurrentThreadId(), RestorePinnedWindow, 0); }
