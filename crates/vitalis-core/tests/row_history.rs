//! Tests of the series that the panel rows publish into the history store (popup-history-storage,
//! tasks T022 to T025). Each test opens a panel, so the panel-only sources are read, ticks a resident
//! core with scripted readings and then queries the history file for the key under test. A key that
//! was never recorded reads back as a gap.

mod common;

use common::{resident_options, SharedFake, TempDir, BASE_WALL_MS};
use serde_json::{json, Value};
use vitalis_core::catalog::{self, Module};
use vitalis_core::history::query::decode;
use vitalis_core::{Core, CoreOptions, Os};
use vitalis_sensors::{
    CoreTimes, CpuReading, DiskIoCounters, DiskReading, DiskTemp, EnergyReading, FanReading,
    FpsReading, GpuInfo, GpuKind, GpuReading, LatencyReading, MemoryPressure, MemoryReading,
    NetworkReading, PowerComponent, ThermalReading, VolumeInfo, ZoneKind,
};

const GIB: u64 = 1 << 30;

/// Wall-clock milliseconds of test second `second`.
fn wall(second: u64) -> i64 {
    BASE_WALL_MS + second as i64 * 1_000
}

/// A resident core on `dir` that runs as Windows.
fn windows_core(dir: &TempDir, fake: &SharedFake) -> Core {
    Core::new(resident_options(dir.path()), fake.handle()).expect("resident core")
}

/// A resident core on `dir` that runs as macOS.
fn macos_core(dir: &TempDir, fake: &SharedFake) -> Core {
    let options = CoreOptions {
        os: Os::Macos,
        ..resident_options(dir.path())
    };
    Core::new(options, fake.handle()).expect("resident core")
}

/// Opens `module` and ticks the core at test seconds 1 to `ticks`.
fn run(core: &mut Core, module: Module, ticks: u64) {
    core.set_panel(Some(module));
    for second in 1..=ticks {
        core.tick(second * 1_000, wall(second), 0).expect("tick");
    }
}

/// The mean of the values recorded under `key` in the 240 seconds that end at test second
/// `second`, or `None` when the key has no recorded value.
fn recorded(core: &Core, key: &str, second: u64) -> Option<f32> {
    let bytes = core
        .history_query(key, 240, 24, wall(second))
        .expect("history query");
    let result = decode(&bytes).expect("a decodable response");
    let mean = result.means[0];
    mean.is_finite().then_some(mean)
}

fn assert_close(actual: Option<f32>, expected: f32, what: &str) {
    let actual = actual.unwrap_or_else(|| panic!("{what} has no recorded value"));
    assert!(
        (actual - expected).abs() < 0.01,
        "{what}: {actual} is not {expected}"
    );
}

/// Sets `visible` and `keep_history_hidden` of the indicator `id`. The patch replaces the whole
/// indicators array.
fn set_indicator(core: &mut Core, id: &str, visible: bool, keep: bool) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        if item["id"] == id {
            item["visible"] = json!(visible);
            item["keep_history_hidden"] = json!(keep);
        }
    }
    let patch = json!({ "indicators": settings["indicators"] });
    core.settings_update(&patch.to_string())
        .expect("the patch is valid");
}

fn memory(used: u64, cached: u64, available: u64, swap: (u64, u64)) -> MemoryReading {
    MemoryReading {
        total_bytes: 8 * GIB,
        used_bytes: used,
        available_bytes: available,
        cached_bytes: cached,
        commit_used_bytes: 0,
        commit_limit_bytes: 0,
        swap_used_bytes: swap.0,
        swap_total_bytes: swap.1,
    }
}

// T022: memory rows.

#[test]
fn memory_rows_publish_app_cached_and_free_on_every_platform() {
    for macos in [false, true] {
        let dir = TempDir::new("rowhist-mem");
        let fake = SharedFake::new();
        // 4 GiB in use, 1 GiB cached, 2 GiB free, of 8 GiB. No commit counter on either platform.
        fake.with(|f| {
            f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (0, 0)))]);
        });
        let mut core = if macos {
            macos_core(&dir, &fake)
        } else {
            windows_core(&dir, &fake)
        };
        run(&mut core, Module::Mem, 2);
        // The app row charts `mem.used`, so the identical `mem.app` series is no longer published.
        assert_close(recorded(&core, "mem.used", 2), 50.0, "mem.used");
        assert!(
            recorded(&core, "mem.app", 2).is_none(),
            "mem.app duplicates mem.used"
        );
        assert_close(recorded(&core, "mem.cached", 2), 12.5, "mem.cached");
        assert_close(recorded(&core, "mem.free", 2), 25.0, "mem.free");
        assert!(
            recorded(&core, "mem.commit", 2).is_none(),
            "no commit counter, no commit series"
        );
    }
}

#[test]
fn memory_swap_is_published_only_while_there_is_swap() {
    let dir = TempDir::new("rowhist-swap-off");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (0, 0)))]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Mem, 2);
    assert!(recorded(&core, "mem.swap", 2).is_none());

    let dir = TempDir::new("rowhist-swap-on");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (GIB, 4 * GIB)))]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Mem, 2);
    assert_close(recorded(&core, "mem.swap", 2), 25.0, "mem.swap");
}

#[test]
fn memory_temperature_and_pressure_are_published_when_they_are_read() {
    let dir = TempDir::new("rowhist-mem-extras");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (0, 0)))]);
        f.script_memory_temp(vec![Ok(55.0)]);
        f.script_memory_pressure(vec![Ok(MemoryPressure {
            level: 1,
            percent: Some(42),
        })]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Mem, 2);
    assert_close(recorded(&core, "mem.temp", 2), 55.0, "mem.temp");
    assert_close(recorded(&core, "mem.pressure", 2), 42.0, "mem.pressure");
}

#[test]
fn memory_pressure_without_a_percent_has_no_series() {
    let dir = TempDir::new("rowhist-mem-level-only");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (0, 0)))]);
        f.script_memory_pressure(vec![Ok(MemoryPressure {
            level: 2,
            percent: None,
        })]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Mem, 2);
    assert!(recorded(&core, "mem.pressure", 2).is_none());
}

#[test]
fn memory_series_are_not_recorded_while_the_memory_indicator_is_not_kept() {
    let dir = TempDir::new("rowhist-mem-gate");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (GIB, 4 * GIB)))]);
        f.script_memory_temp(vec![Ok(55.0)]);
    });
    let mut core = macos_core(&dir, &fake);
    set_indicator(&mut core, "mem", false, false);
    set_indicator(&mut core, "tmp", false, false);
    run(&mut core, Module::Mem, 2);
    for key in ["mem.cached", "mem.free", "mem.swap", "mem.temp"] {
        assert!(recorded(&core, key, 2).is_none(), "{key} is not kept");
    }
}

#[test]
fn memory_temperature_is_also_kept_by_the_temperature_indicator() {
    let dir = TempDir::new("rowhist-mem-temp-tmp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(memory(4 * GIB, GIB, 2 * GIB, (0, 0)))]);
        f.script_memory_temp(vec![Ok(55.0)]);
    });
    let mut core = macos_core(&dir, &fake);
    set_indicator(&mut core, "mem", false, false);
    set_indicator(&mut core, "tmp", true, true);
    run(&mut core, Module::Mem, 2);
    assert_close(recorded(&core, "mem.temp", 2), 55.0, "mem.temp");
    assert!(recorded(&core, "mem.cached", 2).is_none());
}

