// WinHTTP GET rules through the injected transport seam: URL validation and cracking, the response cap, the
// timeout check, the per-request policy and the public refusals. No test here opens a network connection: the fake
// transport answers in memory, and every public call made is refused before WinHTTP is used.
#include "TestHarness.h"
#include "Platform/WinHttpGet.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace {

using vitalis::HttpResponse;
namespace detail = vitalis::winhttp_detail;
using detail::HttpsTarget;

// Serves a fixed body in pieces of at most the requested size, like a real answer would.
struct FakeTransport final : detail::IHttpTransport {
    std::optional<uint16_t> sendStatus = uint16_t{200};
    bool failRead = false;
    bool failReadAfterData = false;  // the first read serves data, the next one fails
    bool oversizedRead = false;      // returns more bytes than requested
    std::string served;
    std::size_t offset = 0;
    int sendCalls = 0;
    int readCalls = 0;
    std::optional<HttpsTarget> lastTarget;
    std::wstring lastUserAgent;
    unsigned lastTimeoutMs = 0;

    std::optional<uint16_t> Send(const HttpsTarget& target, std::wstring_view userAgent, unsigned timeoutMs) override
    {
        ++sendCalls;
        lastTarget = target;
        lastUserAgent = std::wstring(userAgent);
        lastTimeoutMs = timeoutMs;
        return sendStatus;
    }

    std::optional<std::string> Read(std::size_t maxBytes) override
    {
        ++readCalls;
        if (failRead || (failReadAfterData && offset > 0)) {
            return std::nullopt;
        }
        if (oversizedRead) {
            return std::string(maxBytes + 1, 'x');
        }
        const std::size_t count = std::min(maxBytes, served.size() - offset);
        std::string piece = served.substr(offset, count);
        offset += count;
        return piece;
    }
};

std::string repeat(char value, std::size_t count)
{
    return std::string(count, value);
}

}  // namespace

// ---- URL validation and cracking (pure) ----

TEST(winhttp_url_cracks_host_port_and_path)
{
    const std::optional<HttpsTarget> target =
        detail::ParseHttpsUrl("https://api.github.com/repos/owner/repo/releases/latest");
    CHECK(target.has_value());
    if (target) {
        CHECK(target->host == L"api.github.com");
        CHECK(target->path == L"/repos/owner/repo/releases/latest");
        CHECK_EQ(target->port, uint16_t{443});
    }
}

TEST(winhttp_url_defaults_path_to_slash)
{
    const std::optional<HttpsTarget> target = detail::ParseHttpsUrl("https://example.test");
    CHECK(target.has_value());
    if (target) {
        CHECK(target->path == L"/");
    }
}

TEST(winhttp_url_keeps_explicit_port)
{
    const std::optional<HttpsTarget> target = detail::ParseHttpsUrl("https://example.test:8443/a");
    CHECK(target.has_value());
    if (target) {
        CHECK_EQ(target->port, uint16_t{8443});
        CHECK(target->host == L"example.test");
        CHECK(target->path == L"/a");
    }
}

TEST(winhttp_url_keeps_query_in_path)
{
    const std::optional<HttpsTarget> target = detail::ParseHttpsUrl("https://example.test/v1/search?name=Porto");
    CHECK(target.has_value());
    if (target) {
        CHECK(target->path == L"/v1/search?name=Porto");
    }
}

TEST(winhttp_url_accepts_uppercase_scheme)
{
    CHECK(detail::ParseHttpsUrl("HTTPS://example.test/x").has_value());
}

TEST(winhttp_url_refuses_other_schemes)
{
    CHECK(!detail::ParseHttpsUrl("http://example.test/").has_value());
    CHECK(!detail::ParseHttpsUrl("ftp://example.test/file").has_value());
    CHECK(!detail::ParseHttpsUrl("file:///C:/Windows/win.ini").has_value());
    CHECK(!detail::ParseHttpsUrl("javascript:alert(1)").has_value());
    CHECK(!detail::ParseHttpsUrl("//example.test/").has_value());
}

