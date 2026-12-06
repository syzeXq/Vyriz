#include "video_preview.h"
#include "form.h"
#include "i18n.h"
#include "options.h"
#include "recording.h"
#include "resource.h"

#include <algorithm>
#include <cstring>
#include <mfplay.h>
#include <process.h>

namespace {
constexpr UINT_PTR DecodeTimer = 1;

std::wstring ReadTime(HWND window) {
    wchar_t value[32]{};
    GetDlgItemTextW(window, IDC_FRAME_TIME, value, int(std::size(value)));
    return value;
}

std::wstring FormatTime(int value) {
    return std::to_wstring(value / 1000) + L"." + std::to_wstring(1000 + value % 1000).substr(1);
}

class Playback final : public IMFPMediaPlayerCallback {
public:
    explicit Playback(HWND window) : window_(window) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** value) override {
        *value = nullptr;
        if (id != __uuidof(IUnknown) && id != __uuidof(IMFPMediaPlayerCallback)) return E_NOINTERFACE;
        *value = static_cast<IMFPMediaPlayerCallback*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto remaining = --refs_;
        if (!remaining) delete this;
        return remaining;
    }

    void close() {
        window_ = nullptr;
        if (player_) {
            player_->Shutdown();
            player_->Release();
            player_ = nullptr;
        }
    }

    bool play(const std::wstring& source, int milliseconds) {
        if (!player_ && !initialize()) return false;
        playing_ = true;
        ready_ = false;
        time_ = milliseconds;
        if (FAILED(player_->CreateMediaItemFromURL(source.c_str(), FALSE, ++request_, nullptr))) {
            playing_ = false;
            return false;
        }
        return true;
    }

    bool showing() const { return playing_; }

    void stop() {
        ++request_;
        playing_ = false;
        ready_ = false;
        if (player_) player_->ClearMediaItem();
    }

    void restorePreview(bool error) {
        stop();
        if (!window_) return;
        ShowWindow(GetDlgItem(window_, IDC_FRAME_PLAYBACK), SW_HIDE);
        ShowWindow(GetDlgItem(window_, IDC_FRAME_PREVIEW), SW_SHOW);
        SetDlgItemTextW(window_, IDC_FRAME_PLAY, Tr(L"Play from time"));
        SetDlgItemTextW(window_, IDC_FRAME_STATUS, error ? Tr(L"Windows could not play this video. You can still preview and export a frame.") : L"");
    }

    void STDMETHODCALLTYPE OnMediaPlayerEvent(MFP_EVENT_HEADER* event) override {
        // MFPlay delivers events on the thread that created the player.
        if (!window_ || !playing_) return;
        if (event->eEventType == MFP_EVENT_TYPE_MEDIAITEM_CREATED) {
            const auto* created = MFP_GET_MEDIAITEM_CREATED_EVENT(event);
            if (created->dwUserData != request_) return;
            if (FAILED(event->hrEvent) || !created->pMediaItem || FAILED(player_->SetMediaItem(created->pMediaItem)))
                restorePreview(true);
        } else if (event->eEventType == MFP_EVENT_TYPE_MEDIAITEM_SET) {
            DWORD_PTR id = 0;
            const auto* set = MFP_GET_MEDIAITEM_SET_EVENT(event);
            if (!set->pMediaItem || FAILED(set->pMediaItem->GetUserData(&id)) || id != request_) return;
            ready_ = true;
            const GUID hundredNanoseconds{};
            PROPVARIANT position{};
            position.vt = VT_I8;
            position.hVal.QuadPart = LONGLONG(time_) * 10000;
            if (FAILED(event->hrEvent) || (time_ && FAILED(player_->SetPosition(hundredNanoseconds, &position))) ||
                (!time_ && FAILED(player_->Play()))) restorePreview(true);
        } else if (event->eEventType == MFP_EVENT_TYPE_POSITION_SET && ready_) {
            if (FAILED(event->hrEvent) || FAILED(player_->Play())) restorePreview(true);
        } else if (event->eEventType == MFP_EVENT_TYPE_PLAYBACK_ENDED && ready_) {
            restorePreview(false);
        } else if (event->eEventType == MFP_EVENT_TYPE_ERROR) {
            restorePreview(true);
        }
    }

private:
    bool initialize() {
        static const auto api = LoadLibraryExW(L"mfplay.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto raw = api ? GetProcAddress(api, "MFPCreateMediaPlayer") : nullptr;
        if (!raw) return false;
        decltype(&MFPCreateMediaPlayer) create{};
        static_assert(sizeof(create) == sizeof(raw));
        std::memcpy(&create, &raw, sizeof(create));
        return SUCCEEDED(create(nullptr, FALSE, MFP_OPTION_NONE, this,
                                GetDlgItem(window_, IDC_FRAME_PLAYBACK), &player_)) && player_;
    }

    ~Playback() = default;
    HWND window_;
    DWORD_PTR request_ = 0;
    IMFPMediaPlayer* player_ = nullptr;
    std::atomic<ULONG> refs_{1};
    int time_ = 0;
    bool playing_ = false, ready_ = false;
};

struct Preview {
    const Appearance& appearance;
    const std::wstring& source;
    std::size_t budget;
    int position;
    DialogTheme theme;
    HWND window = nullptr;
    Playback* playback = nullptr;
    HANDLE worker = nullptr;
    std::atomic<bool> cancelled{false};
    Image decoded, frame;
    VideoFrameSelection result;