// T023: the CPU family.

/// Four logical cores: two of class 0 and two of class 1, each pair with the cumulative
/// `(busy, idle)` ticks of its class.
fn four_cores(low: (u64, u64), high: (u64, u64)) -> Vec<CoreTimes> {
    let core = |class: u8, (busy, idle): (u64, u64)| CoreTimes {
        idle_ticks: idle,
        busy_ticks: busy,
        efficiency_class: class,
    };
    vec![core(0, low), core(0, low), core(1, high), core(1, high)]
}

fn cpu_with(cores: Vec<CoreTimes>, step: u64) -> CpuReading {
    CpuReading {
        idle_ticks: 1_000 + 50 * step,
        kernel_ticks: 2_000 + 100 * step,
        user_ticks: 500 + 50 * step,
        cores,
        frequency_mhz: None,
        max_frequency_mhz: None,
        class_frequency_mhz: Vec::new(),
    }
}

#[test]
fn cpu_class_usage_is_published_from_the_busy_time_of_each_class() {
    let dir = TempDir::new("rowhist-class");
    let fake = SharedFake::new();
    // Between the two readings the class 0 cores are busy 58 of 100 ticks and the class 1 cores
    // 51 of 100: the same numbers as the CPU panel shows as efficiency and performance cores.
    fake.with(|f| {
        f.script_cpu(vec![
            Ok(cpu_with(four_cores((100, 100), (100, 100)), 0)),
            Ok(cpu_with(four_cores((158, 142), (151, 149)), 1)),
        ]);
    });
    let mut core = windows_core(&dir, &fake);
    run(&mut core, Module::Cpu, 2);
    assert_close(recorded(&core, "cpu.class.e", 2), 58.0, "cpu.class.e");
    assert_close(recorded(&core, "cpu.class.p", 2), 51.0, "cpu.class.p");
}

#[test]
fn a_processor_with_one_class_has_no_class_series() {
    let dir = TempDir::new("rowhist-one-class");
    let fake = SharedFake::new();
    let single = |busy: u64, idle: u64| {
        (0..4)
            .map(|_| CoreTimes {
                idle_ticks: idle,
                busy_ticks: busy,
                efficiency_class: 0,
            })
            .collect::<Vec<_>>()
    };
    fake.with(|f| {
        f.script_cpu(vec![
            Ok(cpu_with(single(100, 100), 0)),
            Ok(cpu_with(single(160, 140), 1)),
        ]);
    });
    let mut core = windows_core(&dir, &fake);
    run(&mut core, Module::Cpu, 2);
    assert!(recorded(&core, "cpu.class.e", 2).is_none());
    assert!(recorded(&core, "cpu.class.p", 2).is_none());
}

#[test]
fn cpu_class_series_follow_the_cpu_indicator() {
    let dir = TempDir::new("rowhist-class-gate");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_cpu(vec![
            Ok(cpu_with(four_cores((100, 100), (100, 100)), 0)),
            Ok(cpu_with(four_cores((158, 142), (151, 149)), 1)),
        ]);
    });
    let mut core = windows_core(&dir, &fake);
    set_indicator(&mut core, "cpu", false, false);
    run(&mut core, Module::Cpu, 2);
    assert!(recorded(&core, "cpu.class.e", 2).is_none());
    assert!(recorded(&core, "cpu.class.p", 2).is_none());
}

fn thermal(zones: &[(&str, f32)]) -> ThermalReading {
    ThermalReading {
        hottest_c: zones.iter().map(|zone| zone.1).fold(f32::MIN, f32::max),
        zones: zones.iter().map(|zone| zone.1).collect(),
        zone_names: zones.iter().map(|zone| zone.0.to_owned()).collect(),
        zone_kinds: vec![ZoneKind::Other; zones.len()],
        cpu_c: None,
    }
}

fn energy(components: &[(&str, f32)], system_w: Option<f32>) -> EnergyReading {
    EnergyReading {
        components: components
            .iter()
            .map(|&(name, watts)| PowerComponent {
                name: name.to_owned(),
                watts,
            })
            .collect(),
        system_w,
    }
}

#[test]
fn the_cpu_indicator_alone_keeps_the_hottest_temperature_and_the_cpu_rail() {
    let dir = TempDir::new("rowhist-cpu-only");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_cpu(vec![Ok(cpu_with(Vec::new(), 0))]);
        f.script_thermal(vec![Ok(thermal(&[("PMU tdie1", 61.0)]))]);
        f.script_energy(vec![Ok(energy(
            &[("CPU Energy", 5.0), ("GPU Energy", 3.0)],
            Some(12.0),
        ))]);
    });
    let mut core = macos_core(&dir, &fake);
    set_indicator(&mut core, "tmp", false, false);
    run(&mut core, Module::Cpu, 2);
    assert_close(recorded(&core, "tmp.max", 2), 61.0, "tmp.max");
    assert_close(recorded(&core, "pwr.CPU Energy", 2), 5.0, "pwr.CPU Energy");
    for key in [
        "pwr.GPU Energy",
        "pwr.total",
        "pwr.system",
        "tmp.zone.PMU tdie1",
    ] {
        assert!(
            recorded(&core, key, 2).is_none(),
            "{key} belongs to the Temperature indicator"
        );
    }
}

// T024: the Temperature family.

#[test]
fn temperature_panel_rows_publish_zones_fans_and_power() {
    let dir = TempDir::new("rowhist-tmp");
    let fake = SharedFake::new();
    fake.with(|f| {
        // Two zones share a label that holds a comma, and the third one has no name.
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 70.0,
            zones: vec![50.0, 60.0, 70.0],
            zone_names: vec!["a,b".to_owned(), "a,b".to_owned(), "  ".to_owned()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
        f.script_fans(vec![Ok(vec![
            FanReading {
                name: Some("Left".to_owned()),
                rpm: 1500.0,
                min_rpm: None,
                max_rpm: None,
            },
            FanReading {
                name: None,
                rpm: 1800.0,
                min_rpm: None,
                max_rpm: None,
            },
        ])]);
        f.script_energy(vec![Ok(energy(
            &[("CPU Energy", 5.0), ("GPU Energy", 3.0)],
            Some(12.0),
        ))]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Tmp, 2);
    assert_close(recorded(&core, "tmp.zone.a_b", 2), 50.0, "first zone");
    assert_close(recorded(&core, "tmp.zone.a_b#2", 2), 60.0, "duplicate zone");
    assert_close(recorded(&core, "tmp.zone.Zone 3", 2), 70.0, "unnamed zone");
    assert_close(recorded(&core, "fan.Left", 2), 1500.0, "named fan");
    assert_close(recorded(&core, "fan.Fan 2", 2), 1800.0, "unnamed fan");
    assert_close(recorded(&core, "pwr.CPU Energy", 2), 5.0, "cpu rail");
    assert_close(recorded(&core, "pwr.GPU Energy", 2), 3.0, "gpu rail");
    assert_close(recorded(&core, "pwr.total", 2), 8.0, "total");
    assert_close(recorded(&core, "pwr.system", 2), 12.0, "system");
}

#[test]
fn a_rail_named_total_does_not_take_the_key_of_the_total() {
    let dir = TempDir::new("rowhist-total-rail");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(thermal(&[("TZ", 40.0)]))]);
        f.script_energy(vec![Ok(energy(
            &[("CPU Energy", 5.0), ("total", 9.0)],
            None,
        ))]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Tmp, 2);
    assert_close(recorded(&core, "pwr.total", 2), 14.0, "the total");
    assert_close(recorded(&core, "pwr.total#2", 2), 9.0, "the renamed rail");
}

#[test]
fn temperature_rows_follow_the_temperature_indicator() {
    let dir = TempDir::new("rowhist-tmp-gate");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(thermal(&[("PMU tdie1", 61.0)]))]);
        f.script_fans(vec![Ok(vec![FanReading {
            name: Some("Left".to_owned()),
            rpm: 1500.0,
            min_rpm: None,
            max_rpm: None,
        }])]);
        f.script_energy(vec![Ok(energy(&[("CPU Energy", 5.0)], Some(12.0)))]);
    });
    let mut core = macos_core(&dir, &fake);
    set_indicator(&mut core, "tmp", false, false);
    set_indicator(&mut core, "cpu", false, false);
    run(&mut core, Module::Tmp, 2);
    for key in [
        "tmp.max",
        "tmp.zone.PMU tdie1",
        "fan.Left",
        "pwr.CPU Energy",
        "pwr.total",
        "pwr.system",
    ] {
        assert!(recorded(&core, key, 2).is_none(), "{key} is not kept");
    }
}

