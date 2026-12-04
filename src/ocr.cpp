#include "ocr.h"
#include "options.h"

#include <process.h>
#include <algorithm>
#include <memory>
#include <utility>
#include <cwchar>
#include <string_view>
#include <cstdint>
#include <vector>

namespace {
struct Job {
    std::shared_ptr<const Image> image;
    HWND notify;
    HANDLE cancel;
    std::wstring language;
    UINT completion;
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

std::wstring ReadResultFile(const std::wstring& path) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    const DWORD size = GetFileSize(file, nullptr);
    std::wstring text;
    if (size <= 4 * 1024 * 1024 && size % sizeof(wchar_t) == 0) {
        text.resize(size / sizeof(wchar_t));
        DWORD read = 0;
        if (!ReadFile(file, text.data(), size, &read, nullptr) || read != size) text.clear();
    }
    CloseHandle(file);
    if (!text.empty() && text.front() == L'\ufeff') text.erase(0, 1);
    return text;
}

bool ParseResult(const std::wstring& file, OcrResult& result, SIZE source, SIZE decoded) {
    if (decoded.cx <= 0 || decoded.cy <= 0) return false;
    const std::wstring_view content(file);
    const auto endOfHeader = content.find(L'\n');
    if (endOfHeader == content.npos || content.substr(0, endOfHeader) != L"KADR-OCR-2\r") return false;

    const auto scale = [](int value, LONG input, LONG output, bool roundUp) -> LONG {
        return LONG((std::int64_t(value) * output + (roundUp ? input - 1 : 0)) / input);
    };
    bool hasLine = false;
    for (std::size_t first = endOfHeader + 1; first < content.size();) {
        const auto next = content.find(L'\n', first);
        auto line = content.substr(first, next == content.npos ? next : next - first);
        first = next == content.npos ? content.size() : next + 1;
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        if (line.size() < 2 || line[1] != L'\t') continue;
        const wchar_t type = line[0];
        line.remove_prefix(2);
        if (type == L'L') {
            const auto tab = line.find(L'\t');
            if (tab != line.npos && tab > 0 && tab <= 80 && result.languages.size() < 128)
                result.languages.push_back({std::wstring(line.substr(0, tab)), std::wstring(line.substr(tab + 1, 160))});
        } else if (type == L'S') {
            result.recognizedLanguage.assign(line);
        } else if (type == L'T') {
            if (hasLine) result.text += L"\r\n";
            result.text.append(line);
            hasLine = true;
        } else if (type == L'W') {
            unsigned row = 0;
            int x = 0, y = 0, right = 0, bottom = 0;
            const auto tab = line.find_last_of(L'\t');
            if (tab == line.npos || tab == 0 || tab > 64 || result.words.size() >= 16000 ||
                std::swscanf(std::wstring(line.substr(0, tab)).c_str(), L"%u %d %d %d %d",
                             &row, &x, &y, &right, &bottom) != 5)
                continue;
            x = std::clamp(x, 0, int(decoded.cx));
            y = std::clamp(y, 0, int(decoded.cy));
            right = std::clamp(right, 0, int(decoded.cx));
            bottom = std::clamp(bottom, 0, int(decoded.cy));
            if (right <= x || bottom <= y || tab + 1 == line.size()) continue;
            result.words.push_back({row, {scale(x, decoded.cx, source.cx, false), scale(y, decoded.cy, source.cy, false),
                                         scale(right, decoded.cx, source.cx, true), scale(bottom, decoded.cy, source.cy, true)},
                                    std::wstring(line.substr(tab + 1, 256))});
        }
    }
    return true;
}

DWORD Recognize(const std::wstring& input, const std::wstring& output, HANDLE cancel, const std::wstring& language) {
    wchar_t system[MAX_PATH]{};
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH) return ERROR_PATH_NOT_FOUND;
    const auto executable = JoinPath(system, L"WindowsPowerShell\\v1.0\\powershell.exe");
    // WinRT OCR is loaded on demand through the Windows PowerShell WinRT projection.
    const auto script = L"$inputFile=" + QuoteScript(input) + L";$outputFile=" + QuoteScript(output) +
                        L";$tag=" + QuoteScript(language) + LR"(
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
 $rows=New-Object 'System.Collections.Generic.List[string]'
 $rows.Add('KADR-OCR-2')
 $languages=[Windows.Media.Ocr.OcrEngine]::AvailableRecognizerLanguages
 $tab=[char]9
 function Clean([string]$text) { $text -replace '[\r\n\t]', ' ' }
 foreach ($lang in $languages) {
  $rows.Add('L'+$tab+$lang.LanguageTag+$tab+(Clean $lang.NativeName))
 }
 [IO.File]::WriteAllLines($outputFile,$rows,[Text.Encoding]::Unicode)
 if ($tag) {
  $selected=$languages | Where-Object { $_.LanguageTag -eq $tag } | Select-Object -First 1
  if ($null -eq $selected) { exit 2 }
  $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($selected)
 } else {
  $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromUserProfileLanguages()
  if ($null -eq $engine -and $languages.Count -gt 0) {
   $engine=[Windows.Media.Ocr.OcrEngine]::TryCreateFromLanguage($languages[0])
  }
 }
 if ($null -eq $engine) { exit 2 }
 $rows.Add('S'+$tab+$engine.RecognizerLanguage.LanguageTag)
 $file=Await ([Windows.Storage.StorageFile]::GetFileFromPathAsync($inputFile)) ([Windows.Storage.StorageFile])
 $stream=Await ($file.OpenAsync([Windows.Storage.FileAccessMode,Windows.Storage,ContentType=WindowsRuntime]::Read)) ([Windows.Storage.Streams.IRandomAccessStream])
 $decoder=Await ([Windows.Graphics.Imaging.BitmapDecoder]::CreateAsync($stream)) ([Windows.Graphics.Imaging.BitmapDecoder])
 $bitmap=Await ($decoder.GetSoftwareBitmapAsync([Windows.Graphics.Imaging.BitmapPixelFormat]::Bgra8,
  [Windows.Graphics.Imaging.BitmapAlphaMode]::Ignore)) ([Windows.Graphics.Imaging.SoftwareBitmap])
 $result=Await ($engine.RecognizeAsync($bitmap)) ([Windows.Media.Ocr.OcrResult])
 $number=0
 foreach ($line in $result.Lines) {
  $rows.Add('T'+$tab+(Clean $line.Text))
  foreach ($word in $line.Words) {
   $rect=$word.BoundingRect
   $coords='{0} {1} {2} {3} {4}' -f $number,[Math]::Floor($rect.X),[Math]::Floor($rect.Y),[Math]::Ceiling(($rect.X+$rect.Width)),[Math]::Ceiling(($rect.Y+$rect.Height))
   $rows.Add('W'+$tab+$coords+$tab+(Clean $word.Text))
  }
  $number++
 }
 [IO.File]::WriteAllLines($outputFile,$rows,[Text.Encoding]::Unicode)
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

}

