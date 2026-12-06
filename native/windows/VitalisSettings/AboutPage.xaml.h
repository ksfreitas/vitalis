// The About page of the settings window: the application icon and name, the version and the copyright line, the update
// check, the licenses and the help for pinning the tray icons. The check runs when the page opens and on "Check for
// updates"; it never downloads or installs anything (FR-026, US-007).
#pragma once
#include "AboutPage.g.h"
#include "CoreSettings.h"
#include "IRefreshablePage.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <memory>
#include <optional>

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
        void ShowChecking();
        // Shows the outcome of a check; nullopt means the check failed (transport failure, refused answer).
        void ShowOutcome(std::optional<vitalis::UpdateOutcome> const& outcome);
        void ShowLicensesFolderState();
        void OpenLicensesFolder();

        // The core handle of this page, created in the constructor and used on the UI thread only.
        std::optional<vitalis::settings::CoreSettings> core_;
        bool checking_ = false;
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