#[test]
fn power_readings_that_are_not_numbers_are_not_published() {
    let dir = TempDir::new("rowhist-nan");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(thermal(&[("PMU tdie1", f32::NAN), ("b", 40.0)]))]);
        f.script_energy(vec![Ok(energy(
            &[("CPU Energy", f32::NAN), ("GPU Energy", 3.0)],
            None,
        ))]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Tmp, 2);
    assert!(recorded(&core, "tmp.zone.PMU tdie1", 2).is_none());
    assert_close(
        recorded(&core, "tmp.zone.b", 2),
        40.0,
        "the zone with a value",
    );
    assert!(recorded(&core, "pwr.CPU Energy", 2).is_none());
    assert_close(
        recorded(&core, "pwr.GPU Energy", 2),
        3.0,
        "the rail with a value",
    );
}

// T025: disk, network, GPU.

const SYSTEM_VOLUME: &str = "sys-vol";

fn volume(id: &str, system: bool, physical_disk: u32) -> VolumeInfo {
    VolumeInfo {
        id: id.to_owned(),
        mount: if system { "/" } else { "/Volumes/Data" }.to_owned(),
        name: id.to_owned(),
        system,
        connected: true,
        total_bytes: 100 * GIB,
        free_bytes: Some(60 * GIB),
        physical_disk: Some(physical_disk),
    }
}

fn script_two_volumes(fake: &SharedFake) {
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes: vec![volume(SYSTEM_VOLUME, true, 0), volume("vol-d", false, 1)],
            io: vec![
                DiskIoCounters {
                    physical_disk: 0,
                    read_bytes: 0,
                    write_bytes: 0,
                },
                DiskIoCounters {
                    physical_disk: 1,
                    read_bytes: 0,
                    write_bytes: 0,
                },
            ],
        })]);
    });
}

#[test]
fn disk_temperature_is_published_per_volume() {
    let dir = TempDir::new("rowhist-disk-temp");
    let fake = SharedFake::new();
    script_two_volumes(&fake);
    fake.with(|f| {
        f.script_disk_temp(vec![Ok(41.0)]);
        f.script_disk_temps(vec![DiskTemp {
            physical_disk: 1,
            celsius: 47.0,
        }]);
    });
    let mut core = windows_core(&dir, &fake);
    core.settings_update(
        &json!({"disks": [
            {"slot": 0, "id": "", "label": "SSD"},
            {"slot": 1, "id": "vol-d", "label": "HD"}
        ]})
        .to_string(),
    )
    .expect("the disks are valid");
    run(&mut core, Module::Disk, 2);
    // The listed physical disk gives its own value; the system volume keeps the internal disk value.
    assert_close(
        recorded(&core, &catalog::series_disk("vol-d", "temp"), 2),
        47.0,
        "disk temperature of vol-d",
    );
    assert_close(
        recorded(&core, &catalog::series_disk(SYSTEM_VOLUME, "temp"), 2),
        41.0,
        "disk temperature of the system volume",
    );
}

#[test]
fn a_mount_path_with_a_comma_gives_a_disk_series_the_query_can_read() {
    // The fallback volume id is `mount:<path>`, and the history query splits its list on commas.
    let id = "mount:/Volumes/Backup, 2024";
    let dir = TempDir::new("rowhist-disk-comma");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes: vec![volume(SYSTEM_VOLUME, true, 0), volume(id, false, 1)],
            io: vec![
                DiskIoCounters {
                    physical_disk: 0,
                    read_bytes: 0,
                    write_bytes: 0,
                },
                DiskIoCounters {
                    physical_disk: 1,
                    read_bytes: 0,
                    write_bytes: 0,
                },
            ],
        })]);
    });
    let mut core = macos_core(&dir, &fake);
    core.settings_update(
        &json!({"disks": [
            {"slot": 0, "id": "", "label": "SSD"},
            {"slot": 1, "id": id, "label": "BK"}
        ]})
        .to_string(),
    )
    .expect("the disks are valid");
    run(&mut core, Module::Disk, 3);
    let key = catalog::series_disk(id, "used");
    assert!(!key.contains(','), "{key}");
    assert_close(recorded(&core, &key, 3), 40.0, "used space of the mount");
    assert!(recorded(&core, &catalog::series_disk(id, "read"), 3).is_some());
}

#[test]
fn disk_temperature_follows_the_disk_indicator() {
    let dir = TempDir::new("rowhist-disk-temp-gate");
    let fake = SharedFake::new();
    script_two_volumes(&fake);
    fake.with(|f| {
        f.script_disk_temp(vec![Ok(41.0)]);
    });
    let mut core = windows_core(&dir, &fake);
    set_indicator(&mut core, "disk:0", false, false);
    run(&mut core, Module::Disk, 2);
    assert!(recorded(&core, &catalog::series_disk(SYSTEM_VOLUME, "temp"), 2).is_none());
}

fn wifi_network() -> NetworkReading {
    NetworkReading {
        interfaces: vec![vitalis_sensors::InterfaceCounters {
            id: 1,
            rx_bytes: 0,
            tx_bytes: 0,
        }],
        connection: vitalis_sensors::ConnectionKind::Wifi,
        connected: true,
        interface_changed: false,
    }
}

#[test]
fn wifi_temperature_is_published_only_when_it_is_in_range() {
    let dir = TempDir::new("rowhist-wifi");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Ok(wifi_network())]);
        f.script_wifi_temp(vec![Ok(52.0)]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Net, 2);
    assert_close(recorded(&core, "net.wifi_temp", 2), 52.0, "net.wifi_temp");

    let dir = TempDir::new("rowhist-wifi-range");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Ok(wifi_network())]);
        f.script_wifi_temp(vec![Ok(0.0)]);
    });
    let mut core = macos_core(&dir, &fake);
    run(&mut core, Module::Net, 2);
    assert!(recorded(&core, "net.wifi_temp", 2).is_none());
}

#[test]
fn latency_is_published_only_while_it_is_enabled() {
    let dir = TempDir::new("rowhist-latency");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Ok(wifi_network())]);
        f.script_latency(vec![Ok(LatencyReading { ms: 18.5 })]);
    });
    let mut core = windows_core(&dir, &fake);
    run(&mut core, Module::Net, 2);
    assert!(
        recorded(&core, "net.latency", 2).is_none(),
        "latency is off by default"
    );

    core.settings_update(&json!({"latency": {"enabled": true}}).to_string())
        .expect("valid");
    core.tick(3_000, wall(3), 0).expect("tick");
    core.tick(4_000, wall(4), 0).expect("tick");
    assert_close(recorded(&core, "net.latency", 4), 18.5, "net.latency");
}

