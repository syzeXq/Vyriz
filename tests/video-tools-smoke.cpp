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

namespace {
bool WaitForParts(const std::wstring& first, std::size_t count) {
    const auto deadline = GetTickCount64() + 14000;
    do {
        if (CompletedRecordingParts(first).size() >= count) return true;
        Sleep(100);
    } while (GetTickCount64() < deadline);
    return false;
}

std::wstring FirstPartIn(const std::wstring& folder) {
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileW(JoinPath(folder, L"Vyriz_*-part-0001.mp4").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) return {};
    FindClose(search);
    return JoinPath(folder, data.cFileName);
}

bool CheckCrash(const wchar_t* executable, const std::wstring& folder, const std::atomic<bool>& cancelled) {
    if (!EnsureFolder(folder)) return false;
    auto command = L"\"" + std::wstring(executable) + L"\" --crash-probe \"" + folder + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &child)) return false;
    CloseHandle(child.hThread);
    std::wstring first;
    const auto deadline = GetTickCount64() + 8000;
    do {
        first = FirstPartIn(folder);
        if (!first.empty()) break;
        Sleep(100);
    } while (GetTickCount64() < deadline && WaitForSingleObject(child.hProcess, 0) == WAIT_TIMEOUT);
    const bool published = !first.empty() && WaitForParts(first, 2);
    const bool killed = TerminateProcess(child.hProcess, 7) && WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0;
    CloseHandle(child.hProcess);
    if (!published || !killed) return false;
    const auto parts = CompletedRecordingParts(first);
    const auto recovered = JoinPath(folder, L"recovered.mp4");
    return parts.size() >= 2 && TrimVideoFile(parts[1], recovered, 0, 500, false, cancelled) && HasFile(recovered);
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3 && argc != 4) return 2;
    if (!wcscmp(argv[1], L"--crash-probe")) {
        Recorder recording;
        VideoSettings settings;
        settings.width = settings.height = 96;
        settings.fps = 8;
        settings.segmentSeconds = 2;
        settings.cursor = false;
        const auto desktop = DesktopBounds();
        const RECT region{desktop.left + 8, desktop.top + 8, desktop.left + 104, desktop.top + 104};
        std::wstring error;
        if (!recording.start(region, settings, argv[2], error)) return 3;
        Sleep(30000);
        return 4;
    }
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
    if (!Check(RemoveDirectoryW(trialFolder.c_str()), "trial deletes its video, progress and log files")) return 1;
    const auto split = JoinPath(folder, L"split % ' Ї folder");
    settings.segmentSeconds = 2;
    if (!Check(recording.start(region, settings, split, error), "start a segmented desktop recording")) return 1;
    if (!Check(!recording.stopIfLowSpace(8ull * 1024 * 1024 * 1024), "space protection leaves a healthy recording running"))
        return 1;
    const auto first = recording.firstPart();
    if (!Check(WaitForParts(first, 2) && recording.active(), "two finished parts are available while recording continues"))
        return 1;
    if (!Check(recording.stopIfLowSpace(32ull * 1024 * 1024), "a low-space sample requests a graceful stop")) return 1;
    const auto stopped = recording.complete(true);
    const auto parts = CompletedRecordingParts(first);
    if (!Check(stopped.saved && stopped.lowSpace && stopped.partCount == parts.size() && parts.size() >= 3,
        "finish the current part and retain the earlier parts")) return 1;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto playable = JoinPath(folder, L"part-check-" + std::to_wstring(i) + L".mp4");
        if (!Check(TrimVideoFile(parts[i], playable, 0, 400, false, cancelled) && HasFile(playable),
                   "each finished part decodes on its own")) return 1;
    }
    const auto timeline = RecordingParts(first);
    if (!Check(timeline.size() == parts.size() && timeline[0].startMs == 0 &&
               timeline[1].startMs >= 1900 && timeline[1].startMs <= 2400 &&
               timeline[1].endMs > timeline[1].startMs, "time the finished parts using the session index")) return 1;
    const auto frame = ReadRecordingFrame(parts[1], 500, 1024 * 1024, cancelled);
    if (!Check(frame && frame.width == 96 && frame.height == 96, "preview a precise full-size video frame")) return 1;
    if (!Check(!ReadRecordingFrame(parts[1], 36000, 1024 * 1024, cancelled) &&
               !ReadRecordingFrame(parts[1], 0, 100, cancelled), "reject missing frames and enforce the frame memory limit"))
        return 1;
    const auto joined = JoinPath(folder, L"joined.mp4");
    if (!Check(JoinRecordingParts(parts, joined, cancelled) && HasFile(joined) &&
                ReadRecordingFrame(joined, timeline[1].startMs + 500, 1024 * 1024, cancelled),
               "join original parts across a boundary from a Unicode folder without re-encoding")) return 1;
    if (!Check(!JoinRecordingParts(parts, joined, cancelled) && HasFile(parts[0]),
               "protect existing outputs and preserve parts when joining")) return 1;
    const auto motionJpeg = JoinPath(folder, L"motion-jpeg");
    settings.codec = 1;
    settings.segmentSeconds = 1;
    settings.limitSeconds = 3;
    if (!Check(recording.start(region, settings, motionJpeg, error), "start a segmented Motion JPEG recording")) return 1;
    const auto mjpegDeadline = GetTickCount64() + 8000;
    while (!recording.finished() && GetTickCount64() < mjpegDeadline) Sleep(100);
    if (!Check(recording.finished(), "finish the Motion JPEG recording")) return 1;
    const auto mov = recording.complete();
    const auto decodedMov = JoinPath(folder, L"mov-check.mp4");
    if (!Check(mov.saved && mov.partCount >= 2 && mov.file.size() >= 4 &&
               mov.file.substr(mov.file.size() - 4) == L".mov" &&
               TrimVideoFile(mov.file, decodedMov, 0, 400, false, cancelled) && HasFile(decodedMov),
               "decode a completed MOV part")) return 1;
    const auto joinedMov = JoinPath(folder, L"joined.mov");
    if (!Check(JoinRecordingParts(CompletedRecordingParts(mov.file), joinedMov, cancelled) &&
               ReadRecordingFrame(joinedMov, 1500, 1024 * 1024, cancelled), "join Motion JPEG parts as MOV")) return 1;
    const auto pausedFolder = JoinPath(folder, L"paused");
    settings.codec = 0;
    settings.segmentSeconds = settings.limitSeconds = 0;
    if (!Check(recording.start(region, settings, pausedFolder, error, false, true), "start a pausable recording with splitting off")) return 1;
    const auto session = recording.firstPart();
    Sleep(1150);
    if (!Check(recording.mark() && recording.requestPause(), "mark and request the first pause")) return 1;
    auto pauseDeadline = GetTickCount64() + 9000;
    while (recording.active() && GetTickCount64() < pauseDeadline) { recording.complete(); Sleep(40); }
    const auto firstRun = RecordingParts(session, true);
    if (!Check(recording.paused() && !recording.active() && firstRun.size() == 1 && firstRun.front().endMs > 0,
               "pause ends the encoder and publishes its finished part")) return 1;
    const auto pausedTime = recording.elapsed();
    Sleep(2100);
    if (!Check(recording.elapsed() == pausedTime && !recording.mark() && recording.resume(error),
               "pause does not advance session time and the same session resumes")) return 1;
    Sleep(1050);
    if (!Check(recording.mark() && recording.requestPause(), "mark the resumed run and pause it")) return 1;
    pauseDeadline = GetTickCount64() + 9000;
    while (recording.active() && GetTickCount64() < pauseDeadline) { recording.complete(); Sleep(40); }
    if (!Check(recording.paused(), "pause again before stopping the session")) return 1;
    recording.requestFinish();
    const auto finished = recording.complete();
    const auto runs = RecordingParts(session, true);
    if (!Check(finished.saved && !recording.busy() && finished.partCount == 2 && runs.size() == 2 &&
               runs[1].startMs == runs[0].endMs && runs[1].endMs > runs[1].startMs,
               "finish both phases at a continuous join point")) return 1;
    const auto joinedPause = JoinPath(folder, L"joined-pause.mp4");
    if (!Check(JoinRecordingParts(CompletedRecordingParts(session, true), joinedPause, cancelled) &&
               ReadRecordingFrame(joinedPause, runs[1].startMs + 250, 1024 * 1024, cancelled),
               "join recording phases and preview a frame after the pause")) return 1;
    if (argc == 4 && !Check(MicrophonePeak(argv[3]) == 50, "read the expected level from a mono PCM microphone sample")) return 1;
    return Check(CheckCrash(argv[0], JoinPath(folder, L"crash"), cancelled),
        "finished parts are still playable after a forced end to Vyriz") ? 0 : 1;
}
