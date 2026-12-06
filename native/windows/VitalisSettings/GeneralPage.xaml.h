// The General page of the settings window: start with Windows, update interval, crisp icon and GPU tray mode.
// The page reads settings.json through its own settings core. Each change is saved as a minimal JSON merge patch
// through CoreSettings::Update; a rejected patch shows an inline message and reverts the control.
#pragma once
#include "GeneralPage.g.h"
#include "CoreSettings.h"
#include "IRefreshablePage.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <optional>
#include <string>

namespace winrt::VitalisSettings::implementation
{
    struct GeneralPage : GeneralPageT<GeneralPage>, vitalis::settings::IRefreshablePage
    {
        GeneralPage();

        // IRefreshablePage: the per-GPU tray mode follows the GPU count in capabilities.json.
        void OnCapabilitiesChanged() override;

    private:
        // The values the controls show, as last read from or saved to settings.json.
        struct StoredValues
        {
            bool startAtLogin = true;
            bool crispIcon = false;
            int updateIntervalS = 1;
            bool perGpu = false;
        };

        // Creates the settings core on first use. False when it cannot be created.
        bool EnsureCore();
        // Reads settings.json into the controls. Without a readable file the controls are disabled.
        void ShowStoredSettings();
        // Enables or disables the controls. The per-GPU option also stays disabled with fewer than two GPUs.
        void SetAvailable(bool available);
        // Reads the GPU count from capabilities.json and enables the per-GPU option only with two or more GPUs.
        void UpdateGpuAvailability();
        // Saves one patch. True when the core accepted it. Otherwise the error bar shows why and the controls revert.
        bool SavePatch(std::string const& patchJson);
        void ShowError(vitalis::settings::UpdateResult const& result);
        void ShowErrorMessage(winrt::hstring const& message);

        void OnStartAtLoginToggled();
        void OnCrispIconToggled();
        void OnUpdateIntervalChanged(double value);
        void OnGpuModeChecked(bool perGpu);

        // The settings core of this page, created on first use. Empty while it cannot be created.
        std::optional<vitalis::settings::CoreSettings> core_;
        StoredValues stored_;
        // Set while the controls are written from settings.json, so their change events are not saved.
        bool populating_ = false;
        // False while settings.json cannot be read.
        bool available_ = false;
        // False when capabilities.json lists fewer GPUs than the per-GPU mode needs.
        bool perGpuSupported_ = true;
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct GeneralPage : GeneralPageT<GeneralPage, implementation::GeneralPage>
    {
    };
}