fn gpu_info() -> GpuInfo {
    GpuInfo {
        slot: 0,
        name: "Test GPU".to_owned(),
        kind: GpuKind::Discrete,
        usage_pct: Some(10.0),
        vram_used_bytes: None,
        vram_total_bytes: None,
        temperature_c: None,
        clock_mhz: Some(1_800.0),
        power_w: Some(95.5),
        fan_rpm: Some(1_200.0),
    }
}

#[test]
fn gpu_clock_power_and_fan_are_published_in_base_units() {
    let dir = TempDir::new("rowhist-gpu-detail");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![gpu_info()],
        })]);
    });
    let mut core = windows_core(&dir, &fake);
    run(&mut core, Module::Gpu, 2);
    assert_close(
        recorded(&core, "gpu.0.clock", 2).map(|hz| hz / 1e6),
        1_800.0,
        "gpu.0.clock in MHz",
    );
    assert_close(recorded(&core, "gpu.0.power", 2), 95.5, "gpu.0.power");
    assert_close(recorded(&core, "gpu.0.fan", 2), 1_200.0, "gpu.0.fan");
}

#[test]
fn gpu_detail_series_follow_the_gpu_indicators() {
    let dir = TempDir::new("rowhist-gpu-gate");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![gpu_info()],
        })]);
    });
    let mut core = windows_core(&dir, &fake);
    for id in ["gpu", "vram", "gtp"] {
        set_indicator(&mut core, id, false, false);
    }
    run(&mut core, Module::Gpu, 2);
    for key in ["gpu.0.clock", "gpu.0.power", "gpu.0.fan"] {
        assert!(recorded(&core, key, 2).is_none(), "{key} is not kept");
    }
}

#[test]
fn frame_rate_is_published_only_while_it_is_enabled() {
    let dir = TempDir::new("rowhist-fps");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![gpu_info()],
        })]);
        f.script_fps(vec![Ok(FpsReading { fps: 27.0 })]);
    });
    let mut core = windows_core(&dir, &fake);
    run(&mut core, Module::Gpu, 2);
    assert!(
        recorded(&core, "gpu.fps", 2).is_none(),
        "frame rate is off by default"
    );

    core.settings_update(&json!({"fps": {"enabled": true}}).to_string())
        .expect("valid");
    core.tick(3_000, wall(3), 0).expect("tick");
    core.tick(4_000, wall(4), 0).expect("tick");
    assert_close(recorded(&core, "gpu.fps", 4), 27.0, "gpu.fps");
}

// The units of the new keys come from `catalog::series_unit`.

#[test]
fn every_published_key_has_a_unit() {
    for key in [
        "mem.app",
        "mem.cached",
        "mem.free",
        "mem.swap",
        "mem.temp",
        "mem.pressure",
        "cpu.class.p",
        "cpu.class.e",
        "tmp.zone.CPU",
        "fan.Left",
        "pwr.CPU Energy",
        "pwr.total",
        "pwr.system",
        "net.wifi_temp",
        "net.latency",
        "gpu.fps",
        "gpu.0.clock",
        "gpu.0.power",
        "gpu.0.fan",
        "disk.vol-d.temp",
    ] {
        assert!(catalog::series_unit(key).is_some(), "{key} has no unit");
    }
}

mod cpu_frequency {
    //! The CPU clock series (US-004, FR-031a): one series for a single clock class, `cpu.freq.p`
    //! and `cpu.freq.e` for two or more. The values are Hertz (MHz x 1e6).

    use super::*;

    /// Two CPU readings; the second one carries the clocks under test.
    fn script(fake: &SharedFake, classes: Vec<(u8, f32)>, average_mhz: Option<f32>) {
        fake.with(|f| {
            let mut second = cpu_with(four_cores((158, 142), (151, 149)), 1);
            second.class_frequency_mhz = classes;
            second.frequency_mhz = average_mhz;
            f.script_cpu(vec![
                Ok(cpu_with(four_cores((100, 100), (100, 100)), 0)),
                Ok(second),
            ]);
        });
    }

    fn assert_hertz(actual: Option<f32>, expected_mhz: f32, what: &str) {
        let hertz = actual.unwrap_or_else(|| panic!("{what} has no recorded value"));
        let expected = f64::from(expected_mhz) * 1e6;
        assert!(
            (f64::from(hertz) - expected).abs() <= expected * 1e-6,
            "{what}: {hertz} is not {expected}"
        );
    }

    #[test]
    fn one_class_publishes_cpu_freq_only() {
        let dir = TempDir::new("rowhist-freq-one");
        let fake = SharedFake::new();
        script(&fake, vec![(0, 3200.0)], Some(3200.0));
        let mut core = windows_core(&dir, &fake);
        run(&mut core, Module::Cpu, 2);
        assert_hertz(recorded(&core, "cpu.freq", 2), 3200.0, "cpu.freq");
        assert!(recorded(&core, "cpu.freq.p", 2).is_none());
        assert!(recorded(&core, "cpu.freq.e", 2).is_none());
    }

    #[test]
    fn two_classes_publish_the_performance_and_efficiency_clocks() {
        let dir = TempDir::new("rowhist-freq-two");
        let fake = SharedFake::new();
        script(&fake, vec![(0, 2100.0), (1, 3200.0)], Some(2650.0));
        let mut core = windows_core(&dir, &fake);
        run(&mut core, Module::Cpu, 2);
        assert_hertz(recorded(&core, "cpu.freq.p", 2), 3200.0, "cpu.freq.p");
        assert_hertz(recorded(&core, "cpu.freq.e", 2), 2100.0, "cpu.freq.e");
        assert!(recorded(&core, "cpu.freq", 2).is_none());
    }

    #[test]
    fn three_classes_keep_the_highest_and_the_lowest() {
        let dir = TempDir::new("rowhist-freq-three");
        let fake = SharedFake::new();
        script(
            &fake,
            vec![(0, 1000.0), (1, 2000.0), (2, 4100.0)],
            Some(2366.0),
        );
        let mut core = windows_core(&dir, &fake);
        run(&mut core, Module::Cpu, 2);
        assert_hertz(recorded(&core, "cpu.freq.p", 2), 4100.0, "cpu.freq.p");
        assert_hertz(recorded(&core, "cpu.freq.e", 2), 1000.0, "cpu.freq.e");
    }

    #[test]
    fn a_reading_with_only_the_average_publishes_cpu_freq() {
        let dir = TempDir::new("rowhist-freq-average");
        let fake = SharedFake::new();
        script(&fake, Vec::new(), Some(2800.0));
        let mut core = windows_core(&dir, &fake);
        run(&mut core, Module::Cpu, 2);
        assert_hertz(recorded(&core, "cpu.freq", 2), 2800.0, "cpu.freq");
        assert!(recorded(&core, "cpu.freq.p", 2).is_none());
    }

    #[test]
    fn no_clock_publishes_no_frequency_series() {
        let dir = TempDir::new("rowhist-freq-none");
        let fake = SharedFake::new();
        script(&fake, Vec::new(), None);
        let mut core = windows_core(&dir, &fake);
        run(&mut core, Module::Cpu, 2);
        for key in ["cpu.freq", "cpu.freq.p", "cpu.freq.e"] {
            assert!(recorded(&core, key, 2).is_none(), "{key}");
        }
    }

