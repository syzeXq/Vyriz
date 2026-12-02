#include "upload.h"

#include <bcrypt.h>
#include <winhttp.h>
#include <algorithm>
#include <array>
#include <cwchar>
#include <string_view>
#include <utility>

namespace {
constexpr wchar_t BasePicHost[] = L"basepic.com";
constexpr wchar_t KappaHost[] = L"kappalol.com";

struct Internet {
    HINTERNET handle;
    ~Internet() { if (handle) WinHttpCloseHandle(handle); }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
    explicit Internet(HINTERNET value) : handle(value) {}
};

HINTERNET OpenSession() {
    HINTERNET session = WinHttpOpen(L"Vyriz screenshot upload/2", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    nullptr, nullptr, 0);
    if (!session) return nullptr;
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (WinHttpSetTimeouts(session, 5000, 6000, 10000, 10000)) {
        if (WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) return session;
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        if (WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) return session;
    }
    WinHttpCloseHandle(session);
    return nullptr;
}

HINTERNET OpenRequest(HINTERNET connection, const wchar_t* method, const std::wstring& path) {
    const auto request = WinHttpOpenRequest(connection, method, path.c_str(), nullptr, nullptr,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!request || WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect))) return request;
    WinHttpCloseHandle(request);
    return nullptr;
}

DWORD Status(HINTERNET request) {
    DWORD code = 0, length = sizeof(code);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              WINHTTP_HEADER_NAME_BY_INDEX, &code, &length, WINHTTP_NO_HEADER_INDEX)) return 0;
    return code;
}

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

constexpr std::wstring_view TokenCharacters = L"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-";

bool IsToken(std::wstring_view token) {
    return !token.empty() && token.size() <= 128 && token.find_first_not_of(TokenCharacters) == token.npos;
}

std::wstring ReadString(std::string_view json, std::string_view key) {
    auto begin = json.find(key);
    if (begin == json.npos) return {};
    begin = json.find_first_not_of(" \r\n\t", begin + key.size());
    if (begin == json.npos || json[begin] != ':') return {};
    begin = json.find_first_not_of(" \r\n\t", begin + 1);
    if (begin == json.npos || json[begin] != '"') return {};
    const auto end = json.find('"', ++begin);
    if (end == json.npos || end - begin > 512) return {};
    const auto value = json.substr(begin, end - begin);
    return std::wstring(value.begin(), value.end());
}

bool Write(HINTERNET request, const char* data, DWORD size) {
    DWORD written = 0;
    return WinHttpWriteData(request, data, size, &written) && written == size;
}

bool Send(HINTERNET request, const std::wstring& headers = {}, DWORD bytes = 0) {
    return WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                              DWORD(headers.size()), WINHTTP_NO_REQUEST_DATA, 0, bytes, 0) != FALSE;
}

bool OpensInline(HINTERNET connection, const std::wstring& path, const wchar_t* mime) {
    Internet request{OpenRequest(connection, L"HEAD", path)};
    if (!request.handle || !Send(request.handle) || !WinHttpReceiveResponse(request.handle, nullptr) ||
        Status(request.handle) != 200) return false;

    wchar_t type[128]{};
    DWORD size = sizeof(type);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CONTENT_TYPE, nullptr, type, &size, nullptr)) return false;
    if (auto* separator = std::wcschr(type, L';')) *separator = L'\0';
    if (_wcsicmp(type, mime) != 0) return false;

    wchar_t disposition[512]{};
    size = sizeof(disposition);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_CUSTOM, L"Content-Disposition", disposition, &size, nullptr))
        return GetLastError() == ERROR_WINHTTP_HEADER_NOT_FOUND;
    if (auto* separator = std::wcschr(disposition, L';')) *separator = L'\0';
    return _wcsicmp(disposition, L"inline") == 0;
}

bool Delete(HINTERNET connection, bool basePic, const std::wstring& id, const std::wstring& key) {
    if (!IsToken(key) || (basePic && !IsToken(id))) return false;
    const std::wstring path = basePic ? L"/api/v1/images/" + id : L"/api/delete?key=" + key;
    Internet request{OpenRequest(connection, basePic ? L"DELETE" : L"GET", path)};
    if (!request.handle || !Send(request.handle, basePic ? L"X-Delete-Key: " + key : L"") ||
        !WinHttpReceiveResponse(request.handle, nullptr)) return false;
    const auto status = Status(request.handle);
    return status >= 200 && status < 300;
}
}  // namespace

