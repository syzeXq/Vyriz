#pragma once
#include <windows.h>

enum class Language { English, Ukrainian, Russian };
inline Language UiLanguage = Language::English;
const wchar_t* Tr(const wchar_t* english);
void TranslateDialog(HWND window, int resource);
