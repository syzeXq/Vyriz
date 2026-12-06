#include "recording.h"
#include "i18n.h"
#include "resource.h"
#include <commctrl.h>
#include <mmsystem.h>
#include <process.h>
#include <cstring>
#include <algorithm>
#include <cwchar>
#include <cstdio>
#include <memory>
#include <map>
#include <cmath>
#include <objbase.h>
#include <dshow.h>
#include <shlwapi.h>

namespace {
std::wstring RecorderExecutable() {
    wchar_t module[MAX_PATH]{};
    const DWORD moduleLength = GetModuleFileNameW(nullptr, module, MAX_PATH);
    if (!moduleLength || moduleLength >= MAX_PATH) return {};
    const std::wstring location(module, moduleLength);
    return JoinPath(location.substr(0, location.find_last_of(L"\\/")),
                                          sizeof(void*) == 8 ? L"recorder-x64.exe" : L"recorder-x86.exe");
}

std::wstring Quote(const std::wstring& text) {
    std::wstring quoted=L"\"";
    unsigned slashes=0;
    for(wchar_t ch:text) {
        if(ch==L'\\') { ++slashes; continue; }
        quoted.append(ch==L'"' ? slashes*2+1 : slashes,L'\\');
        quoted+=ch;
        slashes=0;
    }
    quoted.append(slashes*2,L'\\');
    return quoted+L"\"";
}
}
namespace {
template<class T> struct ComRelease {
    void operator()(T* pointer) const { if (pointer) pointer->Release(); }
};
std::vector<std::wstring> AudioDevices() {
    std::vector<std::wstring> devices;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(initialized) && initialized != RPC_E_CHANGED_MODE) return devices;
    {
        ICreateDevEnum* raw = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_ICreateDevEnum, reinterpret_cast<void**>(&raw)))) {
            std::unique_ptr<ICreateDevEnum, ComRelease<ICreateDevEnum>> enumerator(raw);
            IEnumMoniker* list = nullptr;
            if (enumerator->CreateClassEnumerator(CLSID_AudioInputDeviceCategory, &list, 0) == S_OK) {
                std::unique_ptr<IEnumMoniker, ComRelease<IEnumMoniker>> items(list);
                IMoniker* entry = nullptr;
                while (items->Next(1, &entry, nullptr) == S_OK) {
                    std::unique_ptr<IMoniker, ComRelease<IMoniker>> device(entry);
                    IPropertyBag* properties = nullptr;
                    if (FAILED(device->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                                                     reinterpret_cast<void**>(&properties)))) continue;
                    VARIANT name{};
                    if (SUCCEEDED(properties->Read(L"FriendlyName", &name, nullptr)) && name.vt == VT_BSTR && name.bstrVal) {
                        std::wstring value(name.bstrVal);
                        // DirectShow's input syntax uses colons as delimiters.
                        std::replace(value.begin(), value.end(), L':', L'_');
                        if (value.find_first_of(L"\r\n") == value.npos) devices.push_back(std::move(value));
                    }
                    VariantClear(&name);
                    properties->Release();
                }
            }
        }
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return devices;
}
}

std::wstring RecordingSessionStem(const std::wstring& file) {
    const auto dot = file.rfind(L'.');
    const auto marker = file.rfind(L"-part-");
    const auto name = file.find_last_of(L"\\/") + 1;
    if (dot == file.npos || marker == file.npos || marker < name || dot < marker + 10 ||
        file.compare(name, 6, L"Vyriz_") != 0 ||
        (_wcsicmp(file.c_str() + dot, L".mp4") && _wcsicmp(file.c_str() + dot, L".mov"))) return {};
    const auto number = file.substr(marker + 6, dot - marker - 6);
    if (number.size() > 9 || number.find_first_not_of(L"0123456789") != file.npos) return {};
    return file.substr(0, marker);
}

std::vector<RecordingPart> RecordingParts(const std::wstring& file, bool requireIndex) {
    const auto stem = RecordingSessionStem(file);
    if (stem.empty()) return {};
    const auto slash = stem.find_last_of(L"\\/");
    const auto prefix = stem.substr(slash + 1);
    const auto extension = file.substr(file.rfind(L'.'));
    std::map<std::wstring, std::pair<int, int>> completed;
    bool hasList = false;
    const auto readList = [&](const std::wstring& index, int offset) {
        FILE* list = _wfopen(index.c_str(), L"rb");
        if (!list) return;
        hasList = true;
        char line[256]{};
        while (completed.size() < 65536 && std::fgets(line, sizeof(line), list)) {
            std::string row(line);
            if (row.empty() || row.back() != '\n') continue;
            row.pop_back();
            if (!row.empty() && row.back() == '\r') row.pop_back();
            const auto comma = row.find(',');
            const auto partName = row.substr(0, comma);
            std::wstring name(partName.begin(), partName.end());
            if (RecordingSessionStem(name) != prefix) continue;
            int start = -1, end = -1;
            if (comma != row.npos) {
                double startSeconds = 0, endSeconds = 0;
                char extra = 0;
                if (std::sscanf(row.c_str() + comma, ",%lf,%lf%c", &startSeconds, &endSeconds, &extra) != 2 ||
                    !std::isfinite(startSeconds) || !std::isfinite(endSeconds) ||
                    startSeconds < 0 || endSeconds <= startSeconds || endSeconds > 1000000 ||
                    endSeconds * 1000 + offset > 1000000000) continue;
                start = offset + int(std::lround(startSeconds * 1000));
                end = offset + int(std::lround(endSeconds * 1000));
            }
            completed.emplace(std::move(name), std::make_pair(start, end));
        }
        std::fclose(list);
    };
    const auto index = stem + L".parts";
    readList(index, 0);
    WIN32_FIND_DATAW info{};
    const auto phases = FindFirstFileW((stem + L".phase-*.parts").c_str(), &info);
    if (phases != INVALID_HANDLE_VALUE) {
        const auto begin = prefix.size() + 7;
        do {
            const std::wstring name(info.cFileName);
            if (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) ||
                name.size() <= begin + 6 || name.size() > begin + 16) continue;
            const auto elapsed = name.substr(begin, name.size() - begin - 6);
            if (elapsed.find_first_not_of(L"0123456789") != elapsed.npos) continue;
            const auto offset = std::wcstol(elapsed.c_str(), nullptr, 10);
            if (offset > 0 && offset < 1000000000) readList(stem.substr(0, slash + 1) + name, int(offset));
        } while (FindNextFileW(phases, &info));
        FindClose(phases);
    }
    if (!hasList && (requireIndex || GetFileAttributesW(index.c_str()) != INVALID_FILE_ATTRIBUTES)) return {};
    std::vector<RecordingPart> parts;
    const auto search = FindFirstFileW((stem + L"-part-*" + extension).c_str(), &info);
    if (search == INVALID_HANDLE_VALUE) return parts;
    do {
        const std::wstring name = info.cFileName;
        if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (!info.nFileSizeHigh && info.nFileSizeLow <= 256) ||
            RecordingSessionStem(name) != prefix) continue;
        const auto found = completed.find(name);
        if (hasList && found == completed.end()) continue;
        RecordingPart part{stem.substr(0, slash + 1) + name};
        if (found != completed.end()) {
            part.startMs = found->second.first;
            part.endMs = found->second.second;
        }
        parts.push_back(std::move(part));
    } while (FindNextFileW(search, &info));
    FindClose(search);
    std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) {
        return a.path.size() != b.path.size() ? a.path.size() < b.path.size() : a.path < b.path;
    });
    return parts;
}

