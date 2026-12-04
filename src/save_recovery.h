#pragma once

#include "image.h"
#include <vector>

inline constexpr std::size_t RecoverySaveLimit = 8;
inline constexpr std::uint64_t RecoverySaveBytes = 256ull * 1024 * 1024;

struct RecoverySave {
    std::wstring file, name, folder, path, application;
    ExportOptions options;
    DWORD error = 0;
    std::uint64_t bytes = 0;
};

bool WriteRecoverySave(const std::wstring& directory, RecoverySave& record, const Image& image);
std::vector<RecoverySave> ReadRecoverySaves(const std::wstring& directory);
Image LoadRecoveryImage(const std::wstring& file);
bool DeleteRecoverySave(const std::wstring& file);
