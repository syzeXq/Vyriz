#pragma once
#include "appearance.h"
#include "ocr.h"

struct OcrReviewOutcome {
    std::wstring language;
    DWORD status = ERROR_CANCELLED;
    std::vector<RECT> redactions;
};

OcrReviewOutcome ShowOcrReview(HWND owner, const Appearance& appearance, Image image,
                               const std::wstring& language, bool reviewSensitiveData, bool returnRedactions = false);
