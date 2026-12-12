// The Indicators page of the settings window: a live preview of the tray icons on a light and a dark taskbar, then one
// expander per indicator of settings.json (its order, visibility, style, thresholds or unit, alert color and history
// while hidden). Every change is written through CoreSettings::Update as the whole "indicators" array. A rejected change
// is shown as an InfoBar and reverted. The order is changed by dragging the handle, by the context menu of a row, or by
// Alt+Up and Alt+Down on the focused row.
#pragma once
#include "IndicatorsPage.g.h"
#include "IRefreshablePage.h"
#include "IndicatorsModel.h"
#include "IndicatorsPreview.h"
#include "Platform/DisksRowModel.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis::settings {
class CoreSettings;
}

namespace winrt::VitalisSettings::implementation
{
    struct IndicatorsPage : IndicatorsPageT<IndicatorsPage>, vitalis::settings::IRefreshablePage
    {
        IndicatorsPage();
        // A usage read still running finds the page gone and does nothing.
        ~IndicatorsPage();

        // IRefreshablePage: rereads the settings and the capabilities, so the unavailable rows follow the hardware.
        void OnCapabilitiesChanged() override;

    private:
        // One expander of the list: an indicator of settings.json and the controls that show it. The thresholds exist for
        // the indicators that have them, the unit for the rates; the others stay null.
        struct IndicatorRow
        {
            std::string id;
            // This row stands for net.down and net.up together, as in taskbar mode: it is the leader of a merged group. The
            // other member's row is collapsed. Set by CreateRow.
            bool merged = false;
            winrt::Microsoft::UI::Xaml::Controls::Border root{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Expander expander{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Border handle{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Border chip{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock summary{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch visible{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ComboBox style{ nullptr };
            // The display mode the style ComboBox was last filled for: taskbar mode lists the macOS styles of the module.
            bool styleTaskbar = false;
            winrt::Microsoft::UI::Xaml::Controls::ComboBox rateUnit{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::NumberBox warn{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::NumberBox crit{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch alert{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch keepHistory{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::MenuFlyoutItem menuUp{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::MenuFlyoutItem menuDown{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::MenuFlyoutItem menuStart{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::MenuFlyoutItem menuEnd{ nullptr };
            // The offset of the card while a drag runs: set as its RenderTransform by BeginDrag, null otherwise.
            winrt::Microsoft::UI::Xaml::Media::TranslateTransform translate{ nullptr };
        };

        // The geometry of the running drag, measured once when it starts (BeginDrag). The layout does not change while the
        // cards move, so the centers stay valid until the drag ends.
        struct DragGeometry
        {
            std::size_t index = 0;        // position of the dragged row among the rows that are shown
            std::vector<double> centers;  // center of every shown row in RowsPanel coordinates, at its layout place
            double top = 0.0;             // top of the dragged row
            double height = 0.0;          // height of the dragged row
            double pitch = 0.0;           // height of the dragged row plus the gap between two rows
            double startY = 0.0;          // pointer Y at the start of the drag
            std::size_t target = 0;       // position among the shown rows the row is dropped at: the gap that is shown
        };

        // Reads settings and capabilities from a fresh core handle and shows them.
        void Reload();
        // Shows the stored settings: rows by id, their order, their values, availability and the preview.
        void Apply(winrt::Windows::Data::Json::JsonObject const& settings,
                   std::optional<vitalis::Capabilities> capabilities);
        void ApplyRow(IndicatorRow& row, winrt::Windows::Data::Json::JsonObject const& entry,
                      vitalis::settings::IndicatorView const& view, winrt::Windows::Data::Json::JsonArray const& disks,
                      std::uint32_t position, std::uint32_t count);
        // The live parts of a row: its tray icon (rendered from the entry, not from the core) and its summary line.
        void UpdateLive(IndicatorRow& row, winrt::Windows::Data::Json::JsonObject const& entry,
                        winrt::Windows::Data::Json::JsonArray const& disks);
        // A merged row stands for net.down and net.up together: it is named as the network module.
        IndicatorRow CreateRow(std::string const& id, bool merged);
        IndicatorRow* FindRow(std::string_view id);
        // Indexes into rows_ of the rows that are shown (not collapsed), in list order.
        std::vector<std::size_t> VisibleRowIndexes() const;
        // Lays the page out for its width: the content follows the window width, and the preview bars sit side by side from
        // 668 DIP.
        void LayoutWidth(double scrollWidth);

        // Builds the complete "indicators" array from a copy of the stored one and lets edit change it. Nothing is
        // written when edit returns false. The second argument of edit is taskbar mode of the stored settings, which
        // decides how the rows are grouped (IndicatorGroups).
        void Edit(std::function<bool(winrt::Windows::Data::Json::JsonArray&, bool)> const& edit);
        // Changes the entry of one indicator.
        void Change(std::string const& id, std::function<void(winrt::Windows::Data::Json::JsonObject&)> const& change);
        // Moves the row by a keyboard or menu command (up, down, to the start or to the end), then focuses it.
        void Reorder(std::string const& id, vitalis::settings::MoveTo move);
        // Puts the row at position target, as a drop of the drag handle does.
        void DropAt(std::string const& id, std::size_t target);
        // Starts the drag of a row whose handle was pressed at pointerY (relative to the rows panel): the rows are measured,
        // and the card is raised and almost opaque while it is dragged.
        void BeginDrag(std::string const& id, double pointerY);
        // Moves the dragged card to the pointer and opens the gap of the drop position. pointerY is relative to the rows
        // panel and viewportY to the page's scroll viewer; the page scrolls when the pointer is at its top or bottom edge.
        void MoveDrag(double pointerY, double viewportY);
        // Scrolls the page by one step while viewportY is in its top or bottom edge. Returns the scroll applied, in DIP.
        double AutoScroll(double viewportY);
        // Ends the drag, if one runs: every row returns to its place and no order is changed.
        void EndDrag();
        // Restores the opacity of a row: dimmed when its indicator is unavailable.
        void RestoreOpacity(IndicatorRow const& row);
        void FocusRow(std::string const& id);
        // Asks for confirmation, then resets the indicators to the catalog list.
        void ConfirmRestore();
        void ResetDefaults();
        // Shows the preview of next and its live parts, writes it, and then shows the stored settings whatever the outcome.
        void Commit(vitalis::settings::CoreSettings& core, winrt::Windows::Data::Json::JsonObject const& stored,
                    winrt::Windows::Data::Json::JsonArray const& next);
        void ShowPreview(winrt::Windows::Data::Json::JsonArray const& indicators,
                         winrt::Windows::Data::Json::JsonArray const& disks);
        // Reads the used space of the volumes behind the visible disk indicators, once, on a worker thread. It runs when the
        // page is shown; nothing repeats on a timer.
        void RefreshDiskUsage();
        // Stores the used percent of each disk from the read, then shows the preview and the disk rows again (UI thread).
        void ApplyDiskUsage(std::vector<std::pair<std::string, vitalis::VolumeUsage>> const& results, std::uint64_t generation);
        void ShowError(std::wstring const& message);
        void HideError();
        // The text of a rejected change: it names the field and the indicator. indicators is the array that was sent.
        std::wstring ValidationText(vitalis::ValidationError const& error,
                                    winrt::Windows::Data::Json::JsonArray const& indicators);

        std::vector<IndicatorRow> rows_;
        std::unique_ptr<vitalis::settings::IndicatorsPreview> preview_;
        std::optional<vitalis::Capabilities> capabilities_;
        // The texts of the rows (summary line), in the language of the window.
        vitalis::settings::RowTexts texts_;
        // The taskbar theme of the system, read at each Apply: the chips are drawn on that taskbar.
        bool taskbarLight_ = false;
        // The display mode of settings.json, read at each Apply: in taskbar mode the style ComboBox lists the macOS styles and
        // writes style_macos; in tray mode it lists the Windows styles and writes style_windows.
        bool taskbarMode_ = false;
        // The row whose handle is dragged, empty when no drag is running.
        std::string dragId_;
        // The geometry of that drag (valid while dragId_ is not empty).
        DragGeometry drag_;
        // Above zero while the page sets its own controls: their change events must not write settings.
        int quiet_ = 0;
        // Set to false by the destructor; the background read and its callbacks check it on the UI thread.
        std::shared_ptr<bool> alive_;
        // The indicators and disks of the last Apply. The usage read shows the preview again from them, with no core read.
        winrt::Windows::Data::Json::JsonArray shownIndicators_;
        winrt::Windows::Data::Json::JsonArray shownDisks_;
        // The used percent of each disk slot, from the last usage read. A monitored slot without an entry shows 0 percent.
        std::map<int, int> diskPercent_;
        // Every usage read takes the next generation. ApplyDiskUsage drops a result whose generation is no longer the current one.
        std::uint64_t usageGeneration_ = 0;
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct IndicatorsPage : IndicatorsPageT<IndicatorsPage, implementation::IndicatorsPage>
    {
    };
}
