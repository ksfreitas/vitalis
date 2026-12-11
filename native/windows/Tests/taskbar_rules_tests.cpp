// Tests of the pure rules of the taskbar widget (Platform/TaskbarRules.{h,cpp}): the display mode of the settings, the
// effective mode on this build, the application icon, the auto-hide test, the effect of a probe snapshot, the state of a
// reading and of a fused item, the accent color of a registry value, and the sanitizing of a chart sample. Each rule gets
// plain inputs here, so no window, timer or OS call is needed. The host applies the rules; its functions are the reference
// the rules copy.
#include "TestHarness.h"

#include "Platform/TaskbarRules.h"

#include <limits>

using vitalis::DisplayModeValue;
using vitalis::PixelRect;
using vitalis::ProbeEffect;
using vitalis::ProbeStatus;
using vitalis::RuleItemState;
using vitalis::TaskbarEdge;
using vitalis::WidgetPhase;

namespace {

// The first Windows 11 build, the lowest build that offers the taskbar widget (IsTaskbarModeSupported).
constexpr unsigned long kFirstWindows11Build = 22000;

// The monitor of the bottom, top, left and right cases: one 3840 x 2160 screen.
const PixelRect kMonitor{0, 0, 3840, 2160};

}  // namespace

// Only the exact text "taskbar" selects the widget; case, spaces and other text keep the tray.
TEST(taskbar_rules_display_mode_of_selects_only_the_exact_taskbar_text)
{
    CHECK(vitalis::DisplayModeOf(L"taskbar") == DisplayModeValue::Taskbar);
    CHECK(vitalis::DisplayModeOf(L"Taskbar") == DisplayModeValue::Tray);
    CHECK(vitalis::DisplayModeOf(L"TASKBAR") == DisplayModeValue::Tray);
    CHECK(vitalis::DisplayModeOf(L"tray") == DisplayModeValue::Tray);
    CHECK(vitalis::DisplayModeOf(L"") == DisplayModeValue::Tray);
    CHECK(vitalis::DisplayModeOf(L"taskbar ") == DisplayModeValue::Tray);
}

// Taskbar needs the request and a build of 22000 or later; the tray is the answer otherwise.
TEST(taskbar_rules_effective_mode_needs_the_request_and_build_22000)
{
    CHECK(vitalis::EffectiveDisplayMode(DisplayModeValue::Taskbar, kFirstWindows11Build) == DisplayModeValue::Taskbar);
    CHECK(vitalis::EffectiveDisplayMode(DisplayModeValue::Taskbar, 26300) == DisplayModeValue::Taskbar);
    CHECK(vitalis::EffectiveDisplayMode(DisplayModeValue::Taskbar, 21999) == DisplayModeValue::Tray);
    CHECK(vitalis::EffectiveDisplayMode(DisplayModeValue::Taskbar, 0) == DisplayModeValue::Tray);
    CHECK(vitalis::EffectiveDisplayMode(DisplayModeValue::Tray, 26300) == DisplayModeValue::Tray);
    CHECK(vitalis::EffectiveDisplayMode(DisplayModeValue::Tray, kFirstWindows11Build) == DisplayModeValue::Tray);
}

// The icon is wanted while the widget starts. The hidden phases want it only when the flag says so, which is false for
// both hidden phases in the state machine (the flag is the one of WidgetState::ShowsApplicationIcon).
TEST(taskbar_rules_application_icon_wanted_follows_the_phase)
{
    CHECK(vitalis::ApplicationIconWanted(WidgetPhase::Starting, false));
    CHECK(vitalis::ApplicationIconWanted(WidgetPhase::Starting, true));
    CHECK(!vitalis::ApplicationIconWanted(WidgetPhase::Shown, false));
    CHECK(vitalis::ApplicationIconWanted(WidgetPhase::Empty, true));
    CHECK(vitalis::ApplicationIconWanted(WidgetPhase::Unavailable, true));
    CHECK(!vitalis::ApplicationIconWanted(WidgetPhase::FullscreenHidden, false));
    CHECK(!vitalis::ApplicationIconWanted(WidgetPhase::TaskbarHidden, false));
    CHECK(vitalis::ApplicationIconWanted(WidgetPhase::TaskbarHidden, true));
}

