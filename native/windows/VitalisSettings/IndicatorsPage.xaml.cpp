#include "pch.h"

#include "IndicatorsPage.xaml.h"
#include "CoreSettings.h"
#include "IndicatorsModel.h"
#include "IconGeometry.h"
#include "IndicatorsPreview.h"
#include "SettingsControls.h"
#include "Platform/DiskPreviewUsage.h"
#include "Platform/IndicatorDragLayout.h"
#include "Platform/NumberFormat.h"
#include "Platform/SettingsLayout.h"
#include "Platform/TaskbarSupport.h"
#include "Platform/Tokens.h"
#include "Platform/VolumeUsageReader.h"
#include "Platform/WidgetStyles.h"
#include "StringIds.h"
#include "Strings.h"

#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.DateTimeFormatting.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <limits>
#include <map>
#include <system_error>
#include <thread>
#include <utility>

#if __has_include("IndicatorsPage.g.cpp")
#include "IndicatorsPage.g.cpp"
#endif

namespace winrt::VitalisSettings::implementation
{
    namespace {
        namespace xaml = winrt::Microsoft::UI::Xaml;
        namespace xc = winrt::Microsoft::UI::Xaml::Controls;
        namespace json = winrt::Windows::Data::Json;
        namespace settings = vitalis::settings;
        namespace ui = vitalis::settings::ui;

        // The names of the style ComboBox items, in the order of settings::kStyleValues.
        constexpr unsigned kStyleNames[] = {
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_NUMBER,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_BAR,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_COLUMNS,
        };

        // The names of the taskbar drawings, in the order of settings::RowTexts::macosStyleNames: the area chart, the ring, the
        // icon, the text and the mirrored chart. The aliases bars and columns share the name of the area chart.
        constexpr unsigned kMacosStyleNames[] = {
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_CHART,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_RING,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_GLYPH,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_TEXT,
            vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_READ_WRITE,
        };

        // The names of the unit ComboBox items, in the order of settings::kRateUnitChoices.
        constexpr unsigned kRateUnitNames[] = {
            vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_AUTO,
            vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_KIB,
            vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_MIB,
            vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_BIT,
        };

        // The preview bars sit side by side from this content width: two bars of 330 DIP and the 8 DIP gap between them.
        constexpr double kSideBySideDip = 668.0;
        // The icon of a row is drawn at 32 px, the 2x size of the 16 px tray icon, on its 40 DIP chip.
        constexpr std::uint32_t kChipIconPx = 32;
        // Opacity of a hidden indicator's chip, and of an unavailable indicator's card.
        constexpr double kHiddenChipOpacity = 0.4;
        constexpr double kUnavailableOpacity = 0.5;
        // A dragged card is almost opaque: the cards under it show a little through it.
        constexpr double kDraggedOpacity = 0.95;
        // While a row is dragged, the page scrolls by kAutoScrollStepDip per pointer move when the pointer is within
        // kAutoScrollEdgeDip of the top or the bottom of the page.
        constexpr double kAutoScrollEdgeDip = 48.0;
        constexpr double kAutoScrollStepDip = 12.0;
        // The drag handle: a 16 DIP glyph, then the gap before the chip.
        constexpr int kHandleDip = 16;
        constexpr int kHandleHeightDip = 40;
        constexpr int kHandleGapDip = 12;
        // Width of one threshold box; its unit follows it.
        constexpr double kLimitBoxDip = 110.0;
        // The rows of an expander start where the header text starts: the card padding, the handle, the chip and their gaps.
        const int kRowIndentDip = vitalis::NestedIndentDip(kHandleDip + kHandleGapDip + vitalis::kChipDip, vitalis::kControlGapDip);
        // The two limit pairs sit side by side in a row at least this wide, and one below the other in a narrower row.
        constexpr double kLimitsSideBySideDip = 560.0;

        // Text of a string id, as the window's language selects it.
        winrt::hstring Localized(unsigned id)
        {
            return winrt::hstring{ settings::Str(id) };
        }

        std::wstring Wide(unsigned id)
        {
            return settings::Str(id);
        }

        // A UTF-8 text as a wide string, e.g. the path of a volume for the file system (as DisksPage does).
        std::wstring WideUtf8(std::string_view utf8)
        {
            const winrt::hstring text = winrt::to_hstring(utf8);
            return std::wstring(text.c_str(), text.size());
        }

        // A string id with its {0} replaced by name, for example the accessible name of a control.
        winrt::hstring Named(unsigned id, std::wstring const& name)
        {
            return winrt::hstring{ settings::FormatText(Wide(id), { name }) };
        }

        // A style of the page (IndicatorsPage.xaml, Page.Resources). Its ThemeResource brushes follow the theme of the element
        // that uses it, so the rows look right in light and dark windows alike.
        xaml::Style PageStyle(xaml::ResourceDictionary const& styles, std::wstring_view key)
        {
            return styles.Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
        }

        // A style of the application (the text styles of the window's theme).
        xaml::Style ThemeStyle(std::wstring_view key)
        {
            return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
        }

        // The taskbar colors of the chips and the preview bars are fixed, not the theme of the app: the preview shows both.
        winrt::Windows::UI::Color ToColor(vitalis::tokens::Rgba const& color)
        {
            return winrt::Windows::UI::Color{ color.a, color.r, color.g, color.b };
        }

        xaml::Media::SolidColorBrush SolidBrush(vitalis::tokens::Rgba const& color)
        {
            return xaml::Media::SolidColorBrush{ ToColor(color) };
        }

        xaml::Thickness Edges(int left, int top, int right, int bottom)
        {
            return xaml::Thickness{ static_cast<double>(left), static_cast<double>(top), static_cast<double>(right),
                                    static_cast<double>(bottom) };
        }

        xc::ColumnDefinition Column(xaml::GridUnitType unit, double value)
        {
            xc::ColumnDefinition column;
            column.Width(xaml::GridLength{ value, unit });
            return column;
        }

