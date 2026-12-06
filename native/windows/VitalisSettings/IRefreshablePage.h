#pragma once
// Interface of a settings page that must refresh its content when the capabilities change.
// The settings window calls OnCapabilitiesChanged on the page that is shown when Vitalis.CapabilitiesChanged
// arrives (SettingsWindow.xaml.cpp). Pages that show no capability data keep the empty default.

namespace vitalis::settings {

class IRefreshablePage {
public:
    virtual ~IRefreshablePage() = default;

    // Called on the UI thread when capabilities.json was rewritten while this page is shown.
    virtual void OnCapabilitiesChanged() = 0;
};

}  // namespace vitalis::settings
