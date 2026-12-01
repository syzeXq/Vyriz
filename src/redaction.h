#pragma once
#include "ocr.h"

enum class DataKind { Email, Phone, IPv4 };
struct SensitiveFragment {
    DataKind kind;
    RECT bounds;
    std::wstring text;
};

std::vector<SensitiveFragment> FindSensitiveFragments(const std::vector<OcrWord>& words, RECT imageBounds);
Image FlattenRedactions(const Image& source, const std::vector<RECT>& confirmed);
