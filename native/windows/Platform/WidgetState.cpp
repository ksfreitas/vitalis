#include "WidgetState.h"

namespace vitalis {
namespace {

// Decision 9 of architecture.md: the probe must report ok within this span, or the widget is unavailable.
constexpr std::int64_t kProbeFailureMs = 3000;
// Contracts: an empty widget shows again once the span has had room for one item for this long.
constexpr std::int64_t kRestoreMs = 1000;
// Value of a timer that is not running.
constexpr std::int64_t kNoTime = -1;

}  // namespace

void WidgetState::Tick(std::int64_t nowMs)
{
    Settle(nowMs);
}

void WidgetState::OnProbeOk(std::int64_t nowMs)
{
    Settle(nowMs);
    failSinceMs_ = kNoTime;
    if (live_ == WidgetPhase::Starting || live_ == WidgetPhase::Unavailable) {
        live_ = WidgetPhase::Shown;
    }
}

void WidgetState::OnProbeFailed(std::int64_t nowMs)
{
    Settle(nowMs);
    // A failure while the taskbar is hidden is not counted: the tree may be reduced then (TaskbarProbe.h).
    if (taskbarHidden_) {
        return;
    }
    if (failSinceMs_ == kNoTime) {
        failSinceMs_ = nowMs;
    }
}

void WidgetState::OnTaskbarRectMissing()
{
    if (live_ == WidgetPhase::Starting || live_ == WidgetPhase::Shown || live_ == WidgetPhase::Empty) {
        live_ = WidgetPhase::Unavailable;
        fitSinceMs_ = kNoTime;
    }
}

void WidgetState::OnItemsFit(std::uint32_t count, std::int64_t nowMs)
{
    Settle(nowMs);
    if (live_ == WidgetPhase::Shown) {
        if (count == 0) {
            live_ = WidgetPhase::Empty;
        }
        return;
    }
    if (live_ == WidgetPhase::Empty) {
        if (count == 0) {
            fitSinceMs_ = kNoTime;
        } else if (fitSinceMs_ == kNoTime) {
            fitSinceMs_ = nowMs;
        }
    }
}

void WidgetState::OnItemsFitSettled(std::uint32_t count, std::int64_t nowMs)
{
    Settle(nowMs);
    if (live_ == WidgetPhase::Empty && count > 0) {
        live_ = WidgetPhase::Shown;
        fitSinceMs_ = kNoTime;
        return;
    }
    OnItemsFit(count, nowMs);
}

void WidgetState::OnFullscreen(bool fullscreen)
{
    fullscreen_ = fullscreen;
}

void WidgetState::OnTaskbarHidden(bool hidden)
{
    taskbarHidden_ = hidden;
    if (hidden) {
        // The probe-failure count pauses and is cleared: it restarts only from failures reported after the show.
        failSinceMs_ = kNoTime;
    }
}

void WidgetState::OnTaskbarCreated()
{
    live_ = WidgetPhase::Starting;
    failSinceMs_ = kNoTime;
    fitSinceMs_ = kNoTime;
}

WidgetPhase WidgetState::Phase() const
{
    if (fullscreen_) {
        return WidgetPhase::FullscreenHidden;
    }
    if (taskbarHidden_) {
        return WidgetPhase::TaskbarHidden;
    }
    return live_;
}

bool WidgetState::ShowsApplicationIcon() const
{
    const WidgetPhase phase = Phase();
    return phase == WidgetPhase::Unavailable || phase == WidgetPhase::Empty;
}

bool WidgetState::WidgetVisible() const
{
    return Phase() == WidgetPhase::Shown;
}

void WidgetState::Settle(std::int64_t nowMs)
{
    if (failSinceMs_ != kNoTime && nowMs - failSinceMs_ >= kProbeFailureMs && live_ != WidgetPhase::Unavailable) {
        live_ = WidgetPhase::Unavailable;
        fitSinceMs_ = kNoTime;
    }
    if (live_ == WidgetPhase::Empty && fitSinceMs_ != kNoTime && nowMs - fitSinceMs_ >= kRestoreMs) {
        live_ = WidgetPhase::Shown;
        fitSinceMs_ = kNoTime;
    }
}

}  // namespace vitalis
