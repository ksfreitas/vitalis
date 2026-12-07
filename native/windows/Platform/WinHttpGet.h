#pragma once
// HTTPS GET through WinHTTP for the update check of the shells.
// The call blocks, so shells run it off the UI thread. It never throws; every refusal or transport failure
// comes back as std::nullopt.
//
// Rules: https only (other schemes are refused before any network use); no credentials in the URL; no cookies;
// redirects are followed only to https; the body is capped at 1 MiB, and a longer body is a failure, not a
// truncated answer; resolve, connect, send and receive all use the same timeout; the default proxy settings apply.
//
// The winhttp_detail namespace is the seam the tests use (tests.exe makes no network requests). Shells call only
// WinHttpGetUtf8.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vitalis {

struct HttpResponse {
    uint16_t status = 0;
    std::string body;
};

// GET of an https url (UTF-8) with userAgent as the User-Agent header. timeoutMs bounds each phase of the exchange.
// Any HTTP status is returned as the answer; only a refusal or a transport failure is nullopt.
std::optional<HttpResponse> WinHttpGetUtf8(std::string_view url, std::wstring_view userAgent, unsigned timeoutMs);

namespace winhttp_detail {

// Largest response body accepted, in bytes.
inline constexpr std::size_t kBodyCapBytes = 1024 * 1024;
// Largest URL accepted, in bytes.
inline constexpr std::size_t kMaxUrlBytes = 8192;
// Largest timeout accepted, in milliseconds. Zero is refused.
inline constexpr unsigned kMaxTimeoutMs = 60000;
// Largest piece of body requested from the transport at a time.
inline constexpr std::size_t kChunkBytes = 16384;

// The per-request settings that the WinHTTP transport applies to every request, as WinHTTP flag values (the
// WINHTTP_DISABLE_COOKIES feature and the WINHTTP_OPTION_REDIRECT_POLICY option). Exposed so the tests can pin them.
struct RequestPolicy {
    unsigned long disableFeatures = 0;  // no cookie store
    unsigned long redirectPolicy = 0;   // redirects are never followed from https to http
};
RequestPolicy DefaultRequestPolicy();

// A parsed https URL: what a transport needs to connect and send the request.
struct HttpsTarget {
    std::wstring host;
    std::wstring path;  // starts with '/' and includes the query; "/" when the URL has no path
    uint16_t port = 443;
};

// The transport seam. The real implementation wraps a WinHTTP session; the tests use a fake.
class IHttpTransport {
public:
    virtual ~IHttpTransport() = default;
    // Sends the GET and returns the status code of the answer, or nullopt on any transport failure.
    virtual std::optional<uint16_t> Send(const HttpsTarget& target, std::wstring_view userAgent,
                                         unsigned timeoutMs) = 0;
    // Returns the next piece of the body, at most maxBytes long. An empty string means the end of the body.
    // Nullopt on a transport failure.
    virtual std::optional<std::string> Read(std::size_t maxBytes) = 0;
};

// Accepts an https URL of printable ASCII without credentials and cracks it into host, port and path. No network.
std::optional<HttpsTarget> ParseHttpsUrl(std::string_view url);

// Appends chunk to body when the result stays within cap bytes. Otherwise body is left unchanged and false is returned.
bool AppendCapped(std::string& body, std::string_view chunk, std::size_t cap);

// The whole exchange over an injected transport: validates the url and the timeout, then Send, then Read until the
// end of the body under kBodyCapBytes. A refused url or timeout never reaches the transport.
std::optional<HttpResponse> GetHttpsWith(IHttpTransport& transport, std::string_view url, std::wstring_view userAgent,
                                         unsigned timeoutMs);

}  // namespace winhttp_detail

}  // namespace vitalis