std::vector<std::wstring> CompletedRecordingParts(const std::wstring& file, bool requireIndex) {
    std::vector<std::wstring> paths;
    for (auto& part : RecordingParts(file, requireIndex)) paths.push_back(std::move(part.path));
    return paths;
}

bool ChooseVideo(HWND owner, const Appearance& appearance, VideoSettings& settings) {
    const auto devices = AudioDevices();
    std::vector<std::wstring> audio{L"Off"};
    audio.insert(audio.end(), devices.begin(), devices.end());
    const auto savedDevice = std::find(devices.begin(), devices.end(), settings.audio);
    const auto deviceIndex = savedDevice == devices.end() ? 0 : 1 + (savedDevice - devices.begin());
    const auto split = std::find(std::begin(RecordingSplitIntervals), std::end(RecordingSplitIntervals), settings.segmentSeconds);
    const auto splitIndex = split == std::end(RecordingSplitIntervals) ? 0 : split - std::begin(RecordingSplitIntervals);
    std::vector<InputField> fields{
        {L"Encoder", std::to_wstring(settings.codec),
         {L"MPEG-4 · MP4", L"Motion JPEG · MOV", L"H.264 software · MP4", L"H.264 hardware · MP4"}},
        {L"Maximum width (0 = original)", std::to_wstring(settings.width), {}},
        {L"Maximum height (0 = original)", std::to_wstring(settings.height), {}},
        {L"Frames per second (1–60)", std::to_wstring(settings.fps), {}},
        {L"Video bitrate (kb/s)", std::to_wstring(settings.bitrate), {}},
        {L"MJPEG quality (2 best, 31 smallest)", std::to_wstring(settings.quality), {}},
        {L"Encoder threads (1–4)", std::to_wstring(settings.threads), {}},
        {L"Time limit in seconds (0 = off)", std::to_wstring(settings.limitSeconds), {}},
        {L"Include pointer", settings.cursor ? L"1" : L"0", {L"Off", L"On"}},
        {L"Audio input", std::to_wstring(deviceIndex), audio},
        {L"Video folder (blank = screenshots)", settings.folder, {}},
        {L"Split recordings", std::to_wstring(splitIndex), {L"Off", L"10 minutes", L"20 minutes", L"30 minutes"}}
    };
    while (EditFields(owner, appearance, L"Recording settings", fields)) {
        VideoSettings value = settings;
        value.codec = FieldNumber(fields[0].value, 0, 3, 0);
        value.width = FieldNumber(fields[1].value, 0, 8192, -1);
        value.height = FieldNumber(fields[2].value, 0, 8192, -1);
        value.fps = FieldNumber(fields[3].value, 1, 60, -1);
        value.bitrate = FieldNumber(fields[4].value, 64, 100000, -1);
        value.quality = FieldNumber(fields[5].value, 2, 31, -1);
        value.threads = FieldNumber(fields[6].value, 1, 4, -1);
        value.limitSeconds = FieldNumber(fields[7].value, 0, 86400, -1);
        value.cursor = fields[8].value == L"1";
        const int selection = FieldNumber(fields[9].value, 0, static_cast<int>(devices.size()), 0);
        value.audio = selection ? devices[selection - 1] : L"";
        value.folder = fields[10].value;
        value.segmentSeconds = RecordingSplitIntervals[FieldNumber(fields[11].value, 0, 3, 0)];
        if (value.width < 0 || value.width == 1 || value.height < 0 || value.height == 1 ||
            value.fps < 0 || value.bitrate < 0 || value.quality < 0 || value.threads < 0 ||
            value.limitSeconds < 0 || (!value.folder.empty() && PathIsRelativeW(value.folder.c_str()))) {
            MessageBoxW(owner, Tr(L"Use a full folder path and dimensions of 0 or 2–8192. Check the numeric ranges."),
                        L"Vyriz", MB_OK | MB_ICONWARNING);
            continue;
        }
        settings = std::move(value);
        return true;
    }
    return false;
}

