// The Disks page of the settings window (FR-005, FR-005a, US-006). One expander per monitored disk: its tray icon with the
// label, the volume, the used share of the volume, and Remove; expanded, the tray label and the volume. The indicator it
// drives is disk:<slot>. Add and remove write the disks and indicators arrays in one patch, so each disk:<slot> indicator
// exists exactly while its disk does. Every action reads settings.json and capabilities.json again through a new core
// handle (see DisksPage.xaml.cpp).
#pragma once
#include "DisksPage.g.h"
#include "IRefreshablePage.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include "CoreSettings.h"
#include "Platform/DisksRowModel.h"
#include "Platform/TrayRenderer.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace winrt::VitalisSettings::implementation
{
    // One entry of the disks array of settings.json. The object keeps the members that this page does not use.
    struct DiskEntry
    {
        winrt::Windows::Data::Json::JsonObject object{ nullptr };
        int slot = 0;
        std::string id;  // volume GUID path; empty for the system volume
        winrt::hstring label;
    };

    // One choice of the volume list. Choice 0 is the system volume entry, whose id is empty (resolved at runtime).
    struct VolumeChoice
    {
        std::string id;
        std::string mount;  // e.g. "D:\"; empty when unknown
        std::wstring name;  // the volume's name, e.g. "Windows"; empty when it has none
        std::wstring text;  // the text of the ComboBox item
        bool system = false;
    };

    // The settings and the volumes that one action works on, read through one core handle.
    struct DiskSnapshot
    {
        std::vector<DiskEntry> disks;  // sorted by slot
        std::vector<winrt::Windows::Data::Json::JsonObject> indicators;
        std::vector<VolumeChoice> choices;  // choices[0] is the system volume entry
        std::vector<std::string> volumeIds;  // every volume of capabilities.json
        std::string systemId;  // the system volume of capabilities.json; empty when it has none
        bool volumesKnown = false;  // false when capabilities.json could not be read

        // The entry of a slot, or nullptr.
        DiskEntry* Find(int slot);
        const DiskEntry* Find(int slot) const;
        // The volume id with the system volume's id for the empty id, so both names of one volume compare equal.
        std::string Canonical(std::string const& id) const;
        bool HasVolume(std::string const& id) const;
        // True when a disk other than exceptSlot already uses the canonical volume id.
        bool IsTaken(std::string const& canonical, int exceptSlot) const;
        // The choice of a volume id (canonical), or nullptr when the volume is not listed.
        const VolumeChoice* ChoiceOf(std::string const& id) const;
        // The lowest slot without a disk, or -1.
        int FreeSlot() const;
        // The first choice whose volume no disk uses, or nullptr.
        const VolumeChoice* Candidate() const;
    };

    struct DisksPage : DisksPageT<DisksPage>, vitalis::settings::IRefreshablePage
    {
        DisksPage();
        // A usage read still running finds the page gone and does nothing.
        ~DisksPage();

        // IRefreshablePage: volumes can arrive or leave (a USB drive), so the rows are built again and the usage is read again.
        void OnCapabilitiesChanged() override;

    private:
        // The controls and the state of one row. Rows are found again by their slot.
        struct Row
        {
            int slot = 0;
            winrt::Microsoft::UI::Xaml::Controls::TextBox label{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ComboBox volume{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Button removeButton{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Image chip{ nullptr };
            // The usage bar and the usage line of the row, updated in place when a usage read finishes.
            winrt::Microsoft::UI::Xaml::Controls::ProgressBar bar{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock description{ nullptr };
            // The canonical volume id of the disk, which keys the usage of the row.
            std::string volumeId;
            // The thresholds and the alert colour of the disk indicator, to paint the chip again with a new usage.
            std::optional<double> warn;
            std::optional<double> crit;
            bool alertColor = true;
            // The stored label, which the chip shows again when an edit is not committed.
            std::wstring stored;
            // The tray icon of the row. Its label is replaced while the field is edited.
            vitalis::TrayIconSpec spec;
        };

        // Builds every row from the current settings. focusSlot (or -1) and focusAdd move the keyboard focus after it. The
        // error bar is cleared first; an error raised while the rows are built is shown after that.
        void Render(int focusSlot, bool focusAdd);
        void AddRow(DiskEntry const& disk, DiskSnapshot const& snap);
        // Sets the rows, the Add button and the chips from the snapshot. Controls keep their identity.
        void ApplyState(DiskSnapshot const& snap);
        // Reads the settings again and applies them, which also restores the controls after a rejected change.
        void Reload();
        // Reads the used space of every listed volume on a worker thread. A result that a later read has overtaken is dropped.
        void RefreshUsage();
        void ApplyUsage(std::vector<std::pair<std::string, vitalis::VolumeUsage>> const& results, std::uint64_t generation);
        // Updates the usage bar, the usage line and the chip of every existing row. The rows and their controls are kept.
        void UpdateUsageViews();
        void ShowUnavailable();
        void ShowError(winrt::hstring const& message);
        void ClearError();
        // Sends a patch. Returns true when the core accepted it; otherwise shows the error.
        bool Send(vitalis::settings::CoreSettings& core, std::wstring const& patch);

        // Paints the tray icon of a row with the label, and keeps the spec for the next paint.
        void PaintChip(Row& row, std::wstring const& label);
        void PaintImage(winrt::Microsoft::UI::Xaml::Controls::Image const& image, vitalis::TrayIconSpec const& spec);
        Row* FindRow(int slot);

        void ChangeVolume(int slot, std::string const& id);
        void ChangeLabel(int slot, winrt::hstring const& text);
        void AddDisk();
        void RemoveDisk(int slot);

        std::vector<Row> rows_;
        // The used space of each volume of capabilities.json, by canonical id, from the last read.
        std::map<std::string, vitalis::VolumeUsage> usage_;
        // False until the first read finishes: the rows then show no usage line rather than an unavailable one.
        bool usageRead_ = false;
        // Counts the usage reads started. A result is applied only when it belongs to the latest read.
        std::uint64_t usageGeneration_ = 0;
        // True while the page sets its own controls; their change events are then ignored.
        bool updating_ = false;
        std::unique_ptr<vitalis::TrayRenderer> renderer_;
        // Set to false by the destructor; the background read and its callbacks check it on the UI thread.
        std::shared_ptr<bool> alive_;

        winrt::Microsoft::UI::Xaml::Controls::InfoBar errorBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button addButton_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::StackPanel diskList_{ nullptr };
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct DisksPage : DisksPageT<DisksPage, implementation::DisksPage>
    {
    };
}
