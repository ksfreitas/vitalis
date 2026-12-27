#pragma once
// Interface of a settings page that refreshes its content when the capabilities change or the window is activated.
// The settings window calls OnCapabilitiesChanged on the page that is shown when Vitalis.CapabilitiesChanged
// arrives, and OnWindowActivated on the page that is shown when the window is activated (SettingsWindow.xaml.cpp).
// Pages that need neither keep the empty defaults.

namespace vitalis::settings {

class IRefreshablePage {
public:
    virtual ~IRefreshablePage() = default;

    // Called on the UI thread when capabilities.json was rewritten while this page is shown.
    virtual void OnCapabilitiesChanged() = 0;

    // Called on the UI thread when the window is activated while this page is shown.
    virtual void OnWindowActivated() {}
};

}  // namespace vitalis::settings
