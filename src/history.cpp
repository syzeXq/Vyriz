#include "history.h"
#include "image.h"
#include "i18n.h"
#include "resource.h"

#include <algorithm>
#include <memory>
#include <process.h>
#include <set>

namespace {
constexpr std::size_t HistoryLimit = 1500, SavedLimit = 256, FavoriteLimit = 128;
constexpr DWORD IndexBytes = 1024 * 1024;
constexpr UINT_PTR ScanTimer = 1, PreviewTimer = 2;

int ComparePath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
}

auto FindPath(std::vector<std::wstring>& paths, const std::wstring& target) {
    return std::find_if(paths.begin(), paths.end(), [&](const auto& path) {
        return ComparePath(path, target) == CSTR_EQUAL;
    });
}

bool IsImageFile(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == name.npos) return false;
    const auto tail = name.c_str() + dot;
    return !_wcsicmp(tail, L".png") || !_wcsicmp(tail, L".jpg") || !_wcsicmp(tail, L".jpeg") ||
           !_wcsicmp(tail, L".bmp") || !_wcsicmp(tail, L".tif") || !_wcsicmp(tail, L".tiff");
}

bool CaptureAttributes(const std::wstring& path, FILETIME& time) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    time = info.ftLastWriteTime;
    return true;
}

bool Newer(const CaptureEntry& a, const CaptureEntry& b) {
    const auto date = CompareFileTime(&a.time, &b.time);
    return date ? date > 0 : ComparePath(a.path, b.path) == CSTR_LESS_THAN;
}

std::wstring DateLabel(FILETIME time) {
    SYSTEMTIME value{};
    FILETIME local{};
    wchar_t text[32]{};
    if (FileTimeToLocalFileTime(&time, &local) && FileTimeToSystemTime(&local, &value))
        swprintf(text, std::size(text), L"%04u-%02u-%02u %02u:%02u", value.wYear, value.wMonth, value.wDay,
                 value.wHour, value.wMinute);
    return text;
}

std::wstring Fold(std::wstring value) {
    if (!value.empty()) CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
}

void LimitPathList(std::vector<std::wstring>& paths, const std::wstring& path, std::size_t limit) {
    if (path.empty() || path.size() > 1024 || path.find_first_of(L"\r\n\t") != path.npos) return;
    const auto found = FindPath(paths, path);
    if (found != paths.end()) paths.erase(found);
    paths.insert(paths.begin(), path);
    if (paths.size() > limit) paths.pop_back();
}
} // namespace

std::vector<CaptureEntry> CollectCaptureFiles(const std::vector<std::wstring>& folders,
    const std::vector<std::wstring>& known, std::size_t limit, const std::atomic<bool>* cancelled) {
    std::set<CaptureEntry, decltype(&Newer)> newest(&Newer);
    const auto stopped = [&] { return cancelled && cancelled->load(); };
    const auto add = [&](std::wstring path, FILETIME time) {
        newest.insert({std::move(path), time});
        if (newest.size() > limit) newest.erase(std::prev(newest.end()));
    };
    for (const auto& path : known) {
        if (stopped()) return {};
        FILETIME time{};
        if (CaptureAttributes(path, time)) add(path, time);
    }
    const auto scan = [&](const auto& walk, const std::wstring& folder, unsigned depth) -> void {
        if (stopped()) return;
        WIN32_FIND_DATAW data{};
        const HANDLE found = FindFirstFileW(JoinPath(folder, L"*").c_str(), &data);
        if (found == INVALID_HANDLE_VALUE) return;
        do {
            if (stopped()) break;
            if (data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring name = data.cFileName;
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (depth == 2) continue;
                if (name.size() == (depth ? 2u : 4u) &&
                    std::all_of(name.begin(), name.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; }) &&
                    (!depth || (name >= L"01" && name <= L"12"))) walk(walk, JoinPath(folder, name), depth + 1);
            } else if (depth != 1 && IsImageFile(name)) add(JoinPath(folder, name), data.ftLastWriteTime);
        } while (FindNextFileW(found, &data));
        FindClose(found);
    };
    for (const auto& folder : folders)
        if (!folder.empty()) scan(scan, folder, 0);
    return {newest.begin(), newest.end()};
}

