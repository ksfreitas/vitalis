// Pure rules of the taskbar widget. Declarations and the rules are documented in TaskbarRules.h.
#include "TaskbarRules.h"

#include "TaskbarSupport.h"

#include <algorithm>
#include <cmath>

namespace vitalis {

namespace {

// How bad a drawn state is, for the worse of two rows. Unavailable is the least: a missing reading is not an alert.
int Severity(RuleItemState state)
{
    switch (state) {
    case RuleItemState::Critical:
        return 3;
    case RuleItemState::Warning:
        return 2;
    case RuleItemState::Normal:
        return 1;
    case RuleItemState::Unavailable:
        return 0;
    }
    return 0;
}

}  // namespace

DisplayModeValue DisplayModeOf(std::wstring_view text)
{
    return text == L"taskbar" ? DisplayModeValue::Taskbar : DisplayModeValue::Tray;
}

DisplayModeValue EffectiveDisplayMode(DisplayModeValue requested, unsigned long build)
{
    if (requested == DisplayModeValue::Taskbar && IsTaskbarModeSupported(build)) {
        return DisplayModeValue::Taskbar;
    }
    return DisplayModeValue::Tray;
}

WidgetSide WidgetSideOf(std::wstring_view text)
{
    return text == L"left" ? WidgetSide::Left : WidgetSide::Right;
}

WidgetSide SideInEffect(WidgetSide stored, bool centered)
{
    return stored == WidgetSide::Left && centered ? WidgetSide::Left : WidgetSide::Right;
}

bool ApplicationIconWanted(WidgetPhase phase, bool showsApplicationIcon)
{
    return phase == WidgetPhase::Starting || showsApplicationIcon;
}

TrayMode TrayModeInTaskbarMode(bool fullscreenHidden, bool applicationIconWanted)
{
    if (fullscreenHidden) {
        return TrayMode::Indicators;
    }
    return applicationIconWanted ? TrayMode::AppIconOnly : TrayMode::None;
}

bool TaskbarStartFailed(bool started, std::uint32_t retries, std::uint32_t maxRetries)
{
    return !started && retries >= maxRetries;
}

bool FirstRunHintDue(bool widgetActive, bool hasTrayIcons)
{
    return !widgetActive && hasTrayIcons;
}

bool AboutTrayHintShown(bool taskbarModeStored, bool taskbarSupported)
{
    return !(taskbarModeStored && taskbarSupported);
}

long VisibleThickness(const PixelRect& window, const PixelRect& monitor, TaskbarEdge edge)
{
    // The part of the window that lies on the monitor, as IntersectRect gives it: nothing when the two do not overlap.
    const long left = std::max(window.left, monitor.left);
    const long top = std::max(window.top, monitor.top);
    const long right = std::min(window.right, monitor.right);
    const long bottom = std::min(window.bottom, monitor.bottom);
    long visibleThickness = 0;
    if (right > left && bottom > top) {
        const bool vertical = edge == TaskbarEdge::Left || edge == TaskbarEdge::Right;
        visibleThickness = vertical ? right - left : bottom - top;
    }
    return visibleThickness;
}

bool IsTaskbarHidden(long visible, long thickness)
{
    return visible < thickness;
}

ProbeEffect ProbeEffectOf(bool newer, ProbeStatus status, bool taskbarHidden)
{
    if (!newer) {
        return ProbeEffect::Ignore;
    }
    if (status == ProbeStatus::Ok) {
        return ProbeEffect::Accept;
    }
    return taskbarHidden ? ProbeEffect::Ignore : ProbeEffect::CountFailure;
}

RuleItemState ItemStateOfCore(int coreState)
{
    switch (coreState) {
    case 0:
    case 4:
        return RuleItemState::Normal;
    case 1:
        return RuleItemState::Warning;
    case 2:
        return RuleItemState::Critical;
    default:
        // Code 3 and every code the shell does not know.
        return RuleItemState::Unavailable;
    }
}

RuleItemState FusedState(RuleItemState up, RuleItemState down)
{
    if (up == RuleItemState::Unavailable) {
        return down;
    }
    if (down == RuleItemState::Unavailable) {
        return up;
    }
    return Severity(up) >= Severity(down) ? up : down;
}

float SanitizeSample(float value, bool network)
{
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    if (network) {
        return std::max(value, 0.0f);
    }
    return std::clamp(value, 0.0f, 1.0f);
}

tokens::Rgba AccentOfAbgr(std::uint32_t abgr)
{
    return tokens::Rgba{static_cast<std::uint8_t>(abgr & 0xFFu), static_cast<std::uint8_t>((abgr >> 8) & 0xFFu),
                        static_cast<std::uint8_t>((abgr >> 16) & 0xFFu), static_cast<std::uint8_t>(0xFFu)};
}

}  // namespace vitalis
