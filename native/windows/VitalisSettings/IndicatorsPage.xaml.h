// The Indicators page of the settings window: a live preview of the tray icons, then one card per indicator of
// settings.json (visibility, style, thresholds, alert color, history while hidden, order). Every change is written
// through CoreSettings::Update as the whole "indicators" array. A rejected change is shown as an InfoBar and reverted.
#pragma once
#include "IndicatorsPage.g.h"
#include "IRefreshablePage.h"
#include "IndicatorsModel.h"
#include "IndicatorsPreview.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vitalis::settings {
class CoreSettings;
}

namespace winrt::VitalisSettings::implementation
{
    struct IndicatorsPage : IndicatorsPageT<IndicatorsPage>, vitalis::settings::IRefreshablePage
    {
        IndicatorsPage();

        // IRefreshablePage: rereads the settings and the capabilities, so the unavailable rows follow the hardware.
        void OnCapabilitiesChanged() override;

    private:
        // One card of the list: an indicator of settings.json and the controls that show it.
        struct IndicatorRow
        {
            std::string id;
            winrt::Microsoft::UI::Xaml::Controls::Border root{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock reason{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Button up{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Button down{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch visible{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ComboBox style{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch alert{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::NumberBox warn{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::NumberBox crit{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch keepHistory{ nullptr };
        };

        // Reads settings and capabilities from a fresh core handle and shows them.
        void Reload();
        // Shows the stored settings: rows by id, their order, their values, availability and the preview.
        void Apply(winrt::Windows::Data::Json::JsonObject const& settings,
                   std::optional<vitalis::Capabilities> capabilities);
        void ApplyRow(IndicatorRow& row, vitalis::settings::IndicatorView const& view, std::uint32_t position,
                      std::uint32_t count);
        IndicatorRow CreateRow(std::string const& id);
        IndicatorRow* FindRow(std::string_view id);

        // Builds the complete "indicators" array from a copy of the stored one and lets edit change it. Nothing is
        // written when edit returns false.
        void Edit(std::function<bool(winrt::Windows::Data::Json::JsonArray&)> const& edit);
        // Changes the entry of one indicator.
        void Change(std::string const& id, std::function<void(winrt::Windows::Data::Json::JsonObject&)> const& change);
        // Swaps the indicator with its neighbour: delta -1 moves it up, +1 moves it down.
        void Move(std::string const& id, int delta);
        // Shows the preview of next, writes it, and then shows the stored settings whatever the outcome.
        void Commit(vitalis::settings::CoreSettings& core, winrt::Windows::Data::Json::JsonObject const& stored,
                    winrt::Windows::Data::Json::JsonArray const& next);
        void FocusMoveButton(std::string const& id, int delta);
        void ShowPreview(winrt::Windows::Data::Json::JsonArray const& indicators,
                         winrt::Windows::Data::Json::JsonArray const& disks);
        void ShowError(std::wstring const& message);
        void HideError();
        // The text of a rejected change: it names the field and the indicator. indicators is the array that was sent.
        std::wstring ValidationText(vitalis::ValidationError const& error,
                                    winrt::Windows::Data::Json::JsonArray const& indicators);

        std::vector<IndicatorRow> rows_;
        std::unique_ptr<vitalis::settings::IndicatorsPreview> preview_;
        std::optional<vitalis::Capabilities> capabilities_;
        // Above zero while the page sets its own controls: their change events must not write settings.
        int quiet_ = 0;
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct IndicatorsPage : IndicatorsPageT<IndicatorsPage, implementation::IndicatorsPage>
    {
    };
}
