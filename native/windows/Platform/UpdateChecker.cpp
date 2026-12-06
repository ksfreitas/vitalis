#include "UpdateChecker.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vitalis {
namespace {

// "Vitalis/" followed by the core version. The version is ASCII, so each byte widens exactly.
std::wstring UserAgentFor(std::string_view installedVersion)
{
    std::wstring userAgent = L"Vitalis/";
    for (const char character : installedVersion) {
        userAgent.push_back(static_cast<wchar_t>(static_cast<unsigned char>(character)));
    }
    return userAgent;
}

}  // namespace

std::optional<HttpResponse> WinHttpUpdateHttp::Get(std::string_view url, std::wstring_view userAgent, unsigned timeoutMs)
{
    return WinHttpGetUtf8(url, userAgent, timeoutMs);
}

UpdateChecker::UpdateChecker(IUpdateCore& core, IUpdateHttp& http, std::string_view installedVersion)
    : core_(core), http_(http), userAgent_(UserAgentFor(installedVersion))
{
}

std::optional<UpdateOutcome> UpdateChecker::Check(int64_t nowMs)
{
    const std::optional<std::string> url = core_.RequestUrl();
    if (!url) {
        // "Not configured" is known without a request, so none is made.
        UpdateOutcome outcome;
        outcome.status = "not_configured";
        return outcome;
    }

    const std::optional<HttpResponse> response = http_.Get(*url, userAgent_, kTimeoutMs);
    if (!response) {
        return std::nullopt;
    }
    // The core evaluates the status and the body. The body is never logged here.
    const std::optional<std::string> evaluated = core_.Evaluate(response->status, response->body, nowMs);
    if (!evaluated) {
        return std::nullopt;
    }
    return ParseUpdateOutcome(*evaluated);
}

}  // namespace vitalis
