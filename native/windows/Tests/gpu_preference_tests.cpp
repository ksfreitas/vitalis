#include "TestHarness.h"

#include "Platform/GpuPreference.h"

#include <optional>
#include <string>

using vitalis::PowerSavingGpuPreferenceValue;
using vitalis::ShouldWriteGpuPreference;

// Only the pure functions are tested here: no test reads or writes the registry.

TEST(gpu_preference_value_is_power_saving)
{
    CHECK_EQ(PowerSavingGpuPreferenceValue(), std::wstring(L"GpuPreference=1;"));
}

TEST(gpu_preference_writes_when_no_entry_exists)
{
    CHECK(ShouldWriteGpuPreference(std::nullopt));
}

TEST(gpu_preference_keeps_high_performance_entry)
{
    // A user who picked High performance in Windows Settings keeps it.
    CHECK(!ShouldWriteGpuPreference(std::optional<std::wstring>(L"GpuPreference=2;")));
}

TEST(gpu_preference_keeps_empty_entry)
{
    // An empty value is still an entry, so it is not overwritten.
    CHECK(!ShouldWriteGpuPreference(std::optional<std::wstring>(L"")));
}

TEST(gpu_preference_keeps_power_saving_entry)
{
    // Already ours: nothing is written again.
    CHECK(!ShouldWriteGpuPreference(std::optional<std::wstring>(L"GpuPreference=1;")));
}
