// Taskbar support tests: the Windows builds that offer the taskbar widget (Windows 11, build 22000 or later)
// and the reading of the running build. IsTaskbarModeSupported is pure and checked for each boundary value.
// CurrentBuild reads the real OS, so its test only checks that a build number came back.
#include "TestHarness.h"

#include "Platform/TaskbarSupport.h"

#include <optional>

using vitalis::CurrentBuild;
using vitalis::IsTaskbarModeSupported;

TEST(taskbar_build_21999_is_unsupported)
{
    // The build just below the first Windows 11 build.
    CHECK(!IsTaskbarModeSupported(21999));
}

TEST(taskbar_build_22000_is_the_first_supported_build)
{
    CHECK(IsTaskbarModeSupported(22000));
}

TEST(taskbar_build_26300_is_supported)
{
    CHECK(IsTaskbarModeSupported(26300));
}

TEST(taskbar_build_0_unknown_is_unsupported)
{
    // CurrentBuild returns 0 when the build cannot be read; that must not offer the taskbar widget.
    CHECK(!IsTaskbarModeSupported(0));
}

TEST(taskbar_current_build_reads_the_running_os)
{
    // RtlGetVersion reports the real build on every Windows; 0 would mean the call was unavailable.
    CHECK(CurrentBuild() > 0);
}

TEST(TaskbarSupportTheTaskbarIsCenteredUnlessTheAlignmentValueIsZero)
{
    CHECK(!vitalis::IsTaskbarCentered(0UL));
    CHECK(vitalis::IsTaskbarCentered(1UL));
    CHECK(vitalis::IsTaskbarCentered(2UL));
    CHECK(vitalis::IsTaskbarCentered(std::nullopt));
}

// The two registry values compare field by field. Equal values are equal, both empty ones included. No registry is
// read.
TEST(taskbar_registry_values_equal_values_compare_equal)
{
    vitalis::TaskbarRegistryValues first;
    first.alignment = 1UL;
    first.widgets = 0UL;
    vitalis::TaskbarRegistryValues second;
    second.alignment = 1UL;
    second.widgets = 0UL;
    CHECK(first == second);

    const vitalis::TaskbarRegistryValues emptyFirst{};
    const vitalis::TaskbarRegistryValues emptySecond{};
    CHECK(emptyFirst == emptySecond);
}

TEST(taskbar_registry_values_alignment_change_differs)
{
    vitalis::TaskbarRegistryValues first;
    first.alignment = 1UL;
    vitalis::TaskbarRegistryValues second;
    second.alignment = 0UL;
    CHECK(!(first == second));
}

TEST(taskbar_registry_values_widgets_change_differs)
{
    vitalis::TaskbarRegistryValues first;
    first.widgets = 1UL;
    vitalis::TaskbarRegistryValues second;
    second.widgets = 0UL;
    CHECK(!(first == second));
}

TEST(taskbar_registry_values_missing_value_differs_from_present_value)
{
    const vitalis::TaskbarRegistryValues missing{};
    vitalis::TaskbarRegistryValues present;
    present.alignment = 0UL;
    CHECK(!(missing == present));
    CHECK(!(present == missing));
}
