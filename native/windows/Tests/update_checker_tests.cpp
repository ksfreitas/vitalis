// The update check through fakes only: a fake core (request URL and evaluation) and a fake transport. No test here
// makes a request. The outcome parser is checked on JSON shaped like the core's answer.
#include "TestHarness.h"
#include "Platform/UpdateChecker.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace {

using vitalis::HttpResponse;
using vitalis::UpdateChecker;
using vitalis::UpdateOutcome;

constexpr char kReleaseUrl[] = "https://api.github.com/repos/owner/repo/releases/latest";

struct FakeCore final : vitalis::IUpdateCore {
    std::optional<std::string> url;
    std::optional<std::string> evaluateNext = std::string(R"({"status":"up_to_date","latest":"0.1.0"})");
    int urlCalls = 0;
    int evaluateCalls = 0;
    uint16_t lastStatus = 0;
    std::string lastBody;
    int64_t lastNowMs = 0;

    std::optional<std::string> RequestUrl() override
    {
        ++urlCalls;
        return url;
    }

    std::optional<std::string> Evaluate(uint16_t status, std::string_view body, int64_t nowMs) override
    {
        ++evaluateCalls;
        lastStatus = status;
        lastBody = std::string(body);
        lastNowMs = nowMs;
        return evaluateNext;
    }
};

struct FakeHttp final : vitalis::IUpdateHttp {
    std::optional<HttpResponse> next = HttpResponse{200, "{}"};
    int calls = 0;
    std::string lastUrl;
    std::wstring lastUserAgent;
    unsigned lastTimeoutMs = 0;

    std::optional<HttpResponse> Get(std::string_view url, std::wstring_view userAgent, unsigned timeoutMs) override
    {
        ++calls;
        lastUrl = std::string(url);
        lastUserAgent = std::wstring(userAgent);
        lastTimeoutMs = timeoutMs;
        return next;
    }
};

// A core that is configured, answering "up_to_date" for version 0.1.0 by default.
FakeCore configuredCore()
{
    FakeCore core;
    core.url = std::string(kReleaseUrl);
    return core;
}

}  // namespace

TEST(update_checker_not_configured_makes_no_request_and_no_evaluation)
{
    FakeCore core;
    core.url = std::nullopt;
    FakeHttp http;
    UpdateChecker checker(core, http, "0.1.0");

    const std::optional<UpdateOutcome> outcome = checker.Check(1000);

    CHECK(outcome.has_value());
    if (outcome) {
        CHECK_EQ(outcome->status, "not_configured");
        CHECK(outcome->latest.empty());
        CHECK(outcome->releaseUrl.empty());
    }
    CHECK_EQ(core.urlCalls, 1);
    CHECK_EQ(http.calls, 0);
    CHECK_EQ(core.evaluateCalls, 0);
}

TEST(update_checker_requests_the_core_url_with_user_agent_and_ten_second_timeout)
{
    FakeCore core = configuredCore();
    FakeHttp http;
    UpdateChecker checker(core, http, "0.1.0");

    checker.Check(1000);

    CHECK_EQ(http.calls, 1);
    CHECK_EQ(http.lastUrl, std::string(kReleaseUrl));
    CHECK(http.lastUserAgent == L"Vitalis/0.1.0");
    CHECK_EQ(http.lastTimeoutMs, 10000u);
    CHECK_EQ(UpdateChecker::kTimeoutMs, 10000u);
}

TEST(update_checker_hands_status_body_and_clock_to_the_core)
{
    FakeCore core = configuredCore();
    core.evaluateNext = std::string(R"({"status":"up_to_date","latest":"0.1.0"})");
    FakeHttp http;
    http.next = HttpResponse{404, "{\"message\":\"Not Found\"}"};
    UpdateChecker checker(core, http, "0.1.0");

    checker.Check(1234567);

    CHECK_EQ(core.evaluateCalls, 1);
    CHECK_EQ(core.lastStatus, uint16_t{404});
    CHECK_EQ(core.lastBody, "{\"message\":\"Not Found\"}");
    CHECK_EQ(core.lastNowMs, int64_t{1234567});
}

