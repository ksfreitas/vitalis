// The Disks page of the settings window (FR-005, FR-005a, US-006).
//
// Every action opens a new core handle, reads settings.json and capabilities.json through it, and writes through the
// same handle. The core keeps the settings in memory per handle and writes the whole document back, so a handle that
// stayed open would overwrite the changes that other pages made. A new handle always starts from the file.
//
// Disks and indicators travel together. Adding a disk adds its disk:<slot> indicator, removing a disk removes it, and
// both arrays go in one patch, because arrays are replaced whole by the JSON merge patch (contracts.md).

#include "pch.h"

#include "DisksPage.xaml.h"
#include "Platform/Strings.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.System.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if __has_include("DisksPage.g.cpp")
#include "DisksPage.g.cpp"
#endif

namespace winrt::VitalisSettings::implementation
{
    namespace json = winrt::Windows::Data::Json;
    namespace xaml = winrt::Microsoft::UI::Xaml;
    namespace ctl = winrt::Microsoft::UI::Xaml::Controls;
    namespace ids = vitalis::strings;

    namespace {
        // Limits of the disks array (contracts.md; the core's MAX_DISKS and MAX_DISK_SLOT).
        constexpr int kMaxDisks = 8;
        constexpr int kMaxSlot = 7;
        // The system volume's slot. It can point to another volume, but it is never removed.
        constexpr int kSystemSlot = 0;
        constexpr int kNoSlot = -1;
        constexpr std::size_t kMaxLabelChars = 4;
        // Thresholds and styles of a new disk indicator (contracts.md, the catalog defaults for disks).
        constexpr double kDefaultWarn = 70.0;
        constexpr double kDefaultCrit = 90.0;
        constexpr std::uint64_t kGigabyte = 1000000000ULL;
        constexpr std::uint64_t kTerabyte = 1000000000000ULL;

        // Sets a flag for the length of a scope and puts back its previous value afterwards.
        class ScopedFlag
        {
        public:
            explicit ScopedFlag(bool& flag) : flag_(flag), previous_(flag) { flag_ = true; }
            ~ScopedFlag() { flag_ = previous_; }
            ScopedFlag(const ScopedFlag&) = delete;
            ScopedFlag& operator=(const ScopedFlag&) = delete;

        private:
            bool& flag_;
            bool previous_;
        };

        // The text of a string id, for std::wstring work.
        std::wstring Wstr(unsigned id)
        {
            return vitalis::settings::Str(id);
        }

        // The text of a string id, for WinRT properties.
        winrt::hstring Localized(unsigned id)
        {
            return winrt::hstring{ vitalis::settings::Str(id) };
        }

        std::wstring Wide(std::string_view utf8)
        {
            const winrt::hstring text = winrt::to_hstring(utf8);
            return std::wstring(text.c_str(), text.size());
        }

        std::wstring Wide(winrt::hstring const& text)
        {
            return std::wstring(text.c_str(), text.size());
        }

        std::string Utf8(std::wstring const& text)
        {
            return winrt::to_string(winrt::hstring{ text });
        }

        // Replaces {0}, {1}, ... in a string resource with the values, in order.
        std::wstring Format(unsigned id, std::initializer_list<std::wstring> values)
        {
            std::wstring result = Wstr(id);
            std::size_t index = 0;
            for (const std::wstring& value : values) {
                const std::wstring token = L"{" + std::to_wstring(index) + L"}";
                for (std::size_t at = result.find(token); at != std::wstring::npos;
                     at = result.find(token, at + value.size())) {
                    result.replace(at, token.size(), value);
                }
                ++index;
            }
            return result;
        }

        std::wstring Trim(std::wstring const& text)
        {
            const std::size_t first = text.find_first_not_of(L" \t\r\n");
            if (first == std::wstring::npos) {
                return {};
            }
            const std::size_t last = text.find_last_not_of(L" \t\r\n");
            return text.substr(first, last - first + 1);
        }

        // Characters as the core counts them: a low surrogate is the second half of one character.
        std::size_t CharCount(std::wstring_view text)
        {
            std::size_t count = 0;
            for (const wchar_t c : text) {
                if (c < 0xDC00 || c > 0xDFFF) {
                    ++count;
                }
            }
            return count;
        }

