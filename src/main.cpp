#include "editor.h"
#include "resource.h"
#include "stitch.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <process.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t Title[] = L"Кадр";
constexpr wchar_t WindowClass[] = L"Kadr.Tray";
constexpr UINT TrayMessage = WM_APP + 1;
constexpr UINT SaveMessage = WM_APP + 2;
constexpr int TrayId = 1;
constexpr UINT ScrollTimer = 1;
constexpr UINT TrayClickTimer = 2;
constexpr UINT ClipboardTimer = 3;
constexpr int FinishScrollKey = 70;
constexpr int CancelScrollKey = 71;
constexpr int FirstHotkey = 100;
constexpr int KeysPerAction = 12;
constexpr std::size_t ScrollLimit = 48u * 1024 * 1024;

enum class Action : int { Inline, Quick, After, Window, Screen, Scroll, Count };

struct ActionInfo {
    const wchar_t* title;
    const wchar_t* setting;
    const wchar_t* defaultKey;
    int control;
};
constexpr ActionInfo Actions[]{
    {L"Область с рисованием", L"Inline", L"Print Screen", IDC_INLINE},
    {L"Область сразу", L"Quick", L"Ctrl+Print Screen", IDC_QUICK},
    {L"Область, затем редактор", L"Editor", L"Shift+Print Screen", IDC_EDITOR},
    {L"Активное окно", L"Window", L"Alt+Print Screen", IDC_WINDOW},
    {L"Весь рабочий стол", L"Screen", L"Ctrl+Shift+Print Screen", IDC_SCREEN},
    {L"Снимок с прокруткой", L"Scroll", L"Ctrl+Alt+Print Screen", IDC_SCROLL},
};
static_assert(std::size(Actions) == static_cast<int>(Action::Count));

struct Settings {
    bool copy = true;
    bool save = true;
    bool right = true;
    bool notify = false;
    bool startup = false;
    std::wstring folder;
    ExportOptions output;
    int importMegapixels = DefaultImportMegapixels;
    Appearance appearance;
    std::array<std::wstring, std::size(Actions)> keys;
};
struct Binding {
    UINT mods = 0, key = 0;
    int id = 0;
};

struct SaveJob {
    Image image;
    std::wstring folder, name;
    ExportOptions options;
    std::shared_ptr<Image> shared;
    HWND notify = nullptr;
    UINT_PTR sequence = 0;
    bool saved = false;
    const Image& source() const { return shared ? *shared : image; }
};

struct ScrollSession {
    RECT area{};
    HWND target = nullptr;
    Image previous, current;
    std::vector<std::vector<std::uint32_t>> strips;
    int height = 0;
    bool unmatched = false;
    bool f8 = false;
    bool escape = false;
};

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &path);
    std::wstring result = SUCCEEDED(hr) && path ? path : L"";
    CoTaskMemFree(path);
    return result;
}

std::wstring Trim(const std::wstring& value) {
    const auto first = value.find_first_not_of(L" \t");
    if (first == std::wstring::npos) return {};
    return value.substr(first, value.find_last_not_of(L" \t") - first + 1);
}

std::wstring Lower(std::wstring value) {
    for (auto& ch : value) ch = static_cast<wchar_t>(std::towlower(ch));
    return value;
}

bool ParseBinding(const std::wstring& input, Binding& binding) {
    std::size_t start = 0;
    while (true) {
        const auto end = input.find(L'+', start);
        const auto word = Lower(Trim(input.substr(start, end - start)));
        if (end != std::wstring::npos) {
            UINT flag = 0;
            if (word == L"ctrl" || word == L"control") flag = MOD_CONTROL;
            if (word == L"shift") flag = MOD_SHIFT;
            if (word == L"alt") flag = MOD_ALT;
            if (word == L"win") flag = MOD_WIN;
            if (!flag || (binding.mods & flag)) return false;
            binding.mods |= flag;
            start = end + 1;
            continue;
        }
        if (word.size() == 1 && ((word[0] >= L'a' && word[0] <= L'z') ||
                                  (word[0] >= L'0' && word[0] <= L'9'))) {
            binding.key = std::towupper(word[0]);
            return binding.mods != 0;
        }
        if (word.size() >= 2 && word.size() <= 3 && word[0] == L'f') {
            int number = 0;
            for (std::size_t index = 1; index < word.size(); ++index) {
                if (word[index] < L'0' || word[index] > L'9') return false;
                number = number * 10 + (word[index] - L'0');
            }
            if (number >= 1 && number <= 24) {
                binding.key = VK_F1 + number - 1;
                return true;
            }
        }
        constexpr std::pair<const wchar_t*, UINT> namedKeys[]{
            {L"print screen", VK_SNAPSHOT}, {L"printscreen", VK_SNAPSHOT}, {L"prtsc", VK_SNAPSHOT},
            {L"insert", VK_INSERT}, {L"home", VK_HOME}, {L"end", VK_END}, {L"delete", VK_DELETE},
            {L"page up", VK_PRIOR}, {L"page down", VK_NEXT}, {L"space", VK_SPACE},
            {L"pause", VK_PAUSE}, {L"up", VK_UP}, {L"down", VK_DOWN}, {L"left", VK_LEFT}, {L"right", VK_RIGHT},
        };
        for (const auto& [name, key] : namedKeys) {
            if (word == name) {
                binding.key = key;
                return key == VK_SNAPSHOT || key == VK_PAUSE || binding.mods != 0;
            }
        }
        return false;
    }
}

