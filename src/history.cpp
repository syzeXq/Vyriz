#include "history.h"
#include "image.h"
#include "i18n.h"
#include "resource.h"
#include "ocr.h"

#include <algorithm>
#include <memory>
#include <process.h>
#include <set>

namespace {
constexpr std::size_t HistoryLimit = 1500, SavedLimit = 256, FavoriteLimit = 128;
constexpr std::size_t ApplicationLimit = 1200;
constexpr DWORD IndexBytes = 4 * 1024 * 1024;
constexpr UINT_PTR ScanTimer = 1, PreviewTimer = 2;

int ComparePath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
}

auto FindPath(std::vector<std::wstring>& paths, const std::wstring& target) {
    return std::find_if(paths.begin(), paths.end(), [&](const auto& path) {
        return ComparePath(path, target) == CSTR_EQUAL;
    });
}

std::wstring ApplicationKey(std::wstring path) {
    if (!path.empty()) CharLowerBuffW(path.data(), DWORD(path.size()));
    return path;
}

bool IsImageFile(const std::wstring& name) {
    const auto dot = name.find_last_of(L'.');
    if (dot == name.npos) return false;
    const auto tail = name.c_str() + dot;
    return !_wcsicmp(tail, L".png") || !_wcsicmp(tail, L".jpg") || !_wcsicmp(tail, L".jpeg") ||
           !_wcsicmp(tail, L".bmp") || !_wcsicmp(tail, L".tif") || !_wcsicmp(tail, L".tiff");
}

bool Newer(const CaptureEntry& a, const CaptureEntry& b) {
    const auto date = CompareFileTime(&a.stamp.modified, &b.stamp.modified);
    return date ? date > 0 : ComparePath(a.path, b.path) == CSTR_LESS_THAN;
}

std::uint64_t FileTicks(FILETIME time) {
    return (std::uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

std::pair<std::uint64_t, std::uint64_t> LocalPeriod(int filter) {
    if (filter <= 0) return {};
    SYSTEMTIME today{};
    GetLocalTime(&today);
    today.wHour = today.wMinute = today.wSecond = today.wMilliseconds = 0;
    FILETIME midnight{};
    if (!SystemTimeToFileTime(&today, &midnight)) return {};
    constexpr std::uint64_t day = 86400ULL * 10000000;
    const auto end = FileTicks(midnight) + day;
    const auto days = filter == 1 ? 1 : filter == 2 ? 7 : 30;
    return {end - days * day, end};
}

bool InPeriod(FILETIME time, const std::pair<std::uint64_t, std::uint64_t>& period) {
    if (!period.second) return true;
    FILETIME local{};
    return FileTimeToLocalFileTime(&time, &local) && FileTicks(local) >= period.first && FileTicks(local) < period.second;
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
    const auto add = [&](std::wstring path, CaptureStamp stamp) {
        newest.insert({std::move(path), stamp});
        if (newest.size() > limit) newest.erase(std::prev(newest.end()));
    };
    for (const auto& path : known) {
        if (stopped()) return {};
        CaptureStamp stamp;
        if (ReadCapture(path, stamp)) add(path, stamp);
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
            } else if (depth != 1 && IsImageFile(name)) add(JoinPath(folder, name), {data.ftLastWriteTime, data.ftCreationTime,
                (std::uint64_t(data.nFileSizeHigh) << 32) | data.nFileSizeLow});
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
        if (end > start + 2 && end <= start + 1160 && data[start + 1] == L'\t') {
            auto path = data.substr(start + 2, end - start - 2);
            if (data[start] == L'A' && applications_.size() < ApplicationLimit) {
                const auto tab = path.find(L'\t');
                if (tab > 0 && tab <= 128 && path.size() > tab + 1 && path.size() - tab <= 1025 &&
                    path.find(L'\r') == path.npos && path.find(L'\0') == path.npos &&
                    path.find(L'\t', tab + 1) == path.npos) {
                    auto key = ApplicationKey(path.substr(tab + 1));
                    if (applications_.emplace(key, path.substr(0, tab)).second)
                        applicationOrder_.push_back(std::move(key));
                }
            } else if (path.size() <= 1024 && path.find_first_of(L"\r\t") == path.npos && path.find(L'\0') == path.npos) {
                if (data[start] == L'F' && favorites_.size() < FavoriteLimit) favorites_.push_back(std::move(path));
                else if (data[start] == L'R' && saved_.size() < SavedLimit) saved_.push_back(std::move(path));
            }
        }
        start = end + 1;
    }
}

void HistoryIndex::remember(const std::wstring& capture, const std::wstring& app) {
    if (path_.empty()) return;
    load();
    LimitPathList(saved_, capture, SavedLimit);
    if (!capture.empty() && capture.size() <= 1024 && capture.find_first_of(L"\r\n\t") == capture.npos &&
        !app.empty() && app.size() <= 128 && app.find_first_of(L"\r\n\t") == app.npos) {
        auto key = ApplicationKey(capture);
        if (applications_.count(key)) {
            const auto stale = std::find(applicationOrder_.begin(), applicationOrder_.end(), key);
            if (stale != applicationOrder_.end()) applicationOrder_.erase(stale);
        } else if (applications_.size() >= ApplicationLimit) {
            applications_.erase(applicationOrder_.front());
            applicationOrder_.pop_front();
        }
        applications_[key] = app;
        applicationOrder_.push_back(std::move(key));
    }
    dirty_ = true;
}

std::wstring HistoryIndex::application(const std::wstring& capture) {
    load();
    const auto found = applications_.find(ApplicationKey(capture));
    if (found != applications_.end()) return found->second;
    const auto name = capture.substr(capture.find_last_of(L"\\/") + 1);
    const auto dot = name.find_last_of(L'.'), sep = name.find_last_of(L'_');
    constexpr wchar_t alphabet[] = L"abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    if (dot != name.npos && sep != name.npos && sep > 0 && dot == sep + 9 &&
        name.substr(sep + 1, 8).find_first_not_of(alphabet) == name.npos) return name.substr(0, sep);
    return {};
}

