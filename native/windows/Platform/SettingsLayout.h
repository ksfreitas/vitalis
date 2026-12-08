#pragma once
// Metrics and layout rules of the settings window controls (VitalisSettings: SettingsControls.h). The rules are pure
// functions with no WinUI, so tests.exe checks them without a display. Sizes are DIP (96 per inch), which WinUI uses
// for every element size and margin, so no DPI scaling happens here.
//
// Where the values come from: design/vitalis-design-system/components/WindowsSettings (README.md and preview.html:
// .c card at :24, .grp .sub nested row at :31, h1 and h2 at :22-23, chip at :55) and the decisions of the settings
// window work package (P1a): card radius 8, padding 16 / 12, card gap 4, section gap 24, control wrap below 476, compact
// navigation below 780.

namespace vitalis {

// Card (SettingsCard and the header of SettingsExpander).
inline constexpr int kCardRadiusDip = 8;
inline constexpr int kCardPaddingXDip = 16;
inline constexpr int kCardPaddingYDip = 12;
inline constexpr int kCardGapDip = 4;                    // between two cards, and between a card and the next item
inline constexpr int kCardMinHeightDip = 68;             // a card with a description
inline constexpr int kCardMinHeightNoDescriptionDip = 48;
inline constexpr int kControlGapDip = 16;                // between the icon, the text and the control
inline constexpr int kWrappedControlGapDip = 12;         // between the text and a control that moved below it
inline constexpr int kNestedRowMinHeightDip = 52;        // a row inside an expander
// How much farther from the card edge the control of an expander header ends than the control of a plain card (the
// chevron of the built-in Expander takes the space). Measured on the offscreen render of the Optional page: 66 px at
// 120 DPI. A plain card that sits among expanders adds it to its right padding so both controls line up.
inline constexpr int kExpanderControlInsetDip = 53;

// Icons of the cards.
inline constexpr int kHeaderIconDip = 20;                // a glyph
inline constexpr int kChipDip = 40;                      // the square chip of the tray icon rows
inline constexpr int kChipRadiusDip = 6;

// Sections and the page.
inline constexpr int kSectionGapDip = 24;                // above a section title
// The page stacks its children kCardGapDip apart, so the title adds only the rest of the gap above it.
inline constexpr int kSectionTitleTopMarginDip = kSectionGapDip - kCardGapDip;
inline constexpr int kSectionTitleBottomMarginDip = 4;   // with the stack gap, 8 DIP above the first card (preview.html:23)
inline constexpr int kPageTitleBottomMarginDip = 16;     // with the stack gap, 20 DIP above the first item (preview.html:22)
inline constexpr int kPagePaddingDip = 24;               // on each side of the page; the page content has no maximum width

// Below this card width the control of a card moves under its text, aligned right (README.md: the 476 DIP rule).
inline constexpr int kWrapBelowDip = 476;
// Below this window width the navigation shows only its icons (README.md: LeftCompact below 780 px).
inline constexpr int kNavCompactBelowDip = 780;

// True when a card of widthDip is too narrow for its control beside the text, so the control moves below the text.
bool ShouldWrapControl(int widthDip);

// True when the navigation of a window of widthDip shows only its icons (PaneDisplayMode LeftCompact).
bool ShouldUseCompactNav(int widthDip);

// The left indent of the rows inside an expander, in DIP, from the card's left edge. It is the card padding plus the width
// of the header icon column and the gap after it, so a row's text starts where the header text starts. A card without
// an icon passes 0 for both arguments, which gives the card padding.
int NestedIndentDip(int iconColumnWidthDip, int gapDip);

}  // namespace vitalis