bool ParseSettings(const Settings& settings, std::vector<Binding>& bindings, std::wstring& problem) {
    for (std::size_t action = 0; action < settings.keys.size(); ++action) {
        const auto& keys = settings.keys[action];
        if (Trim(keys).empty()) continue;
        std::size_t start = 0;
        for (int item = 0; ; ++item) {
            const auto end = keys.find(L',', start);
            const auto choice = Trim(keys.substr(start, end - start));
            Binding binding{};
            binding.id = FirstHotkey + static_cast<int>(action) * KeysPerAction + item;
            if (item == KeysPerAction || !ParseBinding(choice, binding)) {
                problem = std::wstring(Actions[action].title) + L" — проверь сочетание «" + choice + L"».";
                return false;
            }
            if (std::any_of(bindings.begin(), bindings.end(), [&binding](const Binding& existing) {
                return existing.key == binding.key && existing.mods == binding.mods;
            })) {
                problem = L"Сочетание «" + choice + L"» указано несколько раз.";
                return false;
            }
            bindings.push_back(binding);
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
    }
    return true;
}

std::wstring DefaultFolder() {
    auto pictures = KnownFolder(FOLDERID_Pictures);
    if (pictures.empty()) pictures = KnownFolder(FOLDERID_LocalAppData);
    return JoinPath(pictures, Title);
}

std::wstring DialogText(HWND window, int id) {
    HWND control = GetDlgItem(window, id);
    const int length = GetWindowTextLengthW(control);
    std::wstring value(length + 1, L'\0');
    GetWindowTextW(control, value.data(), length + 1);
    value.resize(length);
    return value;
}

bool SetStartup(bool startup) {
    constexpr wchar_t runKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    HKEY key = nullptr;
    LONG status = RegCreateKeyExW(HKEY_CURRENT_USER, runKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS) return false;
    if (startup) {
        wchar_t exe[MAX_PATH]{};
        const DWORD size = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!size || size >= MAX_PATH) {
            RegCloseKey(key);
            return false;
        }
        std::wstring command = L"\"" + std::wstring(exe, size) + L"\"";
        status = RegSetValueExW(key, L"Kadr", 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                               static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(key, L"Kadr");
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

std::wstring SelectFolder(HWND owner, const std::wstring& current) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IFileDialog* dialog = nullptr;
    std::wstring selected;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_IFileDialog, reinterpret_cast<void**>(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dialog->SetTitle(L"Папка для скриншотов");
        IShellItem* start = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_IShellItem,
                                                  reinterpret_cast<void**>(&start)))) {
            dialog->SetFolder(start);
            start->Release();
        }
        if (SUCCEEDED(dialog->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) selected = path;
                CoTaskMemFree(path);
                item->Release();
            }
        }
        dialog->Release();
    }
    if (SUCCEEDED(initialized)) CoUninitialize();
    return selected;
}

std::wstring NewFilename() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t name[64]{};
    swprintf(name, std::size(name), L"Кадр_%04u-%02u-%02u_%02u-%02u-%02u-%03u",
             now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    return name;
}

unsigned __stdcall SaveWorker(void* data) {
    auto& job = *static_cast<SaveJob*>(data);
    job.saved = SaveImage(job.source(), job.folder, job.name, job.options);
    PostMessageW(job.notify, SaveMessage, job.sequence, 0);
    return 0;
}

class App {
public:
    bool initialize(HINSTANCE instance);
    int run();
    static App* active;

private:
    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND settingsWindow_ = nullptr;
    HFONT settingsHeading_ = nullptr;
    bool settingsHighContrast_ = false;
    int settingsPage_ = IDC_PAGE_CAPTURE;
    Appearance appearanceDraft_;
    COLORREF settingsColors_[16]{};
    HICON icon_ = nullptr;
    UINT taskbarCreated_ = 0;
    Settings settings_;
    std::wstring settingsFile_;
    std::vector<Binding> bindings_;
    std::optional<ScrollSession> scroll_;
    std::deque<std::unique_ptr<SaveJob>> pending_;
    std::unique_ptr<SaveJob> saving_;
    HANDLE worker_ = nullptr;
    UINT_PTR nextSequence_ = 0;
    std::shared_ptr<Image> clipboard_;
    int clipboardRetries_ = 0;
    bool trayReady_ = false;
    bool exiting_ = false;

    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
    static INT_PTR CALLBACK SettingsProc(HWND, UINT, WPARAM, LPARAM);
    static void EditorComplete(EditorResult, Image, RECT);
    LRESULT message(UINT message, WPARAM wparam, LPARAM lparam);
    void start(Action action, HWND foreground = nullptr);
    void output(Image image);
    void enqueue(std::unique_ptr<SaveJob> job);
    void startSave();
    void completeSave(bool notify);
    void tryClipboard();
    void readSettings();
    bool writeSettings(const Settings& settings);
    void showSettings();
    bool applySettings(const Settings& candidate, std::wstring& problem);
    bool setBindings(const std::vector<Binding>& desired, std::wstring& problem);
    void addTray();
    void updateTray();
    void menu();
    void report(const wchar_t* text, bool error = false);
    void beginScroll(RECT bounds);
    void sampleScroll();
    void endScroll(bool save, const wchar_t* note = nullptr);
    void shutdown();
};

App* App::active = nullptr;

int ReadNumber(const std::wstring& text, int fallback, int low, int high) {
    wchar_t* end = nullptr;
    const long number = std::wcstol(text.c_str(), &end, 10);
    return end != text.c_str() && !*end && number >= low && number <= high ? int(number) : fallback;
}

COLORREF ReadColor(const std::wstring& text, COLORREF fallback) {
    return static_cast<COLORREF>(ReadNumber(text, static_cast<int>(fallback), 0, 0xffffff));
}

void App::readSettings() {
    auto local = KnownFolder(FOLDERID_LocalAppData);
    if (!local.empty()) {
        std::wstring configFolder = JoinPath(local, L"Kadr");
        if (EnsureFolder(configFolder)) settingsFile_ = JoinPath(configFolder, L"settings.ini");
    }
    const auto setting = [&](const wchar_t* key, const wchar_t* fallback) {
        if (settingsFile_.empty()) return std::wstring(fallback);
        wchar_t text[2048]{};
        GetPrivateProfileStringW(L"Kadr", key, fallback, text, std::size(text), settingsFile_.c_str());
        return std::wstring(text);
    };
    settings_.copy = setting(L"Copy", L"1") == L"1";
    settings_.save = setting(L"Save", L"1") == L"1";
    settings_.right = setting(L"RightButton", L"1") == L"1";
    settings_.notify = setting(L"Notifications", L"0") == L"1";
    settings_.startup = setting(L"Startup", L"0") == L"1";
    settings_.folder = setting(L"Folder", DefaultFolder().c_str());
    const auto format = setting(L"ImageFormat", L"PNG");
    for (std::size_t i = 0; i < std::size(ImageFormats); ++i) {
        if (format == ImageFormats[i].name) settings_.output.format = static_cast<ImageFormat>(i);
    }
    settings_.output.jpegQuality = ReadNumber(setting(L"JpegQuality", L"100"), 100, 1, 100);
    const int megapixels = ReadNumber(setting(L"ImportMegapixels", L"8"), DefaultImportMegapixels, 0, 32);
    for (const auto& size : ImportSizes) {
        if (size.megapixels == megapixels) settings_.importMegapixels = megapixels;
    }
    auto& appearance = settings_.appearance;
    appearance.theme = static_cast<Theme>(ReadNumber(setting(L"Theme", L"0"), 0, 0, int(Theme::Count) - 1));
    appearance.accent = ReadColor(setting(L"Accent", L""), DefaultAccent);
    appearance.panel = ReadColor(setting(L"PanelColor", L""), CLR_INVALID);
    appearance.pen = ReadColor(setting(L"PenColor", L""), DefaultPenColor);
    appearance.penSize = ReadNumber(setting(L"PenSize", L"4"), 4, 1, 28);
    appearance.toolbarFont = {setting(L"ToolbarFont", DefaultFont), setting(L"ToolbarFontFile", L"")};
    appearance.textFont = {setting(L"TextFont", DefaultFont), setting(L"TextFontFile", L"")};
    for (std::size_t i = 0; i < settings_.keys.size(); ++i)
        settings_.keys[i] = setting(Actions[i].setting, Actions[i].defaultKey);
}