        // The name of an indicator. A disk shows its slot, since its label is chosen in the Disks page.
        std::wstring IndicatorName(std::string_view id, settings::IndicatorPolicy const& policy)
        {
            if (const auto slot = settings::DiskSlotOf(id)) {
                return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_NAME_DISK_SLOT),
                                            { Wide(policy.nameId), std::to_wstring(*slot) });
            }
            return Wide(policy.nameId);
        }

        // A limit as the user reads it: an integer with the regional grouping, or one decimal, and its unit (5% or 80 C).
        std::wstring Limit(double value, std::wstring const& unit)
        {
            const vitalis::NumberStyle& style = vitalis::CurrentNumberStyle();
            std::wstring number = std::floor(value) == value
                                      ? vitalis::FormatInteger(static_cast<std::int64_t>(value), style)
                                      : vitalis::FormatNumber(value, 1, style);
            return number + unit;
        }

        // Position of a unit in the unit ComboBox, which lists settings::kRateUnitChoices in order.
        std::size_t PositionOfUnit(settings::RateUnit unit)
        {
            for (std::size_t i = 0; i < std::size(settings::kRateUnitChoices); ++i) {
                if (settings::kRateUnitChoices[i] == unit) {
                    return i;
                }
            }
            return 0;
        }

        // The "indicators" array of a settings object, or an empty array when it has none.
        json::JsonArray ArrayOf(json::JsonObject const& object, winrt::hstring const& name)
        {
            if (object.HasKey(name)) {
                return object.GetNamedArray(name);
            }
            return json::JsonArray{};
        }

        // Position of an indicator in the array, or nullopt.
        std::optional<std::uint32_t> IndexOfId(json::JsonArray const& indicators, std::string_view id)
        {
            for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
                if (settings::ReadIndicator(indicators.GetObjectAt(i)).id == id) {
                    return i;
                }
            }
            return std::nullopt;
        }

        // The id of every entry of the array, in order, unknown ids included: the indexes are those of the array.
        std::vector<std::string> StoredIdsOf(json::JsonArray const& indicators)
        {
            std::vector<std::string> ids;
            ids.reserve(indicators.Size());
            for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
                ids.push_back(settings::ReadIndicator(indicators.GetObjectAt(i)).id);
            }
            return ids;
        }

        // The members of the group of a stored index when the group has more than one member (a merged row of taskbar
        // mode), or nullptr for a row of its own.
        const std::vector<std::size_t>* MergedGroupOf(std::vector<std::vector<std::size_t>> const& groups, std::size_t index)
        {
            const std::size_t group = settings::GroupOfIndex(groups, index);
            if (group >= groups.size() || groups[group].size() < 2) {
                return nullptr;
            }
            return &groups[group];
        }

        // Puts the items of the array in the order of an order from settings::MovedOrder or MovedOrderTo. False when the
        // order is empty, which is a move that changes nothing.
        bool PermuteArray(json::JsonArray& array, std::vector<std::size_t> const& order)
        {
            if (order.empty()) {
                return false;
            }
            std::vector<json::IJsonValue> items;
            items.reserve(array.Size());
            for (std::uint32_t i = 0; i < array.Size(); ++i) {
                items.push_back(array.GetAt(i));
            }
            const std::vector<json::IJsonValue> moved = settings::InOrder(items, order);
            for (std::uint32_t i = 0; i < array.Size(); ++i) {
                array.SetAt(i, moved[i]);
            }
            return true;
        }

        // Raises a counter for the scope of the object, so that the page's own control changes are not written back.
        class QuietScope {
        public:
            explicit QuietScope(int& counter) : counter_(counter)
            {
                ++counter_;
            }
            ~QuietScope()
            {
                --counter_;
            }
            QuietScope(const QuietScope&) = delete;
            QuietScope& operator=(const QuietScope&) = delete;

        private:
            int& counter_;
        };

        // The header switch of a row: its state words are the on and off texts, its name names the indicator.
        xc::ToggleSwitch MakeToggle(winrt::hstring const& accessibleName, winrt::hstring const& tooltip)
        {
            xc::ToggleSwitch toggle;
            toggle.OnContent(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ON)));
            toggle.OffContent(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_OFF)));
            // The default template reserves a wide track, which would crowd the row.
            toggle.MinWidth(0);
            xaml::Automation::AutomationProperties::SetName(toggle, accessibleName);
            xc::ToolTipService::SetToolTip(toggle, winrt::box_value(tooltip));
            return toggle;
        }

        // A limit box (Atencao or Critico). Its label and its unit are beside it, see LimitPair.
        xc::NumberBox MakeLimitBox(winrt::hstring const& accessibleName, double maximum)
        {
            xc::NumberBox box;
            box.Minimum(0.0);
            box.Maximum(maximum);
            box.SmallChange(1.0);
            box.LargeChange(10.0);
            box.SpinButtonPlacementMode(xc::NumberBoxSpinButtonPlacementMode::Compact);
            box.Width(kLimitBoxDip);
            xaml::Automation::AutomationProperties::SetName(box, accessibleName);
            return box;
        }

        // A label, its limit box and the unit, in one line that wraps as a whole: the label never leaves its field.
        xc::StackPanel LimitPair(xaml::ResourceDictionary const& styles, winrt::hstring const& label, xc::NumberBox const& box,
                                 winrt::hstring const& unit)
        {
            xc::TextBlock labelText;
            labelText.Text(label);
            labelText.Style(ThemeStyle(L"CaptionTextBlockStyle"));
            labelText.VerticalAlignment(xaml::VerticalAlignment::Center);

            xc::StackPanel pair;
            pair.Orientation(xc::Orientation::Horizontal);
            pair.Spacing(8);
            pair.VerticalAlignment(xaml::VerticalAlignment::Center);
            pair.Children().Append(labelText);
            pair.Children().Append(box);
            if (!unit.empty()) {
                xc::TextBlock unitText;
                unitText.Text(unit);
                unitText.Style(PageStyle(styles, L"IndicatorSecondaryTextStyle"));
                unitText.VerticalAlignment(xaml::VerticalAlignment::Center);
                pair.Children().Append(unitText);
            }
            return pair;
        }

        // One row of an expander: a divider above it, the indent that aligns it with the header text, and the card padding.
        xc::Border MakeRowFrame(xaml::ResourceDictionary const& styles, xaml::UIElement const& item)
        {
            xc::Border frame;
            frame.Style(PageStyle(styles, L"IndicatorRowStyle"));
            frame.Padding(Edges(kRowIndentDip, vitalis::kCardPaddingYDip, vitalis::kCardPaddingXDip, vitalis::kCardPaddingYDip));
            frame.MinHeight(vitalis::kNestedRowMinHeightDip);
            frame.Child(item);
            return frame;
        }

        // The drag handle: six dots of 16 DIP (UiIcon.ui.drag), dimmed, with no background of its own. The handle is the
        // only place that starts a drag, so the switches and the expander keep their clicks.
        xc::Border MakeHandle(std::wstring const& name, xaml::ResourceDictionary const& styles)
        {
            xc::Border handle;
            handle.Width(kHandleDip);
            handle.Height(kHandleHeightDip);
            handle.Background(xaml::Media::SolidColorBrush{ winrt::Windows::UI::Colors::Transparent() });
            handle.Margin(Edges(0, 0, kHandleGapDip, 0));
            handle.VerticalAlignment(xaml::VerticalAlignment::Center);

            xaml::Shapes::Path dots;
            // A resource geometry cannot be set as Data (E_INVALIDARG): IconGeometryOf gives a copy with the same figures.
            dots.Data(ui::IconGeometryOf(L"UiIcon.ui.drag"));
            dots.Width(kHandleDip);
            dots.Height(kHandleDip);
            dots.Style(PageStyle(styles, L"IndicatorHandleStyle"));
            dots.HorizontalAlignment(xaml::HorizontalAlignment::Center);
            dots.VerticalAlignment(xaml::VerticalAlignment::Center);
            handle.Child(dots);

            xaml::Automation::AutomationProperties::SetName(handle, Named(vitalis::strings::IDS_SETTINGS_INDICATORS_DRAG_NAMED, name));
            xc::ToolTipService::SetToolTip(handle, winrt::box_value(Named(vitalis::strings::IDS_SETTINGS_INDICATORS_DRAG_NAMED, name)));
            return handle;
        }

        // The "Restaurar padrao" button: the refresh glyph (UiIcon.ui.refresh) at 14 DIP, then the text.
        xc::StackPanel MakeRestoreContent(xaml::ResourceDictionary const& styles)
        {
            xc::Viewbox glyph;
            glyph.Width(14);
            glyph.Height(14);
            xc::Canvas canvas;
            canvas.Width(16);
            canvas.Height(16);
            xaml::Shapes::Path path;
            path.Data(ui::IconGeometryOf(L"UiIcon.ui.refresh"));
            path.Style(PageStyle(styles, L"IndicatorGlyphStyle"));
            canvas.Children().Append(path);
            glyph.Child(canvas);

            xc::TextBlock text;
            text.Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RESTORE));

            xc::StackPanel content;
            content.Orientation(xc::Orientation::Horizontal);
            content.Spacing(8);
            content.Children().Append(glyph);
            content.Children().Append(text);
            return content;
        }

        xc::MenuFlyoutItem MakeMenuItem(winrt::hstring const& text, std::function<void()> onClick)
        {
            xc::MenuFlyoutItem item;
            item.Text(text);
            item.Click([onClick](auto const&, auto const&) { onClick(); });
            return item;
        }

        // Fills the style ComboBox with the values of a module in a display mode, in the order of settings::StyleValuesOf.
        void FillStyleChoices(xc::ComboBox combo, std::string_view module, bool taskbar, settings::RowTexts const& texts)
        {
            combo.Items().Clear();
            for (const std::string_view style : settings::StyleValuesOf(module, taskbar)) {
                xc::ComboBoxItem item;
                item.Content(winrt::box_value(winrt::hstring{ settings::StyleChoiceName(style, taskbar, texts) }));
                combo.Items().Append(item);
            }
        }

        // Text of a rejected change: its field and its indicator are named by the core's field path.
        std::wstring FieldText(std::string const& member)
        {
            if (member == "warn") {
                return Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_WARN);
            }
            if (member == "crit") {
                return Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_CRIT);
            }
            if (member == "style_windows" || member == "style_macos") {
                return Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_STYLE);
            }
            return Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_FIELD_OTHER);
        }
    }

    IndicatorsPage::IndicatorsPage()
    {
        InitializeComponent();
        alive_ = std::make_shared<bool>(true);

        texts_.hidden = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_HIDDEN);
        texts_.unavailable = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_UNAVAILABLE);
        texts_.needsElevation = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_UNAVAILABLE_NEEDS_ELEVATION);
        texts_.thresholds = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_SUMMARY_THRESHOLDS);
        texts_.rate = Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_SUMMARY_RATE);
        for (std::size_t i = 0; i < std::size(kStyleNames); ++i) {
            texts_.styleNames[i] = Wide(kStyleNames[i]);
        }
        for (std::size_t i = 0; i < std::size(kMacosStyleNames); ++i) {
            texts_.macosStyleNames[i] = Wide(kMacosStyleNames[i]);
        }
        for (std::size_t i = 0; i < std::size(kRateUnitNames); ++i) {
            texts_.rateUnitNames[i] = Wide(kRateUnitNames[i]);
        }

        TitleText().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_TITLE));
        PreviewCaption().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_CAPTION));
        PreviewEmpty().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_EMPTY));
        ListHeading().Text(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_LIST_HEADING));

        // The bars take the taskbar colors of their theme, with the clock in the tray ink of that taskbar.
        LightBar().Background(SolidBrush(vitalis::tokens::kLight.kTaskbar));
        DarkBar().Background(SolidBrush(vitalis::tokens::kDark.kTaskbar));
        xaml::Automation::AutomationProperties::SetName(LightBar(), Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_LIGHT));
        xaml::Automation::AutomationProperties::SetName(DarkBar(), Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_PREVIEW_DARK));
        LightTime().Foreground(SolidBrush(vitalis::tokens::kLight.kTrayInk));
        LightDate().Foreground(SolidBrush(vitalis::tokens::kLight.kTrayInk));
        DarkTime().Foreground(SolidBrush(vitalis::tokens::kDark.kTrayInk));
        DarkDate().Foreground(SolidBrush(vitalis::tokens::kDark.kTrayInk));

        // The clock is read once here, with the regional short formats (no timer on the settings page).
        const winrt::Windows::Foundation::DateTime now = winrt::clock::now();
        const winrt::Windows::Globalization::DateTimeFormatting::DateTimeFormatter timeFormat{ L"shorttime" };
        const winrt::Windows::Globalization::DateTimeFormatting::DateTimeFormatter dateFormat{ L"shortdate" };
        LightTime().Text(timeFormat.Format(now));
        LightDate().Text(dateFormat.Format(now));
        DarkTime().Text(timeFormat.Format(now));
        DarkDate().Text(dateFormat.Format(now));

        RestoreButton().Content(MakeRestoreContent(Resources()));
        RestoreButton().Click([this](auto const&, auto const&) { ConfirmRestore(); });

        PageScroll().SizeChanged([this](auto const&, xaml::SizeChangedEventArgs const& args) {
            LayoutWidth(args.NewSize().Width);
        });

        // Esc cancels a drag: the rows return to their places and nothing is written. The keys go to the focused element,
        // so the page sees them when the focus is inside it.
        KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (dragId_.empty() || args.Key() != winrt::Windows::System::VirtualKey::Escape) {
                return;
            }
            EndDrag();
            args.Handled(true);
        });

        preview_ = std::make_unique<settings::IndicatorsPreview>(LightIcons(), DarkIcons());
        Reload();

        // The used space of the volumes behind the disk indicators is read each time the page is shown (no timer).
        // The page is read again each time it is shown (as the General page does), so a display mode changed elsewhere shows here.
        // The used space of the volumes behind the disk indicators is read at the same time (no timer).
        Loaded([this](auto const&, auto const&) {
            Reload();
            RefreshDiskUsage();
        });
    }

    IndicatorsPage::~IndicatorsPage()
    {
        *alive_ = false;
    }

    void IndicatorsPage::OnCapabilitiesChanged()
    {
        Reload();
    }

    void IndicatorsPage::LayoutWidth(double scrollWidth)
    {
        const double content = std::max(scrollWidth - 2.0 * vitalis::kPagePaddingDip, 0.0);
        PageStack().Width(content);
        // Side by side when the content is wide enough for two bars; otherwise the dark bar goes below the light one.
        const bool sideBySide = content >= kSideBySideDip;
        xc::Grid::SetColumn(DarkBar(), sideBySide ? 1 : 0);
        xc::Grid::SetRow(DarkBar(), sideBySide ? 0 : 1);
        PreviewGrid().ColumnDefinitions().GetAt(1).Width(
            sideBySide ? xaml::GridLength{ 1.0, xaml::GridUnitType::Star } : xaml::GridLength{ 0.0, xaml::GridUnitType::Pixel });
    }

    void IndicatorsPage::Reload()
    {
        // A fresh handle reads settings.json as it is now: the core merges a patch into the settings it holds, so a
        // handle kept from an earlier change could overwrite what another page wrote since.
        auto core = settings::CoreSettings::Create();
        if (!core) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        const auto stored = core->Get();
        if (!stored) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        Apply(*stored, core->Capabilities());
    }

    void IndicatorsPage::Apply(json::JsonObject const& stored, std::optional<vitalis::Capabilities> capabilities)
    {
        QuietScope quiet{ quiet_ };
        // The rows are rebuilt below, so a drag that runs now ends first (no order is changed).
        EndDrag();
        capabilities_ = std::move(capabilities);
        // Without taskbar support the tray runs whatever is stored, so the page shows the mode that runs.
        taskbarMode_ = settings::TaskbarModeOf(stored) && vitalis::IsTaskbarModeSupported(vitalis::CurrentBuild());
        taskbarLight_ = settings::IndicatorsPreview::SystemUsesLightTaskbar();
        const json::JsonArray indicators = ArrayOf(stored, L"indicators");
        const json::JsonArray disks = ArrayOf(stored, L"disks");
        // The usage read shows the preview again from these arrays, so it needs no core read.
        shownIndicators_ = indicators;
        shownDisks_ = disks;

        // The groups of the stored entries, unknown ids included so that the indexes are those of the array. In taskbar mode
        // the network indicators make one row, led by the first of them in the stored order (see IndicatorGroups).
        const std::vector<std::string> storedIds = StoredIdsOf(indicators);
        const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(storedIds, taskbarMode_);

        // Rows are kept by id, so the controls the user is working on remain the same objects. A row is kept only when its
        // merged state is the same; otherwise it is built again, and the old one leaves the list below.
        std::vector<IndicatorRow> previous = std::move(rows_);
        rows_.clear();
        for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
            const std::string& id = storedIds[i];
            if (settings::FindIndicatorPolicy(id) == nullptr) {
                continue;  // the core drops unknown ids when it loads settings (settings.rs clamp_indicators); this is a second check
            }
            const std::size_t index = static_cast<std::size_t>(i);
            const std::vector<std::size_t>* members = MergedGroupOf(groups, index);
            const bool merged = members != nullptr && members->front() == index;
            const auto found = std::find_if(previous.begin(), previous.end(),
                                            [&id](IndicatorRow const& row) { return row.id == id; });
            if (found != previous.end() && found->merged == merged) {
                rows_.push_back(std::move(*found));
                previous.erase(found);
            } else {
                rows_.push_back(CreateRow(id, merged));
            }
        }

        // Rows of indicators that are gone leave the list; the others are put in the stored order.
        const auto children = RowsPanel().Children();
        for (IndicatorRow const& row : previous) {
            std::uint32_t index = 0;
            if (children.IndexOf(row.root, index)) {
                children.RemoveAt(index);
            }
        }
        for (std::uint32_t i = 0; i < rows_.size(); ++i) {
            std::uint32_t current = 0;
            if (children.IndexOf(rows_[i].root, current)) {
                if (current != i) {
                    children.RemoveAt(current);
                    children.InsertAt(i, rows_[i].root);
                }
            } else {
                children.InsertAt(i, rows_[i].root);
            }
        }

        // A row takes the position of its group in the list, and the count is the number of groups. The other member of a
        // merged group has a collapsed row, which takes no place in the list. The merged row's switch is on when either of
        // its indicators is visible; its chip and summary are those of the leader entry.
        const auto count = static_cast<std::uint32_t>(groups.size());
        for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
            const json::JsonObject entry = indicators.GetObjectAt(i);
            settings::IndicatorView view = settings::ReadIndicator(entry, taskbarMode_);
            IndicatorRow* row = FindRow(view.id);
            if (row == nullptr) {
                continue;
            }
            const std::size_t index = static_cast<std::size_t>(i);
            const std::vector<std::size_t>* members = MergedGroupOf(groups, index);
            const bool leader = members != nullptr && members->front() == index;
            row->root.Visibility(members != nullptr && !leader ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
            if (leader) {
                for (const std::size_t member : *members) {
                    if (member != index) {
                        const settings::IndicatorView other =
                            settings::ReadIndicator(indicators.GetObjectAt(static_cast<std::uint32_t>(member)), taskbarMode_);
                        view.visible = view.visible || other.visible;
                    }
                }
            }
            const auto position = static_cast<std::uint32_t>(settings::GroupOfIndex(groups, index));
            ApplyRow(*row, entry, view, disks, position, count);
        }
        ShowPreview(indicators, disks);
    }

    void IndicatorsPage::ApplyRow(IndicatorRow& row, json::JsonObject const& entry, settings::IndicatorView const& view,
                                  json::JsonArray const& disks, std::uint32_t position, std::uint32_t count)
    {
        const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(view.id);
        if (policy == nullptr) {
            return;
        }
        // Unknown counts as available: only an explicit unavailable module dims the row (see ModuleStatus).
        const bool available = !settings::AvailabilityOf(*policy, capabilities_).unavailable();

        // The style ComboBox lists the values of the display mode. It is filled again only when the mode has changed.
        if (row.styleTaskbar != taskbarMode_) {
            FillStyleChoices(row.style, policy->module, taskbarMode_, texts_);
            row.styleTaskbar = taskbarMode_;
        }
        row.visible.IsOn(view.visible);
        row.visible.IsEnabled(available);
        // A stored style the mode does not offer shows the default of the mode.
        const std::string_view shown = settings::ShownStyleOf(policy->module, taskbarMode_, view.style);
        row.style.SelectedIndex(static_cast<int>(settings::StyleIndexIn(policy->module, taskbarMode_, shown).value_or(0)));
        row.style.IsEnabled(available);
        row.keepHistory.IsOn(view.keepHistory);
        row.keepHistory.IsEnabled(available);
        if (row.alert) {
            row.alert.IsOn(view.alertColor);
            row.alert.IsEnabled(available);
        }
        if (row.rateUnit) {
            const settings::RateUnit unit = settings::RateUnitOf(view.unit).value_or(settings::RateUnit::Auto);
            row.rateUnit.SelectedIndex(static_cast<int>(PositionOfUnit(unit)));
            row.rateUnit.IsEnabled(available);
        }
        if (row.warn) {
            constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();
            row.warn.Value(view.warn.value_or(kNoValue));
            row.crit.Value(view.crit.value_or(kNoValue));
            row.warn.IsEnabled(available);
            row.crit.IsEnabled(available);
        }

        // Reordering is allowed for every row; a command is off where it would not move the row.
        const bool canUp = position > 0;
        const bool canDown = position + 1 < count;
        row.menuUp.IsEnabled(canUp);
        row.menuStart.IsEnabled(canUp);
        row.menuDown.IsEnabled(canDown);
        row.menuEnd.IsEnabled(canDown);

        UpdateLive(row, entry, disks);
        RestoreOpacity(row);
    }

    void IndicatorsPage::UpdateLive(IndicatorRow& row, json::JsonObject const& entry, json::JsonArray const& disks)
    {
        const settings::IndicatorView view = settings::ReadIndicator(entry, taskbarMode_);
        const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(view.id);
        if (policy == nullptr) {
            return;
        }
        const bool available = !settings::AvailabilityOf(*policy, capabilities_).unavailable();

        // The chip is the live tray icon of the indicator, drawn by the renderer on the system taskbar.
        if (const auto spec = settings::IndicatorSpec(entry, disks, capabilities_, diskPercent_)) {
            const xc::Image image = preview_->Icon(*spec, taskbarLight_, kChipIconPx);
            if (image) {
                row.chip.Child(image);
            }
        }
        row.chip.Opacity(view.visible ? 1.0 : kHiddenChipOpacity);

        settings::RowSummaryInput input;
        input.style = std::string(settings::ShownStyleOf(policy->module, taskbarMode_, view.style));
        input.taskbar = taskbarMode_;
        input.visible = view.visible;
        input.unavailable = !available;
        input.unavailableReason = settings::AvailabilityOf(*policy, capabilities_).reason;
        input.thresholds = policy->thresholds;
        if (policy->thresholds) {
            const std::wstring unit = Wide(policy->maxThreshold > 100.0 ? vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_CELSIUS
                                                                       : vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_PERCENT);
            if (view.warn) {
                input.warn = Limit(*view.warn, unit);
            }
            if (view.crit) {
                input.crit = Limit(*view.crit, unit);
            }
        } else {
            input.rateUnit = settings::RateUnitOf(view.unit).value_or(settings::RateUnit::Auto);
        }
        row.summary.Text(winrt::hstring{ settings::RowSummary(input, texts_) });
    }

    IndicatorsPage::IndicatorRow IndicatorsPage::CreateRow(std::string const& id, bool merged)
    {
        const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(id);
        // A merged row stands for net.down and net.up together, so every name of the row is the name of the network module.
        const std::wstring name = merged ? Wide(vitalis::strings::IDS_MODULE_NET_NAME) : IndicatorName(id, *policy);
        const winrt::hstring nameText{ name };

        IndicatorRow row;
        row.id = id;
        row.merged = merged;
        // The page's style dictionary: the colors of the row follow the theme of the page (see IndicatorsPage.xaml).
        const xaml::ResourceDictionary styles = Resources();

        // Header: the drag handle, the live chip, the name with its summary, and the "Mostrar na bandeja" switch.
        row.handle = MakeHandle(name, styles);
        row.handle.PointerPressed([this, id](auto const& sender, xaml::Input::PointerRoutedEventArgs const& args) {
            if (!args.GetCurrentPoint(RowsPanel()).Properties().IsLeftButtonPressed()) {
                return;
            }
            sender.as<xaml::UIElement>().CapturePointer(args.Pointer());
            BeginDrag(id, args.GetCurrentPoint(RowsPanel()).Position().Y);
            args.Handled(true);
        });
        row.handle.PointerMoved([this, id](auto const&, xaml::Input::PointerRoutedEventArgs const& args) {
            if (dragId_ != id) {
                return;
            }
            // The handle has the captured pointer, so the moves of the drag arrive here and no other row sees them.
            MoveDrag(args.GetCurrentPoint(RowsPanel()).Position().Y, args.GetCurrentPoint(PageScroll()).Position().Y);
            args.Handled(true);
        });
        row.handle.PointerReleased([this, id](auto const& sender, xaml::Input::PointerRoutedEventArgs const& args) {
            if (dragId_ != id) {
                return;
            }
            // The drop goes where the gap was shown: the target of the last move, not a new measure of the rows. It is read
            // before the capture is released, because releasing it raises PointerCaptureLost, which ends the drag and clears drag_.
            const std::size_t target = drag_.target;
            sender.as<xaml::UIElement>().ReleasePointerCapture(args.Pointer());
            EndDrag();
            DropAt(id, target);
            args.Handled(true);
        });
        row.handle.PointerCaptureLost([this, id](auto const&, xaml::Input::PointerRoutedEventArgs const&) {
            if (dragId_ == id) {
                EndDrag();
            }
        });
        row.handle.PointerCanceled([this, id](auto const&, xaml::Input::PointerRoutedEventArgs const&) {
            if (dragId_ == id) {
                EndDrag();
            }
        });

        row.chip = ui::MakeChip(xaml::UIElement{ nullptr }, SolidBrush(taskbarLight_ ? vitalis::tokens::kLight.kTaskbar
                                                                                    : vitalis::tokens::kDark.kTaskbar));
        // The gap between the chip and the name is the control gap of the design (16 DIP), as in the other rows.
        row.chip.Margin(Edges(0, 0, vitalis::kControlGapDip, 0));
        // The chip repeats the summary line for a screen reader, so it is decorative there.
        xaml::Automation::AutomationProperties::SetAccessibilityView(row.chip, xaml::Automation::Peers::AccessibilityView::Raw);

        xc::TextBlock title;
        title.Text(nameText);
        title.Style(ThemeStyle(L"BodyStrongTextBlockStyle"));
        title.TextWrapping(xaml::TextWrapping::Wrap);

        row.summary = xc::TextBlock{};
        row.summary.Style(PageStyle(styles, L"IndicatorSecondaryTextStyle"));

        xc::StackPanel text;
        text.VerticalAlignment(xaml::VerticalAlignment::Center);
        text.Children().Append(title);
        text.Children().Append(row.summary);

        row.visible = MakeToggle(Named(vitalis::strings::IDS_SETTINGS_INDICATORS_VISIBLE_NAMED, name),
                                 Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_VISIBLE));
        row.visible.Margin(Edges(vitalis::kControlGapDip, 0, 0, 0));
        row.visible.VerticalAlignment(xaml::VerticalAlignment::Center);
        row.visible.Toggled([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            const bool on = current->visible.IsOn();
            Change(id, [on](json::JsonObject& entry) {
                entry.SetNamedValue(L"visible", json::JsonValue::CreateBooleanValue(on));
            });
        });

        xc::Grid header;
        header.Margin(Edges(0, vitalis::kCardPaddingYDip, vitalis::kCardPaddingXDip / 2, vitalis::kCardPaddingYDip));
        header.ColumnDefinitions().Append(Column(xaml::GridUnitType::Auto, 0));
        header.ColumnDefinitions().Append(Column(xaml::GridUnitType::Auto, 0));
        header.ColumnDefinitions().Append(Column(xaml::GridUnitType::Star, 1));
        header.ColumnDefinitions().Append(Column(xaml::GridUnitType::Auto, 0));
        xc::Grid::SetColumn(row.handle, 0);
        xc::Grid::SetColumn(row.chip, 1);
        xc::Grid::SetColumn(text, 2);
        xc::Grid::SetColumn(row.visible, 3);
        header.Children().Append(row.handle);
        header.Children().Append(row.chip);
        header.Children().Append(text);
        header.Children().Append(row.visible);

        // The expanded rows: style, then thresholds (or the unit of a rate), the alert color and the history.
        xc::StackPanel body;
        row.style = xc::ComboBox{};
        row.style.Width(160);
        FillStyleChoices(row.style, policy->module, taskbarMode_, texts_);
        row.styleTaskbar = taskbarMode_;
        xaml::Automation::AutomationProperties::SetName(row.style, Named(vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE_NAMED, name));
        row.style.SelectionChanged([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            // The values and the field of the display mode of the page: style_macos in taskbar mode, style_windows otherwise.
            const settings::IndicatorPolicy* indicator = settings::FindIndicatorPolicy(id);
            if (indicator == nullptr) {
                return;
            }
            const std::vector<std::string_view> values = settings::StyleValuesOf(indicator->module, taskbarMode_);
            const int index = current->style.SelectedIndex();
            if (index < 0 || static_cast<std::size_t>(index) >= values.size()) {
                return;
            }
            const winrt::hstring style = winrt::to_hstring(values[static_cast<std::size_t>(index)]);
            const winrt::hstring field = winrt::to_hstring(settings::StyleFieldOf(taskbarMode_));
            Change(id, [style, field](json::JsonObject& entry) {
                entry.SetNamedValue(field, json::JsonValue::CreateStringValue(style));
            });
        });
        body.Children().Append(MakeRowFrame(styles, ui::MakeSettingsRow(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_STYLE),
                                                                 winrt::hstring{}, row.style)));

        if (policy->thresholds) {
            const winrt::hstring unit = Localized(policy->maxThreshold > 100.0 ? vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_CELSIUS
                                                                              : vitalis::strings::IDS_SETTINGS_INDICATORS_UNIT_PERCENT);
            row.warn = MakeLimitBox(Named(vitalis::strings::IDS_SETTINGS_INDICATORS_WARNING_NAMED, name), policy->maxThreshold);
            row.warn.ValueChanged([this, id](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
                if (quiet_ > 0) {
                    return;
                }
                const double value = args.NewValue();
                if (std::isnan(value)) {
                    // An empty box is no limit: the stored limit comes back in the box, and nothing is written.
                    Reload();
                    return;
                }
                Change(id, [value](json::JsonObject& entry) {
                    entry.SetNamedValue(L"warn", json::JsonValue::CreateNumberValue(value));
                });
            });
            row.crit = MakeLimitBox(Named(vitalis::strings::IDS_SETTINGS_INDICATORS_CRITICAL_NAMED, name), policy->maxThreshold);
            row.crit.ValueChanged([this, id](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
                if (quiet_ > 0) {
                    return;
                }
                const double value = args.NewValue();
                if (std::isnan(value)) {
                    // An empty box is no limit: the stored limit comes back in the box, and nothing is written.
                    Reload();
                    return;
                }
                Change(id, [value](json::JsonObject& entry) {
                    entry.SetNamedValue(L"crit", json::JsonValue::CreateNumberValue(value));
                });
            });

            // The pairs (label with its field) stay whole: side by side in a wide row, one below the other in a narrow one.
            xc::StackPanel limits;
            limits.Orientation(xc::Orientation::Horizontal);
            limits.Spacing(16);
            limits.Children().Append(LimitPair(styles, Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_WARNING), row.warn, unit));
            limits.Children().Append(LimitPair(styles, Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_CRITICAL), row.crit, unit));
            xc::Border limitsRow = MakeRowFrame(styles, ui::MakeSettingsRow(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_THRESHOLDS),
                                                                    Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_THRESHOLDS_DESCRIPTION),
                                                                    limits));
            limitsRow.SizeChanged([limits](auto const&, xaml::SizeChangedEventArgs const& args) {
                limits.Orientation(args.NewSize().Width < kLimitsSideBySideDip ? xc::Orientation::Vertical : xc::Orientation::Horizontal);
            });
            body.Children().Append(limitsRow);

            row.alert = MakeToggle(Named(vitalis::strings::IDS_SETTINGS_INDICATORS_ALERT_COLOR_NAMED, name),
                                   Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ALERT_COLOR));
            row.alert.Toggled([this, id](auto const&, auto const&) {
                if (quiet_ > 0) {
                    return;
                }
                const IndicatorRow* current = FindRow(id);
                if (current == nullptr) {
                    return;
                }
                const bool on = current->alert.IsOn();
                Change(id, [on](json::JsonObject& entry) {
                    entry.SetNamedValue(L"alert_color", json::JsonValue::CreateBooleanValue(on));
                });
            });
            body.Children().Append(MakeRowFrame(styles, ui::MakeSettingsRow(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ALERT_COLOR),
                                                                     Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ALERT_COLOR_DESCRIPTION),
                                                                     row.alert)));
        } else {
            // A rate has no thresholds: its unit is the choice instead.
            row.rateUnit = xc::ComboBox{};
            row.rateUnit.Width(160);
            for (const unsigned unitName : kRateUnitNames) {
                xc::ComboBoxItem item;
                item.Content(winrt::box_value(Localized(unitName)));
                row.rateUnit.Items().Append(item);
            }
            xaml::Automation::AutomationProperties::SetName(row.rateUnit, Named(vitalis::strings::IDS_SETTINGS_INDICATORS_RATE_UNIT_NAMED, name));
            row.rateUnit.SelectionChanged([this, id](auto const&, auto const&) {
                if (quiet_ > 0) {
                    return;
                }
                const IndicatorRow* current = FindRow(id);
                if (current == nullptr) {
                    return;
                }
                const int index = current->rateUnit.SelectedIndex();
                if (index < 0 || static_cast<std::size_t>(index) >= std::size(settings::kRateUnitChoices)) {
                    return;
                }
                const winrt::hstring unit = winrt::to_hstring(settings::RateUnitValue(settings::kRateUnitChoices[static_cast<std::size_t>(index)]));
                Change(id, [unit](json::JsonObject& entry) {
                    entry.SetNamedValue(L"unit", json::JsonValue::CreateStringValue(unit));
                });
            });
            body.Children().Append(MakeRowFrame(styles, ui::MakeSettingsRow(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RATE_UNIT),
                                                                     Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RATE_UNIT_DESCRIPTION),
                                                                     row.rateUnit)));
        }

        row.keepHistory = MakeToggle(Named(vitalis::strings::IDS_SETTINGS_INDICATORS_KEEP_HISTORY_NAMED, name),
                                     Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_KEEP_HISTORY));
        row.keepHistory.Toggled([this, id](auto const&, auto const&) {
            if (quiet_ > 0) {
                return;
            }
            const IndicatorRow* current = FindRow(id);
            if (current == nullptr) {
                return;
            }
            const bool on = current->keepHistory.IsOn();
            Change(id, [on](json::JsonObject& entry) {
                entry.SetNamedValue(L"keep_history_hidden", json::JsonValue::CreateBooleanValue(on));
            });
        });
        body.Children().Append(MakeRowFrame(styles, ui::MakeSettingsRow(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_KEEP_HISTORY),
                                                                 Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_KEEP_HISTORY_DESCRIPTION),
                                                                 row.keepHistory)));

        row.expander = xc::Expander{};
        row.expander.Style(ThemeStyle(L"SettingsExpanderStyle"));
        row.expander.Header(header);
        row.expander.Content(body);
        row.expander.IsExpanded(false);
        xaml::Automation::AutomationProperties::SetName(row.expander, nameText);
        xaml::Automation::AutomationProperties::SetHelpText(row.expander, Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_KEYS_HINT));

        // The card of the row: the frame of the expander. It carries the menu and the Alt+Up and Alt+Down keys of the row.
        xc::Border card;
        card.Style(PageStyle(styles, L"IndicatorCardStyle"));
        card.Child(row.expander);
        row.root = card;

        row.menuUp = MakeMenuItem(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_MENU_UP),
                                  [this, id] { Reorder(id, settings::MoveTo::Up); });
        row.menuDown = MakeMenuItem(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_MENU_DOWN),
                                    [this, id] { Reorder(id, settings::MoveTo::Down); });
        row.menuStart = MakeMenuItem(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_MENU_START),
                                     [this, id] { Reorder(id, settings::MoveTo::Start); });
        row.menuEnd = MakeMenuItem(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_MENU_END),
                                   [this, id] { Reorder(id, settings::MoveTo::End); });
        xc::MenuFlyout menu;
        menu.Items().Append(row.menuUp);
        menu.Items().Append(row.menuDown);
        menu.Items().Append(row.menuStart);
        menu.Items().Append(row.menuEnd);
        card.ContextFlyout(menu);

        const auto addKey = [this, &row, &id](winrt::Windows::System::VirtualKey key, settings::MoveTo move) {
            xaml::Input::KeyboardAccelerator accelerator;
            accelerator.Key(key);
            accelerator.Modifiers(winrt::Windows::System::VirtualKeyModifiers::Menu);
            accelerator.Invoked([this, id, move](xaml::Input::KeyboardAccelerator const&,
                                                 xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args) {
                Reorder(id, move);
                args.Handled(true);
            });
            row.root.KeyboardAccelerators().Append(accelerator);
        };
        addKey(winrt::Windows::System::VirtualKey::Up, settings::MoveTo::Up);
        addKey(winrt::Windows::System::VirtualKey::Down, settings::MoveTo::Down);
        xaml::Automation::AutomationProperties::SetHelpText(row.root, Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_KEYS_HINT));

        return row;
    }

    IndicatorsPage::IndicatorRow* IndicatorsPage::FindRow(std::string_view id)
    {
        for (IndicatorRow& row : rows_) {
            if (row.id == id) {
                return &row;
            }
        }
        return nullptr;
    }

    std::vector<std::size_t> IndicatorsPage::VisibleRowIndexes() const
    {
        std::vector<std::size_t> shown;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].root.Visibility() == xaml::Visibility::Visible) {
                shown.push_back(i);
            }
        }
        return shown;
    }

    void IndicatorsPage::Edit(std::function<bool(json::JsonArray&, bool)> const& edit)
    {
        // A fresh handle for every change, as in Reload.
        auto core = settings::CoreSettings::Create();
        if (!core) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        const auto stored = core->Get();
        if (!stored) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        // The copy is the array of the patch: the stored settings are only changed by the core.
        json::JsonArray next = settings::CopyArray(ArrayOf(*stored, L"indicators"));
        // The display mode of the stored settings decides how the rows are grouped (in taskbar mode the network pair is one row).
        // Without taskbar support the tray runs whatever is stored, so the mode that runs is used.
        if (!edit(next, settings::TaskbarModeOf(*stored) && vitalis::IsTaskbarModeSupported(vitalis::CurrentBuild()))) {
            return;
        }
        Commit(*core, *stored, next);
    }

    void IndicatorsPage::Change(std::string const& id, std::function<void(json::JsonObject&)> const& change)
    {
        Edit([&id, &change](json::JsonArray& next, bool taskbar) {
            const auto index = IndexOfId(next, id);
            if (!index) {
                return false;
            }
            // A merged row changes every member of its group: the same value for net.down and net.up.
            const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(StoredIdsOf(next), taskbar);
            const std::size_t group = settings::GroupOfIndex(groups, static_cast<std::size_t>(*index));
            if (group >= groups.size()) {
                return false;
            }
            for (const std::size_t member : groups[group]) {
                const auto memberIndex = static_cast<std::uint32_t>(member);
                json::JsonObject entry = next.GetObjectAt(memberIndex);
                change(entry);
                next.SetAt(memberIndex, entry);
            }
            return true;
        });
    }

    void IndicatorsPage::Reorder(std::string const& id, settings::MoveTo move)
    {
        Edit([&id, move](json::JsonArray& next, bool taskbar) {
            const auto index = IndexOfId(next, id);
            if (!index) {
                return false;
            }
            // The group of the row moves as one: its members keep their relative order and stay together.
            const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(StoredIdsOf(next), taskbar);
            const std::size_t group = settings::GroupOfIndex(groups, static_cast<std::size_t>(*index));
            const std::vector<std::size_t> order = settings::MovedOrder(groups.size(), group, move);
            return PermuteArray(next, settings::StoredOrderFromGroups(groups, order));
        });
        // The rows were rebuilt in their new order, so the focus goes to the row that moved.
        FocusRow(id);
    }

    void IndicatorsPage::DropAt(std::string const& id, std::size_t target)
    {
        Edit([&id, target](json::JsonArray& next, bool taskbar) {
            const auto index = IndexOfId(next, id);
            if (!index) {
                return false;
            }
            // target is a position among the shown rows, which is a position among the groups.
            const std::vector<std::vector<std::size_t>> groups = settings::IndicatorGroups(StoredIdsOf(next), taskbar);
            const std::size_t group = settings::GroupOfIndex(groups, static_cast<std::size_t>(*index));
            const std::vector<std::size_t> order = settings::MovedOrderTo(groups.size(), group, target);
            return PermuteArray(next, settings::StoredOrderFromGroups(groups, order));
        });
    }

    void IndicatorsPage::BeginDrag(std::string const& id, double pointerY)
    {
        EndDrag();
        // The drag works on the rows that are shown: a collapsed row of a merged group has no place in the list.
        const std::vector<std::size_t> shown = VisibleRowIndexes();
        const auto found = std::find_if(shown.begin(), shown.end(), [this, &id](std::size_t i) { return rows_[i].id == id; });
        if (found == shown.end()) {
            return;
        }
        dragId_ = id;
        drag_ = DragGeometry{};
        drag_.index = static_cast<std::size_t>(found - shown.begin());
        drag_.startY = pointerY;

        // The centers are measured before any card has an offset: they are the layout places of the shown rows.
        for (const std::size_t i : shown) {
            const IndicatorRow& row = rows_[i];
            const winrt::Windows::Foundation::Point origin =
                row.root.TransformToVisual(RowsPanel()).TransformPoint(winrt::Windows::Foundation::Point{ 0.0f, 0.0f });
            drag_.centers.push_back(static_cast<double>(origin.Y) + row.root.ActualHeight() / 2.0);
        }
        for (const std::size_t i : shown) {
            rows_[i].translate = xaml::Media::TranslateTransform{};
            rows_[i].root.RenderTransform(rows_[i].translate);
        }

        IndicatorRow const& dragged = rows_[shown[drag_.index]];
        drag_.height = dragged.root.ActualHeight();
        drag_.top = drag_.centers[drag_.index] - drag_.height / 2.0;
        // A row moved into the gap of the dragged row takes its height and the gap of the list (the list's Spacing).
        drag_.pitch = drag_.height + RowsPanel().Spacing();
        drag_.target = drag_.index;
        dragged.root.Opacity(kDraggedOpacity);
        xc::Canvas::SetZIndex(dragged.root, 1);
    }

    void IndicatorsPage::EndDrag()
    {
        if (dragId_.empty()) {
            return;
        }
        const std::string id = std::move(dragId_);
        dragId_.clear();
        drag_ = DragGeometry{};
        for (IndicatorRow& row : rows_) {
            row.root.RenderTransform(xaml::Media::Transform{ nullptr });
            row.translate = xaml::Media::TranslateTransform{ nullptr };
            xc::Canvas::SetZIndex(row.root, 0);
        }
        if (const IndicatorRow* row = FindRow(id)) {
            RestoreOpacity(*row);
        }
    }

    void IndicatorsPage::MoveDrag(double pointerY, double viewportY)
    {
        if (dragId_.empty()) {
            return;
        }
        // The positions of the drag are those of the shown rows, as BeginDrag measured them.
        const std::vector<std::size_t> shown = VisibleRowIndexes();
        if (drag_.centers.size() != shown.size()) {
            return;
        }
        // pointerY was read before this step scrolls the page: the scroll of the step moves the content under the pointer
        // by the same amount, so it is added to the drag.
        const double scrolled = AutoScroll(viewportY);
        const double offset = settings::ClampDragOffset(pointerY - drag_.startY + scrolled, drag_.top, drag_.height,
                                                        RowsPanel().ActualHeight());
        drag_.target = settings::DragTargetIndex(drag_.centers, drag_.index, drag_.centers[drag_.index] + offset);
        for (std::size_t i = 0; i < shown.size(); ++i) {
            const double y = i == drag_.index ? offset : settings::DragRowOffset(i, drag_.index, drag_.target, drag_.pitch);
            rows_[shown[i]].translate.Y(y);
        }
    }

    double IndicatorsPage::AutoScroll(double viewportY)
    {
        const xc::ScrollViewer scroll = PageScroll();
        double step = 0.0;
        if (viewportY < kAutoScrollEdgeDip) {
            step = -kAutoScrollStepDip;
        } else if (viewportY > scroll.ActualHeight() - kAutoScrollEdgeDip) {
            step = kAutoScrollStepDip;
        }
        if (step == 0.0) {
            return 0.0;
        }
        const double before = scroll.VerticalOffset();
        const double after = std::clamp(before + step, 0.0, scroll.ScrollableHeight());
        if (after == before) {
            return 0.0;
        }
        // No animation: the step is applied now, so the card keeps its place under the pointer.
        scroll.ChangeView(nullptr, after, nullptr, true);
        return after - before;
    }

    void IndicatorsPage::RestoreOpacity(IndicatorRow const& row)
    {
        const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(row.id);
        const bool unavailable = policy != nullptr && settings::AvailabilityOf(*policy, capabilities_).unavailable();
        row.root.Opacity(unavailable ? kUnavailableOpacity : 1.0);
    }

    void IndicatorsPage::FocusRow(std::string const& id)
    {
        if (const IndicatorRow* row = FindRow(id)) {
            (void)row->expander.Focus(xaml::FocusState::Keyboard);
        }
    }

    void IndicatorsPage::ConfirmRestore()
    {
        xc::ContentDialog dialog;
        dialog.Title(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RESTORE_TITLE)));
        dialog.Content(winrt::box_value(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RESTORE_BODY)));
        dialog.PrimaryButtonText(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RESTORE_CONFIRM));
        dialog.CloseButtonText(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_RESTORE_CANCEL));
        dialog.DefaultButton(xc::ContentDialogButton::Close);
        dialog.XamlRoot(XamlRoot());
        auto self = get_strong();
        dialog.ShowAsync().Completed([self](auto const& operation, auto const&) {
            if (operation.GetResults() == xc::ContentDialogResult::Primary) {
                self->ResetDefaults();
            }
        });
    }

    void IndicatorsPage::ResetDefaults()
    {
        // The null member of the patch takes the default: the catalog list, its order and its values (contracts.md).
        auto core = settings::CoreSettings::Create();
        if (!core) {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_READ));
            return;
        }
        const settings::UpdateResult result = core->Update(settings::ResetIndicatorsPatch());
        if (result.ok) {
            HideError();
        } else {
            ShowError(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_GENERIC));
        }
        if (const auto settled = core->Get()) {
            Apply(*settled, core->Capabilities());
        }
    }

    void IndicatorsPage::Commit(settings::CoreSettings& core, json::JsonObject const& stored, json::JsonArray const& next)
    {
        // The preview and the chips show the change before the write; a rejected write shows the stored state again.
        const json::JsonArray disks = ArrayOf(stored, L"disks");
        ShowPreview(next, disks);
        for (std::uint32_t i = 0; i < next.Size(); ++i) {
            const json::JsonObject entry = next.GetObjectAt(i);
            if (IndicatorRow* row = FindRow(settings::ReadIndicator(entry).id)) {
                UpdateLive(*row, entry, disks);
            }
        }
        const settings::UpdateResult result = core.Update(settings::IndicatorsPatch(next));
        if (result.ok) {
            HideError();
        } else {
            ShowError(result.error ? ValidationText(*result.error, next) : Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_GENERIC));
        }
        if (const auto settled = core.Get()) {
            Apply(*settled, core.Capabilities());
        }
    }

    void IndicatorsPage::ShowPreview(json::JsonArray const& indicators, json::JsonArray const& disks)
    {
        if (taskbarMode_) {
            // Taskbar mode: one item per visible indicator, in the stored order. The label and the value are the tray preview's
            // (IndicatorSpec); the drawing is the macOS style of the display mode (style_macos), resolved for the widget.
            std::vector<settings::TaskbarPreviewSpec> items;
            for (std::uint32_t i = 0; i < indicators.Size(); ++i) {
                const json::JsonObject entry = indicators.GetObjectAt(i);
                const settings::IndicatorView view = settings::ReadIndicator(entry, taskbarMode_);
                if (!view.visible) {
                    continue;
                }
                const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(view.id);
                const std::optional<vitalis::TrayIconSpec> spec = settings::IndicatorSpec(entry, disks, capabilities_, diskPercent_);
                if (policy == nullptr || !spec) {
                    continue;
                }
                settings::TaskbarPreviewSpec item;
                item.id = view.id;
                item.module = std::string(policy->module);
                item.style = vitalis::ResolveStyle(policy->module, settings::ShownStyleOf(policy->module, taskbarMode_, view.style));
                item.label = spec->label;
                item.value = spec->text;
                // The tray state codes (0 normal, 1 warning, 2 critical, 3 unavailable, 4 no thresholds) as widget states.
                // Code 4 has no widget state of its own, so it draws as normal.
                switch (spec->state) {
                case 1:
                    item.state = vitalis::WidgetItemState::Warning;
                    break;
                case 2:
                    item.state = vitalis::WidgetItemState::Critical;
                    break;
                case 3:
                    item.state = vitalis::WidgetItemState::Unavailable;
                    break;
                default:
                    item.state = vitalis::WidgetItemState::Normal;
                    break;
                }
                items.push_back(std::move(item));
            }
            preview_->Show(items);
            PreviewEmpty().Visibility(items.empty() ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
            return;
        }
        const std::vector<vitalis::TrayIconSpec> specs = settings::PreviewSpecs(indicators, disks, capabilities_, diskPercent_);
        preview_->Show(specs);
        PreviewEmpty().Visibility(specs.empty() ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void IndicatorsPage::RefreshDiskUsage()
    {
        // Every call takes a new generation, so a read that started earlier is dropped when it finishes (ApplyDiskUsage).
        // It is taken before the early returns, so a read still running cannot store a reading after them.
        const std::uint64_t generation = ++usageGeneration_;
        // Without the volumes of capabilities.json, or before the first Apply, there is nothing to read: no reading is kept.
        if (!capabilities_ || !shownIndicators_ || !shownDisks_) {
            diskPercent_.clear();
            return;
        }
        const std::vector<vitalis::MonitoredDisk> disks = settings::MonitoredDisksOf(shownDisks_);

        // The volumes behind the visible disk indicators, each once, by canonical volume id. A volume is read by its drive
        // letter, or by its volume path when it has none (as the Disks page reads it).
        std::map<std::string, std::wstring> volumes;
        for (std::uint32_t i = 0; i < shownIndicators_.Size(); ++i) {
            const settings::IndicatorView view = settings::ReadIndicator(shownIndicators_.GetObjectAt(i));
            const std::optional<int> slot = settings::DiskSlotOf(view.id);
            if (!view.visible || !slot) {
                continue;
            }
            const auto disk = std::find_if(disks.begin(), disks.end(),
                                           [slot](vitalis::MonitoredDisk const& entry) { return entry.slot == *slot; });
            if (disk == disks.end()) {
                continue;
            }
            const std::string id = vitalis::CanonicalVolumeId(disk->id, capabilities_);
            const auto volume = std::find_if(capabilities_->volumes.begin(), capabilities_->volumes.end(),
                                             [&id](vitalis::VolumeCapability const& entry) { return !id.empty() && entry.id == id; });
            if (volume == capabilities_->volumes.end() || volumes.count(id) != 0) {
                continue;
            }
            std::wstring path = WideUtf8(volume->mount);
            if (path.empty()) {
                path = WideUtf8(volume->id);
            }
            volumes.emplace(id, std::move(path));
        }
        if (volumes.empty()) {
            diskPercent_.clear();
            return;
        }

        // The worker thread reads the file system only. Its result goes back to the UI thread, which checks that the page is
        // still alive first (the destructor clears the flag).
        const std::shared_ptr<bool> alive = alive_;
        const winrt::Microsoft::UI::Dispatching::DispatcherQueue ui =
            winrt::Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
        IndicatorsPage* self = this;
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
                // The apply runs on the UI thread even when the results are partial or empty: ApplyDiskUsage takes them the same way.
                try {
                    ui.TryEnqueue([alive, self, generation, results = std::move(results)]() {
                        if (*alive) {
                            self->ApplyDiskUsage(results, generation);
                        }
                    });
                }
                catch (...) {
                    // The queue refused the apply: the page keeps the readings it has.
                }
            }).detach();
        }
        catch (const std::system_error&) {
            // No worker thread: the preview keeps the readings it has.
        }
    }

    void IndicatorsPage::ApplyDiskUsage(std::vector<std::pair<std::string, vitalis::VolumeUsage>> const& results,
                                        std::uint64_t generation)
    {
        // A later read has started since this one, and its result is the current one.
        if (generation != usageGeneration_) {
            return;
        }
        // A volume whose read failed, or that is not listed, has no entry: its disk shows no reading (see SpecOf).
        const std::map<std::string, vitalis::VolumeUsage> usage(results.begin(), results.end());
        const std::vector<vitalis::MonitoredDisk> disks = settings::MonitoredDisksOf(shownDisks_);
        std::map<int, int> percents;
        for (vitalis::MonitoredDisk const& disk : disks) {
            if (const std::optional<int> percent = vitalis::DiskUsedPercentFor(disk.slot, disks, capabilities_, usage)) {
                percents[disk.slot] = *percent;
            }
        }
        diskPercent_ = std::move(percents);

        ShowPreview(shownIndicators_, shownDisks_);
        // The chips of the disk rows show the same reading as the preview.
        for (std::uint32_t i = 0; i < shownIndicators_.Size(); ++i) {
            const json::JsonObject entry = shownIndicators_.GetObjectAt(i);
            const std::string id = settings::ReadIndicator(entry).id;
            IndicatorRow* row = settings::DiskSlotOf(id) ? FindRow(id) : nullptr;
            if (row != nullptr) {
                UpdateLive(*row, entry, shownDisks_);
            }
        }
    }

    void IndicatorsPage::ShowError(std::wstring const& message)
    {
        ErrorBar().Title(Localized(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_TITLE));
        ErrorBar().Message(winrt::hstring{ message });
        ErrorBar().IsOpen(true);
    }

    void IndicatorsPage::HideError()
    {
        ErrorBar().IsOpen(false);
    }

    std::wstring IndicatorsPage::ValidationText(vitalis::ValidationError const& error, json::JsonArray const& indicators)
    {
        const auto path = settings::ParseIndicatorField(error.field);
        if (path && path->index < indicators.Size()) {
            const settings::IndicatorView view = settings::ReadIndicator(indicators.GetObjectAt(static_cast<std::uint32_t>(path->index)));
            const settings::IndicatorPolicy* policy = settings::FindIndicatorPolicy(view.id);
            if (policy != nullptr) {
                const std::wstring name = IndicatorName(view.id, *policy);
                const bool warn = path->member == "warn";
                const bool crit = path->member == "crit";
                const std::wstring field = FieldText(path->member);
                if (error.code == "out_of_range" && (warn || crit)) {
                    const auto low = static_cast<long long>(std::llround(error.min.value_or(0.0)));
                    const auto high = static_cast<long long>(std::llround(error.max.value_or(policy->maxThreshold)));
                    const vitalis::NumberStyle& style = vitalis::CurrentNumberStyle();
                    return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_RANGE),
                                                { field, name, vitalis::FormatInteger(low, style), vitalis::FormatInteger(high, style) });
                }
                if (error.code == "invalid_value" && crit && policy->thresholds) {
                    return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_CRITICAL), { name });
                }
                if (error.code == "invalid_value") {
                    return settings::FormatText(Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_INVALID), { field, name });
                }
            }
        }
        return Wide(vitalis::strings::IDS_SETTINGS_INDICATORS_ERROR_GENERIC);
    }
}
