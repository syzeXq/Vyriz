#pragma once

#include <windows.h>
#include <string>

struct UploadedScreenshot {
    std::wstring link;
    std::wstring deleteLink;
    DWORD status = 0;
};

// Takes the screenshot from an already-open file at offset zero.
UploadedScreenshot UploadScreenshot(HANDLE file);
