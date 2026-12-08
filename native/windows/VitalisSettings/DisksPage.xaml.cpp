// The Disks page of the settings window (FR-005, FR-005a, US-006).
//
// Every action opens a new core handle, reads settings.json and capabilities.json through it, and writes through the
// same handle. The core keeps the settings in memory per handle and writes the whole document back, so a handle that
// stayed open would overwrite the changes that other pages made. A new handle always starts from the file.
//
// Disks and indicators travel together. Adding a disk adds its disk:<slot> indicator, removing a disk removes it, and
// both arrays go in one patch, because arrays are replaced whole by the JSON merge patch (contracts.md).
//
// The used space of each volume is read by the file system (GetDiskFreeSpaceExW) on a worker thread when the page opens
// and when the volumes change. The core handle stays on the UI thread; the worker thread touches no core and no control.
// Nothing repeats on a timer.

#include "pch.h"

#include "DisksPage.xaml.h"
#include "Platform/DiskChipIcon.h"
#include "Platform/DiskSubtitleText.h"
#include "Platform/DisksRowModel.h"
#include "Platform/IndicatorsRowModel.h"
#include "Platform/NumberFormat.h"
#include "Platform/SettingsLayout.h"
#include "Platform/Strings.h"
#include "Platform/Tokens.h"
#include "Platform/VolumeUsageReader.h"
#include "IconGeometry.h"
#include "SettingsControls.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#if __has_include("DisksPage.g.cpp")
#include "DisksPage.g.cpp"
#endif

namespace winrt::VitalisSettings::implementation
{
    namespace json = winrt::Windows::Data::Json;
    namespace xaml = winrt::Microsoft::UI::Xaml;
    namespace xc = winrt::Microsoft::UI::Xaml::Controls;
    namespace ids = vitalis::strings;
    namespace settingsui = vitalis::settings::ui;
    namespace imaging = winrt::Windows::Graphics::Imaging;
    namespace streams = winrt::Windows::Storage::Streams;

    namespace {
        // The slots run from 0 to 7 (the core's MAX_DISK_SLOT).
        constexpr int kMaxSlot = 7;
        constexpr int kNoSlot = -1;
        // Thresholds of a new disk indicator (contracts.md, the catalog defaults for disks).
        constexpr double kDefaultWarn = 70.0;
        constexpr double kDefaultCrit = 90.0;
        // Sizes of the controls of a row, in DIP.
        constexpr double kBarWidthDip = 160.0;
        constexpr double kBarHeightDip = 4.0;
        constexpr double kLabelBoxWidthDip = 90.0;
        constexpr double kVolumeBoxWidthDip = 280.0;
        constexpr double kHeaderControlSpacingDip = 12.0;
        constexpr double kButtonSpacingDip = 8.0;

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

        // The live label of a row's tray icon while its field is edited (DisksRowModel.h). The placeholder of an empty field
        // comes from the string table.
        std::wstring LiveLabel(std::wstring_view typed, std::wstring_view stored)
        {
            return vitalis::LivePreviewLabel(typed, stored, Wstr(ids::IDS_SETTINGS_DISKS_LABEL_PLACEHOLDER));
        }

        // The used space of a volume from the last read. Unknown when the volume was not read.
        vitalis::VolumeUsage UsageOf(std::map<std::string, vitalis::VolumeUsage> const& usage, std::string const& volumeId)
        {
            const auto found = usage.find(volumeId);
            return found != usage.end() ? found->second : vitalis::VolumeUsage{};
        }

        // The usage line of a row. It stays empty until the first read finishes, so the row shows no unavailable text before then.
        std::wstring UsageDescription(vitalis::VolumeUsage const& usage, bool usageRead)
        {
            if (!usageRead) {
                return std::wstring{};
            }
            return vitalis::UsageLine(usage, Wstr(ids::IDS_SETTINGS_DISKS_USAGE), Wstr(ids::IDS_SETTINGS_DISKS_UNAVAILABLE),
                                      vitalis::CurrentNumberStyle());
        }

        // The usage line of a row built by MakeSettingsExpander: the caption under the header text. Null when the layout of
        // the expander is not the expected one; the row then keeps the line it was built with.
        xc::TextBlock DescriptionOf(xc::Border const& card)
        {
            const auto expander = card.Child().try_as<xc::Expander>();
            if (!expander) {
                return xc::TextBlock{ nullptr };
            }
            const auto header = expander.Header().try_as<xc::Grid>();
            if (!header) {
                return xc::TextBlock{ nullptr };
            }
            for (const xaml::UIElement& child : header.Children()) {
                const auto text = child.try_as<xc::StackPanel>();
                if (text && text.Children().Size() > 1) {
                    return text.Children().GetAt(1).try_as<xc::TextBlock>();
                }
            }
            return xc::TextBlock{ nullptr };
        }

