#include "../src/updater.h"

#include <cstdio>
#include <cwchar>

// Match the application's path join without linking the capture subsystem.
std::wstring JoinPath(const std::wstring& folder, const std::wstring& name) {
    if (folder.empty() || folder.back() == L'\\' || folder.back() == L'/') return folder + name;
    return folder + L'\\' + name;
}

bool Expect(bool condition, const char* message) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", message);
    std::fflush(stdout);
    return condition;
}

UpdateState Wait(const std::shared_ptr<UpdateTask>& task) {
    const auto until = GetTickCount64() + 75000;
    while (task->state == UpdateState::Working && GetTickCount64() < until) Sleep(100);
    if (task->state == UpdateState::Failed) std::wprintf(L"%ls\n", task->error.c_str());
    return task->state;
}

int wmain(int argc, wchar_t** argv) {
    int status = 1;
    if (RunVyrizUpdateWorker(argc, argv, status)) return status;
    if (argc != 2) return 1;
    if (std::wcscmp(argv[1], L"--vyriz-restored") == 0) {
        auto marker = CreateFileW(L"restored.flag", GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (marker == INVALID_HANDLE_VALUE) return 1;
        CloseHandle(marker);
        return 0;
    }
    if (std::wcscmp(argv[1], L"recovery") == 0)
        return Expect(RecoverVyrizUpdate(status) && status == 0, "interrupted installation enters recovery") ? 0 : 1;
    if (std::wcscmp(argv[1], L"close-vyriz") == 0) {
        HWND tray = nullptr;
        for (unsigned i = 0; i < 60 && !tray; ++i) {
            tray = FindWindowW(L"Kadr.Tray", nullptr);
            if (!tray) Sleep(100);
        }
        if (!Expect(tray != nullptr, "updated Vyriz is running")) return 1;
        for (unsigned i = 0; i < 60 && !FindWindowW(nullptr, L"Vyriz updates"); ++i) Sleep(100);
        if (!Expect(FindWindowW(nullptr, L"Vyriz updates") != nullptr, "What’s new opened after restart")) return 1;
        PostMessageW(tray, WM_CLOSE, 0, 0);
        for (unsigned i = 0; i < 80 && IsWindow(tray); ++i) Sleep(100);
        return Expect(!IsWindow(tray), "updated Vyriz closes cleanly") ? 0 : 1;
    }
    if (std::wcscmp(argv[1], L"live-update") == 0) {
        const auto check = CheckVyrizUpdate();
        if (!Expect(Wait(check) == UpdateState::Available, "official release advertises a newer version")) return 1;
        const auto download = DownloadVyrizUpdate(check->release);
        if (!Expect(Wait(download) == UpdateState::Ready && download->progress == 100,
                    "official release selected and downloaded its changed files")) return 1;
        for (std::size_t i = 0; i < check->release.files.size(); ++i) {
            if (check->release.files[i].path.rfind(L"recorder-", 0) == 0 &&
                !Expect(GetFileAttributesW((L".vyriz-update\\" + std::to_wstring(i) + L".bin").c_str())
                            == INVALID_FILE_ATTRIBUTES, "unchanged recorder was skipped")) return 1;
        }
    }
    return Expect(StartVyrizInstall(), "updater helper is ready before Vyriz exits") ? 0 : 1;
}