bool PickVideoSource(HWND owner, const Appearance& appearance, VideoSettings& settings) {
    std::vector<InputField> fields{
        {L"Recording source", std::to_wstring(settings.source),
         {L"Region", L"Monitor under pointer", L"Entire desktop"}},
        {L"Recording profile", L"0",
         {L"Use saved settings", L"Low load · 480p, 10 FPS", L"Standard · 720p, 24 FPS",
          L"Customize this recording…"}}
    };
    if (!EditFields(owner, appearance, L"Start screen recording", fields)) return false;
    VideoSettings selected = settings;
    selected.source = FieldNumber(fields[0].value, 0, 2, 0);
    const int preset = FieldNumber(fields[1].value, 0, 3, 0);
    if (preset == 3 && !ChooseVideo(owner, appearance, selected)) return false;
    if (preset == 1 || preset == 2) {
        selected.codec = 0;
        selected.width = preset == 1 ? 854 : 1280;
        selected.height = preset == 1 ? 480 : 720;
        selected.fps = preset == 1 ? 10 : 24;
        selected.bitrate = preset == 1 ? 1600 : 3500;
        selected.threads = preset == 1 ? 1 : 2;
    }
    settings = std::move(selected);
    return true;
}
bool Recorder::start(RECT region, const VideoSettings& settings, const std::wstring& folder,
                     std::wstring& error, bool trial, bool pausable) {
    if (busy()) return false;
    pausable_ = pausable && !trial;
    pauseRequested_ = paused_ = resumed_ = false;
    offsetMs_ = 0;
    nextPart_ = 1;
    splitSeconds_ = settings.segmentSeconds;
    markers_.clear();
    if (!startRun(region, settings, folder, error, trial, false)) return false;
    if (pausable_) {
        region_ = region;
        settings_ = settings;
        folder_ = folder;
    }
    return true;
}