void HistoryIndex::setPath(std::wstring path) { path_ = std::move(path); }

void HistoryIndex::load() {
    if (loaded_) return;
    loaded_ = true;
    if (path_.empty()) return;
    const HANDLE file = CreateFileW(path_.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const DWORD size = GetFileSize(file, nullptr);
    std::wstring data;
    if (size >= sizeof(wchar_t) && size <= IndexBytes && size % sizeof(wchar_t) == 0) {
        data.resize(size / sizeof(wchar_t));
        DWORD got = 0;
        if (!ReadFile(file, data.data(), size, &got, nullptr) || got != size) data.clear();
    }
    CloseHandle(file);
    if (data.empty() || data.front() != L'\ufeff') return;
    for (std::size_t start = 1; start < data.size();) {
        auto end = data.find(L'\n', start);
        if (end == data.npos) end = data.size();
        if (end > start + 2 && end <= start + 1026 && data[start + 1] == L'\t') {
            auto path = data.substr(start + 2, end - start - 2);
            if (path.find_first_of(L"\r\t") == path.npos && path.find(L'\0') == path.npos) {
                if (data[start] == L'F' && favorites_.size() < FavoriteLimit) favorites_.push_back(std::move(path));
                else if (data[start] == L'R' && saved_.size() < SavedLimit) saved_.push_back(std::move(path));
            }
        }
        start = end + 1;
    }
}

void HistoryIndex::remember(const std::wstring& capture) {
    if (path_.empty()) return;
    load();
    LimitPathList(saved_, capture, SavedLimit);
    dirty_ = true;
}

bool HistoryIndex::flush() {
    if (!dirty_) return true;
    if (path_.empty()) return false;
    std::wstring data = L"\ufeff";
    for (const auto& path : favorites_) data += L"F\t" + path + L"\n";
    for (const auto& path : saved_) data += L"R\t" + path + L"\n";
    const auto temporary = path_ + L".tmp";
    const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const auto bytes = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    DWORD wrote = 0;
    const bool written = WriteFile(file, data.data(), bytes, &wrote, nullptr) && wrote == bytes;
    CloseHandle(file);
    if (!written || !MoveFileExW(temporary.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    dirty_ = false;
    return true;
}

const std::vector<std::wstring>& HistoryIndex::saved() { load(); return saved_; }
const std::vector<std::wstring>& HistoryIndex::favorites() { load(); return favorites_; }

bool HistoryIndex::isFavorite(const std::wstring& capture) {
    load();
    return FindPath(favorites_, capture) != favorites_.end();
}

bool HistoryIndex::toggleFavorite(const std::wstring& capture) {
    load();
    const auto previous = favorites_;
    const auto found = FindPath(favorites_, capture);
    if (found != favorites_.end()) favorites_.erase(found);
    else {
        if (favorites_.size() >= FavoriteLimit || capture.size() > 1024) return false;
        LimitPathList(favorites_, capture, FavoriteLimit);
    }
    const bool wasDirty = dirty_;
    dirty_ = true;
    if (flush()) return true;
    favorites_ = previous;
    dirty_ = wasDirty;
    return false;
}

namespace {
struct Scan {
    std::atomic<bool> done{false}, cancelled{false};
    std::vector<std::wstring> folders, known, pins;
    std::vector<CaptureEntry> entries;
};

unsigned __stdcall ScanThread(void* data) {
    std::unique_ptr<std::shared_ptr<Scan>> payload(static_cast<std::shared_ptr<Scan>*>(data));
    auto& scan = **payload;
    scan.entries = CollectCaptureFiles(scan.folders, scan.known, HistoryLimit, &scan.cancelled);
    for (const auto& path : scan.pins) {
        if (scan.cancelled) break;
        if (std::any_of(scan.entries.begin(), scan.entries.end(), [&](const auto& item) {
            return ComparePath(item.path, path) == CSTR_EQUAL;
        })) continue;
        FILETIME time{};
        if (CaptureAttributes(path, time)) scan.entries.push_back({path, time});
    }
    std::sort(scan.entries.begin(), scan.entries.end(), Newer);
    scan.done = true;
    return 0;
}

struct HistoryDialog {
    const Appearance& appearance;
    HistoryIndex& index;
    DialogTheme theme;
    std::shared_ptr<Scan> scan;
    HistorySelection result;
    Image preview;
    std::vector<std::wstring> rows, search;
    bool scanFailed = false;

    const CaptureEntry* current(HWND window) const {
        const auto row = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETCURSEL, 0, 0);
        if (row == LB_ERR) return nullptr;
        const auto entry = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETITEMDATA, row, 0);
        return entry >= 0 && static_cast<std::size_t>(entry) < scan->entries.size() ? &scan->entries[entry] : nullptr;
    }

    void selection(HWND window) {
        const auto* entry = current(window);
        for (const int button : {IDOK, IDC_HISTORY_COPY, IDC_HISTORY_REVEAL, IDC_HISTORY_PIN})
            EnableWindow(GetDlgItem(window, button), entry != nullptr);
        SetDlgItemTextW(window, IDC_HISTORY_PATH, entry ? entry->path.c_str() : L"");
        SetDlgItemTextW(window, IDC_HISTORY_PIN,
                        Tr(entry && index.isFavorite(entry->path) ? L"Remove from favorites" : L"Add to favorites"));
        preview = {};
        auto panel = GetDlgItem(window, IDC_HISTORY_PREVIEW);
        InvalidateRect(panel, nullptr, FALSE);
        KillTimer(window, PreviewTimer);
        if (entry) SetTimer(window, PreviewTimer, 140, nullptr);
    }

    void fill(HWND window, const std::wstring& preserve = {}) {
        const auto list = GetDlgItem(window, IDC_HISTORY_LIST);
        wchar_t query[256]{};
        GetDlgItemTextW(window, IDC_HISTORY_SEARCH, query, std::size(query));
        const auto needle = Fold(query);
        const bool pinsOnly = IsDlgButtonChecked(window, IDC_HISTORY_ONLY) == BST_CHECKED;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        int selected = 0;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (!needle.empty() && search[i].find(needle) == search[i].npos) continue;
            const auto& path = scan->entries[i].path;
            const bool pin = index.isFavorite(path);
            if (pinsOnly && !pin) continue;
            const auto title = pin ? L"★  " + rows[i] : rows[i];
            const auto row = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
            if (row < 0) continue;
            SendMessageW(list, LB_SETITEMDATA, row, i);
            if (!preserve.empty() && ComparePath(path, preserve) == CSTR_EQUAL) selected = static_cast<int>(row);
        }
        const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
        if (count > 0) SendMessageW(list, LB_SETCURSEL, selected, 0);
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
        std::wstring status = Tr(L"No matching captures");
        if (scanFailed) status = Tr(L"Could not read capture history.");
        else if (!scan->done) status = Tr(L"Reading capture history…");
        else if (count > 0) status = std::to_wstring(count) + L" / " + std::to_wstring(scan->entries.size());
        SetDlgItemTextW(window, IDC_HISTORY_STATUS, status.c_str());
        selection(window);
    }

    void indexRows(HWND window) {
        for (const auto& entry : scan->entries) {
            const auto name = entry.path.substr(entry.path.find_last_of(L"\\/") + 1);
            const auto date = DateLabel(entry.time);
            rows.push_back(date + L"  ·  " + name);
            search.push_back(Fold(entry.path + L" " + date));
        }
        fill(window);
    }
};

INT_PTR CALLBACK HistoryProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& state = *reinterpret_cast<HistoryDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Capture history"));
        for (const auto& [id, label] : {std::pair{IDC_HISTORY_LABEL, L"Search by name, path or date"},
             {IDC_HISTORY_ONLY, L"Favorites only"}, {IDOK, L"Open in editor"}, {IDCANCEL, L"Close"},
             {IDC_HISTORY_COPY, L"Copy image"}, {IDC_HISTORY_REVEAL, L"Show in Explorer"}})
            SetDlgItemTextW(window, id, Tr(label));
        SendDlgItemMessageW(window, IDC_HISTORY_SEARCH, EM_SETLIMITTEXT, 255, 0);
        state.theme.apply(window, state.appearance);
        state.fill(window);
        SetTimer(window, ScanTimer, 60, nullptr);
        return TRUE;
    }
    auto* state = reinterpret_cast<HistoryDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!state) return FALSE;
    if (message == WM_TIMER) {
        if (wparam == ScanTimer && state->scan->done) {
            KillTimer(window, ScanTimer);
            state->indexRows(window);
        } else if (wparam == PreviewTimer) {
            KillTimer(window, PreviewTimer);
            const auto* entry = state->current(window);
            if (entry) state->preview = LoadThumbnail(entry->path.c_str());
            InvalidateRect(GetDlgItem(window, IDC_HISTORY_PREVIEW), nullptr, FALSE);
        }
        return TRUE;
    }
    if (message == WM_DRAWITEM && wparam == IDC_HISTORY_PREVIEW) {
        const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
        FillRect(item.hDC, &item.rcItem, state->theme.brush() ? state->theme.brush() : GetSysColorBrush(COLOR_WINDOW));
        const auto& image = state->preview;
        if (image) {
            const auto box = item.rcItem;
            const auto scale = std::min(Width(box) / double(image.width), Height(box) / double(image.height));
            const int width = std::max(1, int(image.width * scale)), height = std::max(1, int(image.height * scale));
            SetStretchBltMode(item.hDC, HALFTONE);
            StretchBlt(item.hDC, box.left + (Width(box) - width) / 2, box.top + (Height(box) - height) / 2,
                       width, height, image.dc, 0, 0, image.width, image.height, SRCCOPY);
        }
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const auto id = LOWORD(wparam);
        if ((id == IDC_HISTORY_SEARCH && HIWORD(wparam) == EN_CHANGE) || id == IDC_HISTORY_ONLY) {
            state->fill(window);
            return TRUE;
        }
        if (id == IDC_HISTORY_LIST && HIWORD(wparam) == LBN_SELCHANGE) {
            state->selection(window);
            return TRUE;
        }
        if (id == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
        const auto* entry = state->current(window);
        if (!entry) return FALSE;
        if (id == IDC_HISTORY_PIN) {
            if (state->index.toggleFavorite(entry->path)) state->fill(window, entry->path);
            else MessageBoxW(window, Tr(L"Could not change favorites. The list can hold up to 128 captures."),
                             L"Vyriz", MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        const bool open = id == IDOK || (id == IDC_HISTORY_LIST && HIWORD(wparam) == LBN_DBLCLK);
        if (open || id == IDC_HISTORY_COPY || id == IDC_HISTORY_REVEAL) {
            state->result = {open ? HistoryAction::Open : id == IDC_HISTORY_COPY ? HistoryAction::Copy : HistoryAction::Reveal,
                             entry->path};
            EndDialog(window, IDOK);
            return TRUE;
        }
    }
    if (message == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
    return state->theme.handle(window, message, wparam, lparam);
}
} // namespace

HistorySelection ShowCaptureHistory(HWND owner, const Appearance& appearance, HistoryIndex& index,
    std::vector<std::wstring> folders, std::vector<std::wstring> recent) {
    auto scan = std::make_shared<Scan>();
    scan->folders = std::move(folders);
    scan->known = std::move(recent);
    const auto& saved = index.saved();
    scan->known.insert(scan->known.end(), saved.begin(), saved.end());
    scan->pins = index.favorites();
    auto* payload = new std::shared_ptr<Scan>(scan);
    const HANDLE thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, ScanThread, payload, 0, nullptr));
    HistoryDialog state{appearance, index, {}, scan, {}, {}, {}, {}, !thread};
    if (thread) CloseHandle(thread);
    else { delete payload; scan->done = true; }
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_HISTORY), owner, HistoryProc,
                    reinterpret_cast<LPARAM>(&state));
    scan->cancelled = true;
    return std::move(state.result);
}