bool HistoryIndex::flush() {
    if (!dirty_) return true;
    if (path_.empty()) return false;
    std::wstring data = L"\ufeff";
    for (const auto& path : favorites_) data += L"F\t" + path + L"\n";
    for (const auto& path : saved_) data += L"R\t" + path + L"\n";
    for (const auto& path : applicationOrder_) data += L"A\t" + applications_.at(path) + L"\t" + path + L"\n";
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
    std::wstring textPath;
    CaptureTextIndex text;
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
        CaptureStamp stamp;
        if (ReadCapture(path, stamp)) scan.entries.push_back({path, stamp});
    }
    std::sort(scan.entries.begin(), scan.entries.end(), Newer);
    if (!scan.cancelled) scan.text.load(std::move(scan.textPath));
    scan.done = true;
    return 0;
}

constexpr int CombineLimit = 16;
constexpr UINT_PTR CombineTimer = 1;

struct CombineTask {
    std::vector<std::wstring> paths;
    int columns = 1;
    std::size_t budget = 0;
    std::atomic<bool> cancelled{false}, done{false};
    Image image;
    const wchar_t* error = nullptr;
};

void BuildCombinedImage(CombineTask& task) {
    std::vector<SIZE> sizes;
    std::vector<LONG> widths(task.columns), heights((task.paths.size() + task.columns - 1) / task.columns);
    std::uint64_t largest = 0;
    for (std::size_t i = 0; i < task.paths.size(); ++i) {
        if (task.cancelled) return;
        const auto size = ReadPictureSize(task.paths[i].c_str());
        if (!size.cx || !size.cy) {
            task.error = L"Could not read one of the selected captures.";
            return;
        }
        sizes.push_back(size);
        auto& width = widths[i % task.columns];
        auto& height = heights[i / task.columns];
        width = std::max(width, size.cx);
        height = std::max(height, size.cy);
        largest = std::max(largest, std::uint64_t(size.cx) * size.cy);
    }
    std::vector<std::int64_t> x(widths.size() + 1), y(heights.size() + 1);
    for (std::size_t i = 0; i < widths.size(); ++i) x[i + 1] = x[i] + widths[i];
    for (std::size_t i = 0; i < heights.size(); ++i) y[i + 1] = y[i] + heights[i];
    const auto pixels = std::uint64_t(x.back()) * y.back();
    if (pixels + largest > task.budget / 4) {
        task.error = L"Combined image exceeds the editor memory limit.";
        return;
    }
    auto canvas = Image::Allocate(static_cast<int>(x.back()), static_cast<int>(y.back()), true);
    if (!canvas) {
        task.error = L"Combined image exceeds the editor memory limit.";
        return;
    }
    std::fill_n(canvas.pixels, pixels, 0x00ffffffu);
    for (std::size_t i = 0; i < task.paths.size(); ++i) {
        if (task.cancelled) return;
        const auto size = sizes[i];
        auto input = LoadPictureWithin(task.paths[i].c_str(), std::size_t(size.cx) * size.cy * 4);
        if (!input.image || input.scaled || input.image.width != size.cx || input.image.height != size.cy) {
            task.error = L"Could not read one of the selected captures.";
            return;
        }
        auto* destination = canvas.pixels + y[i / task.columns] * canvas.width + x[i % task.columns];
        for (int row = 0; row < size.cy; ++row)
            std::copy_n(input.image.pixels + std::size_t(row) * size.cx, size.cx,
                        destination + std::size_t(row) * canvas.width);
    }
    task.image = std::move(canvas);
}

unsigned __stdcall CombineThread(void* data) {
    std::unique_ptr<std::shared_ptr<CombineTask>> payload(static_cast<std::shared_ptr<CombineTask>*>(data));
    auto& task = **payload;
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(initialized)) {
        BuildCombinedImage(task);
        CoUninitialize();
    } else task.error = L"Could not read one of the selected captures.";
    task.done.store(true, std::memory_order_release);
    return 0;
}

struct CombineDialog {
    const Appearance& appearance;
    std::vector<std::wstring> paths;
    std::size_t budget;
    DialogTheme theme;
    std::shared_ptr<CombineTask> task;
    Image result;

