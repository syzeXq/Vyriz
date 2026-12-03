#include "../src/recording.h"
#include <cstdio>

namespace {
bool HasFile(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && (info.nFileSizeHigh || info.nFileSizeLow > 0);
}

bool Check(bool ok, const char* message) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", message);
    return ok;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) return 2;
    const std::wstring folder = argv[2];
    if (!EnsureFolder(folder)) return 2;
    const auto fast = JoinPath(folder, L"fast.mp4");
    const auto precise = JoinPath(folder, L"precise.mp4");
    DeleteFileW(fast.c_str());
    DeleteFileW(precise.c_str());
    std::atomic<bool> cancelled{false};
    if (!Check(TrimVideoFile(argv[1], fast, 700, 2300, true, cancelled) && HasFile(fast),
               "fast trim makes a stream-copy MP4") ||
        !Check(TrimVideoFile(fast, precise, 100, 1000, false, cancelled) && HasFile(precise),
               "precise trim decodes the fast output and re-encodes a new MP4") ||
        !Check(!TrimVideoFile(argv[1], fast, 0, 1000, true, cancelled) && HasFile(fast),
               "trim protects an existing destination")) return 1;
    Recorder recording;
    VideoSettings settings;
    settings.width = settings.height = 96;
    settings.fps = 8;
    settings.cursor = false;
    const auto desktop = DesktopBounds();
    const RECT region{desktop.left + 8, desktop.top + 8, desktop.left + 104, desktop.top + 104};
    std::wstring error;
    if (!Check(recording.start(region, settings, folder, error), "start a small desktop recording")) return 1;
    Sleep(800);
    if (!Check(recording.mark(), "store first recording timestamp")) return 1;
    Sleep(450);
    if (!Check(recording.mark(), "store second recording timestamp")) return 1;
    const auto result = recording.complete(true);
    if (!Check(result.saved && !result.markerError && HasFile(result.file), "finish the recorded MP4")) return 1;
    const auto markerPath = result.file + L".markers.txt";
    const auto file = CreateFileW(markerPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    char marker[128]{};
    DWORD read = 0;
    const bool markers = file != INVALID_HANDLE_VALUE && ReadFile(file, marker, sizeof(marker) - 1, &read, nullptr) &&
        std::string(marker, read).find("#1\r\n") != std::string::npos &&
        std::string(marker, read).find("#2\r\n") != std::string::npos;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (!Check(markers, "write both markers into a sidecar file")) return 1;
    const auto trialFolder = JoinPath(folder, L"trial");
    if (!Check(EnsureFolder(trialFolder) && recording.start(region, settings, trialFolder, error, true),
               "start the recording trial with the packaged encoder")) return 1;
    const auto deadline = GetTickCount64() + 15000;
    while (!recording.finished() && GetTickCount64() < deadline) Sleep(100);
    if (!Check(recording.finished(), "recording trial stops without a manual stop")) return 1;
    const auto trial = recording.complete();
    if (!Check(trial.saved && trial.frames > 0 && trial.measuredMs >= 8000 && trial.measuredMs <= 10000,
               "parse measured frames and elapsed time from the trial")) return 1;
    return Check(RemoveDirectoryW(trialFolder.c_str()), "trial deletes its video, progress and log files") ? 0 : 1;
}
