#pragma once
#include "image.h"

constexpr UINT OcrCompleteMessage = WM_APP + 7;
struct OcrResult {
    std::wstring text;
    DWORD status = ERROR_GEN_FAILURE;
};

HANDLE StartOcr(HWND window, Image image, HANDLE cancel);
