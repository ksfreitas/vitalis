// Tests of the pure rules of the Optional page of the settings window (VitalisSettings: OptionalPage): the frame rate
// card and its reason line, the latency destination and its combo index, the address field, the host check and when a
// typed host is written. The rules live in Platform/OptionalPageModel.h, so no window is created here.
#include "TestHarness.h"

#include "Platform/OptionalPageModel.h"

#include <cstddef>
#include <string>

namespace {

using vitalis::settings::FpsStatus;
using vitalis::settings::HostCheck;
using vitalis::settings::HostMessage;
using vitalis::settings::LatencyDestination;

std::wstring Repeat(wchar_t c, std::size_t count)
{
    return std::wstring(count, c);
}

}  // namespace

TEST(fps_status_is_available_when_the_reading_works)
{
    CHECK(vitalis::settings::FpsStatusOf(true, true, "") == FpsStatus::Available);
    // An available reading ignores any reason text the core might still send.
    CHECK(vitalis::settings::FpsStatusOf(true, true, "needs_perf_log_users") == FpsStatus::Available);
}

TEST(fps_status_needs_perf_log_users_for_the_missing_group)
{
    CHECK(vitalis::settings::FpsStatusOf(true, false, "needs_perf_log_users") == FpsStatus::NeedsPerfLogUsers);
}

TEST(fps_status_unsupported_os_for_the_other_platforms)
{
    CHECK(vitalis::settings::FpsStatusOf(true, false, "unsupported_os") == FpsStatus::UnsupportedOs);
}

TEST(fps_status_is_unavailable_for_any_other_reason)
{
    CHECK(vitalis::settings::FpsStatusOf(true, false, "counter_missing") == FpsStatus::Unavailable);
    CHECK(vitalis::settings::FpsStatusOf(true, false, "") == FpsStatus::Unavailable);
}

TEST(fps_status_is_not_configured_without_a_capabilities_document)
{
    // No capabilities.json yet: whatever the defaults say, the card shows no reason.
    CHECK(vitalis::settings::FpsStatusOf(false, false, "needs_perf_log_users") == FpsStatus::NotConfigured);
    CHECK(vitalis::settings::FpsStatusOf(false, true, "") == FpsStatus::NotConfigured);
}

TEST(fps_reason_line_is_shown_only_for_a_reading_that_does_not_work)
{
    CHECK(vitalis::settings::FpsShowsReason(FpsStatus::NeedsPerfLogUsers));
    CHECK(vitalis::settings::FpsShowsReason(FpsStatus::UnsupportedOs));
    CHECK(vitalis::settings::FpsShowsReason(FpsStatus::Unavailable));
    CHECK(!vitalis::settings::FpsShowsReason(FpsStatus::Available));
    CHECK(!vitalis::settings::FpsShowsReason(FpsStatus::NotConfigured));
}

TEST(fps_command_row_is_shown_only_for_the_missing_group)
{
    CHECK(vitalis::settings::FpsShowsCommand(FpsStatus::NeedsPerfLogUsers));
    CHECK(!vitalis::settings::FpsShowsCommand(FpsStatus::UnsupportedOs));
    CHECK(!vitalis::settings::FpsShowsCommand(FpsStatus::Unavailable));
    CHECK(!vitalis::settings::FpsShowsCommand(FpsStatus::Available));
    CHECK(!vitalis::settings::FpsShowsCommand(FpsStatus::NotConfigured));
}

TEST(latency_destination_of_the_saved_target)
{
    // An empty target is the settings default, which is the gateway.
    CHECK(vitalis::settings::LatencyDestinationOf(L"") == LatencyDestination::Gateway);
    CHECK(vitalis::settings::LatencyDestinationOf(L"gateway") == LatencyDestination::Gateway);
    // The reserved word is the same in any case as the typed-text check and the core's probe (which ignores case).
    CHECK(vitalis::settings::LatencyDestinationOf(L"GATEWAY") == LatencyDestination::Gateway);
    CHECK(vitalis::settings::LatencyDestinationOf(L"Gateway") == LatencyDestination::Gateway);
    CHECK(vitalis::settings::LatencyDestinationOf(L"8.8.8.8") == LatencyDestination::Host);
    CHECK(vitalis::settings::LatencyDestinationOf(L"example.com") == LatencyDestination::Host);
}

TEST(latency_destination_combo_index_maps_gateway_to_zero_and_host_to_one)
{
    CHECK_EQ(vitalis::settings::DestinationIndexOf(LatencyDestination::Gateway), 0);
    CHECK_EQ(vitalis::settings::DestinationIndexOf(LatencyDestination::Host), 1);
    CHECK(vitalis::settings::DestinationFromIndex(0) == LatencyDestination::Gateway);
    CHECK(vitalis::settings::DestinationFromIndex(1) == LatencyDestination::Host);
    // Any other index is not a gateway, so the host rules apply to it.
    CHECK(vitalis::settings::DestinationFromIndex(7) == LatencyDestination::Host);
}

TEST(latency_address_is_enabled_only_for_a_host)
{
    CHECK(!vitalis::settings::AddressEnabled(LatencyDestination::Gateway));
    CHECK(vitalis::settings::AddressEnabled(LatencyDestination::Host));
}

TEST(latency_host_check_accepts_ipv4_ipv6_and_host_names)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"1.1.1.1") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"255.255.255.255") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"2001:db8::1") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"::1") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"example.com") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"a-b_c.local") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"localhost") == HostCheck::Ok);
}

TEST(latency_host_check_rejects_bad_ipv4_addresses)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"256.1.1.1") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"01.2.3.4") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"1.2.3") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"1.2.3.4.5") == HostCheck::Invalid);
}

