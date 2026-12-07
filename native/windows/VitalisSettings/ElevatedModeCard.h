#pragma once
// The control of the "Run as administrator" card of the General page (ADR 0010): a ToggleSwitch with a ProgressRing beside
// it, which turns while the helper waits for the Windows prompt. The card itself is built by MakeSettingsCard
// (SettingsControls.h), and the flow (the confirmation, the request and the result) is in GeneralPage.xaml.cpp.
#include "SettingsControls.h"
#include "pch.h"

namespace vitalis::settings::ui {

struct ElevatedModeControl {
    // The control of the card: the progress ring, then the switch.
    xc::StackPanel panel{ nullptr };
    xc::ToggleSwitch toggle{ nullptr };
    xc::ProgressRing progress{ nullptr };
};

// Builds the control. name and help are the accessible name and help text of the switch; working is the name of the
// progress ring (the text the user hears while the Windows prompt is open). The ring is collapsed until the request runs.
ElevatedModeControl MakeElevatedModeControl(winrt::hstring const& name, winrt::hstring const& help,
                                            winrt::hstring const& working);

// The busy state of the control: while busy the switch is disabled and the ring turns; otherwise the switch is enabled
// again and the ring is collapsed.
void SetElevatedModeBusy(ElevatedModeControl const& control, bool busy);

}  // namespace vitalis::settings::ui
