// The Optional page of the settings window (T103): the frame rate card and the latency expander, under the section
// "Optional measurements". The page is built in code from the factories of SettingsControls.h. The rules that every
// method keeps are described in OptionalPage.xaml.cpp.
#pragma once
#include "OptionalPage.g.h"
#include "CoreSettings.h"
#include "IRefreshablePage.h"
#include "Platform/OptionalPageModel.h"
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
        // Builds the frame rate card again from fpsOn_ and fpsCapabilities_: the card text carries the reason, so a change
        // of the reason needs a new card. The command row is added only for the missing group.
        void BuildFpsCard();
        // Applies one merge patch. On a rejected or failed write the error bar says so and the controls revert.
        bool Write(const std::string& patchJson);
        void ShowError(unsigned id);
        // Enables the address box only for a host, and shows the host message under it.
        void UpdateAddressState();
        void ValidateHost();
        // Writes the typed host when it is valid and changed. Called on Enter and when the box loses focus.
        void CommitHost();

        // True while the controls are set from the settings: their events must not write.
        bool loading_ = false;
        // The latency target as saved (the gateway, or a host name or IP).
        std::wstring latencyTarget_;
        // The frame rate switch as saved, and the capabilities and status the card was built from.
        bool fpsOn_ = false;
        std::optional<vitalis::Capabilities> fpsCapabilities_;
        vitalis::settings::FpsStatus fpsStatus_ = vitalis::settings::FpsStatus::NotConfigured;

        // The controls that the handlers and the refresh read. Created in the constructor, on the UI thread.
        winrt::Microsoft::UI::Xaml::Controls::StackPanel fpsHost_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar errorBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch latencyToggle_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox destinationBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBox addressBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock addressError_{ nullptr };
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct OptionalPage : OptionalPageT<OptionalPage, implementation::OptionalPage>
    {
    };
}