// A bottom taskbar, 60 px high: the visible thickness is the height on the monitor. Fully visible is 60, exactly
// half is 30, 29 px is 29, and no overlap is 0.
TEST(taskbar_rules_visible_thickness_on_a_bottom_edge)
{
    CHECK(vitalis::VisibleThickness(PixelRect{0, 2100, 3840, 2160}, kMonitor, TaskbarEdge::Bottom) == 60);
    CHECK(vitalis::VisibleThickness(PixelRect{0, 2130, 3840, 2190}, kMonitor, TaskbarEdge::Bottom) == 30);
    CHECK(vitalis::VisibleThickness(PixelRect{0, 2131, 3840, 2191}, kMonitor, TaskbarEdge::Bottom) == 29);
    CHECK(vitalis::VisibleThickness(PixelRect{0, 2160, 3840, 2220}, kMonitor, TaskbarEdge::Bottom) == 0);
}

// A top taskbar: the visible part is measured by the height. Fully visible is 60, exactly half is 30, 29 px is 29.
TEST(taskbar_rules_visible_thickness_on_a_top_edge)
{
    CHECK(vitalis::VisibleThickness(PixelRect{0, 0, 3840, 60}, kMonitor, TaskbarEdge::Top) == 60);
    CHECK(vitalis::VisibleThickness(PixelRect{0, -30, 3840, 30}, kMonitor, TaskbarEdge::Top) == 30);
    CHECK(vitalis::VisibleThickness(PixelRect{0, -31, 3840, 29}, kMonitor, TaskbarEdge::Top) == 29);
    CHECK(vitalis::VisibleThickness(PixelRect{0, -2000, 3840, -1940}, kMonitor, TaskbarEdge::Top) == 0);
}

// A left taskbar, 64 px wide: the visible part is measured by the width, not the height. A window that is full height
// but only 24 px wide on the monitor shows 24 px, and exactly 32 px of 64 is 32.
TEST(taskbar_rules_visible_thickness_on_a_left_edge_uses_the_width)
{
    CHECK(vitalis::VisibleThickness(PixelRect{0, 0, 64, 2160}, kMonitor, TaskbarEdge::Left) == 64);
    CHECK(vitalis::VisibleThickness(PixelRect{-32, 0, 32, 2160}, kMonitor, TaskbarEdge::Left) == 32);
    CHECK(vitalis::VisibleThickness(PixelRect{-33, 0, 31, 2160}, kMonitor, TaskbarEdge::Left) == 31);
    CHECK(vitalis::VisibleThickness(PixelRect{-40, 0, 24, 2160}, kMonitor, TaskbarEdge::Left) == 24);
}

// A right taskbar, 64 px wide at the right edge of a 3840 px monitor: 64 px visible is 64, 32 px is 32, 31 px is 31.
TEST(taskbar_rules_visible_thickness_on_a_right_edge)
{
    CHECK(vitalis::VisibleThickness(PixelRect{3776, 0, 3840, 2160}, kMonitor, TaskbarEdge::Right) == 64);
    CHECK(vitalis::VisibleThickness(PixelRect{3808, 0, 3872, 2160}, kMonitor, TaskbarEdge::Right) == 32);
    CHECK(vitalis::VisibleThickness(PixelRect{3809, 0, 3873, 2160}, kMonitor, TaskbarEdge::Right) == 31);
}