    void updateOrder(HWND window, int selected) const {
        const auto list = GetDlgItem(window, IDC_COMBINE_ORDER);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        for (const auto& path : paths)
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(path.c_str() + (path.find_last_of(L"\\/") + 1)));
        SendMessageW(list, LB_SETCURSEL, selected, 0);
        updateButtons(window);
    }

    void updateButtons(HWND window) const {
        const auto selected = SendDlgItemMessageW(window, IDC_COMBINE_ORDER, LB_GETCURSEL, 0, 0);
        EnableWindow(GetDlgItem(window, IDC_COMBINE_UP), !task && selected > 0);
        EnableWindow(GetDlgItem(window, IDC_COMBINE_DOWN), !task && selected >= 0 && selected + 1 < int(paths.size()));
    }
};

INT_PTR CALLBACK CombineProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& state = *reinterpret_cast<CombineDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Combine captures"));
        for (const auto& [id, label] : {std::pair{IDC_COMBINE_LABEL, L"Layout"}, {IDC_COMBINE_UP, L"Move up"},
             {IDC_COMBINE_DOWN, L"Move down"}, {IDOK, L"Combine"}, {IDCANCEL, L"Cancel"}})
            SetDlgItemTextW(window, id, Tr(label));
        for (const auto* label : {L"Vertical", L"Horizontal", L"Grid (2 columns)", L"Grid (3 columns)", L"Grid (4 columns)"})
            SendDlgItemMessageW(window, IDC_COMBINE_LAYOUT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(label)));
        SendDlgItemMessageW(window, IDC_COMBINE_LAYOUT, CB_SETCURSEL, 0, 0);
        state.theme.apply(window, state.appearance);
        state.updateOrder(window, 0);
        return TRUE;
    }
    auto* state = reinterpret_cast<CombineDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!state) return FALSE;
    if (message == WM_TIMER && wparam == CombineTimer && state->task && state->task->done.load(std::memory_order_acquire)) {
        KillTimer(window, CombineTimer);
        if (state->task->cancelled) { EndDialog(window, IDCANCEL); return TRUE; }
        if (state->task->image) {
            state->result = std::move(state->task->image);
            EndDialog(window, IDOK);
        } else {
            SetDlgItemTextW(window, IDC_COMBINE_STATUS, Tr(state->task->error ? state->task->error
                                                      : L"Could not read one of the selected captures."));
            state->task.reset();
            for (int id : {IDOK, IDC_COMBINE_ORDER, IDC_COMBINE_LAYOUT}) EnableWindow(GetDlgItem(window, id), TRUE);
            state->updateButtons(window);
        }
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (state->task) {
            state->task->cancelled = true;
            SetDlgItemTextW(window, IDC_COMBINE_STATUS, Tr(L"Cancelling…"));
            EnableWindow(GetDlgItem(window, IDCANCEL), FALSE);
        } else EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND && !state->task) {
        const int id = LOWORD(wparam);
        if (id == IDC_COMBINE_UP || id == IDC_COMBINE_DOWN) {
            const int selected = int(SendDlgItemMessageW(window, IDC_COMBINE_ORDER, LB_GETCURSEL, 0, 0));
            const int target = selected + (id == IDC_COMBINE_UP ? -1 : 1);
            if (selected >= 0 && target >= 0 && target < int(state->paths.size())) {
                std::swap(state->paths[selected], state->paths[target]);
                state->updateOrder(window, target);
            }
            return TRUE;
        }
        if (id == IDC_COMBINE_ORDER && HIWORD(wparam) == LBN_SELCHANGE) state->updateButtons(window);
        if (id == IDOK) {
            const auto layout = SendDlgItemMessageW(window, IDC_COMBINE_LAYOUT, CB_GETCURSEL, 0, 0);
            auto task = std::make_shared<CombineTask>();
            task->paths = state->paths;
            task->budget = state->budget;
            task->columns = layout == 1 ? int(task->paths.size()) : layout >= 2 ? int(layout) : 1;
            task->columns = std::min(task->columns, int(task->paths.size()));
            if (!SetTimer(window, CombineTimer, 60, nullptr)) {
                SetDlgItemTextW(window, IDC_COMBINE_STATUS, Tr(L"Could not start combining captures."));
                return TRUE;
            }
            auto* payload = new std::shared_ptr<CombineTask>(task);
            auto worker = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, CombineThread, payload, 0, nullptr));
            if (!worker) {
                delete payload;
                KillTimer(window, CombineTimer);
                SetDlgItemTextW(window, IDC_COMBINE_STATUS, Tr(L"Could not start combining captures."));
                return TRUE;
            }
            CloseHandle(worker);
            state->task = std::move(task);
            SetDlgItemTextW(window, IDC_COMBINE_STATUS, Tr(L"Combining captures…"));
            for (int control : {IDOK, IDC_COMBINE_ORDER, IDC_COMBINE_LAYOUT})
                EnableWindow(GetDlgItem(window, control), FALSE);
            state->updateButtons(window);
            return TRUE;
        }
    }
    return state->theme.handle(window, message, wparam, lparam);
}

Image CombineCaptures(HWND owner, const Appearance& appearance, std::vector<std::wstring> paths, int memoryMiB) {
    CombineDialog dialog{appearance, std::move(paths), std::size_t(memoryMiB) * 1024 * 1024, {}, {}, {}};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_COMBINE), owner, CombineProc,
                    reinterpret_cast<LPARAM>(&dialog));
    if (dialog.task) dialog.task->cancelled = true;
    return std::move(dialog.result);
}