    #[test]
    fn the_frequency_series_follow_the_cpu_indicator() {
        let dir = TempDir::new("rowhist-freq-gate");
        let fake = SharedFake::new();
        script(&fake, vec![(0, 2100.0), (1, 3200.0)], Some(2650.0));
        let mut core = windows_core(&dir, &fake);
        set_indicator(&mut core, "cpu", false, false);
        run(&mut core, Module::Cpu, 2);
        for key in ["cpu.freq", "cpu.freq.p", "cpu.freq.e"] {
            assert!(recorded(&core, key, 2).is_none(), "{key}");
        }
    }
}

// T028 to T031: the background history (popup-history-storage, US-003, US-005, US-006).
mod background_history {
    use super::{
        energy, gpu_info, macos_core, script_two_volumes, thermal, wall, wifi_network,
        windows_core, GIB,
    };
    use crate::common::{cpu, SharedFake, TempDir, BASE_WALL_MS};
    use serde_json::{json, Value};
    use std::fs;
    use vitalis_core::catalog::{self, Module};
    use vitalis_core::history::file::{HistoryFile, HISTORY_FILE};
    use vitalis_core::history::query::{decode, query_checked};
    use vitalis_core::history::store::HistoryStore;
    use vitalis_core::planner::Planner;
    use vitalis_core::settings::Settings;
    use vitalis_core::Core;
    use vitalis_sensors::{
        DiskHealth, DiskHealthStatus, FanReading, GpuReading, MemoryInfo, MemoryPressure, NetLink,
        NetProcessRow, ProcessReading, ProcessUsage, SourceSet,
    };

    /// Every source flag, with its name for the failure messages.
    const ALL_SOURCES: [(&str, SourceSet); 27] = [
        ("CPU", SourceSet::CPU),
        ("CPU_DETAIL", SourceSet::CPU_DETAIL),
        ("CPU_CORES", SourceSet::CPU_CORES),
        ("CPU_MODEL", SourceSet::CPU_MODEL),
        ("MEMORY", SourceSet::MEMORY),
        ("MEMORY_INFO", SourceSet::MEMORY_INFO),
        ("MEMORY_PRESSURE", SourceSet::MEMORY_PRESSURE),
        ("MEM_TEMP", SourceSet::MEM_TEMP),
        ("DISK_SPACE", SourceSet::DISK_SPACE),
        ("DISK_IO", SourceSet::DISK_IO),
        ("DISK_HEALTH", SourceSet::DISK_HEALTH),
        ("DISK_TEMP", SourceSet::DISK_TEMP),
        ("NETWORK", SourceSet::NETWORK),
        ("NET_PROCESSES", SourceSet::NET_PROCESSES),
        ("NET_LINK", SourceSet::NET_LINK),
        ("WIFI_TEMP", SourceSet::WIFI_TEMP),
        ("GPU", SourceSet::GPU),
        ("GPU_DETAIL", SourceSet::GPU_DETAIL),
        ("GPU_VRAM", SourceSet::GPU_VRAM),
        ("GPU_TEMP", SourceSet::GPU_TEMP),
        ("THERMAL", SourceSet::THERMAL),
        ("FANS", SourceSet::FANS),
        ("ENERGY", SourceSet::ENERGY),
        ("PROCESSES", SourceSet::PROCESSES),
        ("UPTIME", SourceSet::UPTIME),
        ("LATENCY", SourceSet::LATENCY),
        ("FPS", SourceSet::FPS),
    ];

    /// The sources that never reach `keep`, and reach `read` only through the open panel that needs
    /// them (contracts section 6).
    const PANEL_ONLY_TEXT: [(&str, SourceSet); 7] = [
        ("PROCESSES", SourceSet::PROCESSES),
        ("NET_PROCESSES", SourceSet::NET_PROCESSES),
        ("DISK_HEALTH", SourceSet::DISK_HEALTH),
        ("NET_LINK", SourceSet::NET_LINK),
        ("UPTIME", SourceSet::UPTIME),
        ("CPU_MODEL", SourceSet::CPU_MODEL),
        ("MEMORY_INFO", SourceSet::MEMORY_INFO),
    ];

    const MODULES: [Module; 6] = [
        Module::Cpu,
        Module::Gpu,
        Module::Mem,
        Module::Disk,
        Module::Net,
        Module::Tmp,
    ];

    /// Makes exactly the indicators in `monitored` visible and kept, and every other one neither.
    fn monitor_only(core: &mut Core, monitored: &[&str]) {
        let mut settings: Value =
            serde_json::from_str(&core.settings_json()).expect("settings JSON");
        for item in settings["indicators"]
            .as_array_mut()
            .expect("indicators array")
        {
            let on = monitored.contains(&item["id"].as_str().expect("indicator id"));
            item["visible"] = json!(on);
            item["keep_history_hidden"] = json!(on);
        }
        let patch = json!({ "indicators": settings["indicators"] });
        core.settings_update(&patch.to_string())
            .expect("the patch is valid");
    }

    fn set_history_interval(core: &mut Core, seconds: u32) {
        core.settings_update(&json!({ "history_interval_s": seconds }).to_string())
            .expect("the interval is valid");
    }

    /// Ticks the core at test seconds `from` to `to` (exclusive), one per second.
    fn tick_range(core: &mut Core, from: u64, to: u64) {
        for second in from..to {
            core.tick(second * 1_000, wall(second), 0).expect("tick");
        }
    }

    /// The 10 s tier: the `bars` buckets that end at test second `end`.
    fn buckets(core: &Core, key: &str, bars: u32, end: u64) -> Vec<f32> {
        let bytes = core
            .history_query(key, bars * 10, bars, wall(end))
            .expect("history query");
        decode(&bytes).expect("a decodable response").avg[0].clone()
    }

    /// The series keys that `dir` lists after the core that owned it was closed.
    fn stored_keys(core: &mut Core, dir: &TempDir) -> Vec<String> {
        core.close();
        let (store, _) = HistoryStore::open(dir.path(), (BASE_WALL_MS / 1_000) as u64 + 100_000)
            .expect("open the history file");
        store.file().series_keys()
    }

    /// Scripts the readings of the Temperature and CPU modules.
    fn script_cpu_and_tmp(fake: &SharedFake, ticks: usize) {
        fake.with(|f| {
            f.script_cpu((0..ticks as u64).map(cpu).collect());
            f.script_thermal(vec![Ok(thermal(&[("PMU tdie1", 61.0), ("GPU", 50.0)]))]);
            f.script_fans(vec![Ok(vec![FanReading {
                name: Some("Left".to_owned()),
                rpm: 1_500.0,
                min_rpm: None,
                max_rpm: None,
            }])]);
            f.script_energy(vec![Ok(energy(
                &[("CPU Energy", 5.0), ("GPU Energy", 3.0)],
                Some(12.0),
            ))]);
            f.script_memory_temp(vec![Ok(55.0)]);
            f.script_wifi_temp(vec![Ok(52.0)]);
        });
    }

    /// The series that the `cpu` and `tmp` modules publish and the fake can script.
    const CPU_AND_TMP_SERIES: [&str; 11] = [
        "cpu.user",
        "cpu.system",
        "tmp.max",
        "tmp.zone.PMU tdie1",
        "tmp.zone.GPU",
        "fan.Left",
        "pwr.CPU Energy",
        "pwr.GPU Energy",
        "pwr.total",
        "pwr.system",
        "mem.temp",
    ];