// The rule follows the direction of travel, at a thickness of 60 px. At least 54 px on the monitor is shown. Below
// that, a taskbar that is leaving is hidden, and one that is arriving is shown again at 30 px or more (exactly 30 is
// shown). A previousVisible of -1 is no earlier read and takes the arriving rule. Equal values keep the last result.
// Between 50% and 90% the direction decides, so the state does not flip there.
TEST(taskbar_rules_hidden_follows_the_direction_of_travel)
{
    // At least 90% is shown, whatever the direction and the last result.
    CHECK(!vitalis::IsTaskbarHidden(60, 60, 60, false));
    CHECK(!vitalis::IsTaskbarHidden(54, 60, 60, false));
    // Leaving below 90% is hidden.
    CHECK(vitalis::IsTaskbarHidden(53, 60, 60, false));
    CHECK(vitalis::IsTaskbarHidden(0, 2, 60, false));
    // Arriving from no earlier read: the old rule, shown at half or more.
    CHECK(!vitalis::IsTaskbarHidden(30, -1, 60, false));
    CHECK(vitalis::IsTaskbarHidden(29, -1, 60, false));
    // Arriving below 90%: shown again at half or more.
    CHECK(!vitalis::IsTaskbarHidden(40, 20, 60, true));
    CHECK(vitalis::IsTaskbarHidden(25, 10, 60, true));
    CHECK(!vitalis::IsTaskbarHidden(30, 10, 60, true));
    // Unchanged below 90%: the last result stays.
    CHECK(vitalis::IsTaskbarHidden(25, 25, 60, true));
    CHECK(!vitalis::IsTaskbarHidden(25, 25, 60, false));
    // The band between 50% and 90%: leaving stays hidden, arriving stays shown.
    CHECK(vitalis::IsTaskbarHidden(45, 50, 60, false));
    CHECK(!vitalis::IsTaskbarHidden(45, 40, 60, true));
}

// A stale snapshot is ignored whatever its status. A current ok snapshot is accepted, hidden or not. A failure is counted
// while the taskbar shows and ignored while it is hidden.
TEST(taskbar_rules_probe_effect_table)
{
    CHECK(vitalis::ProbeEffectOf(false, ProbeStatus::Ok, false) == ProbeEffect::Ignore);
    CHECK(vitalis::ProbeEffectOf(false, ProbeStatus::Timeout, false) == ProbeEffect::Ignore);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::Ok, false) == ProbeEffect::Accept);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::Ok, true) == ProbeEffect::Accept);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::Timeout, false) == ProbeEffect::CountFailure);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::NoTaskbar, false) == ProbeEffect::CountFailure);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::ElementMissing, false) == ProbeEffect::CountFailure);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::ComError, false) == ProbeEffect::CountFailure);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::Timeout, true) == ProbeEffect::Ignore);
    CHECK(vitalis::ProbeEffectOf(true, ProbeStatus::ElementMissing, true) == ProbeEffect::Ignore);
}

// The core codes of a reading: 0 and 4 normal, 1 warning, 2 critical, 3 unavailable.
TEST(taskbar_rules_item_state_of_core_maps_the_known_codes)
{
    CHECK(vitalis::ItemStateOfCore(0) == RuleItemState::Normal);
    CHECK(vitalis::ItemStateOfCore(4) == RuleItemState::Normal);
    CHECK(vitalis::ItemStateOfCore(1) == RuleItemState::Warning);
    CHECK(vitalis::ItemStateOfCore(2) == RuleItemState::Critical);
    CHECK(vitalis::ItemStateOfCore(3) == RuleItemState::Unavailable);
}

// Every other code reads as unavailable, as the host's WidgetStateOf reads it.
TEST(taskbar_rules_item_state_of_core_other_codes_are_unavailable)
{
    CHECK(vitalis::ItemStateOfCore(5) == RuleItemState::Unavailable);
    CHECK(vitalis::ItemStateOfCore(-1) == RuleItemState::Unavailable);
    CHECK(vitalis::ItemStateOfCore(255) == RuleItemState::Unavailable);
}