bool Recorder::startRun(RECT region, const VideoSettings& s, const std::wstring& folder,
                        std::wstring& error, bool trial, bool continuing) {
    error=Tr(L"Could not start recording.");
    const auto encoder = RecorderExecutable();
    if(GetFileAttributesW(encoder.c_str())==INVALID_FILE_ATTRIBUTES) {
        error=Tr(L"Extract the recorder executable beside Vyriz.");
        return false;
    }
    RECT desktop=DesktopBounds(),clipped{};
    if(!IntersectRect(&clipped,&desktop,&region) || !EqualRect(&clipped,&region) ||
       Width(region)<2 || Height(region)<2 || !EnsureFolder(folder)) return false;
    if (std::uint64_t(Width(region)) * Height(region) > 16ull * 1024 * 1024) {
        error = Tr(L"Select a smaller recording area.");
        return false;
    }
    const int captureWidth = Width(region), captureHeight = Height(region);
    const int maxWidth = s.width ? std::min(captureWidth, s.width) : captureWidth;
    const int maxHeight = s.height ? std::min(captureHeight, s.height) : captureHeight;
    const bool widthLimited = std::int64_t(maxWidth) * captureHeight <= std::int64_t(maxHeight) * captureWidth;
    const int w = std::max(2, (widthLimited ? maxWidth : MulDiv(captureWidth, maxHeight, captureHeight)) & ~1);
    const int h = std::max(2, (widthLimited ? MulDiv(captureHeight, maxWidth, captureWidth) : maxHeight) & ~1);
    if (w > 8192 || h > 8192) return false;
    GUID guid{};
    if(FAILED(CoCreateGuid(&guid))) return false;
    wchar_t id[40]{};
    StringFromGUID2(guid,id,40);
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t prefix[80]{};
    swprintf(prefix,80,L"Vyriz_%04u-%02u-%02u_%02u-%02u-%02u_",time.wYear,time.wMonth,time.wDay,
             time.wHour,time.wMinute,time.wSecond);
    const auto stem = continuing ? RecordingSessionStem(firstPart_) :
        JoinPath(folder, std::wstring(prefix) + std::wstring(id + 1, 8));
    const std::wstring format = s.codec == 1 ? L"mov" : L"mp4";
    const auto extension = L"." + format;
    const bool split = !trial && (s.segmentSeconds > 0 || pausable_);
    firstPart_ = split ? stem + L"-part-0001" + extension : std::wstring{};
    destination_ = split ? firstPart_ : stem + extension;
    temporary_=stem+L".recording";
    const auto phase = continuing ? stem + L".phase-" + std::to_wstring(offsetMs_) : stem;
    log_ = phase + L".log";
    trial_ = trial;
    width_ = w;
    height_ = h;
    progress_ = trial ? stem + L".progress" : std::wstring{};
    lowSpace_ = false;
    constexpr std::uint64_t MiB = 1024 * 1024;
    const auto expected = s.codec == 1 ? std::uint64_t(w) * h * s.fps * 3 :
        std::uint64_t(s.bitrate + (s.audio.empty() ? 0 : 96)) * 125 * 8;
    diskReserve_ = std::max(s.codec == 1 ? 128 * MiB : 64 * MiB, expected);
    const auto n=[](int i){return std::to_wstring(i);};
    std::vector<std::wstring> args{encoder,L"-hide_banner",L"-loglevel",L"error",L"-n",L"-stdin",
        L"-filter_threads",L"1",L"-thread_queue_size",L"2"};
    if (pausable_) args.insert(args.end(), {L"-fpsprobesize", L"0"});
    args.insert(args.end(), {L"-f",L"gdigrab",L"-draw_mouse",s.cursor?L"1":L"0",
        L"-framerate",n(s.fps),L"-offset_x",n(region.left),L"-offset_y",n(region.top),L"-video_size",
        n(Width(region))+L"x"+n(Height(region)),L"-i",L"desktop"});
    if(!s.audio.empty()) args.insert(args.end(),{L"-f",L"dshow",L"-rtbufsize",L"8M",L"-thread_queue_size",L"4",L"-i",L"audio="+s.audio,
        L"-map",L"0:v:0",L"-map",L"1:a:0",L"-c:a",L"aac",L"-b:a",L"96k"});
    else args.push_back(L"-an");
    args.insert(args.end(),{L"-vf",L"scale="+n(w)+L":"+n(h)+L":flags=fast_bilinear",
        L"-threads",n(s.threads),L"-c:v",s.codec==0?L"mpeg4":s.codec==1?L"mjpeg":L"h264_mf",
        L"-pix_fmt",s.codec==1?L"yuvj420p":s.codec>=2?L"nv12":L"yuv420p",L"-fps_mode",L"vfr"});
    if(s.codec==1) args.insert(args.end(),{L"-q:v",n(s.quality)});
    else args.insert(args.end(),{L"-b:v",n(s.bitrate)+L"k"});
    if(s.codec==3) args.insert(args.end(),{L"-hw_encoding",L"1"});
    if (trial) args.insert(args.end(), {L"-progress", progress_, L"-stats_period", L"0.5"});
    if (trial || s.limitSeconds) {
        const int remaining = trial ? 10000 : s.limitSeconds * 1000 - offsetMs_;
        if (remaining <= 0) return false;
        args.insert(args.end(), {L"-t", n(remaining / 1000) + L"." + n(1000 + remaining % 1000).substr(1)});
    }
    constexpr wchar_t fragmented[] = L"+frag_keyframe+empty_moov+default_base_moof";
    args.insert(args.end(), {L"-g", n(s.fps * 2)});
    if (split) {
        std::wstring pattern;
        for (const auto ch : stem) {
            pattern += ch;
            if (ch == L'%') pattern += ch;
        }
        pattern += L"-part-%04d" + extension;
        args.insert(args.end(), {L"-f", L"segment", L"-segment_format", format,
            L"-segment_format_options", std::wstring(L"movflags=") + fragmented,
            L"-segment_time", n(s.segmentSeconds ? s.segmentSeconds : 1000000),
            L"-segment_start_number", n(nextPart_),
            L"-reset_timestamps", L"1", L"-segment_list", phase + L".parts", L"-segment_list_type", L"csv", pattern});
    } else args.insert(args.end(), {L"-movflags", fragmented, L"-f", format, temporary_});
    std::wstring command;
    for(const auto& arg:args) { if(!command.empty()) command+=L' '; command+=Quote(arg); }
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    HANDLE read=nullptr;
    if(!CreatePipe(&read,&input_,&sa,0)) return false;
    SetHandleInformation(input_,HANDLE_FLAG_INHERIT,0);
    HANDLE log=CreateFileW(log_.c_str(),GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    STARTUPINFOW si{};
    si.cb=sizeof(si);
    si.dwFlags=STARTF_USESTDHANDLES;
    si.hStdInput=read;
    si.hStdOutput=si.hStdError=log;
    PROCESS_INFORMATION pi{};
    job_=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool ready=job_ && SetInformationJobObject(job_,JobObjectExtendedLimitInformation,&limits,sizeof(limits));
    const bool created=ready && log!=INVALID_HANDLE_VALUE && CreateProcessW(encoder.c_str(),command.data(),
        nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED|BELOW_NORMAL_PRIORITY_CLASS,nullptr,nullptr,&si,&pi);
    if(log!=INVALID_HANDLE_VALUE) CloseHandle(log);
    CloseHandle(read);
    if(created) {
        if(AssignProcessToJobObject(job_,pi.hProcess) && ResumeThread(pi.hThread)!=DWORD(-1)) process_=pi.hProcess;
        else { TerminateProcess(pi.hProcess,1); CloseHandle(pi.hProcess); }
        CloseHandle(pi.hThread);
    }
    if (process_) {
        phaseMarkers_ = markers_.size();
        startedAt_ = GetTickCount64();
        stoppedAt_ = 0;
        return true;
    }
    CloseHandle(input_); input_=nullptr;
    if(job_) CloseHandle(job_);
    job_=nullptr;
    DeleteFileW(log_.c_str());
    return false;
}
bool Recorder::finished() const { return active() && WaitForSingleObject(process_,0)==WAIT_OBJECT_0; }
void Recorder::requestStop() {
    if (!input_) return;
    stoppedAt_ = std::max<ULONGLONG>(1, GetTickCount64());
    DWORD written=0;
    WriteFile(input_,"q\n",2,&written,nullptr);
    CloseHandle(input_);
    input_=nullptr;
}
bool Recorder::requestPause() {
    if (!pausable_ || !active() || stopping() || finished()) return false;
    pauseRequested_ = true;
    requestStop();
    return true;
}

bool Recorder::resume(std::wstring& error) {
    if (!paused_ || active()) return false;
    if (!startRun(region_, settings_, folder_, error, false, true)) return false;
    paused_ = false;
    resumed_ = true;
    return true;
}

void Recorder::requestFinish() {
    pauseRequested_ = false;
    if (paused_) paused_ = false;
    requestStop();
}

bool Recorder::stopIfLowSpace(std::uint64_t available) {
    if (!active() || trial_ || stopping() || finished() || available >= diskReserve_) return false;
    lowSpace_ = true;
    requestStop();
    return true;
}

bool Recorder::mark() {
    if (!active() || stopping() || finished() || markers_.size() >= 1024) return false;
    markers_.push_back(offsetMs_ + GetTickCount64() - startedAt_);
    return true;
}

bool Recorder::writeMarkers(const std::wstring& destination) const {
    if (markers_.empty()) return true;
    const auto markerFile = destination + L".markers.txt";
    const auto temporary = markerFile + L".tmp";
    const auto file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::string text;
    for (std::size_t i = 0; i < markers_.size(); ++i) {
        const auto ms = markers_[i];
        char row[80]{};
        std::snprintf(row, sizeof(row), "%02llu:%02llu:%02llu.%03llu  #%zu\r\n",
            ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000, i + 1);
        text += row;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), DWORD(text.size()), &written, nullptr) && written == text.size();
    CloseHandle(file);
    const bool published = ok && MoveFileExW(temporary.c_str(), markerFile.c_str(),
                                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!published) DeleteFileW(temporary.c_str());
    return published;
}

