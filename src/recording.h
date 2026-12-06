#pragma once
#include "form.h"
#include "image.h"
#include <atomic>

struct VideoSettings {
    int codec = 0, width = 854, height = 480, fps = 10, bitrate = 1600;
    int threads = 1, limitSeconds = 0, quality = 7, source = 0;
    bool cursor = true;
    int segmentSeconds = 0;
    std::wstring folder;
    std::wstring audio;
};
inline std::uint64_t RecordingSpaceNeeded(const VideoSettings& settings) {
    constexpr std::uint64_t minimum = 256ull * 1024 * 1024;
    if (settings.limitSeconds <= 0 || settings.codec == 1) return minimum;
    const std::uint64_t rate = settings.bitrate + (settings.audio.empty() ? 0 : 96);
    const auto estimate = rate * 125 * settings.limitSeconds;
    const auto recommended = estimate + estimate / 10;
    return recommended > minimum ? recommended : minimum;
}

inline constexpr int RecordingSplitIntervals[]{0, 600, 1200, 1800};
std::wstring RecordingSessionStem(const std::wstring& file);
struct RecordingPart {
    std::wstring path;
    int startMs = -1, endMs = -1;
};
std::vector<RecordingPart> RecordingParts(const std::wstring& file, bool requireIndex = false);
std::vector<std::wstring> CompletedRecordingParts(const std::wstring& file, bool requireIndex = false);

bool ChooseVideo(HWND owner, const Appearance& appearance, VideoSettings& settings);
bool PickVideoSource(HWND owner, const Appearance& appearance, VideoSettings& settings);
struct RecordingResult {
    std::wstring file, details;
    bool saved = false;
    bool markerError = false;
    int frames = 0, dropped = 0, measuredMs = 0;
    int width = 0, height = 0;
    std::size_t partCount = 0;
    bool lowSpace = false;
};
class Recorder {
public:
    bool start(RECT region,const VideoSettings& settings,const std::wstring& folder,std::wstring& error, bool trial = false, bool pausable = false);
    bool active() const { return process_!=nullptr; }
    bool busy() const { return active() || paused_; }
    bool paused() const { return paused_; }
    bool finished() const;
    bool requestPause();
    bool resume(std::wstring& error);
    void requestStop();
    void requestFinish();
    bool stopIfLowSpace(std::uint64_t available);
    const std::wstring& firstPart() const { return firstPart_; }
    bool mark();
    RecordingResult complete(bool shuttingDown = false);
    bool stopping() const { return stoppedAt_ != 0; }
    ULONGLONG elapsed() const {
        const auto current = active() ? (stoppedAt_ ? stoppedAt_ : GetTickCount64()) - startedAt_ : 0;
        return (offsetMs_ + current) / 1000;
    }
    ~Recorder();
private:
    HANDLE process_ = nullptr, input_ = nullptr, job_ = nullptr;
    ULONGLONG startedAt_ = 0, stoppedAt_ = 0;
    std::wstring temporary_, destination_, log_, progress_, firstPart_;
    std::uint64_t diskReserve_ = 0;
    bool lowSpace_ = false;
    bool writeMarkers(const std::wstring& file) const;
    bool startRun(RECT region, const VideoSettings& settings, const std::wstring& folder,
                  std::wstring& error, bool trial, bool continuing);
    RecordingResult finishParts(DWORD status);
    bool trial_ = false, pausable_ = false, pauseRequested_ = false, paused_ = false, resumed_ = false;
    int offsetMs_ = 0, nextPart_ = 1, splitSeconds_ = 0;
    RECT region_{};
    VideoSettings settings_;
    std::wstring folder_;
    std::size_t phaseMarkers_ = 0;
    int width_ = 0, height_ = 0;
    std::vector<ULONGLONG> markers_;
};

bool TrimVideoFile(const std::wstring& source, const std::wstring& destination, int startMs, int endMs,
                   bool streamCopy, const std::atomic<bool>& cancelled);
bool JoinRecordingParts(const std::vector<std::wstring>& sources, const std::wstring& destination,
                        const std::atomic<bool>& cancelled);
Image ReadRecordingFrame(const std::wstring& source, int positionMs, std::size_t budget,
                         const std::atomic<bool>& cancelled);
int ParseVideoTime(const std::wstring& text, int blank);
int MicrophonePeak(const std::wstring& path);
void ShowMicrophoneCheck(HWND owner, const Appearance& appearance, const std::wstring& preferred);