        // The decimal separator of the user's locale, with a point when the locale gives none.
        std::wstring DecimalSeparator()
        {
            wchar_t buffer[16] = {};
            const int count =
                GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SDECIMAL, buffer, static_cast<int>(std::size(buffer)));
            return count > 1 ? std::wstring(buffer) : std::wstring(L".");
        }

        // A capacity for the list: one decimal in terabytes, whole gigabytes below that.
        std::wstring SizeText(std::uint64_t bytes)
        {
            if (bytes >= kTerabyte) {
                // Tenths of a terabyte, rounded to the nearest.
                const std::uint64_t tenths = (bytes + kTerabyte / 20) / (kTerabyte / 10);
                const std::wstring number =
                    std::to_wstring(tenths / 10) + DecimalSeparator() + std::to_wstring(tenths % 10);
                return Format(ids::IDS_SETTINGS_DISKS_SIZE_TB, { number });
            }
            return Format(ids::IDS_SETTINGS_DISKS_SIZE_GB, { std::to_wstring((bytes + kGigabyte / 2) / kGigabyte) });
        }

        // "C:\ - Windows - 1.8 TB", or without the name when the volume has none.
        std::wstring ItemText(vitalis::VolumeCapability const& volume)
        {
            const std::wstring size = SizeText(volume.totalBytes);
            const std::wstring mount = Wide(volume.mount);
            const std::wstring name = Wide(volume.name);
            if (name.empty()) {
                return Format(ids::IDS_SETTINGS_DISKS_VOLUME_ITEM_UNNAMED, { mount, size });
            }
            return Format(ids::IDS_SETTINGS_DISKS_VOLUME_ITEM, { mount, name, size });
        }

        // The label of a new disk: SSD for the system volume, the drive letter with a colon ("D:") for another volume
        // with a drive letter, and SSD otherwise (the core's disk_default_label).
        std::wstring DefaultLabel(VolumeChoice const& choice)
        {
            const std::string& mount = choice.mount;
            if (!choice.system && mount.size() >= 2 && mount[1] == ':' &&
                std::isalpha(static_cast<unsigned char>(mount[0]))) {
                return std::wstring(1, static_cast<wchar_t>(std::toupper(static_cast<unsigned char>(mount[0])))) + L":";
            }
            return Wstr(ids::IDS_SETTINGS_DISKS_LABEL_SYSTEM);
        }

        winrt::hstring IndicatorIdOf(int slot)
        {
            return winrt::hstring{ Format(ids::IDS_SETTINGS_DISKS_INDICATOR_ID, { std::to_wstring(slot) }) };
        }

        // The string of a JSON member; empty when it is missing or not a string.
        winrt::hstring ReadText(json::JsonObject const& object, wchar_t const* key)
        {
            if (!object.HasKey(key)) {
                return {};
            }
            const json::IJsonValue value = object.GetNamedValue(key);
            return value.ValueType() == json::JsonValueType::String ? value.GetString() : winrt::hstring{};
        }

        // The slot of a disk entry, or nullopt when it is missing or outside 0 to 7.
        std::optional<int> ReadSlot(json::JsonObject const& object)
        {
            if (!object.HasKey(L"slot")) {
                return std::nullopt;
            }
            const json::IJsonValue value = object.GetNamedValue(L"slot");
            if (value.ValueType() != json::JsonValueType::Number) {
                return std::nullopt;
            }
            const double number = value.GetNumber();
            if (!(number >= 0.0 && number <= kMaxSlot)) {
                return std::nullopt;
            }
            return static_cast<int>(number);
        }

        // A JSON array of the given objects, as text.
        std::wstring ArrayText(std::vector<json::JsonObject> const& objects)
        {
            std::wstring text = L"[";
            for (std::size_t i = 0; i < objects.size(); ++i) {
                if (i > 0) {
                    text += L',';
                }
                text += Wide(objects[i].Stringify());
            }
            text += L']';
            return text;
        }

        std::optional<json::JsonObject> FindIndicator(std::vector<json::JsonObject> const& indicators,
                                                      winrt::hstring const& id)
        {
            for (const json::JsonObject& indicator : indicators) {
                if (ReadText(indicator, L"id") == id) {
                    return indicator;
                }
            }
            return std::nullopt;
        }

