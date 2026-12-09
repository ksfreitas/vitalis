// Tests of the sensor names (Platform/SensorNames): every raw id of contracts.md maps to its label key and number, a
// malformed id has no key, and an id that is not mapped keeps its raw name for the label.
#include "TestHarness.h"

#include "Platform/SensorNames.h"

#include <string>

namespace {

vitalis::SensorName Classify(const wchar_t* rawId)
{
    return vitalis::ClassifySensor(std::wstring(rawId));
}

}  // namespace

TEST(sensor_names_processor_temperature_has_no_number)
{
    CHECK_EQ(Classify(L"amd:tctl").key, std::wstring(L"panel.tmp.zone.cpu"));
    CHECK_EQ(Classify(L"amd:tctl").number, -1);
    CHECK_EQ(Classify(L"intel:package").key, std::wstring(L"panel.tmp.zone.cpu"));
    CHECK_EQ(Classify(L"intel:package").number, -1);
}

TEST(sensor_names_ccd_is_numbered_from_one)
{
    CHECK_EQ(Classify(L"amd:ccd1").key, std::wstring(L"panel.tmp.zone.ccd"));
    CHECK_EQ(Classify(L"amd:ccd1").number, 1);
    CHECK_EQ(Classify(L"amd:ccd2").key, std::wstring(L"panel.tmp.zone.ccd"));
    CHECK_EQ(Classify(L"amd:ccd2").number, 2);
    CHECK_EQ(Classify(L"amd:ccd2").raw, std::wstring(L"amd:ccd2"));
}

TEST(sensor_names_board_sensor_and_fan_take_their_index)
{
    CHECK_EQ(Classify(L"ite:8689:temp3").key, std::wstring(L"panel.tmp.zone.board"));
    CHECK_EQ(Classify(L"ite:8689:temp3").number, 3);
    CHECK_EQ(Classify(L"ite:8689:fan1").key, std::wstring(L"panel.tmp.fan"));
    CHECK_EQ(Classify(L"ite:8689:fan1").number, 1);
}

TEST(sensor_names_memory_module_is_the_spd_address_slot)
{
    CHECK_EQ(Classify(L"spd:50").key, std::wstring(L"panel.tmp.zone.memory"));
    CHECK_EQ(Classify(L"spd:50").number, 1);
    CHECK_EQ(Classify(L"spd:51").number, 2);
    CHECK_EQ(Classify(L"spd:57").number, 8);
}

TEST(sensor_names_power_ids_map_to_their_rows)
{
    CHECK_EQ(Classify(L"cpu:package").key, std::wstring(L"panel.tmp.power.package"));
    CHECK_EQ(Classify(L"cpu:package").number, -1);
    CHECK_EQ(Classify(L"cpu:cores").key, std::wstring(L"panel.tmp.power.cores"));
    CHECK_EQ(Classify(L"cpu:dram").key, std::wstring(L"panel.tmp.power.dram"));
    CHECK_EQ(Classify(L"gpu:1").key, std::wstring(L"panel.tmp.power.gpu"));
    CHECK_EQ(Classify(L"gpu:1").number, 1);
}

TEST(sensor_names_malformed_ids_have_no_key)
{
    CHECK(Classify(L"amd:ccd").key.empty());
    CHECK(Classify(L"amd:ccdX").key.empty());
    CHECK(Classify(L"ite:x:tempZ").key.empty());
    CHECK(Classify(L"ite:8689:temp").key.empty());
    CHECK(Classify(L"ite:8689:fan").key.empty());
    CHECK(Classify(L"ite::temp1").key.empty());
    CHECK(Classify(L"spd:").key.empty());
    CHECK(Classify(L"spd:zz").key.empty());
    CHECK(Classify(L"spd:4f").key.empty());  // below the SPD5118 address range
    CHECK(Classify(L"spd:58").key.empty());  // above it
    CHECK(Classify(L"gpu:").key.empty());
    CHECK(Classify(L"gpu:x").key.empty());
    CHECK(Classify(L"cpu:package2").key.empty());
    CHECK(Classify(L"").key.empty());
    CHECK_EQ(Classify(L"amd:ccd").number, -1);
}

TEST(sensor_names_unmapped_ids_keep_the_raw_name)
{
    // ACPI thermal zones and macOS sensor names have no key: the caller shows the raw name.
    CHECK(Classify(L"\\_tz.tz10").key.empty());
    CHECK_EQ(Classify(L"\\_tz.tz10").number, -1);
    CHECK_EQ(Classify(L"\\_tz.tz10").raw, std::wstring(L"\\_tz.tz10"));
    CHECK(Classify(L"PMU tdie0").key.empty());
    CHECK_EQ(Classify(L"PMU tdie0").raw, std::wstring(L"PMU tdie0"));
}
