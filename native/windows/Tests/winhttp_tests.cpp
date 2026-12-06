// WinHTTP GET rules through the injected transport seam: URL validation and cracking, the response cap, the
// timeout check and the public refusals. No test here opens a network connection: the fake transport answers
// in memory, and the only public call made is one that is refused before WinHTTP is used.
#include "TestHarness.h"
#include "Platform/WinHttpGet.h"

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
    bool oversizedRead = false;  // returns more bytes than requested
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
        if (failRead) {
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

TEST(winhttp_public_refuses_http_and_empty_urls)
{
    CHECK(!vitalis::WinHttpGetUtf8("http://example.invalid/", L"Vitalis/0.1.0", 10000).has_value());
    CHECK(!vitalis::WinHttpGetUtf8("", L"Vitalis/0.1.0", 10000).has_value());
    CHECK(!vitalis::WinHttpGetUtf8("https://example.invalid/", L"Vitalis/0.1.0", 0).has_value());
}