bool App::writeSettings(const Settings& settings) {
    if (settingsFile_.empty()) return false;
    std::wstring data = L"\ufeff[Kadr]\r\n";
    const auto add = [&data](const wchar_t* key, const std::wstring& value) {
        data += key;
        data += L'=';
        data += value;
        data += L"\r\n";
    };
    add(L"Copy", settings.copy ? L"1" : L"0");
    add(L"Save", settings.save ? L"1" : L"0");
    add(L"RightButton", settings.right ? L"1" : L"0");
    add(L"Notifications", settings.notify ? L"1" : L"0");
    add(L"Startup", settings.startup ? L"1" : L"0");
    add(L"Folder", settings.folder);
    add(L"ImageFormat", ImageFormats[static_cast<int>(settings.output.format)].name);
    add(L"JpegQuality", std::to_wstring(settings.output.jpegQuality));
    add(L"ImportMegapixels", std::to_wstring(settings.importMegapixels));
    const auto& appearance = settings.appearance;
    add(L"Theme", std::to_wstring(static_cast<int>(appearance.theme)));
    add(L"Accent", std::to_wstring(appearance.accent));
    add(L"PanelColor", appearance.panel == CLR_INVALID ? L"" : std::to_wstring(appearance.panel));
    add(L"PenColor", std::to_wstring(appearance.pen));
    add(L"PenSize", std::to_wstring(appearance.penSize));
    add(L"ToolbarFont", appearance.toolbarFont.face);
    add(L"ToolbarFontFile", appearance.toolbarFont.file);
    add(L"TextFont", appearance.textFont.face);
    add(L"TextFontFile", appearance.textFont.file);
    for (std::size_t i = 0; i < settings.keys.size(); ++i) add(Actions[i].setting, settings.keys[i]);

    const std::wstring temporary = settingsFile_ + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(data.size() * sizeof(wchar_t));
    DWORD written = 0;
    const bool ok = WriteFile(file, data.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExW(temporary.c_str(), settingsFile_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        WritePrivateProfileStringW(nullptr, nullptr, nullptr, settingsFile_.c_str());
        return true;
    }
    DeleteFileW(temporary.c_str());
    return false;
}

bool App::setBindings(const std::vector<Binding>& desired, std::wstring& problem) {
    for (const auto& key : bindings_) UnregisterHotKey(hwnd_, key.id);
    bindings_.clear();
    for (const auto& key : desired) {
        if (RegisterHotKey(hwnd_, key.id, key.mods | MOD_NOREPEAT, key.key)) {
            bindings_.push_back(key);
        } else {
            const auto action = (key.id - FirstHotkey) / KeysPerAction;
            if (!problem.empty()) problem += L"\n";
            problem += std::wstring(Actions[action].title) + L" — сочетание уже занято или недоступно.";
        }
    }
    return problem.empty();
}

bool App::applySettings(const Settings& candidate, std::wstring& problem) {
    if (candidate.save && (candidate.folder.empty() || PathIsRelativeW(candidate.folder.c_str()))) {
        problem = L"Выбери папку для сохранения или введи её полный путь.";
        return false;
    }
    std::vector<Binding> desired;
    if (!ParseSettings(candidate, desired, problem)) return false;

    // Reuse working registrations when only non-keyboard settings changed.
    const bool keysChanged = candidate.keys != settings_.keys;
    auto previous = bindings_;
    const auto restoreKeys = [&] {
        if (!keysChanged) return;
        std::wstring ignored;
        setBindings(previous, ignored);
    };
    if (keysChanged) {
        // Existing unavailable shortcuts do not prevent fixing another action.
        setBindings(desired, problem);
        for (const auto& key : desired) {
            const int action = (key.id - FirstHotkey) / KeysPerAction;
            const bool changed = candidate.keys[action] != settings_.keys[action];
            const bool registered = std::any_of(bindings_.begin(), bindings_.end(),
                                                [&key](const Binding& active) { return active.id == key.id; });
            if (!registered && changed) {
                restoreKeys();
                return false;
            }
        }
        // Keep the notice for optional shortcuts that the OS still owns.
    }
    const bool startupChanged = candidate.startup != settings_.startup;
    if (startupChanged && !SetStartup(candidate.startup)) {
        restoreKeys();
        problem = L"Windows не разрешила изменить автозапуск.";
        return false;
    }
    if (!writeSettings(candidate)) {
        if (startupChanged) SetStartup(settings_.startup);
        restoreKeys();
        problem = L"Не удалось записать настройки в папку LocalAppData.";
        return false;
    }
    settings_ = candidate;
    return true;
}

void App::addTray() {
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = TrayId;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = TrayMessage;
    icon.hIcon = icon_;
    wcscpy(icon.szTip, L"Кадр");
    trayReady_ = Shell_NotifyIconW(NIM_ADD, &icon);
}

void App::updateTray() {
    if (!trayReady_) return;
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = TrayId;
    icon.uFlags = NIF_TIP;
    wcscpy(icon.szTip, scroll_ ? L"Кадр · прокрутка · F8 — готово, Esc — отмена" : L"Кадр");
    Shell_NotifyIconW(NIM_MODIFY, &icon);
}

void App::report(const wchar_t* text, bool error) {
    if (!trayReady_) {
        if (error) MessageBoxW(hwnd_, text, Title, MB_OK | MB_ICONWARNING);
        return;
    }
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = TrayId;
    icon.uFlags = NIF_INFO;
    icon.dwInfoFlags = (error ? NIIF_WARNING : NIIF_INFO) | NIIF_NOSOUND;
    wcscpy(icon.szInfoTitle, Title);
    wcsncpy(icon.szInfo, text, std::size(icon.szInfo) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &icon);
}

bool App::initialize(HINSTANCE instance) {
    active = this;
    instance_ = instance;
    icon_ = LoadIconW(instance, MAKEINTRESOURCEW(IDI_KADR));
    InitCommonControls();
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW type{};
    type.cbSize = sizeof(type);
    type.hInstance = instance;
    type.lpfnWndProc = WindowProc;
    type.lpszClassName = WindowClass;
    type.hIcon = icon_;
    if (!RegisterClassExW(&type)) return false;
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW, WindowClass, Title, WS_POPUP, 0, 0, 0, 0,
                            nullptr, nullptr, instance, this);
    if (!hwnd_) return false;

    readSettings();
    addTray();
    if (!trayReady_) SetTimer(hwnd_, TrayClickTimer, 1500, nullptr);
    std::vector<Binding> desired;
    std::wstring problem;
    if (!ParseSettings(settings_, desired, problem)) {
        desired.clear();
        for (std::size_t i = 0; i < settings_.keys.size(); ++i) settings_.keys[i] = Actions[i].defaultKey;
        std::wstring ignored;
        ParseSettings(settings_, desired, ignored);
    }
    setBindings(desired, problem);
    if (!problem.empty()) report(problem.c_str(), true);
    return true;
}