        // The members of an indicator row that this page writes. Any other member is copied from the disk:0 row.
        bool IsKnownIndicatorMember(winrt::hstring const& key)
        {
            static constexpr std::wstring_view known[] = { L"id",   L"visible",    L"style_windows",
                                                           L"style_macos", L"warn", L"crit",
                                                           L"alert_color", L"keep_history_hidden" };
            const std::wstring_view name(key.c_str(), key.size());
            return std::find(std::begin(known), std::end(known), name) != std::end(known);
        }

        // The disk:<slot> indicator row for a new disk (contracts.md, the indicator defaults for disks).
        json::JsonObject NewIndicator(int slot, std::vector<json::JsonObject> const& indicators)
        {
            json::JsonObject indicator;
            indicator.SetNamedValue(L"id", json::JsonValue::CreateStringValue(IndicatorIdOf(slot)));
            indicator.SetNamedValue(L"visible", json::JsonValue::CreateBooleanValue(true));
            indicator.SetNamedValue(L"style_windows", json::JsonValue::CreateStringValue(L"bar"));
            indicator.SetNamedValue(L"style_macos", json::JsonValue::CreateStringValue(L"read_write"));
            indicator.SetNamedValue(L"warn", json::JsonValue::CreateNumberValue(kDefaultWarn));
            indicator.SetNamedValue(L"crit", json::JsonValue::CreateNumberValue(kDefaultCrit));
            indicator.SetNamedValue(L"alert_color", json::JsonValue::CreateBooleanValue(true));
            indicator.SetNamedValue(L"keep_history_hidden", json::JsonValue::CreateBooleanValue(false));
            // Members that this page does not know are copied from the disk:0 row, so a newer core keeps its fields.
            if (std::optional<json::JsonObject> first = FindIndicator(indicators, IndicatorIdOf(0))) {
                for (const auto& pair : *first) {
                    if (!IsKnownIndicatorMember(pair.Key())) {
                        indicator.SetNamedValue(pair.Key(), pair.Value());
                    }
                }
            }
            return indicator;
        }

        std::wstring DisksText(DiskSnapshot const& snap)
        {
            std::vector<json::JsonObject> objects;
            objects.reserve(snap.disks.size());
            for (const DiskEntry& disk : snap.disks) {
                objects.push_back(disk.object);
            }
            return ArrayText(objects);
        }

        // The columns of the header row and of every row: indicator, label, volume and the remove button.
        void AddColumns(ctl::Grid const& grid)
        {
            const xaml::GridLength widths[] = {
                xaml::GridLengthHelper::FromPixels(88),
                xaml::GridLengthHelper::FromPixels(120),
                xaml::GridLengthHelper::FromValueAndType(1, xaml::GridUnitType::Star),
                xaml::GridLengthHelper::FromValueAndType(1, xaml::GridUnitType::Auto),
            };
            for (const xaml::GridLength& width : widths) {
                ctl::ColumnDefinition column;
                column.Width(width);
                grid.ColumnDefinitions().Append(column);
            }
        }

        // A new core handle: it reads settings.json and capabilities.json as they are now.
        std::optional<vitalis::settings::CoreSettings> OpenCore()
        {
            return vitalis::settings::CoreSettings::Create();
        }