OcrResult RecognizeImage(const Image& source, HANDLE cancel, const std::wstring& language) {
    OcrResult result;
    if (!source || !cancel) return result;
    wchar_t local[MAX_PATH]{}, input[MAX_PATH]{}, output[MAX_PATH]{};
    const DWORD size = GetTempPathW(MAX_PATH, local);
    if (size && size < MAX_PATH && GetTempFileNameW(local, L"Koi", 0, input)) {
        if (GetTempFileNameW(local, L"Kor", 0, output)) {
            const Image* image = &source;
            Image scaled;
            constexpr int edge = 2400;
            const int largest = std::max(source.width, source.height);
            if (largest > edge) {
                scaled = ResizeImage(source, std::max(1, MulDiv(source.width, edge, largest)),
                                    std::max(1, MulDiv(source.height, edge, largest)));
                image = &scaled;
            }
            if (WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) result.status = ERROR_CANCELLED;
            else if (SaveImageAs(*image, input, {})) {
                result.status = Recognize(input, output, cancel, language);
                if (result.status == ERROR_SUCCESS || result.status == ERROR_RESOURCE_LANG_NOT_FOUND) {
                    if (!ParseResult(ReadResultFile(output), result, {source.width, source.height},
                                     {image->width, image->height}) && result.status == ERROR_SUCCESS)
                        result.status = ERROR_INVALID_DATA;
                }
            }
            DeleteFileW(output);
        }
        DeleteFileW(input);
    }
    return result;
}

namespace {
unsigned __stdcall Run(void* data) {
    std::unique_ptr<Job> job(static_cast<Job*>(data));
    auto result = std::make_unique<OcrResult>(RecognizeImage(*job->image, job->cancel, job->language));
    if (PostMessageW(job->notify, job->completion, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
    return 0;
}
}

HANDLE StartOcr(HWND window, std::shared_ptr<const Image> image, HANDLE cancel, const std::wstring& language, UINT completion) {
    if (!image || !*image || !cancel) return nullptr;
    GdiFlush();
    auto job = std::make_unique<Job>(Job{std::move(image), window, cancel, language, completion});
    const auto thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Run, job.get(), CREATE_SUSPENDED, nullptr));
    if (!thread) return nullptr;
    job.release();
    ResumeThread(thread);
    return thread;
}
