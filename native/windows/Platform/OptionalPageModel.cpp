// The rules of the Optional and About pages. See OptionalPageModel.h for the contract of each function.
#include "OptionalPageModel.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace vitalis::settings {

namespace {

// The fps reasons of contracts.md that change the card.
constexpr std::string_view kReasonNeedsPerfLogUsers = "needs_perf_log_users";
constexpr std::string_view kReasonUnsupportedOs = "unsupported_os";

// The placeholder of a localized text that takes one value.
constexpr std::wstring_view kPlaceholder = L"{0}";

bool IsDigit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

bool IsAsciiLetter(wchar_t c)
{
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

bool IsHexDigit(wchar_t c)
{
    return IsDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

// A dotted IPv4 address: four decimal parts from 0 to 255, without leading zeros.
bool IsIpv4(std::wstring_view text)
{
    std::size_t parts = 0;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = text.find(L'.', start);
        const std::size_t length = dot == std::wstring_view::npos ? std::wstring_view::npos : dot - start;
        const std::wstring_view part = text.substr(start, length);
        if (part.empty() || part.size() > 3) {
            return false;
        }
        unsigned value = 0;
        for (const wchar_t c : part) {
            if (!IsDigit(c)) {
                return false;
            }
            value = value * 10 + static_cast<unsigned>(c - L'0');
        }
        if (value > 255 || (part.size() > 1 && part[0] == L'0')) {
            return false;
        }
        ++parts;
        if (dot == std::wstring_view::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts == 4;
}

// Checks one side of an IPv6 gap and adds its number of groups. An IPv4 tail counts as two groups.
bool CheckIpv6Side(std::wstring_view side, bool mayEndWithIpv4, std::size_t& groups)
{
    if (side.empty()) {
        return true;
    }
    std::size_t start = 0;
    while (true) {
        const std::size_t colon = side.find(L':', start);
        const bool last = colon == std::wstring_view::npos;
        const std::size_t length = last ? std::wstring_view::npos : colon - start;
        const std::wstring_view token = side.substr(start, length);
        if (last && mayEndWithIpv4 && token.find(L'.') != std::wstring_view::npos) {
            if (!IsIpv4(token)) {
                return false;
            }
            groups += 2;
        } else {
            if (token.empty() || token.size() > 4) {
                return false;
            }
            for (const wchar_t c : token) {
                if (!IsHexDigit(c)) {
                    return false;
                }
            }
            groups += 1;
        }
        if (last) {
            return true;
        }
        start = colon + 1;
    }
}

// An IPv6 address: groups of one to four hex digits separated by colons, at most one "::" for zero groups, and an
// IPv4 address allowed as the last two groups.
bool IsIpv6(std::wstring_view text)
{
    const std::size_t gap = text.find(L"::");
    if (gap != std::wstring_view::npos && text.find(L"::", gap + 1) != std::wstring_view::npos) {
        return false;
    }
    std::size_t groups = 0;
    if (gap == std::wstring_view::npos) {
        return CheckIpv6Side(text, true, groups) && groups == 8;
    }
    return CheckIpv6Side(text.substr(0, gap), false, groups) && CheckIpv6Side(text.substr(gap + 2), true, groups) &&
           groups <= 7;
}

// A host name: dot-separated labels of letters, digits, hyphens and underscores. A label has one to 63 characters
// and does not start or end with a hyphen. The core checks only the character set and that the text is not empty,
// so these label rules make this check stricter than the core's.
bool IsHostName(std::wstring_view text)
{
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = text.find(L'.', start);
        const std::size_t length = dot == std::wstring_view::npos ? std::wstring_view::npos : dot - start;
        const std::wstring_view label = text.substr(start, length);
        if (label.empty() || label.size() > 63 || label.front() == L'-' || label.back() == L'-') {
            return false;
        }
        for (const wchar_t c : label) {
            if (!IsDigit(c) && !IsAsciiLetter(c) && c != L'-' && c != L'_') {
                return false;
            }
        }
        if (dot == std::wstring_view::npos) {
            return true;
        }
        start = dot + 1;
    }
}

// Case-insensitive match of two ASCII texts.
bool EqualsAsciiIgnoreCase(std::wstring_view a, std::wstring_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        wchar_t x = a[i];
        wchar_t y = b[i];
        if (x >= L'A' && x <= L'Z') {
            x = static_cast<wchar_t>(x + (L'a' - L'A'));
        }
        if (y >= L'A' && y <= L'Z') {
            y = static_cast<wchar_t>(y + (L'a' - L'A'));
        }
        if (x != y) {
            return false;
        }
    }
    return true;
}

// Joins two lines with a line break. An empty line is left out.
std::wstring JoinLines(std::wstring_view first, std::wstring_view second)
{
    if (second.empty()) {
        return std::wstring{ first };
    }
    if (first.empty()) {
        return std::wstring{ second };
    }
    std::wstring joined{ first };
    joined += L'\n';
    joined += second;
    return joined;
}

}  // namespace

FpsStatus FpsStatusOf(bool capabilitiesKnown, bool available, std::string_view reason)
{
    if (!capabilitiesKnown) {
        return FpsStatus::NotConfigured;
    }
    if (available) {
        return FpsStatus::Available;
    }
    if (reason == kReasonNeedsPerfLogUsers) {
        return FpsStatus::NeedsPerfLogUsers;
    }
    if (reason == kReasonUnsupportedOs) {
        return FpsStatus::UnsupportedOs;
    }
    return FpsStatus::Unavailable;
}

bool FpsShowsReason(FpsStatus status)
{
    return status == FpsStatus::NeedsPerfLogUsers || status == FpsStatus::UnsupportedOs ||
           status == FpsStatus::Unavailable;
}

bool FpsShowsCommand(FpsStatus status)
{
    return status == FpsStatus::NeedsPerfLogUsers;
}

LatencyDestination LatencyDestinationOf(std::wstring_view target)
{
    // The same case-insensitive reserved word as CheckLatencyTarget; the core's probe also matches it ignoring case.
    if (target.empty() || EqualsAsciiIgnoreCase(target, kGatewayTarget)) {
        return LatencyDestination::Gateway;
    }
    return LatencyDestination::Host;
}

int DestinationIndexOf(LatencyDestination destination)
{
    return destination == LatencyDestination::Gateway ? 0 : 1;
}

LatencyDestination DestinationFromIndex(int index)
{
    return index == 0 ? LatencyDestination::Gateway : LatencyDestination::Host;
}

bool AddressEnabled(LatencyDestination destination)
{
    return destination == LatencyDestination::Host;
}

std::wstring TrimmedTarget(std::wstring_view text)
{
    const auto isSpace = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && isSpace(text[first])) {
        ++first;
    }
    while (last > first && isSpace(text[last - 1])) {
        --last;
    }
    return std::wstring{ text.substr(first, last - first) };
}