constexpr UINT_PTR TextTimer = 3;
constexpr int TextBatchLimit = 16;

struct TextBatch {
    std::vector<CaptureEntry> targets;
    std::vector<std::pair<CaptureEntry, std::wstring>> recognized;
    std::wstring language;
    std::size_t budget = 0;
    HANDLE cancel = nullptr;
    std::atomic<unsigned> processed{0};
    std::atomic<bool> done{false};
    DWORD error = ERROR_SUCCESS;
    ~TextBatch() { if (cancel) CloseHandle(cancel); }
};

unsigned __stdcall RunTextBatch(void* data) {
    const std::unique_ptr<std::shared_ptr<TextBatch>> payload(static_cast<std::shared_ptr<TextBatch>*>(data));
    auto& batch = **payload;
    for (const auto& entry : batch.targets) {
        if (WaitForSingleObject(batch.cancel, 0) == WAIT_OBJECT_0) break;
        CaptureStamp before, after;
        if (ReadCapture(entry.path, before) && before == entry.stamp) {
            auto image = LoadPictureWithin(entry.path.c_str(), batch.budget);
            if (image.image) {
                const auto result = RecognizeImage(image.image, batch.cancel, batch.language);
                if (result.status == ERROR_CANCELLED) break;
                if (result.status == ERROR_RESOURCE_LANG_NOT_FOUND) {
                    batch.error = result.status;
                    break;
                }
                if (result.status == ERROR_SUCCESS && ReadCapture(entry.path, after) && after == before)
                    batch.recognized.emplace_back(entry, result.text.substr(0, 2048));
                else if (result.status != ERROR_SUCCESS) batch.error = result.status;
            }
        }
        ++batch.processed;
    }
    batch.done.store(true, std::memory_order_release);
    return 0;
}

struct RecyclePreview {
    const Appearance& appearance;
    const std::vector<CaptureEntry>& entries;
    std::size_t skipped;
    DialogTheme theme;
};

INT_PTR CALLBACK RecyclePreviewProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& state = *reinterpret_cast<RecyclePreview*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Review files for the Recycle Bin"));
        SetDlgItemTextW(window, IDC_RECYCLE_HINT, Tr(L"Only the files listed below will be sent to the Recycle Bin."));
        SetDlgItemTextW(window, IDOK, Tr(L"Move to Recycle Bin"));
        SetDlgItemTextW(window, IDCANCEL, Tr(L"Cancel"));
        std::uint64_t bytes = 0;
        const auto list = GetDlgItem(window, IDC_RECYCLE_LIST);
        const auto dc = GetDC(list);
        const auto font = reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0));
        const auto old = dc && font ? SelectObject(dc, font) : nullptr;
        int width = 0;
        for (const auto& entry : state.entries) {
            bytes += entry.stamp.bytes;
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.path.c_str()));
            SIZE extent{};
            if (dc && GetTextExtentPoint32W(dc, entry.path.c_str(), static_cast<int>(entry.path.size()), &extent))
                width = std::max(width, static_cast<int>(extent.cx));
        }
        if (dc) {
            if (old) SelectObject(dc, old);
            ReleaseDC(list, dc);
        }
        SendMessageW(list, LB_SETHORIZONTALEXTENT, width + 20, 0);
        auto total = std::to_wstring(state.entries.size()) + L" " + Tr(L"files") + L" · " +
            std::to_wstring(bytes / 1024 + (bytes % 1024 != 0)) + L" KiB";
        if (state.skipped)
            total += L" · " + std::to_wstring(state.skipped) + L" " + Tr(L"skipped");
        SetDlgItemTextW(window, IDC_RECYCLE_TOTAL, total.c_str());
        state.theme.apply(window, state.appearance);
        SetFocus(GetDlgItem(window, IDCANCEL));
        return FALSE;
    }
    auto* state = reinterpret_cast<RecyclePreview*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!state) return FALSE;
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wparam) == IDOK || LOWORD(wparam) == IDCANCEL))) {
        EndDialog(window, message == WM_COMMAND ? LOWORD(wparam) : IDCANCEL);
        return TRUE;
    }
    return state->theme.handle(window, message, wparam, lparam);
}

struct HistoryDialog {
    const Appearance& appearance;
    HistoryIndex& index;
    DialogTheme theme;
    std::shared_ptr<Scan> scan;
    HistorySelection result;
    Image preview;
    std::vector<std::wstring> rows, search, apps;
    std::vector<std::wstring> appFilters;
    bool scanFailed = false;
    const HistoryLink& link;
    const HistoryCopy& copy;
    const HistoryCopy& copyLink;
    int memoryMiB;
    std::wstring language;
    std::shared_ptr<TextBatch> batch;
    bool closeAfterOcr = false;