RecordingResult Recorder::finishParts(DWORD status) {
    const auto parts = RecordingParts(firstPart_, pausable_);
    RecordingResult result;
    result.partCount = parts.size();
    result.lowSpace = lowSpace_;
    result.saved = !parts.empty();
    if (result.saved) {
        result.file = parts.front().path;
        const bool hasMoreTime = !settings_.limitSeconds || parts.back().endMs < settings_.limitSeconds * 1000;
        if (parts.back().endMs > offsetMs_) {
            for (std::size_t i = phaseMarkers_; i < markers_.size(); ++i)
                markers_[i] = std::min(markers_[i], ULONGLONG(parts.back().endMs - 1));
        }
        if (pauseRequested_ && !status && hasMoreTime && parts.back().endMs > offsetMs_) {
            const auto& last = parts.back();
            const auto number = last.path.rfind(L"-part-") + 6;
            nextPart_ = 1 + static_cast<int>(std::wcstol(last.path.c_str() + number, nullptr, 10));
            offsetMs_ = last.endMs;
            result.markerError = !writeMarkers(result.file);
            paused_ = true;
        } else if (pausable_ && !paused_ && !resumed_ && nextPart_ == 1 && !splitSeconds_ && parts.size() == 1 && !status) {
            const auto stem = RecordingSessionStem(firstPart_);
            const auto path = stem + firstPart_.substr(firstPart_.rfind(L'.'));
            if (MoveFileExW(result.file.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW((stem + L".parts").c_str());
                result.file = path;
                result.partCount = 0;
            }
        }
        if (!paused_) result.markerError = !writeMarkers(result.file);
    }
    pauseRequested_ = false;
    if (result.saved && !status) DeleteFileW(log_.c_str());
    else result.details = log_;
    if (!paused_) firstPart_.clear();
    return result;
}

RecordingResult Recorder::complete(bool shuttingDown) {
    if (!active()) {
        if (paused_ && !shuttingDown) return {};
        if (paused_ || (!firstPart_.empty() && nextPart_ > 1)) {
            paused_ = false;
            return finishParts(0);
        }
        return {};
    }
    if (shuttingDown) {
        requestFinish();
        WaitForSingleObject(process_, 8000);
    }
    if (stoppedAt_ && GetTickCount64() - stoppedAt_ >= 8000 && !finished()) {
        TerminateJobObject(job_, 1);
        if (shuttingDown) WaitForSingleObject(process_, 1000);
    }
    if (!finished()) return {};

    DWORD status = 1;
    GetExitCodeProcess(process_, &status);
    if (input_) CloseHandle(input_);
    CloseHandle(process_);
    CloseHandle(job_);
    input_ = process_ = job_ = nullptr;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (trial_) {
        RecordingResult result;
        result.width = width_;
        result.height = height_;
        const auto end = stoppedAt_ ? stoppedAt_ : GetTickCount64();
        result.measuredMs = static_cast<int>(std::clamp<ULONGLONG>(end - startedAt_, 1, 10000));
        if (FILE* file = _wfopen(progress_.c_str(), L"rb")) {
            char row[80]{};
            for (int i = 0; i < 8192 && std::fgets(row, sizeof(row), file); ++i) {
                int value = 0;
                if (std::sscanf(row, "frame=%d", &value) == 1) result.frames = std::max(0, value);
                if (std::sscanf(row, "drop_frames=%d", &value) == 1) result.dropped = std::max(0, value);
            }
            std::fclose(file);
        }
        result.saved = !status && result.frames > 0;
        DeleteFileW(progress_.c_str());
        DeleteFileW(temporary_.c_str());
        DeleteFileW(log_.c_str());
        return result;
    }
    if (!firstPart_.empty()) return finishParts(status);
    const bool hasData = GetFileAttributesExW(temporary_.c_str(), GetFileExInfoStandard, &data) &&
                         (data.nFileSizeHigh || data.nFileSizeLow > 256);
    if (!status && hasData && MoveFileExW(temporary_.c_str(), destination_.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(log_.c_str());
        RecordingResult result{destination_, {}, true, !writeMarkers(destination_)};
        result.lowSpace = lowSpace_;
        return result;
    }

    std::wstring partial;
    if (hasData) {
        const auto recovered = destination_.substr(0, destination_.find_last_of(L'.')) +
                               L".partial" + destination_.substr(destination_.find_last_of(L'.'));
        partial = MoveFileExW(temporary_.c_str(), recovered.c_str(), MOVEFILE_WRITE_THROUGH)
            ? recovered : temporary_;
    } else DeleteFileW(temporary_.c_str());
    RecordingResult result{partial, log_, false};
    result.lowSpace = lowSpace_;
    return result;
}

Recorder::~Recorder() {
    complete(true);
    if (input_) CloseHandle(input_);
    if (job_) CloseHandle(job_);
    if (process_) CloseHandle(process_);
}

namespace {
bool RunVideoTask(const std::wstring& encoder, const std::vector<std::wstring>& args,
                  const std::atomic<bool>& cancelled, ULONGLONG timeoutMs = 0) {
    if (cancelled) return false;
    const auto began = GetTickCount64();
    std::wstring command;
    for (const auto& arg : args) {
        if (!command.empty()) command += L' ';
        command += Quote(arg);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool ready = job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    bool saved = false;
    if (ready && CreateProcessW(encoder.c_str(), command.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &startup, &process)) {
        if (AssignProcessToJobObject(job, process.hProcess) && ResumeThread(process.hThread) != DWORD(-1)) {
            DWORD status;
            do { status = WaitForSingleObject(process.hProcess, 100); }
            while (status == WAIT_TIMEOUT && !cancelled && (!timeoutMs || GetTickCount64() - began < timeoutMs));
            if (status == WAIT_OBJECT_0) {
                DWORD code = 1;
                GetExitCodeProcess(process.hProcess, &code);
                saved = !code && !cancelled;
            }
        }
        if (WaitForSingleObject(process.hProcess, 0) != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 1);
            WaitForSingleObject(process.hProcess, 1500);
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    if (job) CloseHandle(job);
    return saved;
}

std::wstring VideoWorkDirectory(const std::wstring& parent) {
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return {};
    wchar_t id[40]{};
    if (!StringFromGUID2(guid, id, int(std::size(id)))) return {};
    auto path = JoinPath(parent, std::wstring(L".vyriz-video-") + id);
    return CreateDirectoryW(path.c_str(), nullptr) ? path : std::wstring{};
}

bool WriteJoinList(const std::wstring& path, const std::vector<std::wstring>& parts) {
    std::wstring text = L"ffconcat version 1.0\n";
    for (const auto& part : parts) {
        // FFmpeg concat lists use single quotes and backslash escapes outside quotes.
        if (part.find_first_of(L"\r\n") != part.npos) return false;
        text += L"file 'file:";
        for (const wchar_t character : part) {
            if (character == L'\'') text += L"'\\''";
            else text += character == L'\\' ? L'/' : character;
        }
        text += L"'\n";
    }
    const auto length = static_cast<int>(text.size());
    const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) return false;
    std::string bytes(size, '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), length, bytes.data(), size, nullptr, nullptr) != size)
        return false;
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(size), &written, nullptr) &&
        written == static_cast<DWORD>(size);
    CloseHandle(file);
    return ok;
}

std::wstring SecondsText(int milliseconds) {
    return std::to_wstring(milliseconds / 1000) + L"." + std::to_wstring(1000 + milliseconds % 1000).substr(1);
}
}

bool TrimVideoFile(const std::wstring& source, const std::wstring& destination, int startMs, int endMs,
                   bool streamCopy, const std::atomic<bool>& cancelled) {
    const auto encoder = RecorderExecutable();
    if (encoder.empty() || GetFileAttributesW(encoder.c_str()) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES || cancelled) return false;
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) return false;
    wchar_t id[40]{};
    StringFromGUID2(guid, id, 40);
    const auto temporary = destination + L"." + std::wstring(id + 1, 8) + L".trimming";
    std::vector<std::wstring> args{encoder, L"-hide_banner", L"-loglevel", L"error", L"-nostdin",
        L"-n", L"-abort_on", L"empty_output", L"-protocol_whitelist", L"file", L"-threads", L"1"};
    if (streamCopy && startMs) args.insert(args.end(), {L"-ss", SecondsText(startMs)});
    args.insert(args.end(), {L"-f", L"mov", L"-i", source});
    if (!streamCopy && startMs) args.insert(args.end(), {L"-ss", SecondsText(startMs)});
    if (endMs > startMs) args.insert(args.end(), {L"-t", SecondsText(endMs - startMs)});
    args.insert(args.end(), {L"-map", L"0:v:0", L"-map", L"0:a?", L"-map_metadata", L"-1"});
    if (streamCopy) args.insert(args.end(), {L"-c", L"copy", L"-avoid_negative_ts", L"make_zero"});
    else args.insert(args.end(), {L"-c:v", L"mpeg4", L"-q:v", L"3", L"-pix_fmt", L"yuv420p",
                                 L"-threads", L"1", L"-c:a", L"aac", L"-b:a", L"96k"});
    const auto dot = destination.find_last_of(L'.');
    const bool mov = dot != destination.npos && !_wcsicmp(destination.c_str() + dot, L".mov");
    args.insert(args.end(), {L"-f", mov ? L"mov" : L"mp4", temporary});
    const bool saved = RunVideoTask(encoder, args, cancelled) &&
        MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH);
    if (!saved) DeleteFileW(temporary.c_str());
    return saved;
}

bool JoinRecordingParts(const std::vector<std::wstring>& sources, const std::wstring& destination,
                        const std::atomic<bool>& cancelled) {
    if (sources.size() < 2 || cancelled || GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const auto stem = RecordingSessionStem(sources.front());
    if (stem.empty() || CompletedRecordingParts(sources.front()) != sources) return false;
    const auto dot = destination.rfind(L'.');
    const auto extension = sources.front().substr(sources.front().rfind(L'.'));
    if (dot == destination.npos || _wcsicmp(destination.c_str() + dot, extension.c_str())) return false;
    const auto separator = destination.find_last_of(L"\\/");
    if (separator == destination.npos) return false;
    const auto workspace = VideoWorkDirectory(destination.substr(0, separator + 1));
    if (workspace.empty()) return false;
    const auto list = JoinPath(workspace, L"session.ffconcat");
    const auto video = JoinPath(workspace, L"output" + extension);
    const auto encoder = RecorderExecutable();
    const std::vector<std::wstring> args{encoder, L"-hide_banner", L"-loglevel", L"error", L"-nostdin", L"-n",
        L"-abort_on", L"empty_output", L"-protocol_whitelist", L"file", L"-safe", L"0", L"-auto_convert", L"0",
        L"-f", L"concat", L"-i", list, L"-map", L"0:v:0", L"-map", L"0:a?", L"-c", L"copy",
        L"-avoid_negative_ts", L"make_zero", L"-f", _wcsicmp(extension.c_str(), L".mov") ? L"mp4" : L"mov", video};
    const bool saved = !encoder.empty() && WriteJoinList(list, sources) && RunVideoTask(encoder, args, cancelled) &&
        MoveFileExW(video.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH);
    DeleteFileW(list.c_str());
    DeleteFileW(video.c_str());
    RemoveDirectoryW(workspace.c_str());
    return saved;
}

Image ReadRecordingFrame(const std::wstring& source, int positionMs, std::size_t budget,
                         const std::atomic<bool>& cancelled) {
    if (cancelled || positionMs < 0 || !budget) return {};
    wchar_t temporary[MAX_PATH]{};
    const DWORD size = GetTempPathW(DWORD(std::size(temporary)), temporary);
    if (!size || size >= std::size(temporary)) return {};
    const auto encoder = RecorderExecutable();
    if (encoder.empty()) return {};
    const auto workspace = VideoWorkDirectory(temporary);
    if (workspace.empty()) return {};
    const auto frame = JoinPath(workspace, L"frame.bmp");
    const std::vector<std::wstring> args{encoder, L"-hide_banner", L"-loglevel", L"error", L"-nostdin", L"-n",
        L"-abort_on", L"empty_output", L"-protocol_whitelist", L"file", L"-threads", L"1",
        L"-max_pixels", std::to_wstring(std::clamp<std::size_t>(budget / 4, 1, INT_MAX)),
        L"-ss", SecondsText(positionMs), L"-f", L"mov", L"-i", source, L"-map", L"0:v:0",
        L"-an", L"-frames:v", L"1", L"-threads", L"1", L"-c:v", L"bmp", L"-f", L"image2", L"-update", L"1", frame};
    Image result;
    if (RunVideoTask(encoder, args, cancelled)) {
        auto loaded = LoadPictureWithin(frame.c_str(), budget, true);
        if (!loaded.scaled) result = std::move(loaded.image);
    }
    DeleteFileW(frame.c_str());
    RemoveDirectoryW(workspace.c_str());
    return result;
}


int ParseVideoTime(const std::wstring& text, int blank) {
    const auto first = text.find_first_not_of(L" \t");
    if (first == text.npos) return blank;
    const auto value = text.substr(first, text.find_last_not_of(L" \t") - first + 1);
    const auto dot = value.find_first_of(L".,");
    const auto integral = value.substr(0, dot);
    const auto fraction = dot == value.npos ? std::wstring{} : value.substr(dot + 1);
    if ((integral.empty() && fraction.empty()) || integral.size() > 7 || fraction.size() > 3 ||
        integral.find_first_not_of(L"0123456789") != integral.npos ||
        fraction.find_first_not_of(L"0123456789") != fraction.npos) return -1;
    const long seconds = integral.empty() ? 0 : std::wcstol(integral.c_str(), nullptr, 10);
    if (seconds > 1000000) return -1;
    const auto padded = fraction + std::wstring(3 - fraction.size(), L'0');
    return int(seconds * 1000 + std::wcstol(padded.c_str(), nullptr, 10));
}

int MicrophonePeak(const std::wstring& path) {
    FILE* file = _wfopen(path.c_str(), L"rb");
    if (!file) return -1;
    char header[12]{};
    int peak = -1;
    if (std::fread(header, 1, sizeof(header), file) == sizeof(header) &&
        !std::memcmp(header, "RIFF", 4) && !std::memcmp(header + 8, "WAVE", 4)) {
        char chunk[8]{};
        bool pcm = false;
        for (int i = 0; i < 16 && std::fread(chunk, 1, sizeof(chunk), file) == sizeof(chunk); ++i) {
            std::uint32_t size = 0;
            std::memcpy(&size, chunk + 4, sizeof(size));
            if (!std::memcmp(chunk, "data", 4) && pcm) {
                std::int16_t samples[1024]{};
                std::uint32_t remaining = size ? std::min<std::uint32_t>(size / 2, 64000) : 64000;
                while (remaining) {
                    const auto count = std::fread(samples, sizeof(samples[0]),
                                                  std::min<std::size_t>(remaining, std::size(samples)), file);
                    if (!count) break;
                    remaining -= static_cast<std::uint32_t>(count);
                    for (std::size_t sample = 0; sample < count; ++sample)
                        peak = std::max(peak, std::abs(int(samples[sample])));
                }
                break;
            }
            if (size > 65536) break;
            if (!std::memcmp(chunk, "fmt ", 4) && size >= 16) {
                std::uint16_t format[8]{};
                if (std::fread(format, 1, sizeof(format), file) != sizeof(format)) break;
                pcm = format[0] == 1 && format[1] == 1 && format[7] == 16;
                size -= sizeof(format);
            }
            if (std::fseek(file, long(size + (size & 1)), SEEK_CUR)) break;
        }
    }
    std::fclose(file);
    return peak < 0 ? -1 : (peak * 100 + 16384) / 32768;
}

namespace {
struct MicrophoneTest {
    const Appearance& appearance;
    const std::wstring& device;
    std::wstring file;
    DialogTheme theme;
    std::atomic<bool> cancelled{false};
    HANDLE thread = nullptr;
    bool saved = false;

    static unsigned __stdcall sample(void* data) {
        auto& test = *static_cast<MicrophoneTest*>(data);
        const auto encoder = RecorderExecutable();
        if (encoder.empty()) return 0;
        const std::vector<std::wstring> args{encoder, L"-hide_banner", L"-loglevel", L"error", L"-nostdin", L"-n",
            L"-f", L"dshow", L"-rtbufsize", L"2M", L"-i", L"audio=" + test.device, L"-t", L"3", L"-vn",
            L"-c:a", L"pcm_s16le", L"-ac", L"1", L"-ar", L"16000", L"-f", L"wav", test.file};
        test.saved = RunVideoTask(encoder, args, test.cancelled, 12000);
        return 0;
    }

    void join() {
        if (!thread) return;
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
        thread = nullptr;
    }

    void begin(HWND window) {
        if (thread) return;
        PlaySoundW(nullptr, nullptr, 0);
        DeleteFileW(file.c_str());
        saved = false;
        cancelled = false;
        SendDlgItemMessageW(window, IDC_MIC_LEVEL, PBM_SETPOS, 0, 0);
        EnableWindow(GetDlgItem(window, IDC_MIC_PLAY), FALSE);
        EnableWindow(GetDlgItem(window, IDC_MIC_RETRY), FALSE);
        SetDlgItemTextW(window, IDC_MIC_STATUS, Tr(L"Speak into the microphone for three seconds…"));
        thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, sample, this, 0, nullptr));
        if (thread && SetTimer(window, 1, 150, nullptr)) return;
        cancelled = true;
        join();
        SetDlgItemTextW(window, IDC_MIC_STATUS, Tr(L"Could not start the microphone test."));
        EnableWindow(GetDlgItem(window, IDC_MIC_RETRY), TRUE);
    }

    void update(HWND window) {
        if (!thread) return;
        // WAV sizes are finalized on close. A partial data chunk can still provide a peak reading.
        const int peak = MicrophonePeak(file);
        if (peak >= 0) SendDlgItemMessageW(window, IDC_MIC_LEVEL, PBM_SETPOS, peak, 0);
        if (WaitForSingleObject(thread, 0) != WAIT_OBJECT_0) return;
        join();
        KillTimer(window, 1);
        EnableWindow(GetDlgItem(window, IDC_MIC_RETRY), TRUE);
        const int finalPeak = saved ? MicrophonePeak(file) : -1;
        const auto message = finalPeak < 0 ? std::wstring(Tr(L"Could not capture a sample from this input."))
            : std::wstring(Tr(L"Peak signal")) + L"  " + std::to_wstring(finalPeak) + L"%";
        SetDlgItemTextW(window, IDC_MIC_STATUS, message.c_str());
        if (finalPeak >= 0) SendDlgItemMessageW(window, IDC_MIC_LEVEL, PBM_SETPOS, finalPeak, 0);
        EnableWindow(GetDlgItem(window, IDC_MIC_PLAY), finalPeak >= 0);
    }
};

INT_PTR CALLBACK MicrophoneProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* test = reinterpret_cast<MicrophoneTest*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        test = reinterpret_cast<MicrophoneTest*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Microphone test"));
        SetDlgItemTextW(window, IDC_MIC_RETRY, Tr(L"Try again"));
        SetDlgItemTextW(window, IDC_MIC_PLAY, Tr(L"Play sample"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Close"));
        test->theme.apply(window, test->appearance);
        test->begin(window);
        return TRUE;
    }
    if (!test) return FALSE;
    if (message == WM_TIMER && wparam == 1) { test->update(window); return TRUE; }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_DESTROY) {
        test->cancelled = true;
        test->join();
        PlaySoundW(nullptr, nullptr, 0);
        return FALSE;
    }
    if (message == WM_COMMAND && LOWORD(wparam) == IDC_MIC_RETRY) { test->begin(window); return TRUE; }
    if (message == WM_COMMAND && LOWORD(wparam) == IDC_MIC_PLAY) {
        if (test->saved && !PlaySoundW(test->file.c_str(), nullptr, SND_ASYNC | SND_FILENAME | SND_NODEFAULT))
            SetDlgItemTextW(window, IDC_MIC_STATUS, Tr(L"Could not play the microphone sample."));
        return TRUE;
    }
    return test->theme.handle(window, message, wparam, lparam);
}
}

