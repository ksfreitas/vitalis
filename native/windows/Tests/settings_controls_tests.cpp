// Tests of the pure rules of the settings controls (VitalisSettings SettingsControls): the card metrics, the wrap rule
// under 476 DIP, the nested indent that aligns rows with the header text, the section gap and the compact navigation
// under 780 DIP. The rules live in Platform/SettingsLayout.h, so no window is created here.
#include "TestHarness.h"

#include "Platform/SettingsLayout.h"

TEST(settings_card_metrics_match_the_design_spec)
{
    CHECK_EQ(vitalis::kCardRadiusDip, 8);
    CHECK_EQ(vitalis::kCardPaddingXDip, 16);
    CHECK_EQ(vitalis::kCardPaddingYDip, 12);
    CHECK_EQ(vitalis::kCardGapDip, 4);
    CHECK_EQ(vitalis::kCardMinHeightDip, 68);
    CHECK_EQ(vitalis::kCardMinHeightNoDescriptionDip, 48);
    CHECK_EQ(vitalis::kControlGapDip, 16);
    CHECK_EQ(vitalis::kWrappedControlGapDip, 12);
}

TEST(settings_section_gap_is_24_dip_above_a_section_title)
{
    CHECK_EQ(vitalis::kSectionGapDip, 24);
    // The page stacks its children kCardGapDip apart, so the section title adds only the rest of the gap.
    CHECK_EQ(vitalis::kSectionTitleTopMarginDip + vitalis::kCardGapDip, 24);
    CHECK_EQ(vitalis::kSectionTitleBottomMarginDip, 4);
}

TEST(settings_header_icon_and_chip_sizes)
{
    CHECK_EQ(vitalis::kHeaderIconDip, 20);
    CHECK_EQ(vitalis::kChipDip, 40);
    CHECK_EQ(vitalis::kChipRadiusDip, 6);
}

TEST(settings_page_is_padded_24_and_at_most_1000_wide)
{
    CHECK_EQ(vitalis::kPagePaddingDip, 24);
    CHECK_EQ(vitalis::kPageMaxWidthDip, 1000);
    CHECK_EQ(vitalis::kPageTitleBottomMarginDip, 16);
}

TEST(settings_control_wraps_below_476_dip)
{
    CHECK_EQ(vitalis::kWrapBelowDip, 476);
    CHECK(vitalis::ShouldWrapControl(475));
    CHECK(!vitalis::ShouldWrapControl(476));
    CHECK(!vitalis::ShouldWrapControl(477));
    CHECK(vitalis::ShouldWrapControl(0));
    CHECK(!vitalis::ShouldWrapControl(1040));
}

TEST(settings_compact_navigation_below_780_dip)
{
    CHECK_EQ(vitalis::kNavCompactBelowDip, 780);
    CHECK(vitalis::ShouldUseCompactNav(779));
    CHECK(!vitalis::ShouldUseCompactNav(780));
    CHECK(!vitalis::ShouldUseCompactNav(781));
}

TEST(settings_nested_indent_aligns_with_header_text_of_a_glyph_card)
{
    // The header text starts after the card padding, the 20 DIP icon and the 16 DIP gap.
    const int headerTextStart = vitalis::kCardPaddingXDip + vitalis::kHeaderIconDip + vitalis::kControlGapDip;
    CHECK_EQ(headerTextStart, 52);
    CHECK_EQ(vitalis::NestedIndentDip(vitalis::kHeaderIconDip, vitalis::kControlGapDip), headerTextStart);
}

TEST(settings_nested_indent_aligns_with_header_text_of_a_chip_card)
{
    const int headerTextStart = vitalis::kCardPaddingXDip + vitalis::kChipDip + vitalis::kControlGapDip;
    CHECK_EQ(headerTextStart, 72);
    CHECK_EQ(vitalis::NestedIndentDip(vitalis::kChipDip, vitalis::kControlGapDip), headerTextStart);
}

TEST(settings_nested_indent_aligns_with_header_text_of_a_card_without_icon)
{
    // Without an icon there is no icon column and no gap, so the header text starts at the card padding.
    CHECK_EQ(vitalis::NestedIndentDip(0, 0), vitalis::kCardPaddingXDip);
    CHECK_EQ(vitalis::NestedIndentDip(0, 0), 16);
}

TEST(settings_nested_rows_are_at_least_52_dip_high)
{
    CHECK_EQ(vitalis::kNestedRowMinHeightDip, 52);
}