TEST(winhttp_url_refuses_missing_host)
{
    CHECK(!detail::ParseHttpsUrl("https://").has_value());
    CHECK(!detail::ParseHttpsUrl("https:///path").has_value());
}

TEST(winhttp_url_refuses_credentials)
{
    CHECK(!detail::ParseHttpsUrl("https://user:secret@example.test/").has_value());
    CHECK(!detail::ParseHttpsUrl("https://user@example.test/").has_value());
}

TEST(winhttp_url_refuses_spaces_control_and_non_ascii)
{
    CHECK(!detail::ParseHttpsUrl(" https://example.test/").has_value());
    CHECK(!detail::ParseHttpsUrl("https://example.test/a b").has_value());
    CHECK(!detail::ParseHttpsUrl("https://example.test/a\r\nHost: evil").has_value());
    CHECK(!detail::ParseHttpsUrl("https://example.test/\x01").has_value());
    CHECK(!detail::ParseHttpsUrl("https://exemplo.test/caf\xC3\xA9").has_value());
}

TEST(winhttp_url_refuses_empty_and_too_long)
{
    CHECK(!detail::ParseHttpsUrl("").has_value());
    const std::string tooLong = "https://example.test/" + repeat('a', detail::kMaxUrlBytes);
    CHECK(!detail::ParseHttpsUrl(tooLong).has_value());
}

// A URL of exactly the limit is accepted; the test URL prefix "https://example.test/" is 21 bytes.
TEST(winhttp_url_accepts_exactly_the_length_limit)
{
    const std::string atLimit = "https://example.test/" + repeat('a', detail::kMaxUrlBytes - 21);
    CHECK_EQ(atLimit.size(), detail::kMaxUrlBytes);
    CHECK(detail::ParseHttpsUrl(atLimit).has_value());
}

// Port 0 is refused, whether WinHTTP reports it as 0 or refuses the URL.
TEST(winhttp_url_refuses_port_zero)
{
    CHECK(!detail::ParseHttpsUrl("https://example.test:0/").has_value());
}

// ---- response cap (pure) ----

TEST(winhttp_cap_appends_within_limit)
{
    std::string body = "ab";
    CHECK(detail::AppendCapped(body, "cd", 4));
    CHECK_EQ(body, "abcd");
}

TEST(winhttp_cap_accepts_exactly_the_limit)
{
    std::string body;
    CHECK(detail::AppendCapped(body, repeat('x', 1024), 1024));
    CHECK_EQ(body.size(), std::size_t{1024});
}

TEST(winhttp_cap_refuses_overflow_and_keeps_body)
{
    std::string body = "abc";
    CHECK(!detail::AppendCapped(body, "defg", 6));
    CHECK_EQ(body, "abc");
}

// ---- exchange through the fake transport ----

TEST(winhttp_exchange_joins_chunks_and_returns_status)
{
    FakeTransport transport;
    transport.served = "{\"tag_name\":\"v1.2.3\"}";
    const std::optional<HttpResponse> response = detail::GetHttpsWith(
        transport, "https://api.github.com/repos/o/r/releases/latest", L"Vitalis/0.1.0", 10000);
    CHECK(response.has_value());
    if (response) {
        CHECK_EQ(response->status, uint16_t{200});
        CHECK_EQ(response->body, transport.served);
    }
    CHECK_EQ(transport.sendCalls, 1);
}

TEST(winhttp_exchange_passes_target_user_agent_and_timeout)
{
    FakeTransport transport;
    transport.sendStatus = uint16_t{404};
    const std::optional<HttpResponse> response =
        detail::GetHttpsWith(transport, "https://api.github.com/repos/o/r/releases/latest", L"Vitalis/0.1.0", 10000);
    CHECK(response.has_value());
    if (response) {
        CHECK_EQ(response->status, uint16_t{404});
    }
    CHECK(transport.lastTarget.has_value());
    if (transport.lastTarget) {
        CHECK(transport.lastTarget->host == L"api.github.com");
        CHECK(transport.lastTarget->path == L"/repos/o/r/releases/latest");
        CHECK_EQ(transport.lastTarget->port, uint16_t{443});
    }
    CHECK(transport.lastUserAgent == L"Vitalis/0.1.0");
    CHECK_EQ(transport.lastTimeoutMs, 10000u);
}

