#include "image.h"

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

ImportedImage DecodePicture(const wchar_t* filename, int megapixels) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IWICImagingFactory), reinterpret_cast<void**>(factory.put()));
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromFilename(filename, nullptr, GENERIC_READ,
                                                               WICDecodeMetadataCacheOnDemand, decoder.put());
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, frame.put());
    UINT width = 0, height = 0;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&width, &height);
    if (FAILED(hr) || !width || !height) return {};

    std::uint64_t budget = megapixels > 0 ? std::min(MaxImagePixels, std::uint64_t(megapixels) * 1000000u)
                                         : MaxImagePixels;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const Dimensions target = FitPixels(width, height, budget);
        const bool scaled = target.width != width || target.height != height;
        Image image = Image::Allocate(target.width, target.height);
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

Image Image::Allocate(int width, int height) {
    Image image;
    if (width <= 0 || height <= 0 || std::uint64_t(width) * height > MaxImagePixels) return image;

    image.dc = CreateCompatibleDC(nullptr);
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

Image Image::Capture(RECT screen) {
    Image image = Allocate(Width(screen), Height(screen));
    if (!image || !image.captureInto(screen)) return {};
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
    if (folder.empty()) return false;
    DWORD attributes = GetFileAttributesW(folder.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const int result = SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
    return result == ERROR_SUCCESS || result == ERROR_ALREADY_EXISTS || result == ERROR_FILE_EXISTS;
}

std::wstring JoinPath(const std::wstring& folder, const std::wstring& name) {
    if (folder.empty() || folder.back() == L'\\' || folder.back() == L'/') return folder + name;
    return folder + L'\\' + name;
}

ImportedImage LoadPicture(const wchar_t* filename, int megapixels) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto result = (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE)
        ? DecodePicture(filename, megapixels) : ImportedImage{};
    if (SUCCEEDED(initialized)) CoUninitialize();
    return result;
}

bool SaveImage(const Image& image, const std::wstring& folder, const std::wstring& name, ExportOptions options) {
    const auto index = static_cast<unsigned>(options.format);
    if (!image || index >= std::size(ImageFormats) || !EnsureFolder(folder)) return false;
    const auto extension = ImageFormats[index].extension;
    wchar_t temp[MAX_PATH]{};
    if (!GetTempFileNameW(folder.c_str(), L"Kdr", 0, temp)) return false;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT saved = (SUCCEEDED(initialized) || initialized == RPC_E_CHANGED_MODE)
        ? EncodeImage(image, temp, options) : initialized;
    if (SUCCEEDED(initialized)) CoUninitialize();

    if (SUCCEEDED(saved)) {
        for (int index = 0; index < 100; ++index) {
            const std::wstring suffix = index ? L"-" + std::to_wstring(index) : L"";
            const std::wstring path = JoinPath(folder, name + suffix + extension);
            if (MoveFileExW(temp, path.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
            const DWORD error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) break;
        }
    }
    DeleteFileW(temp);
    return false;
}