    /// The sources that only the background read feeds when `cpu` and `tmp` are monitored: the
    /// indicators read `CPU` and `THERMAL` on every tick.
    const BACKGROUND_ONLY: [(&str, SourceSet); 6] = [
        ("CPU_DETAIL", SourceSet::CPU_DETAIL),
        ("CPU_CORES", SourceSet::CPU_CORES),
        ("ENERGY", SourceSet::ENERGY),
        ("FANS", SourceSet::FANS),
        ("WIFI_TEMP", SourceSet::WIFI_TEMP),
        ("MEM_TEMP", SourceSet::MEM_TEMP),
    ];

    /// A source is never in `read` and `keep` on the same tick.
    fn assert_disjoint(fake: &SharedFake) {
        for (tick, (read, keep)) in fake.requests().iter().zip(fake.keeps()).enumerate() {
            for (name, source) in ALL_SOURCES {
                assert!(
                    !(read.contains(source) && keep.contains(source)),
                    "{name} is in read and keep on tick {tick}"
                );
            }
        }
    }

    /// Runs `cpu` and `tmp` for 10 simulated minutes at `interval_s`, with the panel closed.
    fn run_cpu_and_tmp(interval_s: u32) -> (Core, SharedFake, TempDir) {
        let dir = TempDir::new("background-cpu-tmp");
        let fake = SharedFake::new();
        script_cpu_and_tmp(&fake, 600);
        let mut core = macos_core(&dir, &fake);
        monitor_only(&mut core, &["cpu", "tmp"]);
        set_history_interval(&mut core, interval_s);
        core.set_panel(None);
        tick_range(&mut core, 0, 600);
        (core, fake, dir)
    }

    // T028.

    #[test]
    fn a_closed_panel_reads_the_history_sources_once_per_10_s_and_keeps_them_between() {
        let (core, fake, _dir) = run_cpu_and_tmp(10);
        let (requests, keeps) = (fake.requests(), fake.keeps());
        assert_eq!(requests.len(), 600);
        for (name, source) in BACKGROUND_ONLY {
            let reads = requests.iter().filter(|r| r.contains(source)).count();
            assert_eq!(reads, 60, "{name} is read once per 10 s");
            for (tick, (read, keep)) in requests.iter().zip(&keeps).enumerate() {
                if tick % 10 == 0 {
                    assert!(read.contains(source), "{name} is read on tick {tick}");
                    assert!(
                        !keep.contains(source),
                        "{name} is read, not kept, on {tick}"
                    );
                } else {
                    assert!(keep.contains(source), "{name} is kept on tick {tick}");
                    assert!(!read.contains(source), "{name} is not read on tick {tick}");
                }
            }
        }
        // What the indicators read on every tick stays in `read`, and never in `keep`
        // (FR-022c).
        for (tick, (read, keep)) in requests.iter().zip(&keeps).enumerate() {
            for source in [SourceSet::CPU, SourceSet::THERMAL] {
                assert!(read.contains(source), "tick {tick}");
                assert!(!keep.contains(source), "tick {tick}");
            }
        }
        assert_disjoint(&fake);
        drop(core);
    }

    #[test]
    fn a_closed_panel_with_a_10_s_interval_has_60_buckets_in_every_series() {
        let (core, _fake, _dir) = run_cpu_and_tmp(10);
        for key in CPU_AND_TMP_SERIES.iter().chain(&["net.wifi_temp"]) {
            let bars = buckets(&core, key, 60, 600);
            assert_eq!(bars.len(), 60, "{key}");
            let missing: Vec<usize> = (0..60).filter(|&i| !bars[i].is_finite()).collect();
            assert!(
                missing.is_empty(),
                "{key} has no data in buckets {missing:?}"
            );
        }
    }

    #[test]
    fn a_30_s_interval_leaves_no_empty_10_s_window() {
        let (core, fake, _dir) = run_cpu_and_tmp(30);
        // The sources are read once per 30 s and kept on the other ticks.
        for (name, source) in BACKGROUND_ONLY {
            for (tick, (read, keep)) in fake.requests().iter().zip(fake.keeps()).enumerate() {
                if tick % 30 == 0 {
                    assert!(read.contains(source), "{name} is read on tick {tick}");
                } else {
                    assert!(keep.contains(source), "{name} is kept on tick {tick}");
                    assert!(!read.contains(source), "{name} is not read on tick {tick}");
                }
            }
        }
        // The values that only the background read feeds are held across the 10 s windows
        // between two reads (FR-022b), and the ones the indicators read are not affected.
        for key in CPU_AND_TMP_SERIES.iter().chain(&["net.wifi_temp"]) {
            let bars = buckets(&core, key, 60, 600);
            let missing: Vec<usize> = (0..60).filter(|&i| !bars[i].is_finite()).collect();
            assert!(missing.is_empty(), "{key} has gaps in windows {missing:?}");
        }
    }

    #[test]
    fn a_held_value_is_the_value_of_the_last_read() {
        let dir = TempDir::new("background-hold-value");
        let fake = SharedFake::new();
        script_cpu_and_tmp(&fake, 120);
        // The fan reads 1,000 rpm on the first background read and 2,000 rpm on the second.
        fake.with(|f| {
            f.script_fans(vec![
                Ok(vec![FanReading {
                    name: Some("Left".to_owned()),
                    rpm: 1_000.0,
                    min_rpm: None,
                    max_rpm: None,
                }]),
                Ok(vec![FanReading {
                    name: Some("Left".to_owned()),
                    rpm: 2_000.0,
                    min_rpm: None,
                    max_rpm: None,
                }]),
            ]);
        });
        let mut core = macos_core(&dir, &fake);
        monitor_only(&mut core, &["cpu", "tmp"]);
        set_history_interval(&mut core, 30);
        tick_range(&mut core, 0, 60);
        let bars = buckets(&core, "fan.Left", 6, 60);
        assert_eq!(bars.len(), 6);
        // Reads at ticks 0 and 30 (windows 0 and 3). The hold repeats each one in the two windows
        // after it.
        for (window, expected) in [1_000.0, 1_000.0, 1_000.0, 2_000.0, 2_000.0, 2_000.0]
            .into_iter()
            .enumerate()
        {
            assert!(
                (bars[window] - expected).abs() < 0.01,
                "window {window}: {} is not {expected}",
                bars[window]
            );
        }
    }

    // T029 (US-005).

    /// Names of the processes that the fake reports. No stored key may carry one.
    const PROCESS_NAMES: [&str; 3] = ["zzprobe.exe", "QuuxHelper", "netchatter"];