HostCheck CheckLatencyTarget(std::wstring_view text)
{
    if (text.empty()) {
        return HostCheck::Empty;
    }
    if (text.size() > kMaxLatencyTargetChars) {
        return HostCheck::Invalid;
    }
    if (text.find(L':') != std::wstring_view::npos) {
        return IsIpv6(text) ? HostCheck::Ok : HostCheck::Invalid;
    }
    if (EqualsAsciiIgnoreCase(text, kGatewayTarget)) {
        return HostCheck::Reserved;
    }
    bool numeric = true;
    for (const wchar_t c : text) {
        if (!IsDigit(c) && c != L'.') {
            numeric = false;
            break;
        }
    }
    if (numeric) {
        return IsIpv4(text) ? HostCheck::Ok : HostCheck::Invalid;
    }
    return IsHostName(text) ? HostCheck::Ok : HostCheck::Invalid;
}

HostMessage HostMessageOf(HostCheck check)
{
    if (check == HostCheck::Ok) {
        return HostMessage::None;
    }
    return check == HostCheck::Reserved ? HostMessage::Reserved : HostMessage::Invalid;
}

bool ShouldCommitHost(LatencyDestination destination, HostCheck check, std::wstring_view typed, std::wstring_view saved)
{
    return destination == LatencyDestination::Host && check == HostCheck::Ok && typed != saved;
}

bool UpdateCheckEnabled(bool configured, bool checking)
{
    return configured && !checking;
}

UpdateStatus UpdateStatusOf(bool configured, bool checking, bool hasOutcome, std::string_view outcomeStatus)
{
    if (!configured) {
        return UpdateStatus::NotConfigured;
    }
    if (checking || !hasOutcome) {
        return UpdateStatus::Checking;
    }
    if (outcomeStatus == "update_available") {
        return UpdateStatus::UpdateAvailable;
    }
    if (outcomeStatus == "up_to_date") {
        return UpdateStatus::UpToDate;
    }
    if (outcomeStatus == "not_found") {
        return UpdateStatus::NotFound;
    }
    if (outcomeStatus == "rate_limited") {
        return UpdateStatus::RateLimited;
    }
    if (outcomeStatus == "not_configured") {
        return UpdateStatus::NotConfigured;
    }
    return UpdateStatus::Failed;
}

bool LicensesFolderActionVisible(bool folderExists)
{
    return folderExists;
}

std::wstring FillPlaceholder(std::wstring_view text, std::wstring_view value)
{
    std::wstring filled{ text };
    const std::size_t at = filled.find(kPlaceholder);
    if (at != std::wstring::npos) {
        filled.replace(at, kPlaceholder.size(), value);
    }
    return filled;
}

std::wstring ComposeAboutDescription(std::wstring_view versionLine, std::wstring_view authorLine)
{
    return JoinLines(versionLine, authorLine);
}

std::wstring ComposeCardText(std::wstring_view description, std::wstring_view secondLine)
{
    return JoinLines(description, secondLine);
}

}  // namespace vitalis::settings
