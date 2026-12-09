#pragma once
// The labels of the sensor rows of the Temperature and Power cards (contracts.md, "Sensor ids"). The core sends the raw id of
// a sensor as the label of a numbers entry; ClassifySensor maps it to a string key and the number that key formats, so the
// shell builds the words from its own string table. The core sends keys and numbers only, never words. No Win32 call: the
// rules are pure, so tests.exe checks them.

#include <string>

namespace vitalis {

// The label of one sensor row: the string key (for example "panel.tmp.zone.ccd") and the number the key formats ({0}), or -1
// when the key takes none. raw keeps the id as the core sent it, and is the label of a row whose id is not recognized.
struct SensorName {
    std::wstring key;   // empty when the id has no key: the shell shows raw instead
    int number = -1;    // the index in the key's text, e.g. the CCD index; -1 when none
    std::wstring raw;   // the raw id
};

// Maps a raw sensor id to its label. The ids are amd:tctl and intel:package (processor temperature), amd:ccd<i> (CCD i),
// ite:<chip hex>:temp<i> (board sensor i), ite:<chip hex>:fan<i> (fan i), spd:<hex address> (memory module, 1 at address 0x50
// up to 8 at 0x57), cpu:package, cpu:cores and cpu:dram (processor power parts) and gpu:<i> (GPU power). Any other id,
// malformed ids included, has an empty key: ACPI names such as \_tz.tz10 and macOS names are shown as they are.
SensorName ClassifySensor(const std::wstring& rawId);

}  // namespace vitalis