TEST(latency_host_check_rejects_bad_ipv6_addresses)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"2001:db8:::1") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"12345::1") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"1:2:3:4:5:6:7:8:9") == HostCheck::Invalid);
}

TEST(latency_host_check_accepts_an_ipv4_tail_in_ipv6)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"::ffff:1.2.3.4") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(L"1:2:3:4:5:6:1.2.3.4") == HostCheck::Ok);
    // Seven groups and an IPv4 tail make nine: too many.
    CHECK(vitalis::settings::CheckLatencyTarget(L"1:2:3:4:5:6:7:1.2.3.4") == HostCheck::Invalid);
}

TEST(latency_host_check_rejects_bad_host_names)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"-bad.com") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"bad-.com") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"a..b") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"sp ace") == HostCheck::Invalid);
    CHECK(vitalis::settings::CheckLatencyTarget(L"bad!.com") == HostCheck::Invalid);
    // A label has at most 63 characters.
    CHECK(vitalis::settings::CheckLatencyTarget(Repeat(L'a', 63) + L".com") == HostCheck::Ok);
    CHECK(vitalis::settings::CheckLatencyTarget(Repeat(L'a', 64) + L".com") == HostCheck::Invalid);
}

TEST(latency_host_check_empty_and_length_limit)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"") == HostCheck::Empty);
    // Four labels of 63 characters and three dots: 255 characters, above the 253 limit.
    const std::wstring label = Repeat(L'a', 63);
    CHECK(vitalis::settings::CheckLatencyTarget(label + L"." + label + L"." + label + L"." + label) ==
          HostCheck::Invalid);
    CHECK_EQ(vitalis::settings::kMaxLatencyTargetChars, 253u);
    // The boundary: 253 characters (labels of 63, 63, 63 and 61) are accepted, 254 are not.
    const std::wstring host253 = Repeat(L'a', 63) + L"." + Repeat(L'b', 63) + L"." + Repeat(L'c', 63) + L"." + Repeat(L'd', 61);
    CHECK_EQ(host253.size(), std::size_t{253});
    CHECK(vitalis::settings::CheckLatencyTarget(host253) == HostCheck::Ok);
    const std::wstring host254 = Repeat(L'a', 63) + L"." + Repeat(L'b', 63) + L"." + Repeat(L'c', 63) + L"." + Repeat(L'd', 62);
    CHECK(vitalis::settings::CheckLatencyTarget(host254) == HostCheck::Invalid);
}

TEST(latency_host_check_reserves_gateway_in_any_case)
{
    CHECK(vitalis::settings::CheckLatencyTarget(L"gateway") == HostCheck::Reserved);
    CHECK(vitalis::settings::CheckLatencyTarget(L"GATEWAY") == HostCheck::Reserved);
}

TEST(latency_host_message_reuses_the_host_check)
{
    CHECK(vitalis::settings::HostMessageOf(HostCheck::Ok) == HostMessage::None);
    CHECK(vitalis::settings::HostMessageOf(HostCheck::Empty) == HostMessage::Invalid);
    CHECK(vitalis::settings::HostMessageOf(HostCheck::Invalid) == HostMessage::Invalid);
    CHECK(vitalis::settings::HostMessageOf(HostCheck::Reserved) == HostMessage::Reserved);
}

TEST(latency_trimmed_target_drops_spaces_and_line_breaks_at_both_ends)
{
    CHECK_EQ(vitalis::settings::TrimmedTarget(L"  example.com \r\n"), std::wstring(L"example.com"));
    CHECK_EQ(vitalis::settings::TrimmedTarget(L"\t8.8.8.8"), std::wstring(L"8.8.8.8"));
    CHECK_EQ(vitalis::settings::TrimmedTarget(L"  "), std::wstring());
}

TEST(latency_host_is_written_only_when_valid_changed_and_in_host_mode)
{
    CHECK(vitalis::settings::ShouldCommitHost(LatencyDestination::Host, HostCheck::Ok, L"a.com", L"b.com"));
    // Unchanged: nothing is written.
    CHECK(!vitalis::settings::ShouldCommitHost(LatencyDestination::Host, HostCheck::Ok, L"a.com", L"a.com"));
    // Invalid, empty or reserved text is never written; the error stays on screen.
    CHECK(!vitalis::settings::ShouldCommitHost(LatencyDestination::Host, HostCheck::Invalid, L"a..b", L"b.com"));
    CHECK(!vitalis::settings::ShouldCommitHost(LatencyDestination::Host, HostCheck::Empty, L"", L"b.com"));
    CHECK(!vitalis::settings::ShouldCommitHost(LatencyDestination::Host, HostCheck::Reserved, L"gateway", L"b.com"));
    // In gateway mode the typed text is not a target.
    CHECK(!vitalis::settings::ShouldCommitHost(LatencyDestination::Gateway, HostCheck::Ok, L"a.com", L"b.com"));
}

TEST(fill_placeholder_replaces_only_the_first_placeholder)
{
    CHECK_EQ(vitalis::settings::FillPlaceholder(L"Version {0} \u00b7 {0}", L"0.1.0"),
             std::wstring(L"Version 0.1.0 \u00b7 {0}"));
    // A text without a placeholder is returned as it is.
    CHECK_EQ(vitalis::settings::FillPlaceholder(L"MIT", L"0.1.0"), std::wstring(L"MIT"));
}

TEST(card_text_adds_a_second_line_only_when_given)
{
    CHECK_EQ(vitalis::settings::ComposeCardText(L"Shows the frames.", L""), std::wstring(L"Shows the frames."));
    CHECK_EQ(vitalis::settings::ComposeCardText(L"Shows the frames.", L"Not available."),
             std::wstring(L"Shows the frames.\nNot available."));
}
