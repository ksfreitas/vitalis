// The General page of the settings window: start with Windows, the display mode (tray icons or the taskbar), the
// position on the taskbar, the update interval, the listed processes, the GPU tray mode, the crisp icon and the
// elevated mode (ADR 0010). The page opens a settings core for each read and each write, so it never keeps a copy of
// settings.json. Each change is saved as a minimal JSON merge patch through CoreSettings::Update; a rejected patch
// shows an inline message and reverts the control. The elevated mode is a Task Scheduler task. Its state is read when
// the page opens, and a change asks for confirmation, then runs the helper on a background thread while the Windows
// prompt is open.
#pragma once
#include "GeneralPage.g.h"
#include "CoreSettings.h"
#include "ElevatedModeCard.h"
#include "IRefreshablePage.h"
#include "Platform/GeneralPageModel.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <optional>
#include <string>
#include <vector>

namespace winrt::VitalisSettings::implementation
{
    struct GeneralPage : GeneralPageT<GeneralPage>, vitalis::settings::IRefreshablePage
    {
        GeneralPage();

        // IRefreshablePage: the per-GPU tray mode follows the GPU count in capabilities.json.
        void OnCapabilitiesChanged() override;
        // IRefreshablePage: the taskbar alignment may have changed while the window was in the background.
        void OnWindowActivated() override;

    private:
        // The values the controls show, as last read from or saved to settings.json.
        struct StoredValues
        {
            bool startAtLogin = true;
            bool crispIcon = false;
            int updateIntervalS = 1;
            int historyIntervalS = vitalis::general::kHistoryIntervalDefaultS;
            int processRows = vitalis::general::kProcessRowsDefault;
            bool perGpu = false;
            bool taskbarMode = false;
            bool positionLeft = false;
        };

        // Builds the title, the three sections and their cards, and sets the page content.
        void BuildLayout();
        // Runs when the page is loaded: reads the settings and the elevated mode again.
        void OnLoaded();

        // Reads settings.json into the controls. Without a readable file the controls are disabled.
        void ShowStoredSettings();
        // Fills the interval list for the stored value and selects it. The list keeps a stored value outside the fixed choices.
        void PopulateIntervalChoices(int storedSeconds);
        // Fills the background history interval list for the stored value and selects it. Same rules as PopulateIntervalChoices.
        void PopulateHistoryIntervalChoices(int storedSeconds);
        // Shows a process count in the Listed processes box. Its change event is not saved.
        void ShowProcessRows(int rows);
        // Enables or disables the settings controls. The per-GPU option also stays disabled with fewer than two GPUs.
        void SetAvailable(bool available);
        // Reads the GPU count from capabilities.json. The per-GPU option needs two or more GPUs; an unknown count keeps it enabled.
        void UpdateGpuAvailability();
        // Enables the Position box and shows its note by the taskbar alignment (general::PositionCardStateFor).
        void UpdatePositionCard();
        // Saves one patch. True when the core accepted it. Otherwise the error bar shows why and the controls revert.
        bool SavePatch(std::string const& patchJson);
        void ShowError(vitalis::settings::UpdateResult const& result);
        void ShowErrorMessage(winrt::hstring const& message);

        void OnStartAtLoginToggled();
        void OnCrispIconToggled();
        void OnDisplayModeSelected(int index);
        void OnPositionSelected(int index);
        void OnIntervalSelected(int index);
        void OnHistoryIntervalSelected(int index);
        void OnProcessRowsChanged(double value);
        void OnGpuModeSelected(int index);
        void OnResetClicked();

        // The elevated mode. The state is read on a background thread; a change asks for confirmation, then runs the helper
        // on a background thread. Each coroutine holds a strong reference to the page while it waits.
        winrt::fire_and_forget ReadElevatedState();
        void ShowElevatedInstalled(bool installed);
        void OnElevatedToggled();
        winrt::fire_and_forget ConfirmElevatedChange(bool enable);
        winrt::fire_and_forget RunElevatedChange(bool enable);
        void ShowElevatedOutcome(vitalis::general::ElevatedOutcome const& outcome);
        void ShowElevatedNotice(vitalis::general::ElevatedOutcome const& outcome);
        void UpdateElevatedNote();
        // Shows the sensor state line under the elevated-mode switch for a status code of sensors.cpu_temperature. An empty or
        // unknown code hides the line (GeneralPageModel SensorStateKey).
        void ShowSensorState(std::wstring const& code);

        StoredValues stored_;
        // The interval choices in the order of the list, so a selected index maps to seconds.
        std::vector<int> intervalChoices_;
        // The background history interval choices in the order of the list, so a selected index maps to seconds.
        std::vector<int> historyIntervalChoices_;
        // Set while the controls are written from settings.json, so their change events are not saved.
        bool populating_ = false;
        // False while settings.json cannot be read.
        bool available_ = false;
        // False only when capabilities.json lists fewer GPUs than the per-GPU mode needs. Unknown GPU count leaves it true.
        bool perGpuSupported_ = true;
        // False on Windows versions before 11 (and when the build is unknown): the taskbar option is then disabled, with its reason.
        bool taskbarSupported_ = false;
        // True while the helper runs for the elevated mode, and while the confirmation dialog is open.
        bool elevatedBusy_ = false;
        bool confirming_ = false;

        // The controls, created by BuildLayout.
        winrt::Microsoft::UI::Xaml::Controls::InfoBar saveBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch startAtLoginToggle_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox displayBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBoxItem taskbarItem_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock displayUnavailable_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox positionBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock positionNote_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox intervalBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox historyIntervalBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::NumberBox processRowsBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button resetButton_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox gpuModeBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBoxItem perGpuItem_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock gpuModeUnavailable_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch crispIconToggle_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar elevatedBar_{ nullptr };
        vitalis::settings::ui::ElevatedModeControl elevated_;
        winrt::Microsoft::UI::Xaml::Controls::TextBlock elevatedOffNote_{ nullptr };
        // The sensor state under the switch: hidden until the page has read capabilities.json.
        winrt::Microsoft::UI::Xaml::Controls::TextBlock sensorNote_{ nullptr };
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct GeneralPage : GeneralPageT<GeneralPage, implementation::GeneralPage>
    {
    };
}
