#pragma once
// The rules of the Optional and About pages of the settings window (VitalisSettings: OptionalPage and AboutPage). They are
// pure functions with no WinUI, no core and no text: each returns a code, and the shell maps the code to its own string,
// so tests.exe checks the rules without a window. The frame rate reasons are the ones of contracts.md (fps.reason in
// capabilities.json). The host rules are stricter than the core's: the core accepts any non-empty text of letters,
// digits, dots, hyphens, colons and underscores (settings.json, latency.target), and this shell also checks the label
// and IPv4/IPv6 structure, so every target the shell accepts the core accepts too.
#include <cstddef>
#include <string>
#include <string_view>

namespace vitalis::settings {

// ---- Optional page: frame rate card -----------------------------------------------------------------------------

// What the frame rate card reports for this PC. NotConfigured: no capabilities document has been read yet, so there is
// no reason to show.
enum class FpsStatus { NotConfigured, Available, NeedsPerfLogUsers, UnsupportedOs, Unavailable };

// The status from capabilities.json. "needs_perf_log_users" and "unsupported_os" have their own text; any other reason
// gets the generic line. A reading that is available ignores the reason.
FpsStatus FpsStatusOf(bool capabilitiesKnown, bool available, std::string_view reason);

// True when the card shows a second line with the reason: the reading does not work and the status is known.
bool FpsShowsReason(FpsStatus status);

// True only for the missing group: the card then shows the one-time command with its Copy button.
bool FpsShowsCommand(FpsStatus status);

// ---- Optional page: latency -------------------------------------------------------------------------------------

// The latency destination. Gateway is the default gateway; Host is a host name or an IP address.
enum class LatencyDestination { Gateway, Host };

// The target that means the default gateway in settings.json.
inline constexpr std::wstring_view kGatewayTarget = L"gateway";

// The longest latency target in characters (settings.json, contracts.md).
inline constexpr std::size_t kMaxLatencyTargetChars = 253;

// The destination of a saved target. An empty target is the settings default, the gateway.
LatencyDestination LatencyDestinationOf(std::wstring_view target);

// The index of the Destino combo box: 0 is the gateway, 1 is the host. Any other index is a host.
int DestinationIndexOf(LatencyDestination destination);
LatencyDestination DestinationFromIndex(int index);

// The address text box takes input only for a host: the gateway has no address.
bool AddressEnabled(LatencyDestination destination);

// The result of checking a latency target typed by the user.
enum class HostCheck { Ok, Empty, Invalid, Reserved };

// The message under the address box: none for a valid target, the reserved message for "gateway", else the invalid one.
enum class HostMessage { None, Invalid, Reserved };

// The text without spaces, tabs and line breaks at either end.
std::wstring TrimmedTarget(std::wstring_view text);

// Checks a latency target (trimmed). An empty text is Empty. "gateway" in any case is reserved for the default gateway.
// A text with colons is an IPv6 address, a text of digits and dots is an IPv4 address, and anything else must be a
// host name: dot-separated labels of letters, digits, hyphens and underscores, 1 to 63 characters each, with no hyphen
// at either end of a label.
HostCheck CheckLatencyTarget(std::wstring_view text);

HostMessage HostMessageOf(HostCheck check);

// True when a typed host is written: host mode, a valid target and a target that differs from the saved one.
bool ShouldCommitHost(LatencyDestination destination, HostCheck check, std::wstring_view typed, std::wstring_view saved);

// ---- About page -------------------------------------------------------------------------------------------------

// The status of the update card. Checking while a check runs; NotConfigured when the build has no repository (no request
// is made for it); the others are the outcome words of the update check (contracts.md) and Failed for any other.
enum class UpdateStatus { Checking, NotConfigured, UpdateAvailable, UpToDate, NotFound, RateLimited, Failed };

// The update button is enabled when a repository is configured and no check runs.
bool UpdateCheckEnabled(bool configured, bool checking);

// The status shown on the update card. hasOutcome is true once a check has shown its answer; a check that gave no answer
// passes hasOutcome true and an empty outcomeStatus, which is Failed.
UpdateStatus UpdateStatusOf(bool configured, bool checking, bool hasOutcome, std::string_view outcomeStatus);

// The button that opens the licenses folder is shown only while the folder exists beside VitalisSettings.exe.
bool LicensesFolderActionVisible(bool folderExists);

// ---- Texts ------------------------------------------------------------------------------------------------------

// Replaces the first "{0}" of text with value. A text without the placeholder is returned unchanged.
std::wstring FillPlaceholder(std::wstring_view text, std::wstring_view value);

// The app card text: the version line, then the author line on the next line. An empty author line gives the version line.
std::wstring ComposeAboutDescription(std::wstring_view versionLine, std::wstring_view authorLine);

// A card description with a second line, such as the frame rate reason. An empty second line gives the description alone.
std::wstring ComposeCardText(std::wstring_view description, std::wstring_view secondLine);

}  // namespace vitalis::settings