int App::run() {
    MSG event{};
    while (GetMessageW(&event, nullptr, 0, 0) > 0) {
        if (settingsWindow_ && IsDialogMessageW(settingsWindow_, &event)) continue;
        TranslateMessage(&event);
        DispatchMessageW(&event);
    }
    return static_cast<int>(event.wParam);
}

void App::EditorComplete(EditorResult result, Image image, RECT area) {
    if (result == EditorResult::Captured) active->output(std::move(image));
    if (result == EditorResult::Scroll) active->beginScroll(area);
    if (result == EditorResult::Failed) active->report(L"Не удалось получить снимок экрана.", true);
}

void App::start(Action action, HWND foreground) {
    if (exiting_) return;
    if (scroll_) {
        if (action == Action::Scroll) endScroll(true);
        return;
    }
    if (settingsWindow_) {
        SetForegroundWindow(settingsWindow_);
        return;
    }
    if (IsEditorOpen()) {
        OpenEditor(instance_, Mode::Inline, settings_.right, settings_.appearance, settings_.importMegapixels, EditorComplete);
        return;
    }
    switch (action) {
    case Action::Inline: OpenEditor(instance_, Mode::Inline, settings_.right, settings_.appearance, settings_.importMegapixels, EditorComplete); break;
    case Action::Quick: OpenEditor(instance_, Mode::Quick, false, settings_.appearance, settings_.importMegapixels, EditorComplete); break;
    case Action::After: OpenEditor(instance_, Mode::After, false, settings_.appearance, settings_.importMegapixels, EditorComplete); break;
    case Action::Scroll: OpenEditor(instance_, Mode::Scroll, false, settings_.appearance, settings_.importMegapixels, EditorComplete); break;
    case Action::Window: {
        if (!foreground) foreground = GetForegroundWindow();
        if (!foreground || foreground == hwnd_ || IsIconic(foreground)) {
            report(L"Сначала выбери окно, которое нужно снять.", true);
            return;
        }
        RECT window{};
        if (FAILED(DwmGetWindowAttribute(foreground, DWMWA_EXTENDED_FRAME_BOUNDS, &window, sizeof(window))) &&
            !GetWindowRect(foreground, &window)) {
            report(L"Не удалось определить размеры окна.", true);
            return;
        }
        const RECT desktop = DesktopBounds();
        RECT clipped{};
        if (!IntersectRect(&clipped, &desktop, &window)) {
            report(L"Выбранное окно находится вне экрана.", true);
            return;
        }
        output(Image::Capture(clipped));
        break;
    }
    case Action::Screen: output(Image::Capture(DesktopBounds())); break;
    default: break;
    }
}

void App::output(Image image) {
    if (!image) {
        report(L"Не удалось получить снимок экрана.", true);
        return;
    }
    GdiFlush();
    auto shared = settings_.copy ? std::make_shared<Image>(std::move(image)) : nullptr;
    if (shared) {
        clipboard_ = shared;
        clipboardRetries_ = 8;
        tryClipboard();
    }
    if (settings_.save) {
        auto job = std::make_unique<SaveJob>();
        job->image = std::move(image);
        job->shared = std::move(shared);
        job->folder = settings_.folder;
        job->name = NewFilename();
        job->options = settings_.output;
        job->notify = hwnd_;
        enqueue(std::move(job));
    } else if (settings_.copy && settings_.notify && !clipboard_) {
        report(L"Снимок скопирован в буфер.");
    }
}

void App::tryClipboard() {
    if (!clipboard_) return;
    if (CopyImage(hwnd_, *clipboard_)) {
        clipboard_.reset();
        KillTimer(hwnd_, ClipboardTimer);
        return;
    }
    if (--clipboardRetries_ > 0 && SetTimer(hwnd_, ClipboardTimer, 30, nullptr)) return;
    clipboard_.reset();
    KillTimer(hwnd_, ClipboardTimer);
    report(L"Снимок не попал в буфер обмена. Возможно, буфер занят другим приложением.", true);
}

void App::enqueue(std::unique_ptr<SaveJob> job) {
    std::size_t queuedBytes = job->source().bytes();
    if (saving_) queuedBytes += saving_->source().bytes();
    for (const auto& queued : pending_) queuedBytes += queued->source().bytes();
    if (queuedBytes > 96u * 1024 * 1024 || pending_.size() >= 6) {
        completeSave(!exiting_);
        for (const auto& queued : pending_) {
            const bool saved = SaveImage(queued->source(), queued->folder, queued->name, queued->options);
            if (!saved) report(L"Не удалось сохранить снимок. Проверь папку и свободное место.", true);
        }
        pending_.clear();
    }
    job->sequence = ++nextSequence_;
    pending_.push_back(std::move(job));
    startSave();
}

void App::startSave() {
    while (!saving_ && !pending_.empty()) {
        saving_ = std::move(pending_.front());
        pending_.pop_front();
        worker_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, SaveWorker, saving_.get(), 0, nullptr));
        if (worker_) return;
        saving_->saved = SaveImage(saving_->source(), saving_->folder, saving_->name, saving_->options);
        completeSave(true);
    }
}

void App::completeSave(bool notify) {
    if (!saving_) return;
    if (worker_) {
        WaitForSingleObject(worker_, INFINITE);
        CloseHandle(worker_);
        worker_ = nullptr;
    }
    if (!saving_->saved) report(L"Не удалось сохранить снимок. Проверь папку и свободное место.", true);
    else if (notify && settings_.notify) report(L"Снимок сохранён.");
    saving_.reset();
}

void App::beginScroll(RECT area) {
    scroll_.emplace();
    scroll_->area = area;
    const POINT center{area.left + Width(area) / 2, area.top + Height(area) / 2};
    scroll_->target = GetAncestor(WindowFromPoint(center), GA_ROOT);
    scroll_->f8 = RegisterHotKey(hwnd_, FinishScrollKey, MOD_NOREPEAT, VK_F8);
    scroll_->escape = RegisterHotKey(hwnd_, CancelScrollKey, MOD_NOREPEAT, VK_ESCAPE);
    if (!SetTimer(hwnd_, ScrollTimer, 220, nullptr)) {
        endScroll(false);
        report(L"Не удалось начать захват с прокруткой.", true);
        return;
    }
    updateTray();
}