        // A style of the theme or of SettingsStyles.xaml. The colours of a style follow the theme of the element.
        xaml::Style ThemeStyleOf(std::wstring_view key)
        {
            return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
        }

        // The colors of a chip are the Vitalis taskbar swatches (Tokens.h), chosen by the taskbar theme.
        winrt::Windows::UI::Color ToColor(vitalis::tokens::Rgba const& color)
        {
            return winrt::Windows::UI::Color{ color.a, color.r, color.g, color.b };
        }

        xaml::Media::Brush TaskbarBrush(bool lightTaskbar)
        {
            const vitalis::tokens::ThemeColors& theme = lightTaskbar ? vitalis::tokens::kLight : vitalis::tokens::kDark;
            return xaml::Media::SolidColorBrush{ ToColor(theme.kTaskbar) };
        }

        // Sets the tooltip and the help text of a control. An empty text removes both.
        void SetTip(xaml::DependencyObject const& element, std::wstring const& text)
        {
            if (text.empty()) {
                xc::ToolTipService::SetToolTip(element, nullptr);
                xaml::Automation::AutomationProperties::SetHelpText(element, winrt::hstring{});
                return;
            }
            xc::ToolTipService::SetToolTip(element, winrt::box_value(winrt::hstring{ text }));
            xaml::Automation::AutomationProperties::SetHelpText(element, winrt::hstring{ text });
        }

