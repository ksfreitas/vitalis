#pragma once
// The update check of the shells (ADR 0006; contracts.md, "GitHub releases (update check)"). The core supplies the
// request URL and evaluates the answer; this unit performs the GET through an injected transport. Nothing is
// downloaded or installed. Check blocks on the network: call it off the UI thread.
#include "CoreJson.h"
#include "WinHttpGet.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace vitalis {

// The core side of the check. The settings core implements it; the tests use a fake.
class IUpdateCore {
public:
    virtual ~IUpdateCore() = default;
    // The release check URL (vt_update_request), or nullopt while the build has no repository: "not configured".
    virtual std::optional<std::string> RequestUrl() = 0;
    // Evaluates the answer (vt_update_evaluate) and returns the outcome JSON, or nullopt when the core refuses it.
    virtual std::optional<std::string> Evaluate(uint16_t httpStatus, std::string_view body, int64_t nowMs) = 0;
};

// The HTTP side of the check. WinHttpUpdateHttp is the real one; the tests use a fake.
class IUpdateHttp {
public:
    virtual ~IUpdateHttp() = default;
    // A GET of url with the given User-Agent. Nullopt on any refusal or transport failure.
    virtual std::optional<HttpResponse> Get(std::string_view url, std::wstring_view userAgent, unsigned timeoutMs) = 0;
};

// The real transport: WinHttpGetUtf8.
class WinHttpUpdateHttp final : public IUpdateHttp {
public:
    std::optional<HttpResponse> Get(std::string_view url, std::wstring_view userAgent, unsigned timeoutMs) override;
};

class UpdateChecker {
public:
    // The timeout of the GET, in milliseconds (resolve, connect, send and receive).
    static constexpr unsigned kTimeoutMs = 10000;

    // installedVersion is the core version without a prefix, e.g. "0.1.0". The User-Agent is "Vitalis/<version>".
    UpdateChecker(IUpdateCore& core, IUpdateHttp& http, std::string_view installedVersion);

    // One check. Returns the outcome the core reports, or nullopt when the check failed: the transport failed, the
    // core refused the answer, or the outcome does not parse. "not_configured" is an outcome, and it makes no request.
    std::optional<UpdateOutcome> Check(int64_t nowMs);

private:
    IUpdateCore& core_;
    IUpdateHttp& http_;
    std::wstring userAgent_;
};

}  // namespace vitalis