void App::sampleScroll() {
    if (!scroll_) return;
    auto& session = *scroll_;
    const POINT center{session.area.left + Width(session.area) / 2,
                       session.area.top + Height(session.area) / 2};
    if (session.target && GetAncestor(WindowFromPoint(center), GA_ROOT) != session.target) return;
    const int width = Width(session.area), height = Height(session.area);
    if (std::size_t(width) * height * 4 > ScrollLimit) {
        endScroll(false);
        report(L"Выбери область поменьше для захвата с прокруткой.", true);
        return;
    }
    if (!session.current) session.current = Image::Allocate(width, height);
    auto& frame = session.current;
    if (!frame) {
        endScroll(false);
        report(L"Недостаточно памяти для захвата с прокруткой.", true);
        return;
    }
    if (!frame.captureInto(session.area)) return;
    if (!session.previous) {
        session.height = height;
        session.strips.emplace_back(frame.pixels, frame.pixels + std::size_t(width) * height);
        std::swap(session.previous, session.current);
        return;
    }
    auto match = MatchScroll(session.previous.pixels, frame.pixels, width, height);
    if (match.kind == MatchKind::Unchanged) {
        session.unmatched = false;
        return;
    }
    session.unmatched = match.kind == MatchKind::Unmatched;
    if (session.unmatched) return;
    if (std::size_t(session.height + match.rows) * frame.width * 4 > ScrollLimit) {
        endScroll(true, L"Достигнут предел размера. Сохранена собранная часть длинного снимка.");
        return;
    }
    auto* first = frame.pixels + std::size_t(frame.height - match.rows) * frame.width;
    session.strips.emplace_back(first, frame.pixels + std::size_t(frame.width) * frame.height);
    session.height += match.rows;
    std::swap(session.previous, session.current);
}

void App::endScroll(bool save, const wchar_t* note) {
    if (!scroll_) return;
    KillTimer(hwnd_, ScrollTimer);
    ScrollSession session = std::move(*scroll_);
    scroll_.reset();
    if (session.f8) UnregisterHotKey(hwnd_, FinishScrollKey);
    if (session.escape) UnregisterHotKey(hwnd_, CancelScrollKey);
    updateTray();
    if (!save) return;

    if (session.strips.empty()) {
        report(L"Захват с прокруткой не успел получить первый кадр.", true);
        return;
    }
    Image result;
    if (session.strips.size() == 1) {
        result = std::move(session.previous);
    } else {
        result = Image::Allocate(Width(session.area), session.height);
        if (!result) {
            report(L"Недостаточно памяти для сборки длинного снимка.", true);
            return;
        }
        auto* destination = result.pixels;
        for (const auto& strip : session.strips)
            destination = std::copy(strip.begin(), strip.end(), destination);
    }
    session.strips.clear();
    session.previous = {};
    session.current = {};
    output(std::move(result));
    if (note) report(note, true);
    else if (session.unmatched)
        report(L"Последний кадр не состыковался. Сохранена собранная часть. Листай вниз меньшими шагами.", true);
}