        // The text of a ComboBox item: "C:\ - Windows - 931 GiB", or without the name when the volume has none.
        std::wstring ItemText(vitalis::VolumeCapability const& volume)
        {
            const std::wstring size = vitalis::FormatBinaryBytes(volume.totalBytes, vitalis::CurrentNumberStyle());
            const std::wstring mount = Wide(volume.mount);
            const std::wstring name = Wide(volume.name);
            if (name.empty()) {
                return vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_ITEM_UNNAMED), { mount, size });
            }
            return vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_ITEM), { mount, name, size });
        }

        // The header of a row: "C:\ · Windows", or the letter alone when the volume has no name. The system volume without
        // any name or letter is "Volume do sistema".
        std::wstring HeaderText(VolumeChoice const& choice)
        {
            const std::wstring mount = Wide(choice.mount);
            if (mount.empty() && choice.name.empty()) {
                return choice.system ? Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_UNKNOWN) : Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_FIELD);
            }
            if (choice.name.empty()) {
                return mount;
            }
            if (mount.empty()) {
                return choice.name;
            }
            return vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_HEADER), { mount, choice.name });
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
            return winrt::hstring{ vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_INDICATOR_ID), { std::to_wstring(slot) }) };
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

        // A number member; nullopt when it is missing, null or not a number.
        std::optional<double> ReadNumber(json::JsonObject const& object, wchar_t const* key)
        {
            if (!object.HasKey(key)) {
                return std::nullopt;
            }
            const json::IJsonValue value = object.GetNamedValue(key);
            if (value.ValueType() != json::JsonValueType::Number) {
                return std::nullopt;
            }
            return value.GetNumber();
        }

        // A boolean member; the fallback when it is missing or not a boolean.
        bool ReadBool(json::JsonObject const& object, wchar_t const* key, bool fallback)
        {
            if (!object.HasKey(key)) {
                return fallback;
            }
            const json::IJsonValue value = object.GetNamedValue(key);
            return value.ValueType() == json::JsonValueType::Boolean ? value.GetBoolean() : fallback;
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

        // The disk:<slot> indicator row for a new disk (contracts.md, the indicator defaults for disks). The history
        // of a hidden indicator is kept: the member is written as true, the core's default, and never as false.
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
            indicator.SetNamedValue(L"keep_history_hidden", json::JsonValue::CreateBooleanValue(true));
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

        // Whether two usage snapshots say the same about every volume.
        bool SameUsage(std::map<std::string, vitalis::VolumeUsage> const& a,
                       std::map<std::string, vitalis::VolumeUsage> const& b)
        {
            if (a.size() != b.size()) {
                return false;
            }
            for (const auto& [id, usage] : a) {
                const auto found = b.find(id);
                if (found == b.end()) {
                    return false;
                }
                const vitalis::VolumeUsage& other = found->second;
                if (usage.known != other.known || usage.totalBytes != other.totalBytes || usage.freeBytes != other.freeBytes) {
                    return false;
                }
            }
            return true;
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
                system.name = Wide(systemVolume->name);
                system.text = vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_SYSTEM), { ItemText(*systemVolume) });
            } else {
                system.text = Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_UNKNOWN);
            }
            snap.choices.push_back(system);
            if (capabilities) {
                for (const vitalis::VolumeCapability& volume : capabilities->volumes) {
                    if (!volume.system) {
                        snap.choices.push_back(VolumeChoice{ volume.id, volume.mount, Wide(volume.name), ItemText(volume), false });
                    }
                }
            }
            return snap;
        }

        // The disks array of a snapshot, as text.
        std::wstring DisksArray(DiskSnapshot const& snap)
        {
            std::vector<json::JsonObject> objects;
            objects.reserve(snap.disks.size());
            for (const DiskEntry& disk : snap.disks) {
                objects.push_back(disk.object);
            }
            return ArrayText(objects);
        }

        // The state of the Add button for a snapshot. The volume list must be read and list a volume, and a listed volume
        // must be free (DisksRowModel.h). AddDisk uses the same rule, so a stale button cannot add a disk.
        vitalis::AddState AddStateOf(DiskSnapshot const& snap)
        {
            return vitalis::AddAvailabilityOf(snap.disks.size(), !snap.volumeIds.empty(), snap.Candidate() != nullptr);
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

    const VolumeChoice* DiskSnapshot::ChoiceOf(std::string const& id) const
    {
        const std::string canonical = Canonical(id);
        for (const VolumeChoice& choice : choices) {
            if (Canonical(choice.id) == canonical) {
                return &choice;
            }
        }
        return nullptr;
    }

    int DiskSnapshot::FreeSlot() const
    {
        for (int slot = 0; slot <= kMaxSlot; ++slot) {
            if (Find(slot) == nullptr) {
                return slot;
            }
        }
        return kNoSlot;
    }

    const VolumeChoice* DiskSnapshot::Candidate() const
    {
        std::vector<bool> monitored;
        monitored.reserve(choices.size());
        for (const VolumeChoice& choice : choices) {
            monitored.push_back(IsTaken(Canonical(choice.id), kNoSlot));
        }
        const int index = vitalis::FirstFreeVolume(monitored);
        return index < 0 ? nullptr : &choices[static_cast<std::size_t>(index)];
    }

    DisksPage::DisksPage()
    {
        InitializeComponent();
        alive_ = std::make_shared<bool>(true);
        renderer_ = std::make_unique<vitalis::TrayRenderer>();

        // The page: the title, a note, the section with the Add button at its right, the error bar and the list of disks.
        xc::TextBlock title = settingsui::MakePageTitle(Localized(ids::IDS_SETTINGS_DISKS_TITLE));

        xc::TextBlock note;
        note.Text(Localized(ids::IDS_SETTINGS_DISKS_NOTE));
        note.TextWrapping(xaml::TextWrapping::Wrap);
        note.Style(ThemeStyleOf(L"SettingsCaptionStyle"));

        // The section title and the Add button share a row. The row carries the section gap; the title has no margin of its own.
        xc::TextBlock section = settingsui::MakeSectionTitle(Localized(ids::IDS_SETTINGS_DISKS_SECTION));
        section.Margin(xaml::Thickness{ 0.0, 0.0, 0.0, 0.0 });
        xc::ColumnDefinition titleColumn;
        titleColumn.Width(xaml::GridLength{ 1.0, xaml::GridUnitType::Star });
        xc::ColumnDefinition buttonColumn;
        buttonColumn.Width(xaml::GridLength{ 0.0, xaml::GridUnitType::Auto });
        xc::Grid sectionRow;
        sectionRow.Margin(xaml::Thickness{ 0.0, static_cast<double>(vitalis::kSectionTitleTopMarginDip), 0.0,
                                           static_cast<double>(vitalis::kSectionTitleBottomMarginDip) });
        sectionRow.ColumnDefinitions().Append(titleColumn);
        sectionRow.ColumnDefinitions().Append(buttonColumn);
        xc::Grid::SetColumn(section, 0);
        sectionRow.Children().Append(section);

        addButton_ = xc::Button();
        addButton_.Style(ThemeStyleOf(L"AccentButtonStyle"));
        xc::PathIcon plusIcon;
        // A copy of the geometry: the resource itself cannot be set as Data (IconGeometry.h).
        plusIcon.Data(settingsui::IconGeometryOf(L"UiIcon.ui.plus"));
        xc::TextBlock addText;
        addText.Text(Localized(ids::IDS_SETTINGS_DISKS_ADD));
        xc::StackPanel addContent;
        addContent.Orientation(xc::Orientation::Horizontal);
        addContent.Spacing(kButtonSpacingDip);
        addContent.Children().Append(plusIcon);
        addContent.Children().Append(addText);
        addButton_.Content(addContent);
        xaml::Automation::AutomationProperties::SetName(addButton_, Localized(ids::IDS_SETTINGS_DISKS_ADD));
        addButton_.Click([this](auto const&, auto const&) { AddDisk(); });
        xc::Grid::SetColumn(addButton_, 1);
        sectionRow.Children().Append(addButton_);

        // Shows a typed validation error or a read failure. Each render and each user operation closes it first; a
        // successful change closes it too.
        errorBar_ = xc::InfoBar();
        errorBar_.Severity(xc::InfoBarSeverity::Error);
        errorBar_.IsOpen(false);
        errorBar_.IsClosable(true);
        xaml::Automation::AutomationProperties::SetLiveSetting(errorBar_, xaml::Automation::Peers::AutomationLiveSetting::Assertive);

        diskList_ = xc::StackPanel();
        diskList_.Spacing(static_cast<double>(vitalis::kCardGapDip));

        std::vector<xaml::UIElement> children;
        children.push_back(title);
        children.push_back(note);
        children.push_back(sectionRow);
        children.push_back(errorBar_);
        children.push_back(diskList_);
        Content(settingsui::MakeSettingsPage(children));

        // The page is shown again from the files each time, because other pages and USB drives can change them.
        Loaded([this](auto const&, auto const&) {
            Render(kNoSlot, false);
            RefreshUsage();
        });
    }

    DisksPage::~DisksPage()
    {
        *alive_ = false;
    }

    void DisksPage::OnCapabilitiesChanged()
    {
        Render(kNoSlot, false);
        RefreshUsage();
    }

    void DisksPage::Render(int focusSlot, bool focusAdd)
    {
        // An error of an earlier render (a volume list that could not be read, say) must not outlive the cause.
        ClearError();
        const ScopedFlag updating{ updating_ };
        rows_.clear();
        diskList_.Children().Clear();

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
            if (Row* row = FindRow(focusSlot)) {
                row->label.Focus(xaml::FocusState::Programmatic);
            }
        } else if (focusAdd && addButton_.IsEnabled()) {
            addButton_.Focus(xaml::FocusState::Programmatic);
        }
    }

    void DisksPage::AddRow(DiskEntry const& disk, DiskSnapshot const& snap)
    {
        const int slot = disk.slot;
        const bool system = slot == vitalis::kSystemDiskSlot;
        const VolumeChoice* choice = snap.ChoiceOf(disk.id);
        const bool disconnected = vitalis::DiskVolumeDisconnected(snap.volumesKnown, snap.HasVolume(disk.id), disk.id.empty());

        // The header names the volume. The system disk says so. A volume that is not in capabilities.json is disconnected, but
        // only when that file was read. When it was not, the volume cannot be named, so the header is the generic volume name.
        std::wstring header;
        if (choice != nullptr && !disconnected) {
            header = HeaderText(*choice);
            if (system && !(choice->mount.empty() && choice->name.empty())) {
                header = vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_SYSTEM), { header });
            }
        } else if (disconnected) {
            header = Wstr(ids::IDS_REASON_DISK_DISCONNECTED);
        } else {
            header = Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_FIELD);
        }

        // The used space, read when the page opened. Before the first read the description stays empty.
        const std::string volumeId = snap.Canonical(disk.id);
        const vitalis::VolumeUsage usage = UsageOf(usage_, volumeId);
        const bool showUsage = usageRead_ && usage.known;
        const int percent = vitalis::UsedPercent(usage);
        const std::wstring description = UsageDescription(usage, usageRead_);

        // The tray icon of the row, with the thresholds of its indicator (disk:<slot>), as the tray draws it.
        const std::optional<json::JsonObject> indicator = FindIndicator(snap.indicators, IndicatorIdOf(slot));
        std::optional<double> warn;
        std::optional<double> crit;
        bool alertColor = true;
        if (indicator) {
            warn = ReadNumber(*indicator, L"warn");
            crit = ReadNumber(*indicator, L"crit");
            alertColor = ReadBool(*indicator, L"alert_color", true);
        }
        const std::wstring stored = Wide(disk.label);
        const bool lightTaskbar = vitalis::TaskbarUsesLightTheme();
        vitalis::TrayIconSpec iconSpec = vitalis::DiskChipSpec(LiveLabel(stored, stored), usage, warn, crit, alertColor,
                                                               lightTaskbar);

        // The chip: the tray icon, decorative for the screen reader (the row names the disk).
        xc::Image chip;
        chip.Width(static_cast<double>(vitalis::kDiskChipIconPx));
        chip.Height(static_cast<double>(vitalis::kDiskChipIconPx));
        chip.Stretch(xaml::Media::Stretch::None);
        xaml::Automation::AutomationProperties::SetAccessibilityView(chip, xaml::Automation::Peers::AccessibilityView::Raw);
        xc::Border chipFrame = settingsui::MakeChip(chip, TaskbarBrush(lightTaskbar));
        xaml::Automation::AutomationProperties::SetAccessibilityView(chipFrame, xaml::Automation::Peers::AccessibilityView::Raw);
        PaintImage(chip, iconSpec);

        // The header control: the usage bar and Remove. The bar is hidden when the volume's usage is unknown.
        xc::ProgressBar bar;
        bar.Minimum(0.0);
        bar.Maximum(100.0);
        bar.Value(vitalis::UsedFraction(usage) * 100.0);
        bar.Width(kBarWidthDip);
        bar.Height(kBarHeightDip);
        bar.VerticalAlignment(xaml::VerticalAlignment::Center);
        bar.Visibility(showUsage ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        xaml::Automation::AutomationProperties::SetName(bar, winrt::hstring{ vitalis::UsageBarName(Wstr(ids::IDS_SETTINGS_DISKS_USAGE_BAR), percent) });

        // The system disk cannot be removed: the button is disabled and says why.
        xc::Button removeButton;
        removeButton.Content(winrt::box_value(Localized(ids::IDS_SETTINGS_DISKS_REMOVE)));
        xaml::Automation::AutomationProperties::SetName(
            removeButton, winrt::hstring{ vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_REMOVE_NAME), { header }) });
        removeButton.IsEnabled(vitalis::CanRemoveDisk(slot));
        SetTip(removeButton, system ? Wstr(ids::IDS_SETTINGS_DISKS_REMOVE_SYSTEM) : std::wstring{});
        removeButton.Click([this, slot](auto const&, auto const&) { RemoveDisk(slot); });

        xc::StackPanel headerControl;
        headerControl.Orientation(xc::Orientation::Horizontal);
        headerControl.Spacing(kHeaderControlSpacingDip);
        headerControl.VerticalAlignment(xaml::VerticalAlignment::Center);
        headerControl.Children().Append(bar);
        headerControl.Children().Append(removeButton);

        // The label is shown on the chip while it is typed, and committed when the field loses focus or Enter is pressed.
        // Escape puts the stored label back.
        xc::TextBox label;
        label.MaxLength(static_cast<int32_t>(vitalis::kMaxTrayLabelChars));
        label.Width(kLabelBoxWidthDip);
        label.Text(disk.label);
        xaml::Automation::AutomationProperties::SetName(
            label, winrt::hstring{ vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_LABEL_NAME), { header }) });
        label.TextChanged([this, slot](auto const& sender, auto const&) {
            if (updating_) {
                return;
            }
            if (Row* row = FindRow(slot)) {
                const std::wstring typed = Wide(sender.as<xc::TextBox>().Text());
                PaintChip(*row, LiveLabel(typed, row->stored));
            }
        });
        label.LostFocus([this, slot](auto const& sender, auto const&) {
            if (!updating_) {
                ChangeLabel(slot, sender.as<xc::TextBox>().Text());
            }
        });
        label.KeyDown([this, slot](auto const& sender, auto const& e) {
            const auto key = e.Key();
            if (key == winrt::Windows::System::VirtualKey::Enter) {
                e.Handled(true);
                ChangeLabel(slot, sender.as<xc::TextBox>().Text());
            } else if (key == winrt::Windows::System::VirtualKey::Escape) {
                e.Handled(true);
                Reload();
            }
        });
        xaml::FrameworkElement labelRow = settingsui::MakeSettingsRow(Localized(ids::IDS_SETTINGS_DISKS_LABEL_FIELD),
                                                                      Localized(ids::IDS_SETTINGS_DISKS_LABEL_HELP), label);

        // The volume list: the system volume first (empty id), then the other volumes. Entries that another disk uses are
        // disabled in ApplyState, so one volume is monitored by one slot only. The system disk keeps its volume.
        xc::ComboBox volume;
        volume.Width(kVolumeBoxWidthDip);
        volume.IsEnabled(!system);
        xaml::Automation::AutomationProperties::SetName(
            volume, winrt::hstring{ vitalis::settings::FormatText(Wstr(ids::IDS_SETTINGS_DISKS_VOLUME_NAME), { header }) });
        for (const VolumeChoice& item : snap.choices) {
            xc::ComboBoxItem entry;
            entry.Content(winrt::box_value(winrt::hstring{ item.text }));
            entry.Tag(winrt::box_value(winrt::to_hstring(item.id)));
            volume.Items().Append(entry);
        }
        volume.SelectionChanged([this, slot](auto const& sender, auto const&) {
            if (updating_) {
                return;
            }
            const auto item = sender.as<xc::ComboBox>().SelectedItem().try_as<xc::ComboBoxItem>();
            if (!item) {
                return;
            }
            ChangeVolume(slot, winrt::to_string(winrt::unbox_value<winrt::hstring>(item.Tag())));
        });
        xaml::FrameworkElement volumeRow = settingsui::MakeSettingsRow(Localized(ids::IDS_SETTINGS_DISKS_VOLUME_FIELD),
                                                                       winrt::hstring{}, volume);

        // The row: the chip with the label, the header (the volume), the description (the usage) and the header control.
        settingsui::SettingsExpanderSpec expander;
        expander.headerIcon = chipFrame;
        expander.headerIconDip = vitalis::kChipDip;
        expander.header = winrt::hstring{ header };
        expander.description = winrt::hstring{ description };
        expander.headerControl = headerControl;
        expander.items.push_back(labelRow);
        expander.items.push_back(volumeRow);
        expander.expanded = true;
        expander.automationName = winrt::hstring{ header };
        const xc::Border card = settingsui::MakeSettingsExpander(expander);
        diskList_.Children().Append(card);

        Row row;
        row.slot = slot;
        row.label = label;
        row.volume = volume;
        row.removeButton = removeButton;
        row.chip = chip;
        row.bar = bar;
        row.description = DescriptionOf(card);
        row.volumeId = volumeId;
        row.warn = warn;
        row.crit = crit;
        row.alertColor = alertColor;
        row.stored = stored;
        row.spec = iconSpec;
        rows_.push_back(std::move(row));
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
                const auto item = row.volume.Items().GetAt(i).as<xc::ComboBoxItem>();
                const std::string canonical = snap.Canonical(winrt::to_string(winrt::unbox_value<winrt::hstring>(item.Tag())));
                item.IsEnabled(!snap.IsTaken(canonical, row.slot));
                if (selected < 0 && canonical == own) {
                    selected = static_cast<int>(i);
                }
            }
            row.volume.SelectedIndex(selected);

            // A volume that is not in capabilities.json is disconnected, but only when that file was read. The entry keeps
            // its settings.
            const bool disconnected =
                vitalis::DiskVolumeDisconnected(snap.volumesKnown, snap.HasVolume(disk->id), disk->id.empty());
            row.volume.PlaceholderText(disconnected ? reason : winrt::hstring{});

            if (row.label.Text() != disk->label) {
                row.label.Text(disk->label);
            }
            row.stored = Wide(disk->label);
            row.removeButton.IsEnabled(vitalis::CanRemoveDisk(row.slot));
            PaintChip(row, LiveLabel(row.stored, row.stored));
        }

        const vitalis::AddState state = AddStateOf(snap);
        addButton_.IsEnabled(state == vitalis::AddState::Enabled && snap.FreeSlot() != kNoSlot);
        std::wstring reasonText;
        if (state == vitalis::AddState::LimitReached) {
            reasonText = Wstr(ids::IDS_SETTINGS_DISKS_ADD_LIMIT);
        } else if (state == vitalis::AddState::NoVolumes) {
            reasonText = Wstr(ids::IDS_SETTINGS_DISKS_ADD_NO_VOLUMES);
        } else if (state == vitalis::AddState::NoFreeVolume) {
            reasonText = Wstr(ids::IDS_SETTINGS_DISKS_ADD_NO_VOLUME);
        }
        SetTip(addButton_, reasonText);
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

    void DisksPage::RefreshUsage()
    {
        // Every read takes a new generation. A result of an earlier read that finishes later is dropped in ApplyUsage.
        const std::uint64_t generation = ++usageGeneration_;

        // The volumes come from a fresh handle on the UI thread. Each one is read by its drive letter, or by its volume
        // path when it has no letter.
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            return;  // Render reports the failure.
        }
        std::vector<std::pair<std::string, std::wstring>> volumes;
        for (const VolumeChoice& choice : snap->choices) {
            const std::string id = snap->Canonical(choice.id);
            if (id.empty()) {
                continue;
            }
            std::wstring path = Wide(choice.mount);
            if (path.empty()) {
                path = Wide(id);
            }
            volumes.emplace_back(id, std::move(path));
        }

        // The worker thread reads the file system only. Its result goes back to the UI thread, which checks that the page
        // is still alive first (the destructor clears the flag).
        const std::shared_ptr<bool> alive = alive_;
        const winrt::Microsoft::UI::Dispatching::DispatcherQueue ui =
            winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        DisksPage* self = this;
        try {
            std::thread([alive, ui, self, generation, volumes = std::move(volumes)]() {
                std::vector<std::pair<std::string, vitalis::VolumeUsage>> results;
                try {
                    results.reserve(volumes.size());
                    for (const auto& [id, path] : volumes) {
                        results.emplace_back(id, vitalis::ReadVolumeUsage(path));
                    }
                }
                catch (...) {
                    // A read that throws ends the worker. The volumes read so far are applied; the others have no entry, as for
                    // a failed read.
                }
                // The apply runs on the UI thread even when the results are partial or empty: ApplyUsage takes them the same way.
                try {
                    ui.TryEnqueue([alive, self, generation, results = std::move(results)]() {
                        if (*alive) {
                            self->ApplyUsage(results, generation);
                        }
                    });
                }
                catch (...) {
                    // The queue refused the apply: the rows keep the usage they had.
                }
            }).detach();
        }
        catch (const std::system_error&) {
            // No worker thread: the rows keep the usage they had.
        }
    }

    void DisksPage::ApplyUsage(std::vector<std::pair<std::string, vitalis::VolumeUsage>> const& results, std::uint64_t generation)
    {
        // A later read has started since this one, and its result is the current one.
        if (generation != usageGeneration_) {
            return;
        }
        std::map<std::string, vitalis::VolumeUsage> next(results.begin(), results.end());
        const bool changed = !usageRead_ || !SameUsage(next, usage_);
        usage_ = std::move(next);
        usageRead_ = true;
        if (changed) {
            UpdateUsageViews();
        }
    }

    void DisksPage::UpdateUsageViews()
    {
        // The rows stay: a focused label keeps its typed text. Only the controls that show the usage change.
        for (Row& row : rows_) {
            const vitalis::VolumeUsage usage = UsageOf(usage_, row.volumeId);
            const bool showUsage = usageRead_ && usage.known;
            row.bar.Value(vitalis::UsedFraction(usage) * 100.0);
            row.bar.Visibility(showUsage ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
            xaml::Automation::AutomationProperties::SetName(
                row.bar, winrt::hstring{ vitalis::UsageBarName(Wstr(ids::IDS_SETTINGS_DISKS_USAGE_BAR), vitalis::UsedPercent(usage)) });

            if (row.description) {
                const std::wstring description = UsageDescription(usage, usageRead_);
                row.description.Text(winrt::hstring{ description });
                row.description.Visibility(description.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
            }

            row.spec = vitalis::DiskChipSpec(row.spec.label, usage, row.warn, row.crit, row.alertColor, row.spec.lightTaskbar);
            PaintImage(row.chip, row.spec);
        }
    }

    void DisksPage::ShowUnavailable()
    {
        ShowError(Localized(ids::IDS_SETTINGS_DISKS_ERROR_READ));
        addButton_.IsEnabled(false);
    }

    void DisksPage::ShowError(winrt::hstring const& message)
    {
        errorBar_.Message(message);
        errorBar_.IsOpen(true);
    }

    void DisksPage::ClearError()
    {
        errorBar_.IsOpen(false);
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

    void DisksPage::PaintImage(xc::Image const& image, vitalis::TrayIconSpec const& spec)
    {
        std::vector<std::uint8_t> pixels;
        if (!renderer_ || !renderer_->Render(spec, pixels)) {
            image.Source(nullptr);
            return;
        }
        const auto count = static_cast<std::uint32_t>(pixels.size());
        streams::Buffer buffer{ count };
        buffer.Length(count);
        std::memcpy(buffer.data(), pixels.data(), pixels.size());

        const auto edge = static_cast<int32_t>(spec.sizePx);
        imaging::SoftwareBitmap bitmap{ imaging::BitmapPixelFormat::Bgra8, edge, edge, imaging::BitmapAlphaMode::Premultiplied };
        bitmap.CopyFromBuffer(buffer);

        xaml::Media::Imaging::SoftwareBitmapSource source;
        // The image shows once the source has the pixels; the operation is not awaited on the UI thread.
        (void)source.SetBitmapAsync(bitmap);
        image.Source(source);
    }

    void DisksPage::PaintChip(Row& row, std::wstring const& label)
    {
        row.spec.label = label;
        PaintImage(row.chip, row.spec);
    }

    DisksPage::Row* DisksPage::FindRow(int slot)
    {
        for (Row& row : rows_) {
            if (row.slot == slot) {
                return &row;
            }
        }
        return nullptr;
    }

    void DisksPage::ChangeVolume(int slot, std::string const& id)
    {
        ClearError();
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }
        DiskEntry* disk = snap->Find(slot);
        if (disk == nullptr) {
            // Render destroys the ComboBox that raised SelectionChanged. It runs after this handler has returned, and the
            // alive flag stops it when the page is gone.
            const std::shared_ptr<bool> alive = alive_;
            DisksPage* self = this;
            DispatcherQueue().TryEnqueue([alive, self, slot]() {
                if (*alive) {
                    self->Render(slot, false);
                }
            });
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
        if (Send(*core, L"{\"disks\":" + DisksArray(*snap) + L"}")) {
            // The header, the usage and the names of the row follow the volume, so the rows are built again from the saved
            // settings and the usage read already held. Render destroys the ComboBox that raised SelectionChanged, so it runs
            // after this handler has returned; the alive flag stops it when the page is gone.
            const std::shared_ptr<bool> alive = alive_;
            DisksPage* self = this;
            DispatcherQueue().TryEnqueue([alive, self, slot]() {
                if (*alive) {
                    self->Render(slot, false);
                }
            });
        } else {
            Reload();
        }
    }

    void DisksPage::ChangeLabel(int slot, winrt::hstring const& text)
    {
        ClearError();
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

        // A label of 1 to 4 characters, trimmed, is written. Anything else is refused and the stored label comes back.
        const std::wstring typed = Wide(text);
        if (vitalis::CheckLabel(typed) != vitalis::LabelCheck::Valid) {
            ShowError(Localized(ids::IDS_SETTINGS_DISKS_ERROR_LABEL));
        } else {
            const std::wstring label = vitalis::TrimLabel(typed);
            if (winrt::hstring{ label } != disk->label) {
                disk->object.SetNamedValue(L"label", json::JsonValue::CreateStringValue(winrt::hstring{ label }));
                Send(*core, L"{\"disks\":" + DisksArray(*snap) + L"}");
            }
        }
        // Whatever happened, the field shows the stored label again (a rejected value is reverted).
        Reload();
    }

    void DisksPage::AddDisk()
    {
        ClearError();
        std::optional<vitalis::settings::CoreSettings> core = OpenCore();
        std::optional<DiskSnapshot> snap = core ? Load(*core) : std::nullopt;
        if (!snap) {
            ShowUnavailable();
            return;
        }

        const int slot = snap->FreeSlot();
        const VolumeChoice* choice = AddStateOf(*snap) == vitalis::AddState::Enabled ? snap->Candidate() : nullptr;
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

        // The disk:<slot> indicator is appended. The core drops a disk:<slot> indicator whose disk is missing when it loads
        // settings (settings.rs clamp_indicators), so a row with that id is not normally there; the check only guards
        // against a duplicate.
        if (!FindIndicator(snap->indicators, IndicatorIdOf(slot)).has_value()) {
            snap->indicators.push_back(NewIndicator(slot, snap->indicators));
        }

        const std::wstring patch =
            L"{\"disks\":" + DisksArray(*snap) + L",\"indicators\":" + ArrayText(snap->indicators) + L"}";
        if (Send(*core, patch)) {
            Render(slot, false);
        } else {
            Reload();
        }
    }

    void DisksPage::RemoveDisk(int slot)
    {
        ClearError();
        if (!vitalis::CanRemoveDisk(slot)) {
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
            L"{\"disks\":" + DisksArray(*snap) + L",\"indicators\":" + ArrayText(snap->indicators) + L"}";
        if (Send(*core, patch)) {
            Render(kNoSlot, true);
        } else {
            Reload();
        }
    }
}
