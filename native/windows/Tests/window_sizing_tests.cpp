// Tests of the settings window size (VitalisSettings.exe): the default size and the minimum size in DIP, scaled to the
// DPI of the window and kept inside the work area of its monitor. The functions are pure, so no window is created.
// The minimum width is below the compact navigation limit (Platform/SettingsLayout.h), so the icon-only navigation is
// reachable.
#include "TestHarness.h"

#include "Platform/SettingsLayout.h"
#include "Platform/WindowSizing.h"

namespace {

using vitalis::PixelSize;

// A work area that holds every size in these tests, so a test never passes by clamping.
const PixelSize kLargeWorkArea{3840, 2160};

}  // namespace

TEST(scale_dip_is_the_identity_at_96_dpi)
{
    CHECK_EQ(vitalis::ScaleDip(880, 96), 880);
    CHECK_EQ(vitalis::ScaleDip(640, 96), 640);
}

TEST(scale_dip_rounds_to_the_nearest_pixel)
{
    CHECK_EQ(vitalis::ScaleDip(880, 110), 1008);  // 1008.33
    CHECK_EQ(vitalis::ScaleDip(640, 110), 733);   // 733.33
    CHECK_EQ(vitalis::ScaleDip(1, 150), 2);       // 1.5625
}

TEST(scale_dip_treats_an_unknown_dpi_as_96)
{
    CHECK_EQ(vitalis::ScaleDip(880, 0), 880);
}

TEST(settings_default_size_scales_by_dpi)
{
    const PixelSize at96 = vitalis::SettingsDefaultSize(96, kLargeWorkArea);
    CHECK_EQ(at96.width, 1100);
    CHECK_EQ(at96.height, 800);

    const PixelSize at144 = vitalis::SettingsDefaultSize(144, kLargeWorkArea);
    CHECK_EQ(at144.width, 1650);
    CHECK_EQ(at144.height, 1200);

    const PixelSize at120 = vitalis::SettingsDefaultSize(120, kLargeWorkArea);
    CHECK_EQ(at120.width, 1375);
    CHECK_EQ(at120.height, 1000);
}

TEST(settings_default_size_treats_an_unknown_dpi_as_96)
{
    const PixelSize size = vitalis::SettingsDefaultSize(0, kLargeWorkArea);
    CHECK_EQ(size.width, 1100);
    CHECK_EQ(size.height, 800);
}

TEST(settings_default_size_is_clamped_to_the_work_area)
{
    // 800 pixels at 96 DPI is taller than this work area, so only the height is clamped.
    const PixelSize short96 = vitalis::SettingsDefaultSize(96, PixelSize{1280, 720});
    CHECK_EQ(short96.width, 1100);
    CHECK_EQ(short96.height, 720);

    // 1650 x 1200 at 144 DPI, clamped to 1700 x 900: only the height is clamped.
    const PixelSize small144 = vitalis::SettingsDefaultSize(144, PixelSize{1700, 900});
    CHECK_EQ(small144.width, 1650);
    CHECK_EQ(small144.height, 900);
}

TEST(settings_default_size_fits_a_work_area_smaller_than_itself)
{
    const PixelSize size = vitalis::SettingsDefaultSize(96, PixelSize{500, 400});
    CHECK_EQ(size.width, 500);
    CHECK_EQ(size.height, 400);
}

TEST(settings_minimum_size_is_760_by_560_dip)
{
    CHECK_EQ(vitalis::kSettingsMinimumDip.width, 760);
    CHECK_EQ(vitalis::kSettingsMinimumDip.height, 560);
}

TEST(settings_minimum_size_scales_by_dpi)
{
    const PixelSize at96 = vitalis::SettingsMinimumSize(96, kLargeWorkArea);
    CHECK_EQ(at96.width, 760);
    CHECK_EQ(at96.height, 560);

    const PixelSize at144 = vitalis::SettingsMinimumSize(144, kLargeWorkArea);
    CHECK_EQ(at144.width, 1140);
    CHECK_EQ(at144.height, 840);

    // 760 x 560 at 110 DPI is 870.83 and 641.67, rounded to 871 and 642.
    const PixelSize at110 = vitalis::SettingsMinimumSize(110, kLargeWorkArea);
    CHECK_EQ(at110.width, 871);
    CHECK_EQ(at110.height, 642);
}

TEST(settings_minimum_size_treats_an_unknown_dpi_as_96)
{
    const PixelSize size = vitalis::SettingsMinimumSize(0, kLargeWorkArea);
    CHECK_EQ(size.width, 760);
    CHECK_EQ(size.height, 560);
}

TEST(settings_minimum_size_is_clamped_to_the_work_area)
{
    // A work area smaller than the minimum in both directions: the window fills it.
    const PixelSize small = vitalis::SettingsMinimumSize(96, PixelSize{500, 400});
    CHECK_EQ(small.width, 500);
    CHECK_EQ(small.height, 400);

    // Only the height is short.
    const PixelSize flat = vitalis::SettingsMinimumSize(96, PixelSize{1000, 500});
    CHECK_EQ(flat.width, 760);
    CHECK_EQ(flat.height, 500);

    // 1140 x 840 at 144 DPI, clamped to 1280 x 768: only the height is clamped.
    const PixelSize scaled = vitalis::SettingsMinimumSize(144, PixelSize{1280, 768});
    CHECK_EQ(scaled.width, 1140);
    CHECK_EQ(scaled.height, 768);
}

TEST(settings_minimum_width_uses_the_compact_navigation)
{
    // The icon-only navigation must be reachable at the minimum width, or its rule never applies.
    CHECK(vitalis::ShouldUseCompactNav(vitalis::kSettingsMinimumDip.width));
}

TEST(settings_default_width_uses_the_full_navigation)
{
    CHECK(!vitalis::ShouldUseCompactNav(vitalis::kSettingsDefaultDip.width));
}

TEST(settings_minimum_size_is_never_larger_than_the_default)
{
    const unsigned dpis[] = {96, 110, 120, 144, 192};
    const PixelSize areas[] = {kLargeWorkArea, PixelSize{1280, 720}, PixelSize{800, 600}};
    for (const unsigned dpi : dpis) {
        for (const PixelSize& area : areas) {
            const PixelSize minimum = vitalis::SettingsMinimumSize(dpi, area);
            const PixelSize preferred = vitalis::SettingsDefaultSize(dpi, area);
            CHECK(minimum.width <= preferred.width);
            CHECK(minimum.height <= preferred.height);
        }
    }
}