void App::menu() {
    HWND foreground = GetForegroundWindow();
    HMENU entries = CreatePopupMenu();
    constexpr int settingsItem = 10, folderItem = 11, exitItem = 12, finishItem = 13, cancelItem = 14;
    if (scroll_) {
        AppendMenuW(entries, MF_STRING, finishItem, L"Завершить прокрутку");
        AppendMenuW(entries, MF_STRING, cancelItem, L"Отменить прокрутку");
    } else {
        for (std::size_t i = 0; i < std::size(Actions); ++i) {
            std::wstring title = Actions[i].title;
            const int firstKey = FirstHotkey + static_cast<int>(i) * KeysPerAction;
            const auto registered = std::any_of(bindings_.begin(), bindings_.end(), [firstKey](const Binding& item) {
                return item.id == firstKey;
            });
            if (registered) title += L"\t" + settings_.keys[i].substr(0, settings_.keys[i].find(L','));
            AppendMenuW(entries, MF_STRING, i + 1, title.c_str());
        }
    }
    AppendMenuW(entries, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(entries, MF_STRING, settingsItem, L"Настройки…");
    AppendMenuW(entries, MF_STRING, folderItem, L"Папка со снимками");
    AppendMenuW(entries, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(entries, MF_STRING, exitItem, L"Выход");

    POINT mouse{};
    GetCursorPos(&mouse);
    if (scroll_) KillTimer(hwnd_, ScrollTimer);
    SetForegroundWindow(hwnd_);
    const int choice = TrackPopupMenu(entries, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                      mouse.x, mouse.y, 0, hwnd_, nullptr);
    DestroyMenu(entries);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    if (scroll_ && choice != finishItem && choice != cancelItem && choice != exitItem)
        SetTimer(hwnd_, ScrollTimer, 220, nullptr);
    if (choice >= 1 && choice <= static_cast<int>(Action::Count)) {
        if (foreground && foreground != hwnd_) SetForegroundWindow(foreground);
        DwmFlush();
        start(static_cast<Action>(choice - 1), foreground);
    } else if (choice == settingsItem) {
        showSettings();
    } else if (choice == folderItem) {
        if (EnsureFolder(settings_.folder)) ShellExecuteW(hwnd_, L"open", settings_.folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else report(L"Не удалось открыть папку со снимками.", true);
    } else if (choice == finishItem || choice == cancelItem) {
        endScroll(choice == finishItem);
    } else if (choice == exitItem) {
        shutdown();
    }
}

constexpr int CaptureFields[] = {
    IDC_SECTION_OUTPUT, IDC_COPY, IDC_SAVE, IDC_LABEL_FOLDER, IDC_FOLDER, IDC_BROWSE,
    IDC_SECTION_BEHAVIOR, IDC_RIGHT, IDC_NOTIFY, IDC_STARTUP, IDC_SECTION_KEYS,
    IDC_LABEL_INLINE, IDC_INLINE, IDC_LABEL_QUICK, IDC_QUICK, IDC_LABEL_EDITOR, IDC_EDITOR,
    IDC_LABEL_WINDOW, IDC_WINDOW, IDC_LABEL_SCREEN, IDC_SCREEN, IDC_LABEL_SCROLL, IDC_SCROLL,
    IDC_KEY_HINT, IDC_RESET_KEYS,
};
constexpr int ImageFields[] = {
    IDC_SECTION_IMAGE, IDC_LABEL_FORMAT, IDC_FORMAT, IDC_FORMAT_HINT, IDC_LABEL_QUALITY,
    IDC_QUALITY, IDC_QUALITY_HINT, IDC_LABEL_IMPORT_SIZE, IDC_IMPORT_SIZE, IDC_IMPORT_HINT,
};
constexpr int StyleFields[] = {
    IDC_SECTION_THEME, IDC_LABEL_THEME, IDC_THEME, IDC_ACCENT, IDC_PANEL_COLOR, IDC_THEME_PREVIEW,
    IDC_SECTION_STYLE, IDC_LABEL_TOOLBAR_FONT, IDC_TOOLBAR_FACE, IDC_TOOLBAR_FONT, IDC_TOOLBAR_FILE,
    IDC_LABEL_TEXT_FONT, IDC_TEXT_FACE, IDC_TEXT_FONT, IDC_TEXT_FILE, IDC_PEN_COLOR,
    IDC_LABEL_PEN_SIZE, IDC_PEN_SIZE, IDC_RESET_STYLE,
};

void ShowSettingsPage(HWND window, int page) {
    CheckRadioButton(window, IDC_PAGE_CAPTURE, IDC_PAGE_STYLE, page);
    const auto show = [window, page](int tab, const auto& fields) {
        for (int id : fields) ShowWindow(GetDlgItem(window, id), page == tab ? SW_SHOW : SW_HIDE);
    };
    show(IDC_PAGE_CAPTURE, CaptureFields);
    show(IDC_PAGE_IMAGE, ImageFields);
    show(IDC_PAGE_STYLE, StyleFields);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

int ReadCombo(HWND window, int id, int count) {
    const LRESULT choice = SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
    return choice >= 0 && choice < count ? int(choice) : 0;
}

void DescribeFormat(HWND window) {
    const int selected = ReadCombo(window, IDC_FORMAT, int(ImageFormat::Count));
    const bool jpeg = selected == int(ImageFormat::Jpeg);
    EnableWindow(GetDlgItem(window, IDC_QUALITY), jpeg);
    EnableWindow(GetDlgItem(window, IDC_LABEL_QUALITY), jpeg);
    SetDlgItemTextW(window, IDC_FORMAT_HINT, ImageFormats[selected].description);
}

void DescribeColor(HWND window, int id, const wchar_t* label, COLORREF color) {
    wchar_t hex[64]{};
    std::swprintf(hex, std::size(hex), L"%ls #%02X%02X%02X", label,
                  unsigned(GetRValue(color)), unsigned(GetGValue(color)), unsigned(GetBValue(color)));
    SetDlgItemTextW(window, id, hex);
}

void ShowAppearance(HWND window, const Appearance& appearance, bool resetPenSize) {
    SendDlgItemMessageW(window, IDC_THEME, CB_SETCURSEL, static_cast<int>(appearance.theme), 0);
    DescribeColor(window, IDC_ACCENT, L"Акцент", appearance.accent);
    if (appearance.panel == CLR_INVALID) SetDlgItemTextW(window, IDC_PANEL_COLOR, L"Панель · по теме");
    else DescribeColor(window, IDC_PANEL_COLOR, L"Панель", appearance.panel);
    DescribeColor(window, IDC_PEN_COLOR, L"Перо", appearance.pen);
    SetDlgItemTextW(window, IDC_TOOLBAR_FACE, appearance.toolbarFont.face.c_str());
    SetDlgItemTextW(window, IDC_TEXT_FACE, appearance.textFont.face.c_str());
    if (resetPenSize) SetDlgItemInt(window, IDC_PEN_SIZE, appearance.penSize, FALSE);
    InvalidateRect(GetDlgItem(window, IDC_THEME_PREVIEW), nullptr, FALSE);
}

void PaintThemePreview(const DRAWITEMSTRUCT& item, const Appearance& appearance) {
    const Palette palette = UsePalette(appearance);
    const HDC dc = item.hDC;
    const HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, palette.panel);
    FillRect(dc, &item.rcItem, brush);
    SetDCBrushColor(dc, palette.border);
    FrameRect(dc, &item.rcItem, brush);

    RECT title = item.rcItem;
    const LONG inset = std::max<LONG>(4, Height(title) / 8);
    InflateRect(&title, -inset, -inset);
    title.bottom = title.top + Height(title) / 2;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, palette.text);
    DrawTextW(dc, L"Панель редактора", -1, &title, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    RECT sample{title.left, title.bottom + 2, title.right, item.rcItem.bottom - inset};
    SetDCBrushColor(dc, palette.accent);
    FillRect(dc, &sample, brush);
    SetTextColor(dc, palette.onAccent);
    DrawTextW(dc, L"Готово", -1, &sample, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}

void PaintSettingsBackground(HWND window, HDC dc, int page) {
    RECT canvas{};
    GetClientRect(window, &canvas);
    const HBRUSH stock = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, RGB(241, 245, 249));
    FillRect(dc, &canvas, stock);

    HGDIOBJ oldBrush = SelectObject(dc, stock);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, GetSysColor(COLOR_WINDOW));
    SetDCPenColor(dc, RGB(215, 224, 231));
    RECT radius{0, 0, 8, 6};
    MapDialogRect(window, &radius);
    const auto card = [&](RECT box, RECT accent) {
        MapDialogRect(window, &box);
        MapDialogRect(window, &accent);
        SetDCBrushColor(dc, GetSysColor(COLOR_WINDOW));
        RoundRect(dc, box.left, box.top, box.right, box.bottom, radius.right, radius.bottom);
        SetDCBrushColor(dc, RGB(40, 147, 130));
        FillRect(dc, &accent, stock);
    };
    if (page == IDC_PAGE_CAPTURE) {
        card({10, 32, 166, 160}, {20, 43, 22, 52});
        card({10, 167, 166, 247}, {20, 178, 22, 187});
        card({176, 32, 396, 247}, {186, 43, 188, 52});
    } else if (page == IDC_PAGE_STYLE) {
        card({10, 32, 396, 118}, {20, 43, 22, 52});
        card({10, 122, 396, 241}, {20, 133, 22, 142});
    } else {
        card({10, 32, 396, 247}, {20, 43, 22, 52});
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
}

void App::showSettings() {
    if (scroll_) return;
    if (settingsWindow_) {
        SetForegroundWindow(settingsWindow_);
        return;
    }
    CloseEditor();
    settingsWindow_ = CreateDialogParamW(instance_, MAKEINTRESOURCEW(IDD_SETTINGS), nullptr, SettingsProc,
                                          reinterpret_cast<LPARAM>(this));
    if (settingsWindow_) {
        ShowWindow(settingsWindow_, SW_SHOWNORMAL);
        SetForegroundWindow(settingsWindow_);
    }
}

INT_PTR CALLBACK App::SettingsProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto* app = reinterpret_cast<App*>(lparam);
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(app->icon_));
        HIGHCONTRASTW contrast{};
        contrast.cbSize = sizeof(contrast);
        app->settingsHighContrast_ = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
                                     (contrast.dwFlags & HCF_HIGHCONTRASTON);
        LOGFONTW heading{};
        const HFONT font = reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0));
        if (font && GetObjectW(font, sizeof(heading), &heading)) {
            heading.lfWeight = FW_SEMIBOLD;
            app->settingsHeading_ = CreateFontIndirectW(&heading);
            if (app->settingsHeading_) {
                for (int id : {IDC_SECTION_OUTPUT, IDC_SECTION_BEHAVIOR, IDC_SECTION_KEYS,
                               IDC_SECTION_IMAGE, IDC_SECTION_THEME, IDC_SECTION_STYLE})
                    SendDlgItemMessageW(window, id, WM_SETFONT, reinterpret_cast<WPARAM>(app->settingsHeading_), FALSE);
            }
        }
        const auto& settings = app->settings_;
        CheckDlgButton(window, IDC_COPY, settings.copy ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_SAVE, settings.save ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_RIGHT, settings.right ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_NOTIFY, settings.notify ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(window, IDC_STARTUP, settings.startup ? BST_CHECKED : BST_UNCHECKED);
        SendDlgItemMessageW(window, IDC_FOLDER, EM_SETLIMITTEXT, MAX_PATH - 20, 0);
        SetDlgItemTextW(window, IDC_FOLDER, settings.folder.c_str());
        for (std::size_t i = 0; i < settings.keys.size(); ++i) {
            SendDlgItemMessageW(window, Actions[i].control, EM_SETLIMITTEXT, 200, 0);
            SetDlgItemTextW(window, Actions[i].control, settings.keys[i].c_str());
        }
        for (const auto& format : ImageFormats)
            SendDlgItemMessageW(window, IDC_FORMAT, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(format.name));
        for (const auto* theme : {L"Графит", L"Светлая", L"Как в Windows"})
            SendDlgItemMessageW(window, IDC_THEME, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(theme));
        for (std::size_t i = 0; i < std::size(ImportSizes); ++i) {
            SendDlgItemMessageW(window, IDC_IMPORT_SIZE, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(ImportSizes[i].name));
            if (ImportSizes[i].megapixels == settings.importMegapixels)
                SendDlgItemMessageW(window, IDC_IMPORT_SIZE, CB_SETCURSEL, i, 0);
        }
        SendDlgItemMessageW(window, IDC_FORMAT, CB_SETCURSEL, static_cast<int>(settings.output.format), 0);
        SendDlgItemMessageW(window, IDC_QUALITY, EM_SETLIMITTEXT, 3, 0);
        SendDlgItemMessageW(window, IDC_PEN_SIZE, EM_SETLIMITTEXT, 2, 0);
        SetDlgItemInt(window, IDC_QUALITY, settings.output.jpegQuality, FALSE);
        DescribeFormat(window);
        app->appearanceDraft_ = settings.appearance;
        ShowAppearance(window, app->appearanceDraft_, true);
        app->settingsPage_ = IDC_PAGE_CAPTURE;
        ShowSettingsPage(window, app->settingsPage_);
        return TRUE;
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, DWLP_USER));
    if (!app) return FALSE;
    switch (message) {
    case WM_ERASEBKGND:
        if (app->settingsHighContrast_) return FALSE;
        PaintSettingsBackground(window, reinterpret_cast<HDC>(wparam), app->settingsPage_);
        return TRUE;
    case WM_DRAWITEM:
        if (wparam != IDC_THEME_PREVIEW) return FALSE;
        PaintThemePreview(*reinterpret_cast<const DRAWITEMSTRUCT*>(lparam), app->appearanceDraft_);
        return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        if (app->settingsHighContrast_) return FALSE;
        const int control = GetDlgCtrlID(reinterpret_cast<HWND>(lparam));
        if (message == WM_CTLCOLORBTN && control != IDC_COPY && control != IDC_SAVE &&
            control != IDC_RIGHT && control != IDC_NOTIFY && control != IDC_STARTUP) return FALSE;
        const HDC dc = reinterpret_cast<HDC>(wparam);
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        SetTextColor(dc, control == IDC_KEY_HINT ? RGB(68, 84, 101) : GetSysColor(COLOR_WINDOWTEXT));
        return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case IDC_PAGE_CAPTURE:
        case IDC_PAGE_IMAGE:
        case IDC_PAGE_STYLE:
            app->settingsPage_ = LOWORD(wparam);
            ShowSettingsPage(window, app->settingsPage_);
            return TRUE;
        case IDC_FORMAT:
            if (HIWORD(wparam) == CBN_SELCHANGE) DescribeFormat(window);
            return TRUE;
        case IDC_THEME:
            if (HIWORD(wparam) == CBN_SELCHANGE) {
                app->appearanceDraft_.theme = static_cast<Theme>(ReadCombo(window, IDC_THEME, int(Theme::Count)));
                InvalidateRect(GetDlgItem(window, IDC_THEME_PREVIEW), nullptr, FALSE);
            }
            return TRUE;
        case IDC_ACCENT:
        case IDC_PANEL_COLOR:
        case IDC_PEN_COLOR: {
            auto& style = app->appearanceDraft_;
            COLORREF& target = LOWORD(wparam) == IDC_ACCENT ? style.accent
                             : LOWORD(wparam) == IDC_PANEL_COLOR ? style.panel : style.pen;
            COLORREF color = target == CLR_INVALID ? UsePalette(style).panel : target;
            if (PickColor(window, color, app->settingsColors_)) {
                target = color;
                ShowAppearance(window, style, false);
            }
            return TRUE;
        }
        case IDC_TOOLBAR_FONT:
        case IDC_TOOLBAR_FILE:
        case IDC_TEXT_FONT:
        case IDC_TEXT_FILE: {
            const int id = LOWORD(wparam);
            auto& style = app->appearanceDraft_;
            auto& choice = id == IDC_TOOLBAR_FONT || id == IDC_TOOLBAR_FILE ? style.toolbarFont : style.textFont;
            const bool changed = id == IDC_TOOLBAR_FILE || id == IDC_TEXT_FILE
                ? PickFontFile(window, choice) : PickScreenFont(window, choice);
            if (changed) ShowAppearance(window, style, false);
            return TRUE;
        }
        case IDC_RESET_STYLE:
            app->appearanceDraft_ = Appearance{};
            ShowAppearance(window, app->appearanceDraft_, true);
            return TRUE;
        case IDC_RESET_KEYS:
            for (const auto& action : Actions) SetDlgItemTextW(window, action.control, action.defaultKey);
            return TRUE;
        case IDC_BROWSE: {
            const auto result = SelectFolder(window, DialogText(window, IDC_FOLDER));
            if (!result.empty()) SetDlgItemTextW(window, IDC_FOLDER, result.c_str());
            return TRUE;
        }
        case IDOK: {
            Settings update;
            update.copy = IsDlgButtonChecked(window, IDC_COPY) == BST_CHECKED;
            update.save = IsDlgButtonChecked(window, IDC_SAVE) == BST_CHECKED;
            update.right = IsDlgButtonChecked(window, IDC_RIGHT) == BST_CHECKED;
            update.notify = IsDlgButtonChecked(window, IDC_NOTIFY) == BST_CHECKED;
            update.startup = IsDlgButtonChecked(window, IDC_STARTUP) == BST_CHECKED;
            update.folder = Trim(DialogText(window, IDC_FOLDER));
            for (std::size_t i = 0; i < update.keys.size(); ++i)
                update.keys[i] = Trim(DialogText(window, Actions[i].control));
            update.importMegapixels = ImportSizes[ReadCombo(window, IDC_IMPORT_SIZE, int(std::size(ImportSizes)))].megapixels;
            update.output = app->settings_.output;
            update.output.format = static_cast<ImageFormat>(ReadCombo(window, IDC_FORMAT, int(ImageFormat::Count)));
            const int quality = ReadNumber(DialogText(window, IDC_QUALITY), 0, 1, 100);
            if (quality) update.output.jpegQuality = quality;
            update.appearance = app->appearanceDraft_;
            update.appearance.theme = static_cast<Theme>(ReadCombo(window, IDC_THEME, int(Theme::Count)));
            update.appearance.penSize = ReadNumber(DialogText(window, IDC_PEN_SIZE), 0, 1, 28);
            if ((update.output.format == ImageFormat::Jpeg && !quality) || !update.appearance.penSize) {
                const bool jpegInvalid = update.output.format == ImageFormat::Jpeg && !quality;
                app->settingsPage_ = jpegInvalid ? IDC_PAGE_IMAGE : IDC_PAGE_STYLE;
                ShowSettingsPage(window, app->settingsPage_);
                MessageBoxW(window, jpegInvalid ? L"Введи качество JPEG от 1 до 100."
                                                : L"Введи толщину пера от 1 до 28.",
                            L"Настройки · Кадр", MB_OK | MB_ICONINFORMATION);
                SetFocus(GetDlgItem(window, jpegInvalid ? IDC_QUALITY : IDC_PEN_SIZE));
                return TRUE;
            }
            std::wstring problem;
            if (!app->applySettings(update, problem)) {
                MessageBoxW(window, problem.c_str(), L"Настройки · Кадр", MB_OK | MB_ICONWARNING);
            } else {
                if (!problem.empty()) MessageBoxW(window, problem.c_str(), L"Горячие клавиши · Кадр", MB_OK | MB_ICONINFORMATION);
                DestroyWindow(window);
            }
            return TRUE;
        }
        case IDCANCEL: DestroyWindow(window); return TRUE;
        default: break;
        }
        break;
    case WM_CLOSE: DestroyWindow(window); return TRUE;
    case WM_NCDESTROY:
        if (app->settingsHeading_) DeleteObject(app->settingsHeading_);
        app->settingsHeading_ = nullptr;
        app->settingsWindow_ = nullptr;
        break;
    default: break;
    }
    return FALSE;
}