// The worse row gives the item state. Unavailable is the least bad: one unavailable row gives the other row, and both
// unavailable gives unavailable.
TEST(taskbar_rules_fused_state_is_the_worse_row)
{
    CHECK(vitalis::FusedState(RuleItemState::Normal, RuleItemState::Warning) == RuleItemState::Warning);
    CHECK(vitalis::FusedState(RuleItemState::Warning, RuleItemState::Critical) == RuleItemState::Critical);
    CHECK(vitalis::FusedState(RuleItemState::Critical, RuleItemState::Warning) == RuleItemState::Critical);
    CHECK(vitalis::FusedState(RuleItemState::Warning, RuleItemState::Warning) == RuleItemState::Warning);
    CHECK(vitalis::FusedState(RuleItemState::Normal, RuleItemState::Normal) == RuleItemState::Normal);
    CHECK(vitalis::FusedState(RuleItemState::Unavailable, RuleItemState::Normal) == RuleItemState::Normal);
    CHECK(vitalis::FusedState(RuleItemState::Normal, RuleItemState::Unavailable) == RuleItemState::Normal);
    CHECK(vitalis::FusedState(RuleItemState::Unavailable, RuleItemState::Critical) == RuleItemState::Critical);
    CHECK(vitalis::FusedState(RuleItemState::Unavailable, RuleItemState::Unavailable) == RuleItemState::Unavailable);
}

// NaN and infinity give 0 for both kinds of series.
TEST(taskbar_rules_sanitize_sample_gives_zero_for_nan_and_infinity)
{
    const float notANumber = std::numeric_limits<float>::quiet_NaN();
    const float positiveInfinity = std::numeric_limits<float>::infinity();
    const float negativeInfinity = -std::numeric_limits<float>::infinity();
    CHECK(vitalis::SanitizeSample(notANumber, true) == 0.0f);
    CHECK(vitalis::SanitizeSample(notANumber, false) == 0.0f);
    CHECK(vitalis::SanitizeSample(positiveInfinity, true) == 0.0f);
    CHECK(vitalis::SanitizeSample(positiveInfinity, false) == 0.0f);
    CHECK(vitalis::SanitizeSample(negativeInfinity, true) == 0.0f);
    CHECK(vitalis::SanitizeSample(negativeInfinity, false) == 0.0f);
}

// A negative value gives 0 for both kinds of series.
TEST(taskbar_rules_sanitize_sample_gives_zero_for_a_negative_value)
{
    CHECK(vitalis::SanitizeSample(-5.0f, true) == 0.0f);
    CHECK(vitalis::SanitizeSample(-0.5f, false) == 0.0f);
}

// A level (percent or temperature) is limited to 0 .. 1.
TEST(taskbar_rules_sanitize_sample_clamps_a_level_to_zero_one)
{
    CHECK(vitalis::SanitizeSample(1.5f, false) == 1.0f);
    CHECK(vitalis::SanitizeSample(0.25f, false) == 0.25f);
    CHECK(vitalis::SanitizeSample(0.0f, false) == 0.0f);
    CHECK(vitalis::SanitizeSample(1.0f, false) == 1.0f);
}

// A network rate is in bytes per second: only the sign is limited, so a large rate passes unchanged.
TEST(taskbar_rules_sanitize_sample_keeps_network_rates_above_one)
{
    CHECK(vitalis::SanitizeSample(2.5f, true) == 2.5f);
    CHECK(vitalis::SanitizeSample(1.0e9f, true) == 1.0e9f);
}

// The registry DWORD is 0xAABBGGRR: 0xFFA15500 (the dark StartColorMenu) gives RGB 0x0055A1. The alpha byte is ignored, and the
// result is opaque.
TEST(taskbar_rules_accent_of_abgr_reads_the_registry_order)
{
    const vitalis::tokens::Rgba dark = vitalis::AccentOfAbgr(0xFFA15500u);
    CHECK(dark.r == 0x00 && dark.g == 0x55 && dark.b == 0xA1 && dark.a == 0xFF);
    const vitalis::tokens::Rgba pure = vitalis::AccentOfAbgr(0xFFB16300u);
    CHECK(pure.r == 0x00 && pure.g == 0x63 && pure.b == 0xB1 && pure.a == 0xFF);
    const vitalis::tokens::Rgba bytes = vitalis::AccentOfAbgr(0x11223344u);
    CHECK(bytes.r == 0x44 && bytes.g == 0x33 && bytes.b == 0x22 && bytes.a == 0xFF);
    const vitalis::tokens::Rgba otherAlpha = vitalis::AccentOfAbgr(0x00A15500u);
    CHECK(otherAlpha.r == 0x00 && otherAlpha.g == 0x55 && otherAlpha.b == 0xA1 && otherAlpha.a == 0xFF);
}
