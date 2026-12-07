#include "WinHttpGet.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#pragma comment(lib, "winhttp.lib")

namespace vitalis {
namespace winhttp_detail {
namespace {

// The URL is widened from ASCII only, so every byte outside printable ASCII or a space is refused before use.
constexpr unsigned char kFirstPrintable = 0x21;
constexpr unsigned char kLastPrintable = 0x7E;

// Closes a WinHTTP handle. WinHTTP handles are void pointers, so the deleter takes void*.
struct HandleCloser {
    void operator()(void* handle) const { WinHttpCloseHandle(handle); }
};

// Declared in open order, so the request closes before its connection, and the connection before its session.
using Handle = std::unique_ptr<void, HandleCloser>;

// The WinHTTP side of IHttpTransport: a synchronous session, one connection and one request per call.
class WinHttpTransport final : public IHttpTransport {
public:
    std::optional<uint16_t> Send(const HttpsTarget& target, std::wstring_view userAgent, unsigned timeoutMs) override
    {
        // WinHTTP reads these as NUL-terminated strings, and the views are not.
        const std::wstring agent(userAgent);
        const std::wstring host(target.host);
        const std::wstring path(target.path);
        const int timeout = static_cast<int>(timeoutMs);

        session_.reset(WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                   WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session_) {
            return std::nullopt;
        }
        // Resolve, connect, send and receive share the one timeout.
        if (!WinHttpSetTimeouts(session_.get(), timeout, timeout, timeout, timeout)) {
            return std::nullopt;
        }

        connection_.reset(WinHttpConnect(session_.get(), host.c_str(), target.port, 0));
        if (!connection_) {
            return std::nullopt;
        }

        request_.reset(WinHttpOpenRequest(connection_.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!request_) {
            return std::nullopt;
        }

        // No cookie store, so nothing from an earlier answer goes back out. Redirects are followed, but never from https
        // to http. Certificate validation stays on (the default).
        const RequestPolicy policy = DefaultRequestPolicy();
        DWORD disableCookies = static_cast<DWORD>(policy.disableFeatures);
        if (!WinHttpSetOption(request_.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disableCookies,
                              static_cast<DWORD>(sizeof(disableCookies)))) {
            return std::nullopt;
        }
        DWORD redirectPolicy = static_cast<DWORD>(policy.redirectPolicy);
        if (!WinHttpSetOption(request_.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy,
                              static_cast<DWORD>(sizeof(redirectPolicy)))) {
            return std::nullopt;
        }

        if (!WinHttpSendRequest(request_.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            return std::nullopt;
        }
        if (!WinHttpReceiveResponse(request_.get(), nullptr)) {
            return std::nullopt;
        }

        DWORD status = 0;
        DWORD statusSize = static_cast<DWORD>(sizeof(status));
        if (!WinHttpQueryHeaders(request_.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            return std::nullopt;
        }
        return static_cast<uint16_t>(status);
    }

    std::optional<std::string> Read(std::size_t maxBytes) override
    {
        if (!request_ || maxBytes == 0 || maxBytes > kChunkBytes) {
            return std::nullopt;
        }
        std::string chunk(maxBytes, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request_.get(), chunk.data(), static_cast<DWORD>(maxBytes), &read)) {
            return std::nullopt;
        }
        chunk.resize(static_cast<std::size_t>(read));
        return chunk;
    }

private:
    Handle session_;
    Handle connection_;
    Handle request_;
};

}  // namespace

RequestPolicy DefaultRequestPolicy()
{
    return RequestPolicy{static_cast<unsigned long>(WINHTTP_DISABLE_COOKIES),
                         static_cast<unsigned long>(WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP)};
}

std::optional<HttpsTarget> ParseHttpsUrl(std::string_view url)
{
    if (url.empty() || url.size() > kMaxUrlBytes) {
        return std::nullopt;
    }
    std::wstring wide;
    wide.reserve(url.size());
    for (const char character : url) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte < kFirstPrintable || byte > kLastPrintable) {
            return std::nullopt;
        }
        wide.push_back(static_cast<wchar_t>(byte));
    }

    // Asking for pointers into wide (the -1 lengths) instead of copies. The user name and password lengths are
    // requested too, so that credentials can be detected.
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUserNameLength = static_cast<DWORD>(-1);
    parts.dwPasswordLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts)) {
        return std::nullopt;
    }
    if (parts.nScheme != INTERNET_SCHEME_HTTPS) {
        return std::nullopt;
    }
    if (parts.lpszHostName == nullptr || parts.dwHostNameLength == 0) {
        return std::nullopt;
    }
    if (parts.dwUserNameLength != 0 || parts.dwPasswordLength != 0) {
        return std::nullopt;
    }
    if (parts.nPort == 0) {
        return std::nullopt;
    }

    HttpsTarget target;
    target.host.assign(parts.lpszHostName, parts.dwHostNameLength);
    target.port = parts.nPort;
    if (parts.lpszUrlPath != nullptr) {
        target.path.assign(parts.lpszUrlPath, parts.dwUrlPathLength);
    }
    if (parts.lpszExtraInfo != nullptr) {
        target.path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    }
    if (target.path.empty()) {
        target.path = L"/";
    }
    return target;
}

bool AppendCapped(std::string& body, std::string_view chunk, std::size_t cap)
{
    if (body.size() > cap || chunk.size() > cap - body.size()) {
        return false;
    }
    body.append(chunk);
    return true;
}

std::optional<HttpResponse> GetHttpsWith(IHttpTransport& transport, std::string_view url, std::wstring_view userAgent,
                                         unsigned timeoutMs)
{
    if (timeoutMs == 0 || timeoutMs > kMaxTimeoutMs) {
        return std::nullopt;
    }
    const std::optional<HttpsTarget> target = ParseHttpsUrl(url);
    if (!target) {
        return std::nullopt;
    }

    const std::optional<uint16_t> status = transport.Send(*target, userAgent, timeoutMs);
    if (!status) {
        return std::nullopt;
    }
    HttpResponse response;
    response.status = *status;
    for (;;) {
        const std::optional<std::string> chunk = transport.Read(kChunkBytes);
        if (!chunk || chunk->size() > kChunkBytes) {
            return std::nullopt;
        }
        if (chunk->empty()) {
            break;
        }
        // A body over the cap is a failure, not a truncated answer.
        if (!AppendCapped(response.body, *chunk, kBodyCapBytes)) {
            return std::nullopt;
        }
    }
    return response;
}

}  // namespace winhttp_detail

std::optional<HttpResponse> WinHttpGetUtf8(std::string_view url, std::wstring_view userAgent, unsigned timeoutMs)
{
    // Nothing reaches the network for a refused url or timeout: the checks run before the session is opened.
    try {
        winhttp_detail::WinHttpTransport transport;
        return winhttp_detail::GetHttpsWith(transport, url, userAgent, timeoutMs);
    } catch (...) {
        return std::nullopt;
    }
}

}  // namespace vitalis
