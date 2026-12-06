#pragma once

#include "appearance.h"
#include "ocr.h"

using OcrTable = std::vector<std::vector<std::wstring>>;

OcrTable BuildOcrTable(const std::vector<OcrWord>& words);
std::wstring OcrTableText(const OcrTable& table);
void ReviewOcrTable(HWND owner, const Appearance& appearance, const std::vector<OcrWord>& words);
