#include "video_history.h"
#include "i18n.h"
#include "image.h"
#include "resource.h"
#include "recording.h"

#include <propkey.h>
#include <shobjidl.h>
#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <set>

namespace {
constexpr std::size_t HistoryLimit = 100;

struct Video {
    std::wstring path;
    FILETIME modified;
    std::uint64_t bytes;
};

bool VideoFile(const std::wstring& name) {
    const auto dot = name.rfind(L'.');
    return dot != name.npos && (!_wcsicmp(name.c_str() + dot, L".mp4") || !_wcsicmp(name.c_str() + dot, L".mov"));
}

struct RecordingSession {
    std::wstring name;
    std::vector<Video> parts;
    FILETIME modified{};
    bool split = false;
};

std::vector<RecordingSession> CollectVideos(const std::vector<std::wstring>& folders,
                                            const std::vector<std::wstring>& known) {
    std::vector<RecordingSession> matches;
    std::set<std::wstring> seen;
    const auto newer = [](const RecordingSession& a, const RecordingSession& b) {
        return CompareFileTime(&a.modified, &b.modified) > 0;
    };
    const auto add = [&](const std::wstring& path) {
        if (!VideoFile(path)) return;
        const auto stem = RecordingSessionStem(path);
        const bool split = !stem.empty();
        // Keep different containers separate if similarly named files are imported.
        auto key = split ? stem + path.substr(path.rfind(L'.')) : path;
        CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
        if (!seen.insert(std::move(key)).second) return;
        const auto selected = split ? stem : path;
        RecordingSession row{selected.substr(selected.find_last_of(L"\\/") + 1), {}, {}, split};
        const auto paths = split ? CompletedRecordingParts(path) : std::vector<std::wstring>{path};
        for (const auto& part : paths) {
            WIN32_FILE_ATTRIBUTE_DATA attributes{};
            if (!GetFileAttributesExW(part.c_str(), GetFileExInfoStandard, &attributes) ||
                (attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            const auto bytes = (std::uint64_t(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
            row.parts.push_back({part, attributes.ftLastWriteTime, bytes});
            if (CompareFileTime(&attributes.ftLastWriteTime, &row.modified) > 0) row.modified = attributes.ftLastWriteTime;
        }
        if (row.parts.empty() || (matches.size() == HistoryLimit && !newer(row, matches.back()))) return;
        matches.insert(std::lower_bound(matches.begin(), matches.end(), row, newer), std::move(row));
        if (matches.size() > HistoryLimit) matches.pop_back();
    };
    for (const auto& path : known) add(path);
    for (const auto& folder : folders) {
        if (folder.empty()) continue;
        WIN32_FIND_DATAW info{};
        const auto find = FindFirstFileW(JoinPath(folder, L"Vyriz_*").c_str(), &info);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = info.cFileName;
            if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && name.find(L".partial.") == name.npos)
                add(JoinPath(folder, name));
        } while (FindNextFileW(find, &info));
        FindClose(find);
    }
    return matches;
}

std::wstring RecordingDate(FILETIME time) {
    FILETIME local{};
    SYSTEMTIME readable{};
    if (!FileTimeToLocalFileTime(&time, &local) || !FileTimeToSystemTime(&local, &readable)) return {};
    wchar_t label[40]{};
    std::swprintf(label, std::size(label), L"%04u-%02u-%02u %02u:%02u",
        readable.wYear, readable.wMonth, readable.wDay, readable.wHour, readable.wMinute);
    return label;
}

std::wstring VideoDetails(const Video& video) {
    IShellItem2* item = nullptr;
    ULONGLONG duration = 0;
    ULONG width = 0, height = 0;
    if (SUCCEEDED(SHCreateItemFromParsingName(video.path.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
        item->GetUInt64(PKEY_Media_Duration, &duration);
        item->GetUInt32(PKEY_Video_FrameWidth, &width);
        item->GetUInt32(PKEY_Video_FrameHeight, &height);
        item->Release();
    }
    const auto ms = duration / 10000;
    wchar_t age[64]{};
    std::swprintf(age, std::size(age), L"%llu:%02llu:%02llu", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60);
    const auto dimensions = width && height ? std::to_wstring(width) + L" × " + std::to_wstring(height) : Tr(L"Unavailable");
    return std::wstring(Tr(L"Duration")) + L"  " + (duration ? age : Tr(L"Unavailable")) +
           L"    ·    " + Tr(L"Resolution") + L"  " + dimensions + L"    ·    " + Tr(L"File size") +
           L"  " + std::to_wstring(video.bytes) + L" " + Tr(L"bytes");
}

struct Dialog {
    const Appearance& appearance;
    const std::vector<RecordingSession>& videos;
    bool canTrim;
    DialogTheme theme;
    VideoHistorySelection selected;

    const RecordingSession* session(HWND window) const {
        const auto row = SendDlgItemMessageW(window, IDC_VIDEO_HISTORY_LIST, LB_GETCURSEL, 0, 0);
        return row >= 0 && std::size_t(row) < videos.size() ? &videos[row] : nullptr;
    }

    const Video* current(HWND window) const {
        const auto record = session(window);
        const auto part = SendDlgItemMessageW(window, IDC_VIDEO_HISTORY_PART, CB_GETCURSEL, 0, 0);
        return record && part >= 0 && std::size_t(part) < record->parts.size() ? &record->parts[part] : nullptr;
    }

    void refreshParts(HWND window) const {
        const auto record = session(window);
        const auto combo = GetDlgItem(window, IDC_VIDEO_HISTORY_PART);
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        const bool split = record && record->split;
        ShowWindow(combo, split ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(window, IDC_VIDEO_HISTORY_PART_LABEL), split ? SW_SHOW : SW_HIDE);
        if (record) {
            for (const auto& part : record->parts) {
                const auto filename = part.path.substr(part.path.find_last_of(L"\\/") + 1);
                SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(filename.c_str()));
            }
            SendMessageW(combo, CB_SETCURSEL, 0, 0);
        }
        refresh(window);
    }

    void refresh(HWND window) const {
        const auto video = current(window);
        EnableWindow(GetDlgItem(window, IDC_VIDEO_HISTORY_OPEN), video != nullptr);
        EnableWindow(GetDlgItem(window, IDC_VIDEO_HISTORY_REVEAL), video != nullptr);
        EnableWindow(GetDlgItem(window, IDC_VIDEO_HISTORY_TRIM), video && canTrim);
        SetDlgItemTextW(window, IDC_VIDEO_HISTORY_DETAILS,
            video ? VideoDetails(*video).c_str() : Tr(L"No recordings found."));
        SetDlgItemTextW(window, IDC_VIDEO_HISTORY_PATH, video ? video->path.c_str() : L"");
    }
};

INT_PTR CALLBACK VideoHistoryProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& dialog = *reinterpret_cast<Dialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Recording history"));
        SetDlgItemTextW(window, IDC_VIDEO_HISTORY_OPEN, Tr(L"Open"));
        SetDlgItemTextW(window, IDC_VIDEO_HISTORY_REVEAL, Tr(L"Show in Explorer"));
        SetDlgItemTextW(window, IDC_VIDEO_HISTORY_TRIM, Tr(L"Trim recording…"));
        SetDlgItemTextW(window, IDC_VIDEO_HISTORY_PART_LABEL, Tr(L"Recording part"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Close"));
        for (const auto& video : dialog.videos) {
            auto label = RecordingDate(video.modified) + L"    ·    " + video.name;
            if (video.split) label += L"    ·    " + std::wstring(Tr(L"Parts")) + L"  " + std::to_wstring(video.parts.size());
            SendDlgItemMessageW(window, IDC_VIDEO_HISTORY_LIST, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (!dialog.videos.empty()) SendDlgItemMessageW(window, IDC_VIDEO_HISTORY_LIST, LB_SETCURSEL, 0, 0);
        dialog.theme.apply(window, dialog.appearance, true);
        dialog.refreshParts(window);
        return TRUE;
    }
    const auto dialog = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!dialog) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const auto id = LOWORD(wparam);
        if (id == IDC_VIDEO_HISTORY_LIST && HIWORD(wparam) == LBN_SELCHANGE) dialog->refreshParts(window);
        else if (id == IDC_VIDEO_HISTORY_PART && HIWORD(wparam) == CBN_SELCHANGE) dialog->refresh(window);
        else if (const auto video = dialog->current(window)) {
            if (id == IDC_VIDEO_HISTORY_OPEN || (id == IDC_VIDEO_HISTORY_LIST && HIWORD(wparam) == LBN_DBLCLK))
                dialog->selected.action = VideoHistoryAction::Open;
            else if (id == IDC_VIDEO_HISTORY_REVEAL) dialog->selected.action = VideoHistoryAction::Reveal;
            else if (id == IDC_VIDEO_HISTORY_TRIM && dialog->canTrim) dialog->selected.action = VideoHistoryAction::Trim;
            if (dialog->selected.action != VideoHistoryAction::None) {
                dialog->selected.path = video->path;
                EndDialog(window, IDOK);
            }
        }
        return TRUE;
    }
    return dialog->theme.handle(window, message, wparam, lparam);
}
}

VideoHistorySelection ShowVideoHistory(HWND owner, const Appearance& appearance,
    const std::vector<std::wstring>& folders, const std::vector<std::wstring>& known, bool canTrim) {
    const auto videos = CollectVideos(folders, known);
    Dialog dialog{appearance, videos, canTrim, {}, {}};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_VIDEO_HISTORY), owner, VideoHistoryProc,
                    reinterpret_cast<LPARAM>(&dialog));
    return std::move(dialog.selected);
}