    fn script_every_module(fake: &SharedFake, ticks: usize) {
        script_cpu_and_tmp(fake, ticks);
        script_two_volumes(fake);
        fake.with(|f| {
            f.script_memory(vec![Ok(super::memory(
                4 * GIB,
                GIB,
                2 * GIB,
                (GIB, 4 * GIB),
            ))]);
            f.script_memory_pressure(vec![Ok(MemoryPressure {
                level: 1,
                percent: Some(42),
            })]);
            f.script_memory_info(vec![Ok(MemoryInfo {
                installed_bytes: 16 * GIB,
                module_count: 2,
                kind: None,
                speed_mts: Some(5_600),
            })]);
            f.script_network(vec![Ok(wifi_network())]);
            f.script_gpu(vec![Ok(GpuReading {
                gpus: vec![gpu_info()],
            })]);
            f.script_disk_temp(vec![Ok(41.0)]);
            f.script_latency(vec![Ok(vitalis_sensors::LatencyReading { ms: 18.5 })]);
            f.script_fps(vec![Ok(vitalis_sensors::FpsReading { fps: 27.0 })]);
            f.script_cpu_model(vec![Ok("Test CPU".to_owned())]);
            f.script_uptime(vec![Ok(3_600)]);
            f.script_net_link(vec![Ok(NetLink::Ethernet {
                speed_bps: Some(1_000_000_000),
            })]);
            f.script_disk_health(vec![Ok(vec![DiskHealth {
                physical_disk: 0,
                status: DiskHealthStatus::Verified,
                pct_used: Some(3),
            }])]);
            f.script_processes(vec![Ok(ProcessReading {
                top: PROCESS_NAMES
                    .iter()
                    .zip(1..)
                    .map(|(name, pid)| ProcessUsage {
                        pid,
                        name: (*name).to_owned(),
                        cpu_pct: 12.0,
                        memory_bytes: 1 << 28,
                        io_bytes_per_s: 1_000.0,
                        gpu_pct: Some(5.0),
                        gpu_slot: Some(0),
                    })
                    .collect(),
            })]);
            f.script_net_processes(vec![Ok(PROCESS_NAMES
                .iter()
                .zip(1..)
                .map(|(name, pid)| NetProcessRow {
                    pid,
                    name: (*name).to_owned(),
                    down_bytes_per_s: 2_000.0,
                    up_bytes_per_s: 500.0,
                })
                .collect())]);
        });
    }

    /// The text and process sources that the panel of `open` is allowed to read.
    fn allowed_panel_sources(open: Option<Module>) -> SourceSet {
        match open {
            Some(Module::Cpu) => SourceSet::PROCESSES
                .union(SourceSet::CPU_MODEL)
                .union(SourceSet::UPTIME),
            Some(Module::Gpu) => SourceSet::PROCESSES,
            Some(Module::Mem) => SourceSet::PROCESSES.union(SourceSet::MEMORY_INFO),
            Some(Module::Disk) => SourceSet::PROCESSES.union(SourceSet::DISK_HEALTH),
            Some(Module::Net) => SourceSet::NET_PROCESSES.union(SourceSet::NET_LINK),
            Some(Module::Tmp) | None => SourceSet::empty(),
        }
    }

    #[test]
    fn no_series_comes_from_process_data_whatever_panel_is_open() {
        let panels: Vec<Option<Module>> = std::iter::once(None)
            .chain(MODULES.iter().copied().map(Some))
            .collect();
        for open in panels {
            for interval_s in [10, 30] {
                let dir = TempDir::new("background-processes");
                let fake = SharedFake::new();
                script_every_module(&fake, 80);
                let mut core = windows_core(&dir, &fake);
                // The optional readings are on, so their series are recorded too.
                core.settings_update(
                    &json!({"latency": {"enabled": true}, "fps": {"enabled": true}}).to_string(),
                )
                .expect("valid");
                set_history_interval(&mut core, interval_s);
                core.set_panel(open);
                tick_range(&mut core, 0, 80);

                let allowed = allowed_panel_sources(open);
                for (tick, (read, keep)) in fake.requests().iter().zip(fake.keeps()).enumerate() {
                    for (name, source) in PANEL_ONLY_TEXT {
                        assert!(
                            !keep.contains(source),
                            "{name} is kept on tick {tick} (panel {open:?})"
                        );
                        if read.contains(source) {
                            assert!(
                                allowed.contains(source),
                                "{name} is read on tick {tick} with panel {open:?}"
                            );
                        } else {
                            assert!(
                                !allowed.contains(source),
                                "{name} is not read on tick {tick} with its panel {open:?} open"
                            );
                        }
                    }
                }
                assert_disjoint(&fake);

                let keys = stored_keys(&mut core, &dir);
                assert!(!keys.is_empty(), "panel {open:?}: nothing was recorded");
                for key in &keys {
                    assert!(
                        catalog::series_unit(key).is_some(),
                        "panel {open:?}: {key} is not a known series"
                    );
                    let lower = key.to_lowercase();
                    assert!(
                        !lower.starts_with("proc") && !lower.starts_with("top."),
                        "panel {open:?}: {key} looks like a process series"
                    );
                    for name in PROCESS_NAMES {
                        assert!(
                            !lower.contains(&name.to_lowercase()),
                            "panel {open:?}: {key} carries the process {name}"
                        );
                    }
                }
            }
        }
    }

    #[test]
    fn the_planner_never_keeps_text_or_process_sources() {
        let settings = Settings::default();
        let panels: Vec<Option<Module>> = std::iter::once(None)
            .chain(MODULES.iter().copied().map(Some))
            .collect();
        for open in panels {
            let mut planner = Planner::new();
            let allowed = allowed_panel_sources(open);
            for second in 0..120u64 {
                let plan = planner.plan(&settings, open, second * 1_000);
                for (name, source) in PANEL_ONLY_TEXT {
                    assert!(
                        !plan.keep.contains(source),
                        "{name} is kept at {second} s (panel {open:?})"
                    );
                    assert_eq!(
                        plan.read.contains(source),
                        allowed.contains(source),
                        "{name} at {second} s with panel {open:?}"
                    );
                }
                for (name, source) in ALL_SOURCES {
                    assert!(
                        !(plan.read.contains(source) && plan.keep.contains(source)),
                        "{name} is in both sets at {second} s"
                    );
                }
            }
        }
    }

    // T030: disabled means free.

    #[test]
    fn a_module_that_is_not_monitored_causes_no_read_no_keep_and_no_record() {
        for interval_s in [10, 30] {
            let dir = TempDir::new("background-disabled");
            let fake = SharedFake::new();
            script_every_module(&fake, 120);
            let mut core = macos_core(&dir, &fake);
            monitor_only(&mut core, &[]);
            set_history_interval(&mut core, interval_s);
            core.set_panel(None);
            tick_range(&mut core, 0, 120);
            for (tick, (read, keep)) in fake.requests().iter().zip(fake.keeps()).enumerate() {
                assert!(read.is_empty(), "tick {tick} reads {read:?}");
                assert!(keep.is_empty(), "tick {tick} keeps {keep:?}");
            }
            // No series, so nothing was recorded and nothing is held for a later tick.
            assert!(stored_keys(&mut core, &dir).is_empty());
        }
    }

    #[test]
    fn the_latency_and_the_frame_rate_store_no_key_while_their_modules_are_not_monitored() {
        let dir = TempDir::new("background-optional-readings");
        let fake = SharedFake::new();
        script_every_module(&fake, 120);
        let mut core = macos_core(&dir, &fake);
        core.settings_update(
            &json!({"latency": {"enabled": true}, "fps": {"enabled": true}}).to_string(),
        )
        .expect("the readings are valid");
        monitor_only(&mut core, &[]);
        set_history_interval(&mut core, 10);
        core.set_panel(None);
        tick_range(&mut core, 0, 60);
        // The readings are enabled and the sampler has values for them, but no indicator keeps the network or the
        // GPU history, so nothing is recorded.
        assert!(stored_keys(&mut core, &dir).is_empty());
    }