    std::vector<int> selectedRows(HWND window) const {
        const auto count = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELCOUNT, 0, 0);
        if (count <= 0 || static_cast<std::size_t>(count) > HistoryLimit + FavoriteLimit) return {};
        std::vector<int> selected(count);
        if (SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELITEMS, count,
                                reinterpret_cast<LPARAM>(selected.data())) != count) return {};
        return selected;
    }

    const CaptureEntry* entryAt(HWND window, int row) const {
        const auto index = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETITEMDATA, row, 0);
        return index >= 0 && static_cast<std::size_t>(index) < scan->entries.size() ? &scan->entries[index] : nullptr;
    }

    const CaptureEntry* current(HWND window) const {
        int row = 0;
        if (SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELCOUNT, 0, 0) != 1 ||
            SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELITEMS, 1, reinterpret_cast<LPARAM>(&row)) != 1)
            return nullptr;
        return entryAt(window, row);
    }

    void selection(HWND window) {
        const auto* entry = current(window);
        const bool linked = entry && !link(entry->path).empty();
        for (const int button : {IDOK, IDC_HISTORY_COPY, IDC_HISTORY_REVEAL, IDC_HISTORY_PIN})
            EnableWindow(GetDlgItem(window, button), entry != nullptr);
        EnableWindow(GetDlgItem(window, IDC_HISTORY_SHARE), entry && !linked);
        EnableWindow(GetDlgItem(window, IDC_HISTORY_LINK), linked);
        const auto count = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELCOUNT, 0, 0);
        EnableWindow(GetDlgItem(window, IDC_HISTORY_COMBINE), count >= 2 && count <= CombineLimit);
        for (const int button : {IDC_HISTORY_BATCH, IDC_HISTORY_REPORT})
            EnableWindow(GetDlgItem(window, button), count >= 1 && count <= CombineLimit);
        SetDlgItemTextW(window, IDC_HISTORY_SELECT_HINT, Tr(count > CombineLimit
            ? L"Select up to 16 captures." : L"Ctrl or Shift selects multiple captures"));
        SetDlgItemTextW(window, IDC_HISTORY_PATH, entry ? entry->path.c_str() : L"");
        SetDlgItemTextW(window, IDC_HISTORY_PIN,
                        Tr(entry && index.isFavorite(entry->path) ? L"Remove from favorites" : L"Add to favorites"));
        preview = {};
        auto panel = GetDlgItem(window, IDC_HISTORY_PREVIEW);
        InvalidateRect(panel, nullptr, FALSE);
        KillTimer(window, PreviewTimer);
        if (entry && !batch) SetTimer(window, PreviewTimer, 140, nullptr);
        const bool ready = scan->done && !scanFailed && !batch;
        const bool canSelect = ready && count > 0;
        EnableWindow(GetDlgItem(window, IDC_HISTORY_OCR),
                     batch || (canSelect && count <= TextBatchLimit && scan->text.canSave()));
        EnableWindow(GetDlgItem(window, IDC_HISTORY_TRASH), canSelect);
        EnableWindow(GetDlgItem(window, IDC_HISTORY_CLEAN), ready &&
                     SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0) > 0);
        EnableWindow(GetDlgItem(window, IDC_HISTORY_CLEAR_OCR), ready && !scan->text.empty());
    }

    void fill(HWND window, const std::wstring& preserve = {}) {
        const auto list = GetDlgItem(window, IDC_HISTORY_LIST);
        wchar_t query[256]{};
        GetDlgItemTextW(window, IDC_HISTORY_SEARCH, query, std::size(query));
        const auto needle = SearchText(query);
        const auto app = SendDlgItemMessageW(window, IDC_HISTORY_APP, CB_GETCURSEL, 0, 0);
        const auto period = LocalPeriod(int(SendDlgItemMessageW(window, IDC_HISTORY_PERIOD, CB_GETCURSEL, 0, 0)));
        const bool pinsOnly = IsDlgButtonChecked(window, IDC_HISTORY_ONLY) == BST_CHECKED;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        SendMessageW(list, LB_RESETCONTENT, 0, 0);
        int selected = 0;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& entry = scan->entries[i];
            if ((app == 1 && !apps[i].empty()) ||
                (app >= 2 && std::size_t(app - 2) < appFilters.size() && apps[i] != appFilters[app - 2]) ||
                !InPeriod(entry.stamp.modified, period)) continue;
            if (!needle.empty() && search[i].find(needle) == search[i].npos &&
                !scan->text.contains(entry, needle)) continue;
            const auto& path = entry.path;
            const bool pin = index.isFavorite(path);
            if (pinsOnly && !pin) continue;
            const auto title = pin ? L"★  " + rows[i] : rows[i];
            const auto row = SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
            if (row < 0) continue;
            SendMessageW(list, LB_SETITEMDATA, row, i);
            if (!preserve.empty() && ComparePath(path, preserve) == CSTR_EQUAL) selected = static_cast<int>(row);
        }
        const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
        if (count > 0) {
            SendMessageW(list, LB_SETCARETINDEX, selected, 0);
            SendMessageW(list, LB_SETSEL, TRUE, selected);
        }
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
        rows.clear();
        search.clear();
        apps.clear();
        std::map<std::wstring, std::wstring> labels;
        for (const auto& entry : scan->entries) {
            const auto name = entry.path.substr(entry.path.find_last_of(L"\\/") + 1);
            const auto date = DateLabel(entry.stamp.modified);
            rows.push_back(date + L"  ·  " + name);
            const auto app = index.application(entry.path);
            apps.push_back(SearchText(app));
            if (!apps.back().empty()) labels.try_emplace(apps.back(), app);
            search.push_back(SearchText(entry.path + L" " + date + L" " + app));
        }
        const auto control = GetDlgItem(window, IDC_HISTORY_APP);
        const auto row = SendMessageW(control, CB_GETCURSEL, 0, 0);
        const auto previous = row >= 2 && std::size_t(row - 2) < appFilters.size() ? appFilters[row - 2] : std::wstring{};
        appFilters.clear();
        SendMessageW(control, CB_RESETCONTENT, 0, 0);
        for (const auto* label : {L"All applications", L"Unknown application"})
            SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(label)));
        LRESULT selected = row == 1 ? 1 : 0;
        for (const auto& [key, label] : labels) {
            appFilters.push_back(key);
            const auto item = SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
            if (key == previous) selected = item;
        }
        SendMessageW(control, CB_SETCURSEL, selected, 0);
        fill(window);
    }
    void startOcr(HWND window) {
        if (batch) {
            SetEvent(batch->cancel);
            EnableWindow(GetDlgItem(window, IDC_HISTORY_OCR), FALSE);
            SetDlgItemTextW(window, IDC_HISTORY_STATUS, Tr(L"Cancelling…"));
            return;
        }
        if (!scan->done || !scan->text.canSave()) return;
        const auto selected = selectedRows(window);
        if (selected.empty() || selected.size() > TextBatchLimit) return;
        auto task = std::make_shared<TextBatch>();
        for (const auto row : selected)
            if (auto entry = entryAt(window, row)) task->targets.push_back(*entry);
        if (task->targets.empty()) return;
        task->language = language;
        task->budget = std::min<std::size_t>(32, memoryMiB) * 1024 * 1024;
        task->cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!task->cancel || !SetTimer(window, TextTimer, 100, nullptr)) {
            SetDlgItemTextW(window, IDC_HISTORY_STATUS, Tr(L"Could not start text recognition."));
            return;
        }
        auto* payload = new std::shared_ptr<TextBatch>(task);
        const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, RunTextBatch, payload, 0, nullptr));
        if (!thread) {
            delete payload;
            KillTimer(window, TextTimer);
            SetDlgItemTextW(window, IDC_HISTORY_STATUS, Tr(L"Could not start text recognition."));
            return;
        }
        CloseHandle(thread);
        batch = std::move(task);
        for (const int id : {IDC_HISTORY_SEARCH, IDC_HISTORY_ONLY, IDC_HISTORY_APP, IDC_HISTORY_PERIOD, IDC_HISTORY_LIST, IDOK, IDC_HISTORY_COPY,
             IDC_HISTORY_SHARE, IDC_HISTORY_LINK, IDC_HISTORY_REVEAL, IDC_HISTORY_PIN, IDC_HISTORY_BATCH,
             IDC_HISTORY_REPORT, IDC_HISTORY_COMBINE, IDC_HISTORY_TRASH, IDC_HISTORY_CLEAN, IDC_HISTORY_CLEAR_OCR})
            EnableWindow(GetDlgItem(window, id), FALSE);
        KillTimer(window, PreviewTimer);
        preview = {};
        InvalidateRect(GetDlgItem(window, IDC_HISTORY_PREVIEW), nullptr, FALSE);
        SetDlgItemTextW(window, IDC_HISTORY_OCR, Tr(L"Cancel OCR"));
        SetDlgItemTextW(window, IDC_HISTORY_STATUS, Tr(L"Indexing screenshot text…"));
    }

    void pollOcr(HWND window) {
        if (!batch->done.load(std::memory_order_acquire)) {
            if (WaitForSingleObject(batch->cancel, 0) == WAIT_OBJECT_0) return;
            const auto status = std::wstring(Tr(L"Indexing screenshot text…")) + L" " +
                std::to_wstring(batch->processed.load()) + L" / " + std::to_wstring(batch->targets.size());
            SetDlgItemTextW(window, IDC_HISTORY_STATUS, status.c_str());
            return;
        }
        KillTimer(window, TextTimer);
        auto result = std::move(batch);
        for (const auto& [entry, text] : result->recognized) scan->text.remember(entry, text);
        const bool saved = scan->text.flush();
        auto status = std::wstring(Tr(L"Indexed captures")) + L" " + std::to_wstring(result->recognized.size()) +
            L" / " + std::to_wstring(result->targets.size());
        if (!saved) status = Tr(L"Could not save the screenshot text index.");
        else if (result->error == ERROR_RESOURCE_LANG_NOT_FOUND)
            status = Tr(L"Install the Windows OCR language pack for this language.");
        else if (result->error != ERROR_SUCCESS && result->recognized.empty())
            status = Tr(L"Windows OCR failed. Check that an OCR language pack is installed.");
        if (closeAfterOcr && saved) { EndDialog(window, IDCANCEL); return; }
        closeAfterOcr = false;
        for (const int id : {IDC_HISTORY_SEARCH, IDC_HISTORY_ONLY, IDC_HISTORY_APP, IDC_HISTORY_PERIOD, IDC_HISTORY_LIST})
            EnableWindow(GetDlgItem(window, id), TRUE);
        SetDlgItemTextW(window, IDC_HISTORY_OCR, Tr(L"Index text"));
        fill(window);
        SetDlgItemTextW(window, IDC_HISTORY_STATUS, status.c_str());
    }

    void recycle(HWND window, bool visible) {
        if (!scan->done || batch) return;
        auto selected = selectedRows(window);
        if (visible) {
            selected.clear();
            const auto count = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETCOUNT, 0, 0);
            for (int row = 0; row < count; ++row) selected.push_back(row);
        }
        std::vector<CaptureEntry> candidates;
        for (const auto row : selected) {
            const auto* entry = entryAt(window, row);
            CaptureStamp now;
            if (!entry || index.isFavorite(entry->path) || !CanRecycleCapture(entry->path) ||
                !ReadCapture(entry->path, now) || !(now == entry->stamp)) continue;
            if (std::none_of(candidates.begin(), candidates.end(), [&](const auto& item) {
                return ComparePath(item.path, entry->path) == CSTR_EQUAL;
            })) candidates.push_back(*entry);
        }
        if (candidates.empty()) {
            SetDlgItemTextW(window, IDC_HISTORY_STATUS, Tr(L"No eligible captures. Favorites are protected."));
            return;
        }
        RecyclePreview preview{appearance, candidates, selected.size() - candidates.size(), {}};
        if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_RECYCLE_PREVIEW), window,
            RecyclePreviewProc, reinterpret_cast<LPARAM>(&preview)) != IDOK) return;
        const auto removed = RecycleCaptures(window, candidates);
        for (const auto& path : removed) scan->text.forget(path);
        const bool saved = scan->text.flush();
        auto& entries = scan->entries;
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const auto& entry) {
            return std::any_of(removed.begin(), removed.end(), [&](const auto& path) {
                return ComparePath(path, entry.path) == CSTR_EQUAL;
            });
        }), entries.end());
        indexRows(window);
        auto status = std::wstring(Tr(L"Moved to Recycle Bin")) + L" " + std::to_wstring(removed.size()) +
            L" / " + std::to_wstring(candidates.size());
        if (!saved) status += L" · " + std::wstring(Tr(L"Could not save the screenshot text index."));
        SetDlgItemTextW(window, IDC_HISTORY_STATUS, status.c_str());
    }

};

