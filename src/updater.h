#pragma once

#include <windows.h>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#ifndef VYRIZ_CURRENT_VERSION
#define VYRIZ_CURRENT_VERSION L"4.15.1"
#endif
inline constexpr wchar_t VyrizVersion[] = VYRIZ_CURRENT_VERSION;

enum class UpdateState { Working, Current, Available, Ready, Failed };
struct UpdateFile {
    std::wstring path, asset;
    DWORD size;
    std::array<unsigned char, 32> digest;
};
struct UpdateRelease {
    std::wstring version, notes;
    std::string manifest;
    std::vector<UpdateFile> files;
};
struct UpdateTask {
    std::atomic<UpdateState> state{UpdateState::Working};
    std::atomic<bool> cancelled{false};
    std::atomic<unsigned> progress{0};
    std::wstring error;
    UpdateRelease release;
};

std::shared_ptr<UpdateTask> CheckVyrizUpdate();
std::shared_ptr<UpdateTask> DownloadVyrizUpdate(const UpdateRelease& release);
bool StartVyrizInstall();
void CleanVyrizUpdate();
bool RunVyrizUpdateWorker(int argc, wchar_t** argv, int& status);
bool AnotherVyrizUpdateIsRunning();
bool RecoverVyrizUpdate(int& status);
std::wstring FinishVyrizUpdate(const wchar_t* signal);
