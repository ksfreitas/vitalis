// The Optional page of the settings window (T103): frame rate and latency, each with its cost note.
// Every write is one merge patch through a fresh settings core, so the patch never applies to a stale copy of
// settings.json.
#pragma once
#include "OptionalPage.g.h"
#include "CoreSettings.h"
#include "IRefreshablePage.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <optional>
#include <string>

namespace winrt::VitalisSettings::implementation
{
    struct OptionalPage : OptionalPageT<OptionalPage>, vitalis::settings::IRefreshablePage
    {
        OptionalPage();

        // IRefreshablePage: re-reads the frame rate availability and its reason from capabilities.json.
        void OnCapabilitiesChanged() override;

    private:
        // Loads the saved settings and the capabilities into the controls. Writes nothing.
        void Refresh();
        // Shows the frame rate availability: the reason, and for Performance Log Users the one-time instructions.
        void ApplyFpsCapability(const std::optional<vitalis::Capabilities>& capabilities);
        // Applies one merge patch. On a rejected or failed write the error bar says so and the controls revert.
        bool Write(const std::string& patchJson);
        void ShowError(unsigned id);
        // The latency target radios and host box: the box is enabled only for a host, and validated live.
        bool IsHostMode();
        void UpdateHostState();
        void ValidateHost();
        // Writes the typed host when it is valid and changed. Called on Enter and when the box loses focus.
        void CommitHost();

        // True while the controls are set from the settings: their events must not write.
        bool loading_ = false;
        // The latency target as saved (gateway, or a host name or IP).
        std::wstring latencyTarget_;
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct OptionalPage : OptionalPageT<OptionalPage, implementation::OptionalPage>
    {
    };
}