void ShowMicrophoneCheck(HWND owner, const Appearance& appearance, const std::wstring& preferred) {
    const auto devices = AudioDevices();
    if (devices.empty()) {
        MessageBoxW(owner, Tr(L"No microphone input was found."), Tr(L"Microphone test"), MB_OK | MB_ICONINFORMATION);
        return;
    }
    const auto selection = std::find(devices.begin(), devices.end(), preferred);
    std::vector<InputField> fields{{L"Audio input",
        std::to_wstring(selection == devices.end() ? 0 : int(selection - devices.begin())), devices}};
    if (!EditFields(owner, appearance, L"Test microphone…", fields)) return;
    wchar_t temporary[MAX_PATH]{};
    const DWORD size = GetTempPathW(DWORD(std::size(temporary)), temporary);
    if (!size || size >= std::size(temporary)) return;
    auto workspace = VideoWorkDirectory(temporary);
    if (workspace.empty()) {
        MessageBoxW(owner, Tr(L"Could not start the microphone test."), Tr(L"Microphone test"), MB_OK | MB_ICONWARNING);
        return;
    }
    const auto device = FieldNumber(fields.front().value, 0, int(devices.size() - 1), 0);
    MicrophoneTest test{appearance, devices[device], JoinPath(workspace, L"sample.wav"), {}, false, nullptr, false};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_MIC_CHECK), owner, MicrophoneProc,
                    reinterpret_cast<LPARAM>(&test));
    DeleteFileW(test.file.c_str());
    RemoveDirectoryW(workspace.c_str());
}
