#pragma once

#include <windows.h>
#include <string>

enum class UploadProvider { BasePic, Kappa };

const wchar_t* UploadProviderName(UploadProvider provider);

struct UploadedScreenshot {
    std::wstring link;
    std::wstring deleteLink;
    std::wstring id, deleteKey;
    DWORD status = 0;
    bool inlineFailed = false;
    std::wstring captureKey{};
};

// Takes a PNG or JPEG from an already-open file at offset zero.
UploadedScreenshot UploadScreenshot(HANDLE file, UploadProvider provider, bool jpeg);
bool DeleteBasePicImage(const UploadedScreenshot& image);
