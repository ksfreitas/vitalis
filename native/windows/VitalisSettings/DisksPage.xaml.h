// The Disks page of the settings window (FR-005, FR-005a, US-006). One row per monitored disk: the indicator it
// drives (disk:<slot>), its label, its volume and its state. Add and remove write the disks and indicators arrays
// in one patch, so each disk:<slot> indicator exists exactly while its disk does. Every action reads settings.json
// and capabilities.json again through a new core handle (see DisksPage.xaml.cpp).
#pragma once
#include "DisksPage.g.h"
#include "IRefreshablePage.h"
#include "pch.h"
#include <winrt/VitalisSettings.h>

#include "CoreSettings.h"

#include <cstdint>
#include <string>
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
        // The lowest slot without a disk, or -1.
        int FreeSlot() const;
        // The first choice whose volume no disk uses, or nullptr.
        const VolumeChoice* Candidate() const;
    };

    struct DisksPage : DisksPageT<DisksPage>, vitalis::settings::IRefreshablePage
    {
        DisksPage();

        // IRefreshablePage: volumes can arrive or leave (a USB drive), so the rows are built again.
        void OnCapabilitiesChanged() override;

    private:
        // The controls of one row. Rows are found again by their slot.
        struct Row
        {
            int slot = 0;
            winrt::Microsoft::UI::Xaml::Controls::TextBox label{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::ComboBox volume{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock state{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::Button removeButton{ nullptr };
        };

        // Builds every row from the current settings. focusSlot (or -1) and focusAdd move the keyboard focus after it.
        void Render(int focusSlot, bool focusAdd);
        void AddRow(DiskEntry const& disk, DiskSnapshot const& snap);
        // Sets the rows, the Add button and the status text from the snapshot. Controls keep their identity.
        void ApplyState(DiskSnapshot const& snap);
        // Reads the settings again and applies them, which also restores the controls after a rejected change.
        void Reload();
        void ShowUnavailable();
        void ShowError(winrt::hstring const& message);
        void ClearError();
        // Sends a patch. Returns true when the core accepted it; otherwise shows the error.
        bool Send(vitalis::settings::CoreSettings& core, std::wstring const& patch);

        void ChangeVolume(int slot, std::string const& id);
        void ChangeLabel(int slot, winrt::hstring const& text);
        void AddDisk();
        void RemoveDisk(int slot);

        std::vector<Row> rows_;
        // True while the page sets its own controls; their change events are then ignored.
        bool updating_ = false;
    };
}

namespace winrt::VitalisSettings::factory_implementation
{
    struct DisksPage : DisksPageT<DisksPage, implementation::DisksPage>
    {
    };
}
