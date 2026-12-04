#pragma once
#include "image.h"
#include <memory>
#include <vector>

constexpr UINT OcrCompleteMessage = WM_APP + 7;

struct OcrLanguage {
    std::wstring tag, name;
};

struct OcrWord {
    unsigned line = 0;
    RECT bounds{};
    std::wstring text;
};

struct OcrResult {
    std::wstring text, recognizedLanguage;
    std::vector<OcrLanguage> languages;
    std::vector<OcrWord> words;
    DWORD status = ERROR_GEN_FAILURE;
};

OcrResult RecognizeImage(const Image& image, HANDLE cancel, const std::wstring& language);
HANDLE StartOcr(HWND window, std::shared_ptr<const Image> image, HANDLE cancel, const std::wstring& language,
                UINT completion = OcrCompleteMessage);