TEST(update_checker_parses_update_available_with_latest_and_release_page)
{
    FakeCore core = configuredCore();
    core.evaluateNext = std::string(
        R"({"status":"update_available","latest":"0.2.0","release_url":"https://github.com/owner/repo/releases/tag/v0.2.0","cache":{"checked_at_ms":5,"latest":"0.2.0","ok":true}})");
    FakeHttp http;
    UpdateChecker checker(core, http, "0.1.0");

    const std::optional<UpdateOutcome> outcome = checker.Check(5);

    CHECK(outcome.has_value());
    if (outcome) {
        CHECK_EQ(outcome->status, "update_available");
        CHECK_EQ(outcome->latest, "0.2.0");
        CHECK_EQ(outcome->releaseUrl, "https://github.com/owner/repo/releases/tag/v0.2.0");
    }
}

TEST(update_checker_up_to_date_has_latest_and_no_release_page)
{
    FakeCore core = configuredCore();
    core.evaluateNext = std::string(R"({"status":"up_to_date","latest":"0.1.0","release_url":null,"cache":null})");
    FakeHttp http;
    UpdateChecker checker(core, http, "0.1.0");

    const std::optional<UpdateOutcome> outcome = checker.Check(5);

    CHECK(outcome.has_value());
    if (outcome) {
        CHECK_EQ(outcome->status, "up_to_date");
        CHECK_EQ(outcome->latest, "0.1.0");
        CHECK(outcome->releaseUrl.empty());
    }
}

TEST(update_checker_every_core_status_passes_through)
{
    const char* statuses[] = {"update_available", "up_to_date", "not_configured", "rate_limited", "not_found", "error"};
    for (const char* status : statuses) {
        FakeCore core = configuredCore();
        core.evaluateNext = std::string("{\"status\":\"") + status + "\"}";
        FakeHttp http;
        UpdateChecker checker(core, http, "0.1.0");

        const std::optional<UpdateOutcome> outcome = checker.Check(5);

        CHECK(outcome.has_value());
        if (outcome) {
            CHECK_EQ(outcome->status, std::string(status));
        }
    }
}

TEST(update_checker_transport_failure_is_nullopt_without_evaluation)
{
    FakeCore core = configuredCore();
    FakeHttp http;
    http.next = std::nullopt;
    UpdateChecker checker(core, http, "0.1.0");

    CHECK(!checker.Check(5).has_value());
    CHECK_EQ(http.calls, 1);
    CHECK_EQ(core.evaluateCalls, 0);
}

TEST(update_checker_refused_evaluation_is_nullopt)
{
    FakeCore core = configuredCore();
    core.evaluateNext = std::nullopt;
    FakeHttp http;
    UpdateChecker checker(core, http, "0.1.0");

    CHECK(!checker.Check(5).has_value());
    CHECK_EQ(core.evaluateCalls, 1);
}

TEST(update_checker_unreadable_outcome_is_nullopt)
{
    const char* unreadable[] = {"not json", "{}", R"({"status":5})", R"(["update_available"])", ""};
    for (const char* text : unreadable) {
        FakeCore core = configuredCore();
        core.evaluateNext = std::string(text);
        FakeHttp http;
        UpdateChecker checker(core, http, "0.1.0");

        CHECK(!checker.Check(5).has_value());
    }
}

TEST(update_checker_http_error_status_is_evaluated_not_failed)
{
    FakeCore core = configuredCore();
    core.evaluateNext = std::string(R"({"status":"error"})");
    FakeHttp http;
    http.next = HttpResponse{500, "boom"};
    UpdateChecker checker(core, http, "0.1.0");

    const std::optional<UpdateOutcome> outcome = checker.Check(5);

    CHECK(outcome.has_value());
    CHECK_EQ(core.lastStatus, uint16_t{500});
}

TEST(update_outcome_parser_reads_status_latest_and_release_url)
{
    const std::optional<UpdateOutcome> outcome = vitalis::ParseUpdateOutcome(
        R"({"status":"update_available","latest":"1.0.0","release_url":"https://example.test/r","cache":{"ok":true}})");
    CHECK(outcome.has_value());
    if (outcome) {
        CHECK_EQ(outcome->status, "update_available");
        CHECK_EQ(outcome->latest, "1.0.0");
        CHECK_EQ(outcome->releaseUrl, "https://example.test/r");
    }
}

TEST(update_outcome_parser_refuses_malformed_or_untyped_json)
{
    CHECK(!vitalis::ParseUpdateOutcome("").has_value());
    CHECK(!vitalis::ParseUpdateOutcome("{").has_value());
    CHECK(!vitalis::ParseUpdateOutcome(R"({"latest":"1.0.0"})").has_value());
    CHECK(!vitalis::ParseUpdateOutcome(R"({"status":true})").has_value());
    CHECK(!vitalis::ParseUpdateOutcome(R"({"status":"up_to_date","latest":7})").has_value());
    CHECK(!vitalis::ParseUpdateOutcome(R"({"status":"update_available","release_url":[]})").has_value());
}
