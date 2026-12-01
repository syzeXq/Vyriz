#pragma once
#include "appearance.h"
#include <vector>

struct InputField {
    std::wstring label, value;
    std::vector<std::wstring> choices;
    bool recordShortcut = false;
};

bool EditFields(HWND owner, const Appearance& appearance, const wchar_t* title, std::vector<InputField>& fields);
int FieldNumber(const std::wstring& value, int low, int high, int fallback);
