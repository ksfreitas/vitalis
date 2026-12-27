// The About page of the settings window: the application card, the taskbar hint, the update card and the licenses. The
// page is built in code from the factories of SettingsControls.h. The check runs when the page opens and on "Check now";
// it never downloads or installs anything (FR-026, US-007).
#pragma once
#include "AboutPage.g.h"
#include "CoreSettings.h"
#include "IRefreshablePage.h"
#include "Platform/OptionalPageModel.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <memory>
#include <optional>
#include <string>

namespace winrt::VitalisSettings::implementation
{
    struct AboutPage : AboutPageT<AboutPage>, vitalis::settings::IRefreshablePage
    {
        AboutPage();
        ~AboutPage();

        // IRefreshablePage: the page shows no capability data.
        void OnCapabilitiesChanged() override;

    private:
        // Starts one check on a worker thread. A check already running is not started again.
        void StartCheck();
        // Shows the outcome of a check; nullopt means the check failed (transport failure, refused answer).
        void ShowOutcome(std::optional<vitalis::UpdateOutcome> const& outcome);
        // Builds the update card from the status: its text, and the button, enabled only when a check can run.
        void RenderUpdates();
        // Opens or closes the hint about hidden tray icons: in taskbar mode the indicators are not in the tray.
        void UpdateTaskbarHint();

        // The core handle of this page, created in the constructor and used on the UI thread only.
        std::optional<vitalis::settings::CoreSettings> core_;
        // True when the build has an update repository. Without one the check still runs and reports "not configured",
        // and no request is made.
        bool configured_ = false;
        bool checking_ = false;
        vitalis::settings::UpdateStatus status_ = vitalis::settings::UpdateStatus::Failed;
        std::wstring latestVersion_;
        // True when the answer offers a release page of the repository; the link to it is then shown under the card.
        bool releaseLinkReady_ = false;

        // The controls that the card rebuilds around. Created in the constructor, on the UI thread.
        winrt::Microsoft::UI::Xaml::Controls::StackPanel updatesHost_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::HyperlinkButton releaseLink_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar taskbarHint_{ nullptr };

        // Shared with the callbacks of a running check. The UI thread sets it false in the destructor, and a callback
        // that finds it false does nothing.
        std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct AboutPage : AboutPageT<AboutPage, implementation::AboutPage>
    {
    };
}