void App::shutdown() {
    if (exiting_) return;
    exiting_ = true;
    CloseEditor();
    endScroll(false);
    if (settingsWindow_) DestroyWindow(settingsWindow_);
    completeSave(false);
    for (const auto& item : pending_) {
        if (!SaveImage(item->source(), item->folder, item->name, item->options))
            report(L"Не удалось сохранить один из последних снимков.", true);
    }
    pending_.clear();
    if (clipboard_) tryClipboard();
    clipboard_.reset();
    for (const auto& binding : bindings_) UnregisterHotKey(hwnd_, binding.id);
    if (trayReady_) {
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof(icon);
        icon.hWnd = hwnd_;
        icon.uID = TrayId;
        Shell_NotifyIconW(NIM_DELETE, &icon);
    }
    DestroyWindow(hwnd_);
}

LRESULT App::message(UINT message, WPARAM wparam, LPARAM lparam) {
    if (taskbarCreated_ && message == taskbarCreated_) {
        addTray();
        updateTray();
        return 0;
    }
    switch (message) {
    case WM_APP + 3:
        showSettings();
        return 0;
    case TrayMessage:
        if (lparam == WM_RBUTTONUP || lparam == WM_CONTEXTMENU) {
            KillTimer(hwnd_, TrayClickTimer);
            menu();
        } else if (lparam == WM_LBUTTONDBLCLK) {
            KillTimer(hwnd_, TrayClickTimer);
            showSettings();
        } else if (lparam == WM_LBUTTONUP) {
            SetTimer(hwnd_, TrayClickTimer, GetDoubleClickTime(), nullptr);
        }
        return 0;
    case WM_TIMER:
        if (wparam == ScrollTimer) sampleScroll();
        if (wparam == ClipboardTimer) tryClipboard();
        if (wparam == TrayClickTimer) {
            KillTimer(hwnd_, TrayClickTimer);
            if (!trayReady_) {
                addTray();
                if (!trayReady_) showSettings();
            } else {
                start(Action::Inline);
            }
        }
        return 0;
    case WM_HOTKEY:
        if (scroll_) {
            if (wparam == CancelScrollKey) endScroll(false);
            else if (wparam == FinishScrollKey ||
                     (wparam >= FirstHotkey && (wparam - FirstHotkey) / KeysPerAction == static_cast<int>(Action::Scroll)))
                endScroll(true);
        } else if (wparam >= FirstHotkey && wparam < FirstHotkey + std::size(Actions) * KeysPerAction) {
            start(static_cast<Action>((wparam - FirstHotkey) / KeysPerAction));
        }
        return 0;
    case WM_DISPLAYCHANGE:
        CloseEditor();
        endScroll(false);
        return 0;
    case SaveMessage:
        if (saving_ && saving_->sequence == wparam) {
            completeSave(true);
            startSave();
        }
        return 0;
    case WM_CLOSE:
        shutdown();
        return 0;
    case WM_ENDSESSION:
        if (wparam) shutdown();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd_, message, wparam, lparam);
    }
}

LRESULT CALLBACK App::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        auto* app = static_cast<App*>(cs->lpCreateParams);
        app->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return TRUE;
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return app ? app->message(message, wparam, lparam) : DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // A second launch brings up settings and keeps the registered hotkeys with
    // the process that already owns them.
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\Kadr.Screenshot.1");
    if (!single) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND window = FindWindowW(WindowClass, Title);
        if (window) PostMessageW(window, WM_APP + 3, 0, 0);
        CloseHandle(single);
        return 0;
    }
    App app;
    int status = 1;
    if (app.initialize(instance)) status = app.run();
    else MessageBoxW(nullptr, L"Не удалось запустить приложение.", Title, MB_OK | MB_ICONERROR);
    CloseHandle(single);
    return status;
}