TEST(winhttp_exchange_accepts_body_of_exactly_the_cap)
{
    FakeTransport transport;
    transport.served = repeat('y', detail::kBodyCapBytes);
    const std::optional<HttpResponse> response =
        detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 10000);
    CHECK(response.has_value());
    if (response) {
        CHECK_EQ(response->body.size(), detail::kBodyCapBytes);
    }
}

TEST(winhttp_exchange_refuses_body_one_byte_over_the_cap)
{
    FakeTransport transport;
    transport.served = repeat('y', detail::kBodyCapBytes + 1);
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 10000).has_value());
}

TEST(winhttp_exchange_fails_when_send_fails)
{
    FakeTransport transport;
    transport.sendStatus = std::nullopt;
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 10000).has_value());
    CHECK_EQ(transport.readCalls, 0);
}

TEST(winhttp_exchange_fails_when_read_fails)
{
    FakeTransport transport;
    transport.failRead = true;
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 10000).has_value());
}

TEST(winhttp_exchange_fails_on_read_larger_than_requested)
{
    FakeTransport transport;
    transport.oversizedRead = true;
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 10000).has_value());
}

// A read that fails after part of the body arrived is a failure, not a truncated answer.
TEST(winhttp_exchange_fails_when_read_fails_after_part_of_body)
{
    FakeTransport transport;
    transport.served = repeat('z', detail::kChunkBytes + 10);
    transport.failReadAfterData = true;
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 10000).has_value());
    CHECK_EQ(transport.readCalls, 2);
}

// The timeout bounds are inclusive: 1 ms and the largest accepted value both reach the transport.
TEST(winhttp_exchange_accepts_timeout_bounds)
{
    FakeTransport transport;
    CHECK(detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 1).has_value());
    CHECK_EQ(transport.lastTimeoutMs, 1u);
    CHECK(detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", detail::kMaxTimeoutMs).has_value());
    CHECK_EQ(transport.lastTimeoutMs, detail::kMaxTimeoutMs);
    CHECK_EQ(transport.sendCalls, 2);
}

// Cookies stay off and a redirect never goes from https to http. The values are the WinHTTP flags the transport sets
// on every request.
TEST(winhttp_request_policy_disables_cookies_and_https_downgrade)
{
    const detail::RequestPolicy policy = detail::DefaultRequestPolicy();
    CHECK_EQ(policy.disableFeatures, static_cast<unsigned long>(WINHTTP_DISABLE_COOKIES));
    CHECK_EQ(policy.redirectPolicy, static_cast<unsigned long>(WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP));
}

TEST(winhttp_exchange_refuses_http_without_touching_transport)
{
    FakeTransport transport;
    CHECK(!detail::GetHttpsWith(transport, "http://example.test/", L"Vitalis/0.1.0", 10000).has_value());
    CHECK_EQ(transport.sendCalls, 0);
    CHECK_EQ(transport.readCalls, 0);
}

TEST(winhttp_exchange_refuses_timeout_out_of_range)
{
    FakeTransport transport;
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0", 0).has_value());
    CHECK(!detail::GetHttpsWith(transport, "https://example.test/", L"Vitalis/0.1.0",
                                detail::kMaxTimeoutMs + 1)
             .has_value());
    CHECK_EQ(transport.sendCalls, 0);
}

// ---- public entry point, refusals only: nothing here reaches the network ----

TEST(winhttp_public_refuses_http_empty_url_and_zero_timeout)
{
    CHECK(!vitalis::WinHttpGetUtf8("http://example.invalid/", L"Vitalis/0.1.0", 10000).has_value());
    CHECK(!vitalis::WinHttpGetUtf8("", L"Vitalis/0.1.0", 10000).has_value());
    CHECK(!vitalis::WinHttpGetUtf8("https://example.invalid/", L"Vitalis/0.1.0", 0).has_value());
}