INT_PTR CALLBACK HistoryProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto& state = *reinterpret_cast<HistoryDialog*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SetWindowTextW(window, Tr(L"Capture history"));
        for (const auto& [id, label] : {std::pair{IDC_HISTORY_LABEL, L"Search by name, path, date or text"},
             {IDC_HISTORY_ONLY, L"Favorites only"}, {IDOK, L"Open in editor"}, {IDCANCEL, L"Close"},
             {IDC_HISTORY_COPY, L"Copy image"}, {IDC_HISTORY_REVEAL, L"Show in Explorer"},
             {IDC_HISTORY_SHARE, L"Share…"}, {IDC_HISTORY_LINK, L"Copy link"},
             {IDC_HISTORY_COMBINE, L"Combine captures…"}, {IDC_HISTORY_BATCH, L"Batch export…"},
             {IDC_HISTORY_REPORT, L"Build bug report…"}, {IDC_HISTORY_OCR, L"Index text"},
             {IDC_HISTORY_TRASH, L"Recycle selected…"}, {IDC_HISTORY_CLEAN, L"Clean visible captures…"},
             {IDC_HISTORY_BIN, L"Open Recycle Bin"}, {IDC_HISTORY_CLEAR_OCR, L"Clear text index…"}})
            SetDlgItemTextW(window, id, Tr(label));
        SendDlgItemMessageW(window, IDC_HISTORY_SEARCH, EM_SETLIMITTEXT, 255, 0);
        for (const auto* label : {L"Any time", L"Today", L"Last 7 days", L"Last 30 days"})
            SendDlgItemMessageW(window, IDC_HISTORY_PERIOD, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(label)));
        SendDlgItemMessageW(window, IDC_HISTORY_PERIOD, CB_SETCURSEL, 0, 0);
        state.theme.apply(window, state.appearance);
        for (const auto* label : {L"All applications", L"Unknown application"})
            SendDlgItemMessageW(window, IDC_HISTORY_APP, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(label)));
        SendDlgItemMessageW(window, IDC_HISTORY_APP, CB_SETCURSEL, 0, 0);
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
        } else if (wparam == TextTimer && state->batch) {
            state->pollOcr(window);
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
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)) {
        if (state->batch) {
            state->closeAfterOcr = true;
            state->startOcr(window);
        } else EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_COMMAND) {
        const auto id = LOWORD(wparam);
        if (id == IDC_HISTORY_OCR) { state->startOcr(window); return TRUE; }
        if (state->batch) return TRUE;
        if (id == IDC_HISTORY_TRASH || id == IDC_HISTORY_CLEAN) {
            state->recycle(window, id == IDC_HISTORY_CLEAN);
            return TRUE;
        }
        if (id == IDC_HISTORY_BIN) {
            ShellExecuteW(window, L"open", L"shell:RecycleBinFolder", nullptr, nullptr, SW_SHOWNORMAL);
            return TRUE;
        }
        if (id == IDC_HISTORY_CLEAR_OCR && state->scan->done && !state->scan->text.empty()) {
            if (MessageBoxW(window, Tr(L"Clear recognized text for all indexed captures?"), Tr(L"Capture history"),
                            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                const bool cleared = state->scan->text.clear();
                state->fill(window);
                SetDlgItemTextW(window, IDC_HISTORY_STATUS, Tr(cleared ? L"Screenshot text index cleared."
                    : L"Could not save the screenshot text index."));
            }
            return TRUE;
        }
        if ((id == IDC_HISTORY_SEARCH && HIWORD(wparam) == EN_CHANGE) || id == IDC_HISTORY_ONLY ||
            ((id == IDC_HISTORY_APP || id == IDC_HISTORY_PERIOD) && HIWORD(wparam) == CBN_SELCHANGE)) {
            state->fill(window);
            return TRUE;
        }
        if (id == IDC_HISTORY_LIST && HIWORD(wparam) == LBN_SELCHANGE) {
            state->selection(window);
            return TRUE;
        }
        if (id == IDC_HISTORY_COMBINE || id == IDC_HISTORY_BATCH || id == IDC_HISTORY_REPORT) {
            int selected[CombineLimit]{};
            const auto count = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELCOUNT, 0, 0);
            if (count < (id == IDC_HISTORY_COMBINE ? 2 : 1) || count > CombineLimit ||
                SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETSELITEMS, count,
                                    reinterpret_cast<LPARAM>(selected)) != count) return TRUE;
            std::vector<std::wstring> paths;
            for (int i = 0; i < count; ++i) {
                const auto index = SendDlgItemMessageW(window, IDC_HISTORY_LIST, LB_GETITEMDATA, selected[i], 0);
                if (index < 0 || static_cast<std::size_t>(index) >= state->scan->entries.size()) return TRUE;
                paths.push_back(state->scan->entries[index].path);
            }
            if (id != IDC_HISTORY_COMBINE) {
                state->result.action = id == IDC_HISTORY_BATCH ? HistoryAction::Batch : HistoryAction::Report;
                state->result.selected = std::move(paths);
                EndDialog(window, IDOK);
                return TRUE;
            }
            state->result.combined = CombineCaptures(window, state->appearance, std::move(paths), state->memoryMiB);
            if (state->result.combined) EndDialog(window, IDOK);
            return TRUE;
        }
        const auto* entry = state->current(window);
        if (!entry) return FALSE;
        if (id == IDC_HISTORY_COPY || id == IDC_HISTORY_LINK) {
            const bool image = id == IDC_HISTORY_COPY;
            const bool copied = (image ? state->copy : state->copyLink)(entry->path);
            SetDlgItemTextW(window, IDC_HISTORY_STATUS,
                Tr(copied ? (image ? L"Screenshot copied to the clipboard." : L"Link copied to the clipboard.")
                          : (image ? L"Could not copy the recent capture." : L"Could not copy the link.")));
            if (!image && !copied) state->selection(window);
            return TRUE;
        }
        if (id == IDC_HISTORY_PIN) {
            if (state->index.toggleFavorite(entry->path)) state->fill(window, entry->path);
            else MessageBoxW(window, Tr(L"Could not change favorites. The list can hold up to 128 captures."),
                             L"Vyriz", MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        const bool open = id == IDOK || (id == IDC_HISTORY_LIST && HIWORD(wparam) == LBN_DBLCLK);
        if (open || id == IDC_HISTORY_SHARE || id == IDC_HISTORY_REVEAL) {
            state->result.action = open ? HistoryAction::Open : id == IDC_HISTORY_SHARE ? HistoryAction::Share
                                                                                       : HistoryAction::Reveal;
            state->result.path = entry->path;
            EndDialog(window, IDOK);
            return TRUE;
        }
    }
    return state->theme.handle(window, message, wparam, lparam);
}
} // namespace

HistorySelection ShowCaptureHistory(HWND owner, const Appearance& appearance, HistoryIndex& index,
    std::vector<std::wstring> folders, std::vector<std::wstring> recent, const HistoryLink& link,
    const HistoryCopy& copy, const HistoryCopy& copyLink, int memoryMiB, const std::wstring& language) {
    auto scan = std::make_shared<Scan>();
    scan->folders = std::move(folders);
    scan->known = std::move(recent);
    const auto& saved = index.saved();
    scan->known.insert(scan->known.end(), saved.begin(), saved.end());
    scan->pins = index.favorites();
    scan->textPath = index.textPath();
    auto* payload = new std::shared_ptr<Scan>(scan);
    const HANDLE thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, ScanThread, payload, 0, nullptr));
    HistoryDialog state{appearance, index, {}, scan, {}, {}, {}, {}, {}, {}, !thread, link, copy, copyLink, memoryMiB, language, {}, false};
    if (thread) CloseHandle(thread);
    else { delete payload; scan->done = true; }
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_HISTORY), owner, HistoryProc,
                    reinterpret_cast<LPARAM>(&state));
    scan->cancelled = true;
    if (state.batch) SetEvent(state.batch->cancel);
    return std::move(state.result);
}