        // Reads the settings and the volumes through one core handle. Nullopt when the settings cannot be read.
        std::optional<DiskSnapshot> Load(vitalis::settings::CoreSettings& core)
        {
            const std::optional<json::JsonObject> settings = core.Get();
            if (!settings) {
                return std::nullopt;
            }

            DiskSnapshot snap;
            if (settings->HasKey(L"disks")) {
                for (const json::IJsonValue& item : settings->GetNamedArray(L"disks")) {
                    if (item.ValueType() != json::JsonValueType::Object) {
                        continue;
                    }
                    const json::JsonObject object = item.GetObject();
                    const std::optional<int> slot = ReadSlot(object);
                    if (!slot || snap.Find(*slot) != nullptr) {
                        // A slot appears at most once; the core drops the same entries on load.
                        continue;
                    }
                    snap.disks.push_back(DiskEntry{ object, *slot, winrt::to_string(ReadText(object, L"id")),
                                                    ReadText(object, L"label") });
                }
            }
            std::stable_sort(snap.disks.begin(), snap.disks.end(),
                             [](DiskEntry const& a, DiskEntry const& b) { return a.slot < b.slot; });

            if (settings->HasKey(L"indicators")) {
                for (const json::IJsonValue& item : settings->GetNamedArray(L"indicators")) {
                    if (item.ValueType() == json::JsonValueType::Object) {
                        snap.indicators.push_back(item.GetObject());
                    }
                }
            }

            const std::optional<vitalis::Capabilities> capabilities = core.Capabilities();
            snap.volumesKnown = capabilities.has_value();
            const vitalis::VolumeCapability* systemVolume = nullptr;
            if (capabilities) {
                for (const vitalis::VolumeCapability& volume : capabilities->volumes) {
                    snap.volumeIds.push_back(volume.id);
                    if (volume.system && systemVolume == nullptr) {
                        systemVolume = &volume;
                    }
                }
            }

            // Choice 0 is the system volume. Its id stays empty, so the core resolves it at runtime.
            VolumeChoice system;
            system.system = true;
            if (systemVolume != nullptr) {
                snap.systemId = systemVolume->id;
                system.mount = systemVolume->mount;
                system.text = Format(ids::IDS_SETTINGS_DISKS_VOLUME_SYSTEM, { ItemText(*systemVolume) });
            } else {
                system.text = Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_UNKNOWN);
            }
            snap.choices.push_back(system);
            if (capabilities) {
                for (const vitalis::VolumeCapability& volume : capabilities->volumes) {
                    if (!volume.system) {
                        snap.choices.push_back(VolumeChoice{ volume.id, volume.mount, ItemText(volume), false });
                    }
                }
            }
            return snap;
        }
    }

    DiskEntry* DiskSnapshot::Find(int slot)
    {
        for (DiskEntry& disk : disks) {
            if (disk.slot == slot) {
                return &disk;
            }
        }
        return nullptr;
    }

    const DiskEntry* DiskSnapshot::Find(int slot) const
    {
        for (const DiskEntry& disk : disks) {
            if (disk.slot == slot) {
                return &disk;
            }
        }
        return nullptr;
    }

    std::string DiskSnapshot::Canonical(std::string const& id) const
    {
        return id.empty() ? systemId : id;
    }

    bool DiskSnapshot::HasVolume(std::string const& id) const
    {
        return std::find(volumeIds.begin(), volumeIds.end(), id) != volumeIds.end();
    }

    bool DiskSnapshot::IsTaken(std::string const& canonical, int exceptSlot) const
    {
        return std::any_of(disks.begin(), disks.end(), [&](DiskEntry const& disk) {
            return disk.slot != exceptSlot && Canonical(disk.id) == canonical;
        });
    }

    int DiskSnapshot::FreeSlot() const
    {
        for (int slot = 0; slot <= kMaxSlot; ++slot) {
            if (Find(slot) == nullptr) {
                return slot;
            }
        }
        return -1;
    }

    const VolumeChoice* DiskSnapshot::Candidate() const
    {
        for (const VolumeChoice& choice : choices) {
            if (!IsTaken(Canonical(choice.id), kNoSlot)) {
                return &choice;
            }
        }
        return nullptr;
    }

    DisksPage::DisksPage()
    {
        InitializeComponent();

        TitleText().Text(Localized(ids::IDS_SETTINGS_DISKS_TITLE));
        NoteText().Text(Localized(ids::IDS_SETTINGS_DISKS_NOTE));
        IndicatorHeader().Text(Localized(ids::IDS_SETTINGS_DISKS_COLUMN_INDICATOR));
        LabelHeader().Text(Localized(ids::IDS_SETTINGS_DISKS_COLUMN_LABEL));
        VolumeHeader().Text(Localized(ids::IDS_SETTINGS_DISKS_COLUMN_VOLUME));
        AddColumns(HeaderRow());
        AddButton().Content(winrt::box_value(Localized(ids::IDS_SETTINGS_DISKS_ADD)));
        AddButton().Click([this](auto const&, auto const&) { AddDisk(); });

        // The page is shown again from the files each time, because other pages and USB drives can change them.
        Loaded([this](auto const&, auto const&) {
            ClearError();
            Render(kNoSlot, false);
        });
    }

    void DisksPage::OnCapabilitiesChanged()
    {
        Render(kNoSlot, false);
    }

    void DisksPage::Render(int focusSlot, bool focusAdd)
    {
        const ScopedFlag updating{ updating_ };
        rows_.clear();
        DiskList().Children().Clear();

        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }
        if (!snap->volumesKnown) {
            ShowError(Localized(ids::IDS_SETTINGS_DISKS_ERROR_VOLUMES));
        }
        for (const DiskEntry& disk : snap->disks) {
            AddRow(disk, *snap);
        }
        ApplyState(*snap);

        if (focusSlot != kNoSlot) {
            for (const Row& row : rows_) {
                if (row.slot == focusSlot) {
                    row.label.Focus(xaml::FocusState::Programmatic);
                    break;
                }
            }
        } else if (focusAdd && AddButton().IsEnabled()) {
            AddButton().Focus(xaml::FocusState::Programmatic);
        }
    }

    void DisksPage::AddRow(DiskEntry const& disk, DiskSnapshot const& snap)
    {
        const int slot = disk.slot;
        const std::wstring slotText = std::to_wstring(slot);

        ctl::Grid row;
        row.ColumnSpacing(12);
        AddColumns(row);

        ctl::TextBlock indicator;
        indicator.Text(IndicatorIdOf(slot));
        indicator.VerticalAlignment(xaml::VerticalAlignment::Center);
        ctl::Grid::SetColumn(indicator, 0);
        row.Children().Append(indicator);

        // The label is committed when the field loses focus or Enter is pressed. Escape puts the stored label back.
        ctl::TextBox label;
        label.MaxLength(static_cast<int32_t>(kMaxLabelChars));
        label.Text(disk.label);
        xaml::Automation::AutomationProperties::SetName(label, winrt::hstring{ Format(ids::IDS_SETTINGS_DISKS_LABEL_NAME, { slotText }) });
        label.LostFocus([this, slot](auto const& sender, auto const&) {
            if (!updating_) {
                ChangeLabel(slot, sender.as<ctl::TextBox>().Text());
            }
        });
        label.KeyDown([this, slot](auto const& sender, auto const& e) {
            const auto key = e.Key();
            if (key == winrt::Windows::System::VirtualKey::Enter) {
                e.Handled(true);
                ChangeLabel(slot, sender.as<ctl::TextBox>().Text());
            } else if (key == winrt::Windows::System::VirtualKey::Escape) {
                e.Handled(true);
                Reload();
            }
        });
        ctl::Grid::SetColumn(label, 1);
        row.Children().Append(label);

        // The volume list: the system volume first (empty id), then the other volumes. Entries that another disk uses are
        // disabled in ApplyState, so one volume is monitored by one slot only.
        ctl::ComboBox volume;
        volume.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
        xaml::Automation::AutomationProperties::SetName(volume, winrt::hstring{ Format(ids::IDS_SETTINGS_DISKS_VOLUME_NAME, { slotText }) });
        for (const VolumeChoice& choice : snap.choices) {
            ctl::ComboBoxItem item;
            item.Content(winrt::box_value(winrt::hstring{ choice.text }));
            item.Tag(winrt::box_value(winrt::to_hstring(choice.id)));
            volume.Items().Append(item);
        }
        volume.SelectionChanged([this, slot](auto const& sender, auto const&) {
            if (updating_) {
                return;
            }
            const auto item = sender.as<ctl::ComboBox>().SelectedItem().try_as<ctl::ComboBoxItem>();
            if (!item) {
                return;
            }
            ChangeVolume(slot, winrt::to_string(winrt::unbox_value<winrt::hstring>(item.Tag())));
        });

        // The state of a disconnected volume is shown under the list, and the entry keeps its label and slot.
        ctl::TextBlock state;
        state.TextWrapping(xaml::TextWrapping::Wrap);
        state.Visibility(xaml::Visibility::Collapsed);
        ctl::StackPanel cell;
        cell.Spacing(4);
        cell.Children().Append(volume);
        cell.Children().Append(state);
        ctl::Grid::SetColumn(cell, 2);
        row.Children().Append(cell);

        ctl::Button removeButton;
        removeButton.Content(winrt::box_value(Localized(ids::IDS_SETTINGS_DISKS_REMOVE)));
        xaml::Automation::AutomationProperties::SetName(removeButton, winrt::hstring{ Format(ids::IDS_SETTINGS_DISKS_REMOVE_NAME, { slotText }) });
        removeButton.Click([this, slot](auto const&, auto const&) { RemoveDisk(slot); });
        ctl::Grid::SetColumn(removeButton, 3);
        row.Children().Append(removeButton);

        DiskList().Children().Append(row);
        rows_.push_back(Row{ slot, label, volume, state, removeButton });
    }

    void DisksPage::ApplyState(DiskSnapshot const& snap)
    {
        const ScopedFlag updating{ updating_ };
        const winrt::hstring reason = Localized(ids::IDS_REASON_DISK_DISCONNECTED);

        for (Row& row : rows_) {
            const DiskEntry* disk = snap.Find(row.slot);
            if (disk == nullptr) {
                continue;
            }

            const std::string own = snap.Canonical(disk->id);
            int selected = -1;
            const uint32_t count = row.volume.Items().Size();
            for (uint32_t i = 0; i < count; ++i) {
                const auto item = row.volume.Items().GetAt(i).as<ctl::ComboBoxItem>();
                const std::string canonical = snap.Canonical(winrt::to_string(winrt::unbox_value<winrt::hstring>(item.Tag())));
                item.IsEnabled(!snap.IsTaken(canonical, row.slot));
                if (selected < 0 && canonical == own) {
                    selected = static_cast<int>(i);
                }
            }
            row.volume.SelectedIndex(selected);

            // A volume that is not in capabilities.json is disconnected. The entry keeps its settings.
            const bool disconnected = !disk->id.empty() && !snap.HasVolume(disk->id);
            row.state.Text(reason);
            row.state.Visibility(disconnected ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
            row.volume.PlaceholderText(disconnected ? reason : winrt::hstring{});

            if (row.label.Text() != disk->label) {
                row.label.Text(disk->label);
            }
            // The system volume's slot cannot be removed.
            row.removeButton.IsEnabled(row.slot != kSystemSlot);
        }

        const bool full = snap.disks.size() >= static_cast<std::size_t>(kMaxDisks);
        const VolumeChoice* candidate = snap.Candidate();
        AddButton().IsEnabled(!full && candidate != nullptr && snap.FreeSlot() != kNoSlot);

        std::wstring status;
        if (full) {
            status = Wstr(ids::IDS_SETTINGS_DISKS_STATUS_LIMIT);
        } else if (candidate == nullptr) {
            status = Wstr(ids::IDS_SETTINGS_DISKS_STATUS_NO_VOLUME);
        }
        StatusText().Text(winrt::hstring{ status });
        StatusText().Visibility(status.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    }

    void DisksPage::Reload()
    {
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }
        ApplyState(*snap);
    }

    void DisksPage::ShowUnavailable()
    {
        ShowError(Localized(ids::IDS_SETTINGS_DISKS_ERROR_READ));
        AddButton().IsEnabled(false);
        StatusText().Visibility(xaml::Visibility::Collapsed);
    }

    void DisksPage::ShowError(winrt::hstring const& message)
    {
        ErrorBar().Message(message);
        ErrorBar().IsOpen(true);
    }

    void DisksPage::ClearError()
    {
        ErrorBar().IsOpen(false);
    }

    bool DisksPage::Send(vitalis::settings::CoreSettings& core, std::wstring const& patch)
    {
        const vitalis::settings::UpdateResult result = core.Update(Utf8(patch));
        if (result.ok) {
            ClearError();
            return true;
        }
        const bool labelError = result.error.has_value() && result.error->field.find(".label") != std::string::npos;
        ShowError(Localized(labelError ? ids::IDS_SETTINGS_DISKS_ERROR_LABEL : ids::IDS_SETTINGS_DISKS_ERROR_SAVE));
        return false;
    }

    void DisksPage::ChangeVolume(int slot, std::string const& id)
    {
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }
        DiskEntry* disk = snap->Find(slot);
        if (disk == nullptr) {
            Render(kNoSlot, false);
            return;
        }

        const std::string next = snap->Canonical(id);
        if (next == snap->Canonical(disk->id)) {
            // The same volume under the other name (the system volume's id or the empty id): nothing to write.
            ApplyState(*snap);
            return;
        }
        if (snap->IsTaken(next, slot)) {
            ShowError(Localized(ids::IDS_SETTINGS_DISKS_ERROR_DUPLICATE));
            ApplyState(*snap);
            return;
        }

        disk->object.SetNamedValue(L"id", json::JsonValue::CreateStringValue(winrt::to_hstring(id)));
        Send(*core, L"{\"disks\":" + DisksText(*snap) + L"}");
        Reload();
    }

    void DisksPage::ChangeLabel(int slot, winrt::hstring const& text)
    {
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }
        DiskEntry* disk = snap->Find(slot);
        if (disk == nullptr) {
            Render(kNoSlot, false);
            return;
        }

        const std::wstring label = Trim(Wide(text));
        const std::size_t length = CharCount(label);
        if (length == 0 || length > kMaxLabelChars) {
            ShowError(Localized(ids::IDS_SETTINGS_DISKS_ERROR_LABEL));
        } else if (winrt::hstring{ label } != disk->label) {
            disk->object.SetNamedValue(L"label", json::JsonValue::CreateStringValue(winrt::hstring{ label }));
            Send(*core, L"{\"disks\":" + DisksText(*snap) + L"}");
        }
        // Whatever happened, the field shows the stored label again (a rejected value is reverted).
        Reload();
    }

    void DisksPage::AddDisk()
    {
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }

        const int slot = snap->FreeSlot();
        const VolumeChoice* choice = snap->disks.size() < static_cast<std::size_t>(kMaxDisks) ? snap->Candidate() : nullptr;
        if (slot == kNoSlot || choice == nullptr) {
            ApplyState(*snap);
            return;
        }

        const std::wstring label = DefaultLabel(*choice);
        json::JsonObject object;
        object.SetNamedValue(L"slot", json::JsonValue::CreateNumberValue(slot));
        object.SetNamedValue(L"id", json::JsonValue::CreateStringValue(winrt::to_hstring(choice->id)));
        object.SetNamedValue(L"label", json::JsonValue::CreateStringValue(winrt::hstring{ label }));
        snap->disks.push_back(DiskEntry{ object, slot, choice->id, winrt::hstring{ label } });

        // The disk:<slot> indicator is appended unless an orphan row with that id is already there.
        if (!FindIndicator(snap->indicators, IndicatorIdOf(slot)).has_value()) {
            snap->indicators.push_back(NewIndicator(slot, snap->indicators));
        }

        const std::wstring patch =
            L"{\"disks\":" + DisksText(*snap) + L",\"indicators\":" + ArrayText(snap->indicators) + L"}";
        if (Send(*core, patch)) {
            Render(slot, false);
        } else {
            Reload();
        }
    }

    void DisksPage::RemoveDisk(int slot)
    {
        if (slot == kSystemSlot) {
            Reload();
            return;
        }
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }

        const winrt::hstring indicatorId = IndicatorIdOf(slot);
        snap->disks.erase(std::remove_if(snap->disks.begin(), snap->disks.end(),
                                         [slot](DiskEntry const& disk) { return disk.slot == slot; }),
                          snap->disks.end());
        snap->indicators.erase(std::remove_if(snap->indicators.begin(), snap->indicators.end(),
                                              [&indicatorId](json::JsonObject const& indicator) {
                                                  return ReadText(indicator, L"id") == indicatorId;
                                              }),
                               snap->indicators.end());

        const std::wstring patch =
            L"{\"disks\":" + DisksText(*snap) + L",\"indicators\":" + ArrayText(snap->indicators) + L"}";
        if (Send(*core, patch)) {
            Render(kNoSlot, true);
        } else {
            Reload();
        }
    }
}
