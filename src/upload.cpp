#include "upload.h"

#include <bcrypt.h>
#include <winhttp.h>
#include <array>
#include <string_view>

namespace {
constexpr wchar_t Host[] = L"kappalol.com";
constexpr DWORD MaxSize = 100u * 1024 * 1024;

struct Internet {
    HINTERNET handle;
    ~Internet() { if (handle) WinHttpCloseHandle(handle); }
};

std::string NewBoundary() {
    std::array<UCHAR, 16> random{};
    if (BCryptGenRandom(nullptr, random.data(), DWORD(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        return {};
    std::string boundary = "Vyriz-";
    constexpr char hex[] = "0123456789abcdef";
    for (const auto byte : random) {
        boundary += hex[byte >> 4];
        boundary += hex[byte & 15];
    }
    return boundary;
}

// The API uses unescaped URL-safe tokens for these two fields.
std::wstring ReadToken(std::string_view json, std::string_view key) {
    auto begin = json.find(key);
    if (begin == json.npos) return {};
    begin = json.find_first_not_of(" \r\n\t", begin + key.size());
    if (begin == json.npos || json[begin] != ':') return {};
    begin = json.find_first_not_of(" \r\n\t", begin + 1);
    if (begin == json.npos || json[begin] != '"') return {};
    const auto end = json.find('"', ++begin);
    if (end == json.npos || end == begin || end - begin > 128) return {};
    const auto token = json.substr(begin, end - begin);
    if (token.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != json.npos)
        return {};
    return std::wstring(token.begin(), token.end());
}

bool Write(HINTERNET request, const char* data, DWORD size) {
    DWORD written = 0;
    return WinHttpWriteData(request, data, size, &written) && written == size;
}
}  // namespace

UploadedScreenshot UploadScreenshot(HANDLE file) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > MaxSize) return {};
    const auto boundary = NewBoundary();
    if (boundary.empty()) return {};
    const auto prefix = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"screenshot\"\r\n"
        "Content-Type: application/octet-stream\r\n\r\n";
    const auto suffix = "\r\n--" + boundary + "--\r\n";
    const auto headers = L"Content-Type: multipart/form-data; boundary=" + std::wstring(boundary.begin(), boundary.end());

    Internet session{WinHttpOpen(L"Vyriz screenshot upload/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 nullptr, nullptr, 0)};
    if (!session.handle || !WinHttpSetTimeouts(session.handle, 5000, 6000, 10000, 10000)) return {};
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        if (!WinHttpSetOption(session.handle, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) return {};
    }
    Internet connection{WinHttpConnect(session.handle, Host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.handle) return {};
    Internet request{WinHttpOpenRequest(connection.handle, L"POST", L"/api/upload", nullptr, nullptr,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!request.handle || !WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect)) ||
        !WinHttpSendRequest(request.handle, headers.c_str(), DWORD(headers.size()), WINHTTP_NO_REQUEST_DATA, 0,
                            DWORD(size.QuadPart + prefix.size() + suffix.size()), 0) ||
        !Write(request.handle, prefix.data(), DWORD(prefix.size()))) return {};

    std::array<char, 32768> buffer{};
    for (DWORD left = DWORD(size.QuadPart); left;) {
        DWORD bytes = 0;
        if (!ReadFile(file, buffer.data(), (std::min)(left, DWORD(buffer.size())), &bytes, nullptr) || !bytes ||
            !Write(request.handle, buffer.data(), bytes)) return {};
        left -= bytes;
    }
    if (!Write(request.handle, suffix.data(), DWORD(suffix.size())) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) return {};

    UploadedScreenshot result;
    DWORD length = sizeof(result.status);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &result.status, &length, WINHTTP_NO_HEADER_INDEX) ||
        result.status < 200 || result.status >= 300) return result;

    std::string response;
    for (;;) {
        DWORD bytes = 0;
        if (!WinHttpReadData(request.handle, buffer.data(), DWORD(buffer.size()), &bytes) ||
            response.size() + bytes > 8192) return result;
        if (!bytes) break;
        response.append(buffer.data(), bytes);
    }
    const auto id = ReadToken(response, "\"id\"");
    const auto key = ReadToken(response, "\"key\"");
    if (id.empty() || key.empty()) return result;
    const auto base = std::wstring(L"https://") + Host + L"/";
    result.link = base + id;
    result.deleteLink = base + L"delete?" + key;
    return result;
}
