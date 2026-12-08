// Factories of the settings window building blocks. See SettingsControls.h for the API and Platform/SettingsLayout.h for
// the metrics. Every color and text style is a theme resource, so light, dark and high contrast follow the system.
#include "pch.h"

#include "SettingsControls.h"

#include "Platform/SettingsLayout.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>

#include <algorithm>
#include <string_view>

namespace vitalis::settings::ui {

namespace {

// A style of SettingsStyles.xaml by key. The colours are ThemeResource setters there, so they follow the theme of the
// element. A brush looked up in code would keep the theme it had when it was read.
xaml::Style ThemeStyle(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
}

// Thickness and corner values from runtime ints. Braced initialization of a double from a non-constant int is narrowing.
xaml::Thickness Edges(int left, int top, int right, int bottom)
{
    return xaml::Thickness{ static_cast<double>(left), static_cast<double>(top), static_cast<double>(right),
                            static_cast<double>(bottom) };
}

xaml::CornerRadius Corners(int radius)
{
    const double value = static_cast<double>(radius);
    return xaml::CornerRadius{ value, value, value, value };
}

xc::RowDefinition AutoRow()
{
    xc::RowDefinition row;
    row.Height(xaml::GridLength{ 0, xaml::GridUnitType::Auto });
    return row;
}

xc::ColumnDefinition ColumnOf(xaml::GridUnitType unit, double value)
{
    xc::ColumnDefinition column;
    column.Width(xaml::GridLength{ value, unit });
    return column;
}

xc::TextBlock MakeTextBlock(winrt::hstring const& text, std::wstring_view styleKey)
{
    xc::TextBlock block;
    block.Text(text);
    block.Style(ThemeStyle(styleKey));
    block.TextWrapping(xaml::TextWrapping::Wrap);
    return block;
}

// Places the control of a row. Beside the text it is in column 2 of row 0, right aligned, with the control gap before it.
// Below the text (a narrow row) it is in row 1, spanning the whole row, right aligned, with the wrapped gap above it.
// A placement that does not change is not written again, so the layout does not run for nothing.
void PlaceControl(xaml::FrameworkElement const& element, bool wrapped)
{
    const int row = wrapped ? 1 : 0;
    const int column = wrapped ? 0 : 2;
    const int span = wrapped ? 3 : 1;
    if (xc::Grid::GetRow(element) == row && xc::Grid::GetColumn(element) == column &&
        xc::Grid::GetColumnSpan(element) == span) {
        return;
    }
    xc::Grid::SetRow(element, row);
    xc::Grid::SetColumn(element, column);
    xc::Grid::SetColumnSpan(element, span);
    element.Margin(wrapped ? Edges(0, kWrappedControlGapDip, 0, 0) : Edges(kControlGapDip, 0, 0, 0));
    element.HorizontalAlignment(xaml::HorizontalAlignment::Right);
    element.VerticalAlignment(xaml::VerticalAlignment::Center);
}

// The icon, the text and the control of a row, in one Grid: columns Auto (icon), Star (text), Auto (control); row 0 holds
// all three, row 1 takes the control when it wraps. An empty icon, description or control leaves its place out.
xc::Grid BuildRow(xaml::UIElement const& icon, int iconDip, winrt::hstring const& header, winrt::hstring const& description,
                  xaml::UIElement const& control)
{
    xc::Grid grid;
    grid.VerticalAlignment(xaml::VerticalAlignment::Center);
    grid.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
    grid.RowDefinitions().Append(AutoRow());
    grid.RowDefinitions().Append(AutoRow());
    grid.ColumnDefinitions().Append(ColumnOf(xaml::GridUnitType::Auto, 0));
    grid.ColumnDefinitions().Append(ColumnOf(xaml::GridUnitType::Star, 1));
    grid.ColumnDefinitions().Append(ColumnOf(xaml::GridUnitType::Auto, 0));

    if (icon) {
        const auto element = icon.as<xaml::FrameworkElement>();
        element.Width(iconDip);
        element.Height(iconDip);
        element.HorizontalAlignment(xaml::HorizontalAlignment::Center);
        element.VerticalAlignment(xaml::VerticalAlignment::Center);
        element.Margin(Edges(0, 0, kControlGapDip, 0));
        xc::Grid::SetRow(element, 0);
        xc::Grid::SetColumn(element, 0);
        grid.Children().Append(element);
    }

    // The text stack. An empty description stays in the tree collapsed, so a row without one keeps the header's height.
    xc::StackPanel text;
    text.VerticalAlignment(xaml::VerticalAlignment::Center);
    text.Children().Append(MakeTextBlock(header, L"BodyTextBlockStyle"));
    xc::TextBlock caption = MakeTextBlock(description, L"SettingsCaptionStyle");
    caption.Visibility(description.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    text.Children().Append(caption);
    xc::Grid::SetRow(text, 0);
    xc::Grid::SetColumn(text, 1);
    grid.Children().Append(text);

    if (control) {
        const auto element = control.as<xaml::FrameworkElement>();
        // The default ToggleSwitch template reserves 154 DIP, which would leave its track away from the right edge.
        if (control.try_as<xc::ToggleSwitch>()) {
            element.MinWidth(0);
        }
        grid.Children().Append(element);
        PlaceControl(element, false);
    }
    return grid;
}

// Moves the control below the text while the root is narrower than kWrapBelowDip. SizeChanged fires on each size change,
// so the placement follows the width with no timer. The handler captures the control, not the root, so no cycle is made.
void AttachWrap(xaml::FrameworkElement const& root, xaml::UIElement const& control)
{
    if (!control) {
        return;
    }
    const auto element = control.as<xaml::FrameworkElement>();
    root.SizeChanged([element](auto const&, xaml::SizeChangedEventArgs const& args) {
        PlaceControl(element, ShouldWrapControl(static_cast<int>(args.NewSize().Width)));
    });
}

// The card frame: the theme background and card stroke (SettingsCardStyle), 1 DIP border, 8 DIP corners.
void ApplyCardFrame(xc::Border const& frame)
{
    frame.Style(ThemeStyle(L"SettingsCardStyle"));
    frame.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
    frame.CornerRadius(Corners(kCardRadiusDip));
}

void SetAutomation(xaml::DependencyObject const& element, winrt::hstring const& name, winrt::hstring const& help)
{
    xaml::Automation::AutomationProperties::SetName(element, name);
    if (!help.empty()) {
        xaml::Automation::AutomationProperties::SetHelpText(element, help);
    }
}

// A clickable card takes the subtle fill on hover: its style is swapped for SettingsCardHoverStyle and back. The hand cursor
// is not set: UIElement.ProtectedCursor belongs to the protected interface, so application code cannot reach it.
void EnableClickFeedback(xc::Border const& card)
{
    card.PointerEntered([](auto const& sender, xaml::Input::PointerRoutedEventArgs const&) {
        sender.as<xc::Border>().Style(ThemeStyle(L"SettingsCardHoverStyle"));
    });
    card.PointerExited([](auto const& sender, xaml::Input::PointerRoutedEventArgs const&) {
        sender.as<xc::Border>().Style(ThemeStyle(L"SettingsCardStyle"));
    });
}

// One row of an expander: a divider above it, the nested indent on the left, 12 DIP above and below, 16 DIP on the right.
xc::Border ExpanderRowFrame(xaml::UIElement const& item, int indentDip)
{
    xc::Border frame;
    frame.Style(ThemeStyle(L"SettingsDividerStyle"));
    frame.BorderThickness(xaml::Thickness{ 0, 1, 0, 0 });
    frame.Padding(Edges(indentDip, kCardPaddingYDip, kCardPaddingXDip, kCardPaddingYDip));
    frame.MinHeight(kNestedRowMinHeightDip);
    frame.Child(item);
    return frame;
}

}  // namespace

xc::Border MakeSettingsCard(SettingsCardSpec const& spec)
{
    xc::Border card;
    card.Name(L"SettingsCard");
    ApplyCardFrame(card);
    // The right padding grows when the card sits among expanders, so its control lines up with their header controls.
    // The wrap rule reads the width of the card itself, which the padding does not change, so the threshold stays.
    const int rightPaddingDip = kCardPaddingXDip + (spec.alignWithExpander ? kExpanderControlInsetDip : 0);
    card.Padding(Edges(kCardPaddingXDip, kCardPaddingYDip, rightPaddingDip, kCardPaddingYDip));
    card.MinHeight(spec.description.empty() ? kCardMinHeightNoDescriptionDip : kCardMinHeightDip);
    card.Child(BuildRow(spec.headerIcon, spec.headerIconDip, spec.header, spec.description, spec.control));
    AttachWrap(card, spec.control);

    SetAutomation(card, spec.automationName.empty() ? spec.header : spec.automationName,
                  spec.automationHelp.empty() ? spec.description : spec.automationHelp);
    if (spec.clickable) {
        EnableClickFeedback(card);
    }
    return card;
}

xc::Border MakeSettingsExpander(SettingsExpanderSpec const& spec)
{
    // The header is a card header. The built-in header of the Expander already insets its content by the card padding
    // (measured on screen: 16 DIP, the same value as kCardPaddingXDip), so the header adds no left margin. With it the
    // header text starts where the card text and the expander rows start. The right margin keeps the control off the chevron.
    xc::Grid header = BuildRow(spec.headerIcon, spec.headerIconDip, spec.header, spec.description, spec.headerControl);
    header.Margin(Edges(0, kCardPaddingYDip, kCardPaddingXDip / 2, kCardPaddingYDip));

    xc::Expander expander;
    expander.Style(ThemeStyle(L"SettingsExpanderStyle"));
    expander.Header(header);
    expander.IsExpanded(spec.expanded);
    SetAutomation(expander, spec.automationName.empty() ? spec.header : spec.automationName,
                  spec.automationHelp.empty() ? spec.description : spec.automationHelp);

    if (!spec.items.empty()) {
        // The indent is the header text's start: the card padding, then the icon column and its gap. Without an icon both
        // are 0, so the rows start at the card padding.
        const int iconDip = spec.headerIcon ? spec.headerIconDip : 0;
        const int indentDip = NestedIndentDip(iconDip, spec.headerIcon ? kControlGapDip : 0);
        xc::StackPanel rows;
        for (xaml::UIElement const& item : spec.items) {
            rows.Children().Append(ExpanderRowFrame(item, indentDip));
        }
        expander.Content(rows);
    }

    xc::Border card;
    card.Name(L"SettingsExpander");
    ApplyCardFrame(card);
    card.Child(expander);
    AttachWrap(card, spec.headerControl);
    return card;
}

xaml::FrameworkElement MakeSettingsRow(winrt::hstring const& header, winrt::hstring const& description,
                                       xaml::UIElement const& control)
{
    xc::Grid row = BuildRow(nullptr, 0, header, description, control);
    AttachWrap(row, control);
    return row;
}

xc::TextBlock MakePageTitle(winrt::hstring const& text)
{
    xc::TextBlock title = MakeTextBlock(text, L"TitleTextBlockStyle");
    title.Margin(Edges(0, 0, 0, kPageTitleBottomMarginDip));
    xaml::Automation::AutomationProperties::SetHeadingLevel(title, xaml::Automation::Peers::AutomationHeadingLevel::Level1);
    return title;
}

xc::TextBlock MakeSectionTitle(winrt::hstring const& text)
{
    xc::TextBlock title = MakeTextBlock(text, L"BodyStrongTextBlockStyle");
    title.Margin(Edges(0, kSectionTitleTopMarginDip, 0, kSectionTitleBottomMarginDip));
    xaml::Automation::AutomationProperties::SetHeadingLevel(title, xaml::Automation::Peers::AutomationHeadingLevel::Level2);
    return title;
}

xc::ScrollViewer MakeSettingsPage(std::vector<xaml::UIElement> const& children)
{
    xc::StackPanel stack;
    stack.Spacing(kCardGapDip);
    // Left aligned and as wide as the page: the window width less the padding, set on each size change (below). The stack
    // has no maximum width, so the content follows the window when it is made wider.
    stack.HorizontalAlignment(xaml::HorizontalAlignment::Left);
    for (xaml::UIElement const& child : children) {
        stack.Children().Append(child);
    }

    xc::ScrollViewer page;
    page.VerticalScrollBarVisibility(xc::ScrollBarVisibility::Auto);
    page.HorizontalScrollBarVisibility(xc::ScrollBarVisibility::Disabled);
    page.Padding(Edges(kPagePaddingDip, kPagePaddingDip, kPagePaddingDip, kPagePaddingDip));
    // SizeChanged fires on each resize of the page; the stack holds no reference back to the page, so no cycle is made.
    page.SizeChanged([stack](auto const&, xaml::SizeChangedEventArgs const& args) {
        const double available = args.NewSize().Width - 2.0 * kPagePaddingDip;
        stack.Width(std::max(available, 0.0));
    });
    xaml::Automation::AutomationProperties::SetLandmarkType(page, xaml::Automation::Peers::AutomationLandmarkType::Main);
    page.Content(stack);
    return page;
}

xc::Border MakeChip(xaml::UIElement const& content, xaml::Media::Brush const& background)
{
    xc::Border chip;
    chip.Width(kChipDip);
    chip.Height(kChipDip);
    chip.CornerRadius(Corners(kChipRadiusDip));
    if (background) {
        chip.Background(background);
    } else {
        chip.Style(ThemeStyle(L"SettingsChipFillStyle"));
    }
    if (content) {
        const auto element = content.as<xaml::FrameworkElement>();
        element.HorizontalAlignment(xaml::HorizontalAlignment::Center);
        element.VerticalAlignment(xaml::VerticalAlignment::Center);
        chip.Child(element);
    }
    return chip;
}

}  // namespace vitalis::settings::ui