    #[test]
    fn only_the_history_sources_of_the_monitored_module_are_read_or_kept() {
        let dir = TempDir::new("background-one-module");
        let fake = SharedFake::new();
        script_every_module(&fake, 120);
        let mut core = macos_core(&dir, &fake);
        monitor_only(&mut core, &["mem"]);
        set_history_interval(&mut core, 30);
        tick_range(&mut core, 0, 120);
        let allowed = SourceSet::MEMORY
            .union(SourceSet::MEM_TEMP)
            .union(SourceSet::MEMORY_PRESSURE);
        for (tick, (read, keep)) in fake.requests().iter().zip(fake.keeps()).enumerate() {
            for (name, source) in ALL_SOURCES {
                if !allowed.contains(source) {
                    assert!(!read.contains(source), "{name} is read on tick {tick}");
                    assert!(!keep.contains(source), "{name} is kept on tick {tick}");
                }
            }
            assert!(read.contains(SourceSet::MEMORY), "tick {tick}");
        }
        assert!(
            fake.keeps()
                .iter()
                .any(|keep| keep.contains(SourceSet::MEM_TEMP)),
            "the background sources are kept between the reads"
        );
        let keys = stored_keys(&mut core, &dir);
        assert!(!keys.is_empty());
        for key in keys {
            assert!(key.starts_with("mem."), "{key} belongs to another module");
        }
    }

    #[test]
    fn a_module_that_stops_being_monitored_leaves_no_held_record() {
        let dir = TempDir::new("background-unmonitored");
        let fake = SharedFake::new();
        script_cpu_and_tmp(&fake, 300);
        let mut core = macos_core(&dir, &fake);
        monitor_only(&mut core, &["cpu", "tmp"]);
        set_history_interval(&mut core, 30);
        tick_range(&mut core, 0, 100);
        let before = buckets(&core, "fan.Left", 6, 100);
        assert!(before.iter().all(|value| value.is_finite()), "{before:?}");

        // From second 100 on nothing is monitored. The held values go with it.
        monitor_only(&mut core, &[]);
        tick_range(&mut core, 100, 200);
        let after = buckets(&core, "fan.Left", 6, 200);
        assert!(
            after.iter().all(|value| !value.is_finite()),
            "a held value was recorded after the module stopped being monitored: {after:?}"
        );
        for (tick, (read, keep)) in fake
            .requests()
            .iter()
            .zip(fake.keeps())
            .enumerate()
            .skip(101)
        {
            assert!(read.is_empty(), "tick {tick}");
            assert!(keep.is_empty(), "tick {tick}");
        }
    }

    // T031 (US-006): the fixed size of the file.

    const SERIES_BYTES: u64 = 33_696;
    const HEADER_BYTES: u64 = 64;
    const INDEX_CRC_BYTES: u64 = 4;
    const START_S: i64 = BASE_WALL_MS / 1_000;

    /// Bytes of the index entry of `key`: `u16` length, the key and the `u64` offset.
    fn index_entry_bytes(key: &str) -> u64 {
        2 + key.len() as u64 + 8
    }

    fn expected_file_size(keys: &[String]) -> u64 {
        HEADER_BYTES
            + keys.iter().map(|key| index_entry_bytes(key)).sum::<u64>()
            + INDEX_CRC_BYTES
            + keys.len() as u64 * SERIES_BYTES
    }

    fn file_size(dir: &TempDir) -> u64 {
        fs::metadata(dir.path().join(HISTORY_FILE))
            .expect("the history file exists")
            .len()
    }

    #[test]
    fn a_store_of_150_series_has_a_fixed_size_and_answers_queries() {
        let dir = TempDir::new("store-150");
        let keys: Vec<String> = (0..150)
            .map(|i| format!("tmp.zone.Sensor {i:03}"))
            .collect();
        let (mut store, _) = HistoryStore::open(dir.path(), START_S as u64).expect("open");
        // Half a minute of samples: the 10 s buckets of the first 20 s are complete.
        for second in 0..25 {
            for (index, key) in keys.iter().enumerate() {
                store.record(key, START_S + second, index as f32);
            }
        }
        store.flush(START_S + 25).expect("flush");
        assert_eq!(
            file_size(&dir),
            expected_file_size(&keys),
            "150 series at {SERIES_BYTES} bytes each, plus the header and the index"
        );
        assert_eq!(store.file().series_keys().len(), 150);

        let names: Vec<&str> = keys.iter().map(String::as_str).collect();
        let bytes =
            query_checked(&store, &names, 3_600, 60, START_S + 30).expect("query 150 series");
        let result = decode(&bytes).expect("a decodable response");
        assert_eq!(result.series, 150);
        for (index, key) in keys.iter().enumerate() {
            assert!(
                (result.means[index] - index as f32).abs() < 0.01,
                "{key} reads back {}",
                result.means[index]
            );
        }

        // The file opens again with every series and the same size, and answers the same query.
        drop(store);
        let (reopened, moved) = HistoryStore::open(dir.path(), START_S as u64 + 60).expect("open");
        assert!(!moved);
        assert_eq!(reopened.file().series_keys().len(), 150);
        assert_eq!(file_size(&dir), expected_file_size(&keys));
        let again = query_checked(&reopened, &names, 3_600, 60, START_S + 30).expect("query");
        let result = decode(&again).expect("a decodable response");
        assert_eq!(result.series, 150);
        assert!((result.means[149] - 149.0).abs() < 0.01);
    }

    #[test]
    fn the_file_grows_only_by_the_fixed_size_of_a_new_series() {
        let dir = TempDir::new("store-growth");
        let keys: Vec<String> = (0..150).map(|i| format!("fan.Fan {i:03}")).collect();
        let (mut store, _) = HistoryStore::open(dir.path(), START_S as u64).expect("open");
        let mut second = 0;
        // Records `seconds` of 1 s samples for `keys` from `second` on, then flushes.
        fn record_all(store: &mut HistoryStore, second: &mut i64, seconds: i64, keys: &[String]) {
            for _ in 0..seconds {
                for key in keys {
                    store.record(key, START_S + *second, 1_000.0);
                }
                *second += 1;
            }
            store.flush(START_S + *second).expect("flush");
        }
        record_all(&mut store, &mut second, 30, &keys);
        let size = file_size(&dir);
        assert_eq!(size, expected_file_size(&keys));

        // Time passing, past the 7 days of the deepest tier, adds nothing to the file.
        let mut later = keys.clone();
        for round in 0..3 {
            let skip = 3 * 24 * 3_600 * (round + 1);
            second += skip;
            record_all(&mut store, &mut second, 30, &keys);
            assert_eq!(file_size(&dir), size, "round {round}");
        }

        // A new series adds its block and its index entry, and nothing else.
        later.push("fan.Fan 150".to_owned());
        record_all(&mut store, &mut second, 30, &later);
        assert_eq!(file_size(&dir), expected_file_size(&later));
        assert_eq!(
            file_size(&dir) - size,
            SERIES_BYTES + index_entry_bytes("fan.Fan 150")
        );
    }

    #[test]
    fn the_file_layout_constants_match_the_format() {
        let dir = TempDir::new("store-constants");
        let opened = HistoryFile::open(dir.path(), START_S as u64).expect("open");
        assert!(opened.file.series_keys().is_empty());
        assert_eq!(file_size(&dir), HEADER_BYTES + INDEX_CRC_BYTES);
        let slots: u32 = vitalis_core::history::file::TIER_SLOTS.iter().sum();
        assert_eq!(u64::from(slots) * 12, SERIES_BYTES);
    }
}