    static unsigned __stdcall Decode(void* payload) {
        auto& preview = *static_cast<Preview*>(payload);
        preview.decoded = ReadRecordingFrame(preview.source, preview.position, preview.budget, preview.cancelled);
        return 0;
    }

    void actions() const {
        const bool canExport = !worker && bool(frame);
        for (int item : {IDC_FRAME_SAVE, IDC_FRAME_COPY, IDC_FRAME_EDIT}) EnableWindow(GetDlgItem(window, item), canExport);
        for (int item : {IDC_FRAME_DECODE, IDC_FRAME_TIME, IDC_FRAME_PLAY}) EnableWindow(GetDlgItem(window, item), !worker);
    }

    void run() {
        if (worker) return;
        const int time = ParseVideoTime(ReadTime(window), -1);
        if (time < 0) {
            SetDlgItemTextW(window, IDC_FRAME_STATUS, Tr(L"Enter a time in seconds, such as 12.500."));
            return;
        }
        if (playback->showing()) playback->restorePreview(false);
        frame = {};
        position = time;
        worker = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Decode, this, 0, nullptr));
        if (worker && !SetTimer(window, DecodeTimer, 80, nullptr)) {
            cancelled = true;
            WaitForSingleObject(worker, INFINITE);
            CloseHandle(worker);
            worker = nullptr;
            cancelled = false;
            decoded = {};
        }
        SetDlgItemTextW(window, IDC_FRAME_STATUS, Tr(worker ? L"Reading the video frame…" : L"Could not start the file operation."));
        actions();
        InvalidateRect(GetDlgItem(window, IDC_FRAME_PREVIEW), nullptr, FALSE);
    }

    void finish() {
        if (!worker || WaitForSingleObject(worker, 0) != WAIT_OBJECT_0) return;
        KillTimer(window, DecodeTimer);
        CloseHandle(worker);
        worker = nullptr;
        frame = std::move(decoded);
        SetDlgItemTextW(window, IDC_FRAME_STATUS,
            frame ? FormatTime(position).c_str() : Tr(L"No frame at this time, or the frame exceeds the memory limit."));
        actions();
        InvalidateRect(GetDlgItem(window, IDC_FRAME_PREVIEW), nullptr, FALSE);
    }

    void draw(const DRAWITEMSTRUCT& item) const {
        const auto rc = item.rcItem;
        FillRect(item.hDC, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        if (!frame) return;
        double fit = std::min({1.0, double(Width(rc)) / frame.width, double(Height(rc)) / frame.height});
        const int width = std::max(1, int(frame.width * fit)), height = std::max(1, int(frame.height * fit));
        const int x = rc.left + (Width(rc) - width) / 2, y = rc.top + (Height(rc) - height) / 2;
        SetStretchBltMode(item.hDC, HALFTONE);
        StretchBlt(item.hDC, x, y, width, height, frame.dc, 0, 0, frame.width, frame.height, SRCCOPY);
    }
};

