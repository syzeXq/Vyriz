#pragma once

#include "image.h"
#include "highlight.h"
#include <array>

enum class ProfileSharing { Inherit, Local, Share };

struct CaptureProfile {
    bool copy = true, save = true;
    std::wstring folder;
    ExportOptions output;
    std::wstring name{};
    ProfileSharing sharing = ProfileSharing::Inherit;
    bool ocr = false;
    std::wstring applications{};
};

struct AdvancedOptions {
    HighlightOptions highlight;
    bool cursor = false, loupe = false, snap = true, toolbarBottom = false;
    int delay = 0, scrollTop = 0, scrollBottom = 0, exportSize = 100, exportWidth = 0;
    int memoryMiB = 96, toolbarSize = 32;
    bool autoTrim = false, keepUnsaved = false;
    int folderLayout = 1;
    std::wstring filename = L"{app}_{random}";
    std::wstring toolbar;
    std::array<CaptureProfile, 3> profiles{{{true, false, {}, {}},
        {false, true, {}, {ImageFormat::Jpeg, 95}}, {true, true, {}, {}, {}, ProfileSharing::Local}}};
};

std::wstring PickPath(HWND owner, bool save, const wchar_t* filter, const wchar_t* extension,
                      DWORD* filterIndex = nullptr);
Image ResizeImage(const Image& image, int width, int height);
Image ClipboardImage(HWND owner, int megapixels);
bool CopyText(HWND owner, const std::wstring& text);
bool SaveImageAs(const Image& image, const std::wstring& path, ExportOptions options);
void PinImage(HINSTANCE instance, Image image, Image comparison = {});
void RestorePinnedClicks();
