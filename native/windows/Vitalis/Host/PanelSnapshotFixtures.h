#pragma once
// Built-in panel details of the offscreen panel renderer (Host/PanelSnapshot.cpp, Vitalis --render-panel). Each fixture is a
// vt_panel_details document as the core returns it (specs/archived/vitalis-system-monitor/contracts.md and
// crates/vitalis-core/src/panel.rs). The hardware model names are the owner's machine (the processor, an AMD Ryzen 7 9800X3D)
// or examples (the GPU and disk names). The readings are synthetic, not measurements: usages, temperatures, fan speeds, power,
// clocks, frame rates, rates, sizes, latency and the memory configuration (16 processors at 5,15 GHz, 64 GiB of DDR5 at 6000 MT/s) are
// fixture values. The texts are the core's (format.rs), in pt-BR: a decimal comma and a dot as group separator from 1000 up.
// Characters outside ASCII are JSON \u escapes, so this file stays ASCII.
//
// The state line of each hero follows its thresholds: cpu Normal (warn 70), cpu-hybrid Warning (warn 30, crit 60), mem Normal
// (warn 70), gpu Critical (crit 30), disk Warning (warn 70, crit 90), net No alert (no thresholds), tmp Normal (warn 80). The
// "-idle" fixtures are the same modules with an empty process list, so their card shows its empty line.
//
// Header only and free of Win32, so tests.exe checks the fixtures (Tests/panel_snapshot_tests.cpp).

#include <optional>
#include <string_view>

namespace vitalis::snapshot {

struct BuiltInFixture {
    std::string_view name;    // the --fixture name, e.g. "cpu-hybrid"
    std::string_view module;  // the module code the document is for, e.g. "cpu"
    std::string_view json;    // the vt_panel_details document
};

inline constexpr BuiltInFixture kBuiltInFixtures[] = {
    // cpu: the owner's processor, 16 processors of the performance class with varied usages. The clock, the temperature and
    // the power are numbers entries on Windows, so the subtitle is empty; the model is sent as its own field. The clock, the
    // power and the temperature are fixture values, not measurements.
    {"cpu", "cpu", R"JSON({
 "module": "cpu",
 "hero": {"value": 45.6, "unit": 1, "text": "46%", "state": 0, "warn": 70, "crit": 90},
 "subtitle": [],
 "numbers": [{"key": "user", "text": "33%"}, {"key": "system", "text": "13%"},
  {"key": "frequency", "text": "5,15 GHz", "history": {"unit": 5, "series": [{"key": "cpu.freq"}]}},
  {"key": "power", "text": "60,6 W"},
  {"key": "uptime", "text": "1:22:15:20"}, {"key": "temperature", "text": "71\u00b0"}],
 "processes": [
  {"name": "Navegador", "value": 17.7, "text": "17,7%"},
  {"name": "Code", "value": 9.4, "text": "9,4%"},
  {"name": "Steam", "value": 4.2, "text": "4,2%"},
  {"name": "vmmem", "value": 2.8, "text": "2,8%"}],
 "cores": [
  {"usage": 62.5, "class": "performance"}, {"usage": 48.1, "class": "performance"},
  {"usage": 71.0, "class": "performance"}, {"usage": 33.2, "class": "performance"},
  {"usage": 12.7, "class": "performance"}, {"usage": 88.4, "class": "performance"},
  {"usage": 45.0, "class": "performance"}, {"usage": 27.6, "class": "performance"},
  {"usage": 55.3, "class": "performance"}, {"usage": 19.8, "class": "performance"},
  {"usage": 66.9, "class": "performance"}, {"usage": 40.2, "class": "performance"},
  {"usage": 8.4, "class": "performance"}, {"usage": 91.5, "class": "performance"},
  {"usage": 36.7, "class": "performance"}, {"usage": 22.0, "class": "performance"}],
 "core_groups": {"performance": 45.6},
 "model": "AMD Ryzen 7 9800X3D"})JSON"},

