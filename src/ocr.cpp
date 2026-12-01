#include "ocr.h"
#include "options.h"

#include <process.h>
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace {
struct Job {
    Image image;
    HWND notify;
    HANDLE cancel;
};

std::wstring QuoteScript(std::wstring path) {
    std::size_t position = 0;
    while ((position = path.find(L'\'', position)) != std::wstring::npos) {
        path.insert(position, 1, L'\'');
        position += 2;
    }
    return L"'" + path + L"'";
}

std::wstring EncodeCommand(const std::wstring& script) {
    constexpr wchar_t digits[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* bytes = reinterpret_cast<const unsigned char*>(script.data());
    const auto size = script.size() * sizeof(wchar_t);
    std::wstring encoded;
    for (std::size_t i = 0; i < size; i += 3) {
        const unsigned a = bytes[i], b = i + 1 < size ? bytes[i + 1] : 0, c = i + 2 < size ? bytes[i + 2] : 0;
        encoded += digits[a >> 2];
        encoded += digits[((a & 3) << 4) | (b >> 4)];
        encoded += i + 1 < size ? digits[((b & 15) << 2) | (c >> 6)] : L'=';
        encoded += i + 2 < size ? digits[c & 63] : L'=';
    }
    return encoded;
}

std::wstring ReadResult(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    const DWORD size = GetFileSize(file, nullptr);
    std::wstring text;
    if (size <= 1024 * 1024 && size % sizeof(wchar_t) == 0) {
        text.resize(size / sizeof(wchar_t));
        DWORD read = 0;
        if (!ReadFile(file, text.data(), size, &read, nullptr) || read != size) text.clear();
    }
    CloseHandle(file);
    if (!text.empty() && text.front() == L'\ufeff') text.erase(0, 1);
    return text;
}

DWORD Recognize(const std::wstring& input, const std::wstring& output, HANDLE cancel) {
    wchar_t system[MAX_PATH]{};
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
    const auto executable = JoinPath(system, L"WindowsPowerShell\\v1.0\\powershell.exe");
    // WinRT OCR is loaded on demand through the Windows PowerShell WinRT projection.
    const auto script = L"$inputFile=" + QuoteScript(input) + L";$outputFile=" + QuoteScript(output) + LR"(
$ErrorActionPreference='Stop'
try {
 Add-Type -AssemblyName System.Runtime.WindowsRuntime
 $null=[Windows.Storage.StorageFile,Windows.Storage,ContentType=WindowsRuntime]
 $null=[Windows.Storage.Streams.IRandomAccessStream,Windows.Storage.Streams,ContentType=WindowsRuntime]
 $null=[Windows.Graphics.Imaging.BitmapDecoder,Windows.Graphics.Imaging,ContentType=WindowsRuntime]
 $null=[Windows.Graphics.Imaging.SoftwareBitmap,Windows.Graphics.Imaging,ContentType=WindowsRuntime]
 $null=[Windows.Graphics.Imaging.BitmapPixelFormat,Windows.Graphics.Imaging,ContentType=WindowsRuntime]
 $null=[Windows.Graphics.Imaging.BitmapAlphaMode,Windows.Graphics.Imaging,ContentType=WindowsRuntime]
 $null=[Windows.Media.Ocr.OcrEngine,Windows.Media.Ocr,ContentType=WindowsRuntime]
 $null=[Windows.Media.Ocr.OcrResult,Windows.Media.Ocr,ContentType=WindowsRuntime]
 $asTask=[System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
  $_.Name -eq 'AsTask' -and $_.IsGenericMethodDefinition -and $_.GetParameters().Count -eq 1 -and
  $_.GetGenericArguments().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq ('IAsyncOperation' + [char]96 + '1')
 } | Select-Object -First 1
 function Await($operation,[Type]$type) {
  $task=$asTask.MakeGenericMethod($type).Invoke($null,@($operation))
  $task.GetAwaiter().GetResult()
 }
 $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
 if ($null -eq $engine) {
  $languages=[Windows.Media.Ocr.OcrEngine]::AvailableRecognizerLanguages
  if ($languages.Count -gt 0) { $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($languages[0]) }
 }
 if ($null -eq $engine) { exit 2 }
 $file=Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync($inputFile)) ([Windows.Storage.StorageFile])
 $stream=Await ($file.OpenAsync([Windows.Storage.FileAccessMode,Windows.Storage,ContentType=WindowsRuntime]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
 $decoder=Await ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
 $bitmap=Await ($decoder.GetSoftwareBitmapAsync([Windows.Graphics.Imaging.BitmapPixelFormat]::Bgra8,
  [Windows.Graphics.Imaging.BitmapAlphaMode]::Ignore)) ([Windows.Graphics.Imaging.SoftwareBitmap])
 $result=Await ($engine.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult])
 [IO.File]::WriteAllText($outputFile,(($result.Lines | ForEach-Object { $_.Text }) -join [Environment]::NewLine),[Text.Encoding]::Unicode)
 exit 0
} catch { exit 1 }
)";
    auto command = L"\"" + executable + L"\" -NoLogo -NoProfile -NonInteractive -EncodedCommand " + EncodeCommand(script);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process)) return GetLastError();
    CloseHandle(process.hThread);
    const HANDLE events[]{process.hProcess, cancel};
    const DWORD wait = WaitForMultipleObjects(2, events, FALSE, 45000);
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 1000);
    }
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hProcess);
    if (wait == WAIT_OBJECT_0) return exitCode == 0 ? ERROR_SUCCESS :
        exitCode == 2 ? ERROR_RESOURCE_LANG_NOT_FOUND : ERROR_GEN_FAILURE;
    return wait == WAIT_OBJECT_0 + 1 ? ERROR_CANCELLED : ERROR_TIMEOUT;
}

unsigned __stdcall Run(void* data) {
    std::unique_ptr<Job> job(static_cast<Job*>(data));
    auto result = std::make_unique<OcrResult>();
    wchar_t local[MAX_PATH]{}, input[MAX_PATH]{}, output[MAX_PATH]{};
    const DWORD size = GetTempPathW(MAX_PATH, local);
    if (size && size < MAX_PATH && GetTempFileNameW(local, L"Koi", 0, input)) {
        if (GetTempFileNameW(local, L"Kor", 0, output)) {
            auto& image = job->image;
            constexpr int edge = 2400;
            const int largest = std::max(image.width, image.height);
            if (largest > edge)
                image = ResizeImage(image, std::max(1, MulDiv(image.width, edge, largest)),
                                   std::max(1, MulDiv(image.height, edge, largest)));
            if (WaitForSingleObject(job->cancel, 0) == WAIT_OBJECT_0) result->status = ERROR_CANCELLED;
            else if (SaveImageAs(image, input, {})) result->status = Recognize(input, output, job->cancel);
            if (result->status == ERROR_SUCCESS) result->text = ReadResult(output);
            DeleteFileW(output);
        }
        DeleteFileW(input);
    }
    if (PostMessageW(job->notify, OcrCompleteMessage, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
    return 0;
}
}

HANDLE StartOcr(HWND window, Image image, HANDLE cancel) {
    if (!image || !cancel) return nullptr;
    GdiFlush();
    auto job = std::make_unique<Job>(Job{std::move(image), window, cancel});
    const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Run, job.get(), CREATE_SUSPENDED, nullptr));
    if (!thread) return nullptr;
    job.release();
    ResumeThread(thread);
    return thread;
}
