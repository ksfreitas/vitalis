// The control of the elevated mode card. See ElevatedModeCard.h.
#include "pch.h"

#include "ElevatedModeCard.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>

namespace vitalis::settings::ui {

ElevatedModeControl MakeElevatedModeControl(winrt::hstring const& name, winrt::hstring const& help,
                                            winrt::hstring const& working)
{
    ElevatedModeControl control;

    control.progress = xc::ProgressRing();
    control.progress.Width(16);
    control.progress.Height(16);
    control.progress.IsActive(false);
    control.progress.Visibility(xaml::Visibility::Collapsed);
    control.progress.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetName(control.progress, working);

    control.toggle = xc::ToggleSwitch();
    control.toggle.MinWidth(0);
    control.toggle.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetName(control.toggle, name);
    xaml::Automation::AutomationProperties::SetHelpText(control.toggle, help);

    control.panel = xc::StackPanel();
    control.panel.Orientation(xc::Orientation::Horizontal);
    control.panel.Spacing(12);
    control.panel.VerticalAlignment(xaml::VerticalAlignment::Center);
    control.panel.Children().Append(control.progress);
    control.panel.Children().Append(control.toggle);
    return control;
}

void SetElevatedModeBusy(ElevatedModeControl const& control, bool busy)
{
    control.toggle.IsEnabled(!busy);
    control.progress.IsActive(busy);
    control.progress.Visibility(busy ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
}

}  // namespace vitalis::settings::ui