    // cpu-hybrid: 14 processors, 6 performance and 8 efficiency, with the mean of each class.
    {"cpu-hybrid", "cpu", R"JSON({
 "module": "cpu",
 "hero": {"value": 39.6, "unit": 1, "text": "40%", "state": 1, "warn": 30, "crit": 60},
 "subtitle": [],
 "numbers": [
  {"key": "user", "text": "27%"}, {"key": "system", "text": "13%"},
  {"key": "frequency", "text": "5,30 GHz",
   "history": {"unit": 5, "series": [{"key": "cpu.freq.p", "role": 1}, {"key": "cpu.freq.e", "role": 2}]}},
  {"key": "uptime", "text": "0:03:05:09"},
  {"key": "efficiency_cores", "text": "24%"}, {"key": "performance_cores", "text": "60%"}],
 "processes": [
  {"name": "Navegador", "value": 11.2, "text": "11,2%"},
  {"name": "Discord", "value": 6.1, "text": "6,1%"},
  {"name": "Code", "value": 3.5, "text": "3,5%"},
  {"name": "svchost", "value": 1.9, "text": "1,9%"}],
 "cores": [
  {"usage": 72.3, "class": "performance"}, {"usage": 64.1, "class": "performance"},
  {"usage": 58.0, "class": "performance"}, {"usage": 81.6, "class": "performance"},
  {"usage": 35.2, "class": "performance"}, {"usage": 47.9, "class": "performance"},
  {"usage": 22.4, "class": "efficiency"}, {"usage": 30.0, "class": "efficiency"},
  {"usage": 18.7, "class": "efficiency"}, {"usage": 41.3, "class": "efficiency"},
  {"usage": 12.5, "class": "efficiency"}, {"usage": 26.9, "class": "efficiency"},
  {"usage": 33.0, "class": "efficiency"}, {"usage": 9.8, "class": "efficiency"}],
 "core_groups": {"performance": 59.9, "efficiency": 24.3},
 "model": "Intel Core i5-14600K"})JSON"},

    // cpu-idle: the owner's processor with no process above zero yet: the process card shows its empty line.
    {"cpu-idle", "cpu", R"JSON({
 "module": "cpu",
 "hero": {"value": 3.1, "unit": 1, "text": "3%", "state": 0, "warn": 70, "crit": 90},
 "subtitle": [],
 "numbers": [{"key": "user", "text": "2%"}, {"key": "system", "text": "1%"},
  {"key": "frequency", "text": "1,20 GHz", "history": {"unit": 5, "series": [{"key": "cpu.freq"}]}},
  {"key": "uptime", "text": "12:00:00:01"}],
 "processes": [],
 "core_groups": {"performance": 3.1},
 "model": "AMD Ryzen 7 9800X3D"})JSON"},

    // mem: 64 GiB of DDR5 at 6000 MT/s in two modules; the numbers and the processes by memory. The memory panel has no
    // subtitle: total_bytes is the physical total of the tick, and the hardware block gives the installed size.
    {"mem", "mem", R"JSON({
 "module": "mem",
 "hero": {"value": 61.1, "unit": 1, "text": "61%", "state": 0, "warn": 70, "crit": 90},
 "subtitle": [],
 "numbers": [
  {"key": "app", "text": "39,1 GiB", "history": {"unit": 1, "series": [{"key": "mem.used"}]}},
  {"key": "cached", "text": "14,6 GiB", "history": {"unit": 1, "series": [{"key": "mem.cached"}]}},
  {"key": "free", "text": "10,3 GiB"}, {"key": "commit", "text": "52,3 GiB / 80,1 GiB"},
  {"key": "swap", "text": "1,1 GiB / 4 GiB"}],
 "processes": [
  {"name": "Navegador", "value": 3221225472, "text": "3 GiB"},
  {"name": "Code", "value": 1610612736, "text": "1,5 GiB"},
  {"name": "Teams", "value": 1073741824, "text": "1 GiB"},
  {"name": "Steam", "value": 536870912, "text": "512 MiB"}],
 "total_bytes": 68610000000,
 "hardware": {"modules": 2, "installed_bytes": 68719476736, "type": "DDR5", "speed_mts": 6000}})JSON"},

    // mem-idle: the same memory with no process above zero yet.
    {"mem-idle", "mem", R"JSON({
 "module": "mem",
 "hero": {"value": 61.1, "unit": 1, "text": "61%", "state": 0, "warn": 70, "crit": 90},
 "subtitle": [],
 "numbers": [
  {"key": "app", "text": "39,1 GiB"}, {"key": "cached", "text": "14,6 GiB"},
  {"key": "free", "text": "10,3 GiB"}],
 "processes": [],
 "total_bytes": 68610000000,
 "hardware": {"modules": 2, "installed_bytes": 68719476736, "type": "DDR5", "speed_mts": 6000}})JSON"},

    // gpu: two GPUs, a discrete one (the busiest) and an integrated one; the frame rate is on. The discrete GPU is above its
    // critical limit (crit 30), so its state line is Critical.
    {"gpu", "gpu", R"JSON({
 "module": "gpu",
 "hero": {"value": 34.0, "unit": 1, "text": "34%", "state": 2, "warn": 20, "crit": 30},
 "subtitle": [],
 "numbers": [{"key": "fps", "text": "118 fps"}],
 "processes": [
  {"name": "cs2.exe", "value": 31.2, "text": "31,2%", "gpu_slot": 0},
  {"name": "dwm.exe", "value": 2.1, "text": "2,1%", "gpu_slot": 1},
  {"name": "msedge.exe", "value": 1.4, "text": "1,4%", "gpu_slot": 0}],
 "busiest_slot": 0,
 "gpus": [
  {"slot": 0, "name": "NVIDIA GeForce RTX 4070", "kind": "discrete", "usage": 34.0, "usage_text": "34%",
   "vram_used_text": "4,1 GiB", "vram_total_text": "12 GiB", "temperature_text": "52\u00b0",
   "clock_text": "2,50 GHz", "history_clock": {"unit": 5, "series": [{"key": "gpu.0.clock"}]},
   "power_text": "118 W", "fan_text": "1.240 rpm",
   "fields": ["usage", "vram", "temperature", "clock", "power", "fan"]},
  {"slot": 1, "name": "AMD Radeon(TM) Graphics", "kind": "integrated", "usage": 3.0, "usage_text": "3%",
   "vram_used_text": "0,6 GiB", "vram_total_text": "2 GiB", "temperature_text": "48\u00b0",
   "clock_text": "2,20 GHz", "fields": ["usage", "vram", "temperature", "clock"]}]})JSON"},

    // gpu-idle: the discrete GPU with no process using it yet: the card shows its empty line. The hero is the busiest GPU,
    // which is this one at 3 %.
    {"gpu-idle", "gpu", R"JSON({
 "module": "gpu",
 "hero": {"value": 3.0, "unit": 1, "text": "3%", "state": 0, "warn": 70, "crit": 90},
 "subtitle": [],
 "numbers": [{"key": "fps", "text": "118 fps"}],
 "processes": [],
 "busiest_slot": 0,
 "gpus": [
  {"slot": 0, "name": "NVIDIA GeForce RTX 4070", "kind": "discrete", "usage": 3.0, "usage_text": "3%",
   "vram_used_text": "4,1 GiB", "vram_total_text": "12 GiB", "temperature_text": "52\u00b0",
   "clock_text": "2,50 GHz", "power_text": "18 W", "fan_text": "1.240 rpm",
   "fields": ["usage", "vram", "temperature", "clock", "power", "fan"]}]})JSON"},

    // disk: three monitored disks; the system disk (C:) has the empty setting id, and the hero is the first disk, whose limits
    // (warn 70, crit 90) give Warning at 82,4 %. The subtitle is the free space of that first disk only, 94,3 GiB. The free
    // space of the three listed disks, 1,4 TiB in all, is free_total_bytes (94,3 GiB, D: 1,1 TiB and E: 213 GiB). Each disk
    // has its own temp_text (fixture values, not measurements); E: has none, as when the sensor gives no reading. Each disk
    // has the histories of its used, read and write rates and, when it has a temperature, of its temperature: the series are
    // disk.<volume_id>.<field> of its volume, as the core names them.
    {"disk", "disk", R"JSON({
 "module": "disk",
 "hero": {"value": 82.4, "unit": 1, "text": "82%", "state": 1, "warn": 70, "crit": 90},
 "subtitle": [{"key": "free", "text": "94,3 GiB"}],
 "numbers": [{"key": "read", "text": "3,2 MiB/s", "history": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\.read"}]}},
  {"key": "write", "text": "1,1 MiB/s", "history": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\.write"}]}}],
 "processes": [
  {"name": "SearchIndexer.exe", "value": 1048576.0, "text": "1 MiB/s"},
  {"name": "Code", "value": 524288.0, "text": "512 KiB/s"},
  {"name": "MsMpEng.exe", "value": 262144.0, "text": "256 KiB/s"}],
 "free_total_bytes": 1539423653069,
 "disks": [
  {"id": "", "volume_id": "\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\", "label": "C:", "used_pct": 82.4,
   "state": 1, "free_text": "94,3 GiB", "read_text": "3,2 MiB/s", "write_text": "1,1 MiB/s", "temp_text": "38\u00b0",
   "history_used": {"unit": 1, "series": [{"key": "disk.\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\.used"}]},
   "history_read": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\.read"}]},
   "history_write": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\.write"}]},
   "history_temp": {"unit": 4, "series": [{"key": "disk.\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\.temp"}]}},
  {"id": "\\\\?\\Volume{c7a2e9d4-61b8-4e3f-8d2a-0f5b9c6e7a13}\\", "volume_id": "\\\\?\\Volume{c7a2e9d4-61b8-4e3f-8d2a-0f5b9c6e7a13}\\",
   "label": "D:", "used_pct": 37.9, "state": 0, "free_text": "1,1 TiB", "read_text": "0 B/s", "write_text": "128 KiB/s", "temp_text": "41\u00b0",
   "history_used": {"unit": 1, "series": [{"key": "disk.\\\\?\\Volume{c7a2e9d4-61b8-4e3f-8d2a-0f5b9c6e7a13}\\.used"}]},
   "history_read": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{c7a2e9d4-61b8-4e3f-8d2a-0f5b9c6e7a13}\\.read"}]},
   "history_write": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{c7a2e9d4-61b8-4e3f-8d2a-0f5b9c6e7a13}\\.write"}]},
   "history_temp": {"unit": 4, "series": [{"key": "disk.\\\\?\\Volume{c7a2e9d4-61b8-4e3f-8d2a-0f5b9c6e7a13}\\.temp"}]}},
  {"id": "\\\\?\\Volume{9b4d1e7c-2a58-4c6f-b3e0-7d91f2a8c5e4}\\", "volume_id": "\\\\?\\Volume{9b4d1e7c-2a58-4c6f-b3e0-7d91f2a8c5e4}\\",
   "label": "E:", "used_pct": 58.4, "state": 0, "free_text": "213 GiB", "read_text": "0 B/s", "write_text": "64 KiB/s",
   "history_used": {"unit": 1, "series": [{"key": "disk.\\\\?\\Volume{9b4d1e7c-2a58-4c6f-b3e0-7d91f2a8c5e4}\\.used"}]},
   "history_read": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{9b4d1e7c-2a58-4c6f-b3e0-7d91f2a8c5e4}\\.read"}]},
   "history_write": {"unit": 3, "series": [{"key": "disk.\\\\?\\Volume{9b4d1e7c-2a58-4c6f-b3e0-7d91f2a8c5e4}\\.write"}]}}]})JSON"},

    // disk-idle: the system disk with no process reading or writing yet: the card shows its empty line.
    {"disk-idle", "disk", R"JSON({
 "module": "disk",
 "hero": {"value": 82.4, "unit": 1, "text": "82%", "state": 1, "warn": 70, "crit": 90},
 "subtitle": [],
 "numbers": [{"key": "read", "text": "0 B/s"}, {"key": "write", "text": "0 B/s"}],
 "processes": [],
 "free_total_bytes": 101253854003,
 "disks": [
  {"id": "", "volume_id": "\\\\?\\Volume{5e1c8f2a-0b3d-4f7e-9a61-2c4d8b7e1f90}\\", "label": "C:", "used_pct": 82.4,
   "state": 1, "free_text": "94,3 GiB", "read_text": "0 B/s", "write_text": "0 B/s"}]})JSON"},

    // net: the rates, the day totals and the latency; the process list is hidden (needs elevation, reason 9). The rates have
    // no thresholds, so the state line is Sem alerta. The link is an ethernet link at 2,5 Gbps, the link row of the numbers card.
    {"net", "net", R"JSON({
 "module": "net",
 "hero": {"value": 1887436.8, "unit": 3, "text": "1,8 MiB/s", "state": 4},
 "subtitle": [{"key": "connection", "code": "ethernet"}, {"key": "connected", "value": true}],
 "numbers": [
  {"key": "down", "text": "1,8 MiB/s", "history": {"unit": 3, "series": [{"key": "net.rx"}]}},
  {"key": "up", "text": "312 KiB/s", "history": {"unit": 3, "series": [{"key": "net.tx"}]}},
  {"key": "today_down", "text": "4,2 GiB"}, {"key": "today_up", "text": "1,1 GiB"},
  {"key": "latency", "text": "14 ms"}],
 "link": {"kind": "ethernet", "speed_text": "2,5 Gbps"},
 "processes_reason": 9})JSON"},

    // net-elevated: the same numbers over Wi-Fi (the 6 GHz band, channel 37, Wi-Fi 6E) with the processes that use the network
    // (the elevated mode). The card has its three rows and the fourth row empty.
    {"net-elevated", "net", R"JSON({
 "module": "net",
 "hero": {"value": 1887436.8, "unit": 3, "text": "1,8 MiB/s", "state": 4},
 "subtitle": [{"key": "connection", "code": "wifi"}, {"key": "connected", "value": true}],
 "numbers": [
  {"key": "down", "text": "1,8 MiB/s"}, {"key": "up", "text": "312 KiB/s"},
  {"key": "today_down", "text": "4,2 GiB"}, {"key": "today_up", "text": "1,1 GiB"},
  {"key": "latency", "text": "14 ms"}],
 "link": {"kind": "wifi", "standard": "wifi6e", "band": "6", "channel": 37},
 "processes": [
  {"name": "Navegador", "value": 3145728.0, "text": "3 MiB/s", "down_text": "2 MiB/s", "up_text": "1 MiB/s"},
  {"name": "Steam", "value": 1048576.0, "text": "1 MiB/s", "down_text": "1 MiB/s", "up_text": "0 B/s"},
  {"name": "OneDrive", "value": 262144.0, "text": "256 KiB/s", "down_text": "128 KiB/s", "up_text": "128 KiB/s"}]})JSON"},

    // net-idle: the elevated mode with no process using the network yet: the card shows its empty line.
    {"net-idle", "net", R"JSON({
 "module": "net",
 "hero": {"value": 0.0, "unit": 3, "text": "0 B/s", "state": 4},
 "subtitle": [{"key": "connection", "code": "ethernet"}, {"key": "connected", "value": true}],
 "numbers": [
  {"key": "down", "text": "0 B/s"}, {"key": "up", "text": "0 B/s"},
  {"key": "today_down", "text": "4,2 GiB"}, {"key": "today_up", "text": "1,1 GiB"},
  {"key": "latency", "text": "14 ms"}],
 "processes": []})JSON"},

    // tmp: the processor temperature (Tctl, 71 degrees) is the hero, under its limit of 80, so the state is Normal. The zones
    // are the processor, the two CPU dies, the board, the memory and the two ACPI sensors, hottest first, each with its kind.
    // The three fans follow, fastest first. The power is the GPU, the processor package and the cores, largest first, and
    // power_total is the sum of the package and the GPU (the cores are inside the package). There is no power_system, as on a
    // desktop without a system power reading. These are fixture values, not measurements. Each zone, fan and power row carries
    // its history as the core sends it (tmp.zone.<label> in Celsius, fan.<label> in rpm, pwr.<label> in watts, and pwr.total for
    // the total); the hero has none. The labels are the fixture's own.
    {"tmp", "tmp", R"JSON({
 "module": "tmp",
 "hero": {"value": 71.4, "unit": 4, "text": "71\u00b0", "state": 0, "warn": 80, "crit": 95},
 "subtitle": [],
 "numbers": [
  {"key": "zone_0", "text": "71\u00b0", "label": "amd:tctl", "kind": "cpu", "history": {"unit": 4, "series": [{"key": "tmp.zone.amd:tctl"}]}},
  {"key": "zone_1", "text": "68\u00b0", "label": "amd:ccd1", "kind": "cpu_die", "history": {"unit": 4, "series": [{"key": "tmp.zone.amd:ccd1"}]}},
  {"key": "zone_2", "text": "66\u00b0", "label": "amd:ccd2", "kind": "cpu_die", "history": {"unit": 4, "series": [{"key": "tmp.zone.amd:ccd2"}]}},
  {"key": "zone_3", "text": "52\u00b0", "label": "ite:8689:temp1", "kind": "board", "history": {"unit": 4, "series": [{"key": "tmp.zone.ite:8689:temp1"}]}},
  {"key": "zone_4", "text": "45\u00b0", "label": "ite:8689:temp2", "kind": "board", "history": {"unit": 4, "series": [{"key": "tmp.zone.ite:8689:temp2"}]}},
  {"key": "zone_5", "text": "43\u00b0", "label": "spd:50", "kind": "memory", "history": {"unit": 4, "series": [{"key": "tmp.zone.spd:50"}]}},
  {"key": "zone_6", "text": "41\u00b0", "label": "spd:52", "kind": "memory", "history": {"unit": 4, "series": [{"key": "tmp.zone.spd:52"}]}},
  {"key": "zone_7", "text": "39\u00b0", "label": "\\_tz.tz10", "kind": "acpi", "history": {"unit": 4, "series": [{"key": "tmp.zone.\\_tz.tz10"}]}},
  {"key": "zone_8", "text": "38\u00b0", "label": "ite:8689:temp3", "kind": "board", "history": {"unit": 4, "series": [{"key": "tmp.zone.ite:8689:temp3"}]}},
  {"key": "zone_9", "text": "34\u00b0", "label": "\\_tz.tz11", "kind": "acpi", "history": {"unit": 4, "series": [{"key": "tmp.zone.\\_tz.tz11"}]}},
  {"key": "fan_0", "text": "1.204 rpm", "label": "ite:8689:fan1", "history": {"unit": 7, "series": [{"key": "fan.ite:8689:fan1"}]}},
  {"key": "fan_1", "text": "1.018 rpm", "label": "ite:8689:fan2", "history": {"unit": 7, "series": [{"key": "fan.ite:8689:fan2"}]}},
  {"key": "fan_2", "text": "862 rpm", "label": "ite:8689:fan3", "history": {"unit": 7, "series": [{"key": "fan.ite:8689:fan3"}]}},
  {"key": "power_total", "text": "272,6 W", "sum": true, "history": {"unit": 6, "series": [{"key": "pwr.total"}]}},
  {"key": "power_0", "text": "212 W", "label": "gpu:0", "history": {"unit": 6, "series": [{"key": "pwr.gpu:0"}]}},
  {"key": "power_1", "text": "60,6 W", "label": "cpu:package", "history": {"unit": 6, "series": [{"key": "pwr.cpu:package"}]}},
  {"key": "power_2", "text": "38,2 W", "label": "cpu:cores", "history": {"unit": 6, "series": [{"key": "pwr.cpu:cores"}]}}]})JSON"},
};

// The fixture of that name, or nullopt. Names are case-sensitive.
inline std::optional<BuiltInFixture> FindBuiltInFixture(std::string_view name)
{
    for (const BuiltInFixture& fixture : kBuiltInFixtures) {
        if (fixture.name == name) {
            return fixture;
        }
    }
    return std::nullopt;
}

}  // namespace vitalis::snapshot
