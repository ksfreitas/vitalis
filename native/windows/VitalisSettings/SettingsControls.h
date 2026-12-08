// Shared building blocks of the settings window: the card, the expander, the page and section titles, the page itself
// and the chip of a tray icon row. They are built in code with theme resources only, as telaviva-oled's SettingRow is.
// The Windows Community Toolkit controls are C# and need .NET, so they are not used.
//
// The layout rules (metrics, the 476 DIP wrap, the nested indent) are in Platform/SettingsLayout.h. Every text is a
// parameter: these factories add no user-visible string.
#pragma once
#include "pch.h"

#include <vector>

namespace vitalis::settings::ui {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

// The content of a SettingsCard. Header and description are required in practice; the rest is optional.
struct SettingsCardSpec {
    // The header icon, a FrameworkElement of headerIconDip (a glyph, or a MakeChip element). Optional.
    xaml::UIElement headerIcon{ nullptr };
    // Width and height of the icon column: kHeaderIconDip for a glyph, kChipDip for a MakeChip element.
    int headerIconDip = 20;
    winrt::hstring header;
    // One sentence under the header. Empty drops the line and gives the card the shorter minimum height.
    winrt::hstring description;
    // The control on the right: ToggleSwitch, ComboBox, NumberBox or Button. It moves below the text when the card is
    // narrower than kWrapBelowDip. Optional.
    xaml::UIElement control{ nullptr };
    // A card the user can click: it takes the subtle fill on hover. The caller handles the click on the returned element.
    // The card is not focusable, so keyboard access needs a button inside it.
    bool clickable = false;
    // The card sits among expanders: its right padding grows by kExpanderControlInsetDip so its control lines up with theirs.
    bool alignWithExpander = false;
    // Accessible name and help text of the card. Empty means the header and the description.
    winrt::hstring automationName;
    winrt::hstring automationHelp;
};

// The content of a SettingsExpander: a header like a card, and rows that show when it is expanded.
struct SettingsExpanderSpec {
    // The header icon, as in SettingsCardSpec. Its width sets the indent of the rows below.
    xaml::UIElement headerIcon{ nullptr };
    int headerIconDip = 20;
    winrt::hstring header;
    winrt::hstring description;
    // The control at the right of the header, before the chevron: a ToggleSwitch for an indicator. Optional.
    xaml::UIElement headerControl{ nullptr };
    // The rows shown when expanded, each a MakeSettingsRow or any element. Each row gets a divider above it and the
    // indent that aligns its text with the header text.
    std::vector<xaml::UIElement> items;
    bool expanded = false;
    // Accessible name and help text of the expander. Empty means the header and the description.
    winrt::hstring automationName;
    winrt::hstring automationHelp;
};

// A card: a bordered Border named "SettingsCard" with the icon, the text and the control in a Grid.
// The control moves under the text, right aligned, when the card is narrower than kWrapBelowDip.
xc::Border MakeSettingsCard(SettingsCardSpec const& spec);

// An expander: the built-in Expander (keyboard, ExpandCollapse pattern, chevron) with the card look, in a Border named
// "SettingsExpander". Its header is the card header and its rows are indented to the header text.
xc::Border MakeSettingsExpander(SettingsExpanderSpec const& spec);

// One row for the items of an expander, or a plain row: the text on the left, the control on the right, moved below the
// text when the row is narrower than kWrapBelowDip. The row takes its width from its parent.
xaml::FrameworkElement MakeSettingsRow(winrt::hstring const& header, winrt::hstring const& description,
                                       xaml::UIElement const& control);

// The title of a page (TitleTextBlockStyle, heading level 1).
xc::TextBlock MakePageTitle(winrt::hstring const& text);

// The title of a section (BodyStrongTextBlockStyle, heading level 2). It has the 24 DIP gap above it when it follows a
// card, with the 4 DIP gap of the page.
xc::TextBlock MakeSectionTitle(winrt::hstring const& text);

// A page: a ScrollViewer (vertical scrolling only) around a StackPanel of children. The stack is as wide as the page, which
// follows the window width, and sits at the left edge. The page has 24 DIP of padding and the children are 4 DIP apart.
xc::ScrollViewer MakeSettingsPage(std::vector<xaml::UIElement> const& children);

// A 40 x 40 square with 6 DIP corners, filled with the background brush the caller passes (the taskbar colour for a tray
// icon row). The content is centered in it. A null brush takes the theme fill of SettingsChipFillStyle, which follows the
// theme of the element.
xc::Border MakeChip(xaml::UIElement const& content, xaml::Media::Brush const& background);

}  // namespace vitalis::settings::ui