INT_PTR CALLBACK PreviewProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<Preview*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        state = reinterpret_cast<Preview*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        state->window = window;
        state->playback = new Playback(window);
        SetWindowTextW(window, Tr(L"Video frame"));
        for (const auto& [id, label] : {std::pair<int, const wchar_t*>{IDC_FRAME_LABEL, L"Time in seconds"},
            {IDC_FRAME_DECODE, L"Preview frame"}, {IDC_FRAME_PLAY, L"Play from time"}, {IDC_FRAME_SAVE, L"Save PNG…"},
            {IDC_FRAME_COPY, L"Copy image"}, {IDC_FRAME_EDIT, L"Open in editor"}, {IDCANCEL, L"Close"}})
            SetDlgItemTextW(window, id, Tr(label));
        SetDlgItemTextW(window, IDC_FRAME_TIME, FormatTime(state->position).c_str());
        SendDlgItemMessageW(window, IDC_FRAME_TIME, EM_SETLIMITTEXT, 12, 0);
        state->theme.apply(window, state->appearance, true);
        state->run();
        return TRUE;
    }
    if (!state) return FALSE;
    if (message == WM_DRAWITEM && wparam == IDC_FRAME_PREVIEW) {
        state->draw(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam));
        return TRUE;
    }
    if (message == WM_TIMER && wparam == DecodeTimer) { state->finish(); return TRUE; }
    if (message == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
    if (message == WM_DESTROY) {
        state->cancelled = true;
        if (state->worker) {
            WaitForSingleObject(state->worker, INFINITE);
            CloseHandle(state->worker);
        }
        state->playback->close();
        state->playback->Release();
        return FALSE;
    }
    if (message == WM_COMMAND) {
        const int id = LOWORD(wparam);
        if (id == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
        if (state->worker) return TRUE;
        if (id == IDC_FRAME_DECODE || id == IDOK) { state->run(); return TRUE; }
        if (id == IDC_FRAME_PLAY) {
            if (state->playback->showing()) state->playback->restorePreview(false);
            else {
                const int time = ParseVideoTime(ReadTime(window), -1);
                if (time < 0) SetDlgItemTextW(window, IDC_FRAME_STATUS, Tr(L"Enter a time in seconds, such as 12.500."));
                else if (state->playback->play(state->source, time)) {
                    ShowWindow(GetDlgItem(window, IDC_FRAME_PREVIEW), SW_HIDE);
                    ShowWindow(GetDlgItem(window, IDC_FRAME_PLAYBACK), SW_SHOW);
                    SetDlgItemTextW(window, IDC_FRAME_PLAY, Tr(L"Stop playback"));
                    SetDlgItemTextW(window, IDC_FRAME_STATUS, L"");
                } else state->playback->restorePreview(true);
            }
            return TRUE;
        }
        if (id == IDC_FRAME_TIME && HIWORD(wparam) == EN_CHANGE && state->frame &&
            ParseVideoTime(ReadTime(window), -1) != state->position) {
            state->frame = {};
            state->actions();
            InvalidateRect(GetDlgItem(window, IDC_FRAME_PREVIEW), nullptr, FALSE);
            return TRUE;
        }
        if ((id == IDC_FRAME_SAVE || id == IDC_FRAME_COPY || id == IDC_FRAME_EDIT) && state->frame) {
            if (id == IDC_FRAME_SAVE) {
                state->result.destination = PickPath(window, true, L"PNG (*.png)\0*.png\0", L"png");
                if (state->result.destination.empty()) return TRUE;
                const auto dot = state->result.destination.rfind(L'.');
                if (dot == state->result.destination.npos || _wcsicmp(state->result.destination.c_str() + dot, L".png")) {
                    SetDlgItemTextW(window, IDC_FRAME_STATUS, Tr(L"Choose a .png filename."));
                    return TRUE;
                }
            }
            state->result.action = id == IDC_FRAME_SAVE ? VideoFrameAction::Save :
                id == IDC_FRAME_COPY ? VideoFrameAction::Copy : VideoFrameAction::Edit;
            state->result.frame = std::move(state->frame);
            EndDialog(window, IDOK);
            return TRUE;
        }
    }
    return state->theme.handle(window, message, wparam, lparam);
}
}

VideoFrameSelection PreviewVideoFrame(HWND owner, const Appearance& appearance, const std::wstring& source,
                                     int initialMs, std::size_t budget) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Preview state{appearance, source, budget, initialMs, {}, nullptr, nullptr, nullptr, false, {}, {}, {}};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_VIDEO_FRAME), owner, PreviewProc,
                    reinterpret_cast<LPARAM>(&state));
    if (SUCCEEDED(com)) CoUninitialize();
    return std::move(state.result);
}