const wchar_t* UploadProviderName(UploadProvider provider) {
    return provider == UploadProvider::Kappa ? L"Kappa (kappalol.com)" : L"BasePic";
}

bool DeleteBasePicImage(const UploadedScreenshot& image) {
    Internet session{OpenSession()};
    if (!session.handle) return false;
    Internet connection{WinHttpConnect(session.handle, BasePicHost, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    return connection.handle && Delete(connection.handle, true, image.id, image.deleteKey);
}

UploadedScreenshot UploadScreenshot(HANDLE file, UploadProvider provider, bool jpeg) {
    const bool basePic = provider == UploadProvider::BasePic;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) return {};
    UploadedScreenshot result;
    if (size.QuadPart > (basePic ? 50000000 : 100 * 1024 * 1024)) {
        result.status = 413;
        return result;
    }

    const wchar_t* host = basePic ? BasePicHost : KappaHost;
    const wchar_t* mime = jpeg ? L"image/jpeg" : L"image/png";
    const std::wstring filename = jpeg ? L"screenshot.jpg" : L"screenshot.png";
    std::wstring headers;
    std::string prefix, suffix;
    if (basePic) {
        headers = std::wstring(L"Content-Type: ") + mime;
    } else {
        const auto boundary = NewBoundary();
        if (boundary.empty()) return {};
        prefix = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"" +
            std::string(filename.begin(), filename.end()) + "\"\r\nContent-Type: " +
            (jpeg ? "image/jpeg" : "image/png") + "\r\n\r\n";
        suffix = "\r\n--" + boundary + "--\r\n";
        headers = L"Content-Type: multipart/form-data; boundary=" + std::wstring(boundary.begin(), boundary.end());
    }

    Internet session{OpenSession()};
    if (!session.handle) return {};
    Internet connection{WinHttpConnect(session.handle, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection.handle) return {};
    Internet request{OpenRequest(connection.handle, L"POST",
                                 basePic ? L"/api/v1/images?filename=" + filename : L"/api/upload")};
    if (!request.handle || !Send(request.handle, headers, DWORD(size.QuadPart + prefix.size() + suffix.size())) ||
        (!prefix.empty() && !Write(request.handle, prefix.data(), DWORD(prefix.size())))) return {};

    std::array<char, 32768> buffer{};
    for (DWORD left = DWORD(size.QuadPart); left;) {
        DWORD bytes = 0;
        if (!ReadFile(file, buffer.data(), (std::min)(left, DWORD(buffer.size())), &bytes, nullptr) || !bytes ||
            !Write(request.handle, buffer.data(), bytes)) return {};
        left -= bytes;
    }
    if ((!suffix.empty() && !Write(request.handle, suffix.data(), DWORD(suffix.size()))) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) return {};
    const auto status = Status(request.handle);
    if (status < 200 || status >= 300) {
        result.status = status;
        return result;
    }

    std::string response;
    for (;;) {
        DWORD bytes = 0;
        if (!WinHttpReadData(request.handle, buffer.data(), DWORD(buffer.size()), &bytes) ||
            response.size() + bytes > 8192) return {};
        if (!bytes) break;
        response.append(buffer.data(), bytes);
    }
    const auto id = ReadString(response, "\"id\"");
    const auto key = ReadString(response, basePic ? "\"delete_key\"" : "\"key\"");
    if (!IsToken(id) || !IsToken(key)) return {};
    const auto origin = std::wstring(L"https://") + host;
    const auto path = basePic ? L"/" + id + L"/" + filename : L"/" + id + (jpeg ? L".jpg" : L".png");
    if ((basePic && ReadString(response, "\"image_url\"") != origin + path) ||
        !OpensInline(connection.handle, path, mime)) {
        Delete(connection.handle, basePic, id, key);
        result.inlineFailed = true;
        return result;
    }
    result.link = origin + path;
    if (basePic) {
        result.id = id;
        result.deleteKey = key;
    } else result.deleteLink = origin + L"/delete?" + key;
    return result;
}
