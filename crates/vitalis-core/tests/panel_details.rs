//! Tests of `vt_panel_details`: the JSON of each module panel, built from scripted readings through a
//! resident core. The panel-only sources run while a panel is open, so each test opens the panel and
//! ticks before it reads the details; the scripts repeat their last entry once they run out.

mod common;

use common::{resident_options, SharedFake, TempDir, BASE_WALL_MS};
use serde_json::{json, Value};
use vitalis_core::catalog::{self, Module};
use vitalis_core::history::query::decode;
use vitalis_core::panel::details_json;
use vitalis_core::{Core, CoreOptions, Os};
use vitalis_sensors::{
    ConnectionKind, CoreClass, CoreReading, CoreTimes, CpuReading, DiskHealth, DiskHealthStatus,
    DiskIoCounters, DiskReading, DiskTemp, FanReading, FpsReading, GpuInfo, GpuKind, GpuReading,
    InterfaceCounters, LatencyReading, MemoryInfo, MemoryKind, MemoryPressure, MemoryReading,
    NetLink, NetProcessRow, NetworkReading, ProcessReading, ProcessUsage, Reason, Sampled,
    SensorStatus, SensorStatuses, SourceSet, ThermalReading, VolumeInfo, WifiBand, WifiStandard,
    ZoneKind,
};

const MIB: u64 = 1 << 20;
const GIB: u64 = 1 << 30;

/// Monotonic milliseconds of test second `second`.
fn mono(second: u64) -> u64 {
    second * 1_000
}

/// Wall-clock milliseconds of test second `second`.
fn wall(second: u64) -> i64 {
    BASE_WALL_MS + second as i64 * 1_000
}

/// A resident core on `dir` with the given separators (decimal first, then group).
fn core_in(dir: &TempDir, fake: &SharedFake, decimal: &str, group: &str) -> Core {
    let options = CoreOptions {
        decimal_sep: decimal.to_string(),
        group_sep: group.to_string(),
        ..resident_options(dir.path())
    };
    Core::new(options, fake.handle()).expect("resident core")
}

/// A resident core that runs as macOS: the macOS-only panel sources and the macOS sort rules apply. Its separators are
/// the same as [`core_in`]'s default (comma decimal, dot group).
fn macos_core_in(dir: &TempDir, fake: &SharedFake) -> Core {
    let options = CoreOptions {
        os: Os::Macos,
        ..resident_options(dir.path())
    };
    Core::new(options, fake.handle()).expect("resident core")
}

/// Ticks the core at test second `second`.
fn tick_at(core: &mut Core, second: u64) {
    core.tick(mono(second), wall(second), 0).expect("tick");
}

/// The parsed `vt_panel_details` JSON of the core.
fn details(core: &Core) -> Value {
    serde_json::from_str(&details_json(core)).expect("the panel details are JSON")
}

/// Opens `module` and ticks `ticks` times (test seconds 1, 2, ...), then returns the details.
fn details_after(core: &mut Core, module: Module, ticks: u64) -> Value {
    core.set_panel(Some(module));
    for second in 1..=ticks {
        tick_at(core, second);
    }
    details(core)
}

/// Applies a settings patch and checks that it was accepted.
fn patch(core: &mut Core, value: Value) {
    core.settings_update(&value.to_string())
        .expect("the patch is valid");
}

/// Shows or hides the indicator `id`. The indicators array is replaced whole by the patch.
fn set_visible(core: &mut Core, id: &str, visible: bool) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        if item["id"] == id {
            item["visible"] = json!(visible);
        }
    }
    patch(core, json!({ "indicators": settings["indicators"] }));
}

/// Sets the `unit` member of `net.down` and `net.up`, or removes it for `None`, which is the automatic unit. The
/// indicators array is replaced whole, as in [`set_visible`].
fn set_net_units(core: &mut Core, down: Option<&str>, up: Option<&str>) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        let unit = match item["id"].as_str() {
            Some("net.down") => down,
            Some("net.up") => up,
            _ => continue,
        };
        match unit {
            Some(unit) => item["unit"] = json!(unit),
            None => {
                item.as_object_mut().expect("an indicator").remove("unit");
            }
        }
    }
    patch(core, json!({ "indicators": settings["indicators"] }));
}

/// The text of the entry with `key` in a list of `{key, text}` entries, if there is one.
fn text_of(list: &Value, key: &str) -> Option<String> {
    list.as_array()
        .expect("a list")
        .iter()
        .find(|entry| entry["key"] == key)
        .map(|entry| entry["text"].as_str().expect("a text").to_owned())
}

/// The keys of a list of entries, in order.
fn keys_of(list: &Value) -> Vec<String> {
    list.as_array()
        .expect("a list")
        .iter()
        .map(|entry| entry["key"].as_str().expect("a key").to_owned())
        .collect()
}

/// True when the history of `series` has a recorded value in the 240 seconds that end at test second `second`.
fn history_has_samples(core: &Core, series: &str, second: u64) -> bool {
    let bytes = core
        .history_query(series, 240, 24, wall(second))
        .expect("history query");
    let result = decode(&bytes).expect("decodable response");
    result.avg[0].iter().any(|value| !value.is_nan())
}

/// A process with the given CPU share, memory and I/O rate, and no GPU share.
fn process(name: &str, cpu_pct: f32, memory_bytes: u64, io_bytes_per_s: f64) -> ProcessUsage {
    ProcessUsage {
        pid: 0,
        name: name.to_owned(),
        cpu_pct,
        memory_bytes,
        io_bytes_per_s,
        gpu_pct: None,
        gpu_slot: None,
    }
}

/// Four logical cores: two efficiency cores (class 0) and two performance cores (class 1). Each pair
/// is the cumulative `(busy, idle)` ticks of that kind of core.
fn cores(efficiency: (u64, u64), performance: (u64, u64)) -> Vec<CoreTimes> {
    let core = |class: u8, (busy, idle): (u64, u64)| CoreTimes {
        idle_ticks: idle,
        busy_ticks: busy,
        efficiency_class: class,
    };
    vec![
        core(0, efficiency),
        core(0, efficiency),
        core(1, performance),
        core(1, performance),
    ]
}

/// A CPU reading with the given cumulative counters.
fn cpu_reading(
    idle: u64,
    kernel: u64,
    user: u64,
    cores: Vec<CoreTimes>,
    frequency_mhz: Option<f32>,
) -> CpuReading {
    CpuReading {
        idle_ticks: idle,
        kernel_ticks: kernel,
        user_ticks: user,
        cores,
        frequency_mhz,
        max_frequency_mhz: Some(4700.0),
        class_frequency_mhz: Vec::new(),
    }
}

/// The CPU script of the two CPU tests. Between the two ticks the busy and idle time grow so that
/// total usage is 53 percent, user 16, system 37 (kernel includes idle); efficiency cores 58 percent
/// and performance cores 51 percent.
fn script_cpu(fake: &SharedFake) {
    fake.with(|f| {
        f.script_cpu(vec![
            Ok(cpu_reading(
                1000,
                2000,
                500,
                cores((0, 0), (0, 0)),
                Some(3820.0),
            )),
            Ok(cpu_reading(
                1047,
                2084,
                516,
                cores((58, 42), (51, 49)),
                Some(3820.0),
            )),
        ]);
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 79.0,
            zones: vec![70.0, 79.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
        f.script_processes(vec![Ok(ProcessReading {
            top: vec![
                process("Navegador", 17.7, 0, 0.0),
                process("Editor de código", 14.1, 0, 0.0),
                process("Indexador", 6.5, 0, 0.0),
                process("Serviço", 3.0, 0, 0.0),
                process("Servidor gráfico", 1.2, 0, 0.0),
                process("Sistema", 0.5, 0, 0.0),
            ],
        })]);
    });
}

#[test]
fn no_open_panel_gives_the_null_module() {
    let dir = TempDir::new("panel-null");
    let fake = SharedFake::new();
    let core = core_in(&dir, &fake, ",", ".");
    assert_eq!(details_json(&core), r#"{"module":null}"#);
}

#[test]
fn cpu_panel_has_the_contract_envelope_in_pt_br() {
    let dir = TempDir::new("panel-cpu-pt");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    // The temperature needs the thermal source, which the Tmp indicator also requests.
    set_visible(&mut core, "tmp", true);
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(details["module"], json!("cpu"));
    assert_eq!(details["hero"]["value"].as_f64(), Some(53.0));
    assert_eq!(details["hero"]["unit"], json!(1));
    assert_eq!(details["hero"]["text"], json!("53%"));
    assert_eq!(details["hero"]["state"], json!(0));
    // The clock is a number row, not a subtitle entry (FR-030), and on Windows the temperature
    // is a number too.
    assert!(keys_of(&details["subtitle"]).is_empty());
    assert_eq!(
        keys_of(&details["numbers"]),
        vec![
            "user",
            "system",
            "frequency",
            "efficiency_cores",
            "performance_cores",
            "temperature",
        ]
    );
    assert_eq!(
        text_of(&details["numbers"], "temperature").as_deref(),
        Some("79°")
    );
    // The reading has no per-class clocks, so the row shows the average clock.
    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("3,82 GHz")
    );
    assert_eq!(text_of(&details["numbers"], "user").as_deref(), Some("16%"));
    assert_eq!(
        text_of(&details["numbers"], "system").as_deref(),
        Some("37%")
    );
    assert_eq!(
        text_of(&details["numbers"], "efficiency_cores").as_deref(),
        Some("58%")
    );
    assert_eq!(
        text_of(&details["numbers"], "performance_cores").as_deref(),
        Some("51%")
    );
}

#[test]
fn cpu_panel_shows_the_temperature_with_the_tmp_indicator_hidden() {
    // FR-002: the panel requests the thermal source itself, so the temperature needs no visible Tmp
    // indicator. The Tmp indicator is hidden here, as it is by default.
    let dir = TempDir::new("panel-cpu-tmp-hidden");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    let settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    let tmp = settings["indicators"]
        .as_array()
        .expect("indicators array")
        .iter()
        .find(|item| item["id"] == "tmp")
        .expect("the tmp indicator");
    assert_eq!(tmp["visible"], json!(false));

    let details = details_after(&mut core, Module::Cpu, 2);

    // On Windows the temperature is the last number and the subtitle is empty.
    assert!(keys_of(&details["subtitle"]).is_empty());
    assert_eq!(
        keys_of(&details["numbers"]).last().map(String::as_str),
        Some("temperature")
    );
    assert_eq!(
        text_of(&details["numbers"], "temperature").as_deref(),
        Some("79°")
    );
}

#[test]
fn windows_cpu_temperature_is_the_last_number_after_the_uptime() {
    let dir = TempDir::new("panel-cpu-temp-last");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_uptime(&fake, Ok(166_520));
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(
        keys_of(&details["numbers"]),
        vec![
            "user",
            "system",
            "frequency",
            "efficiency_cores",
            "performance_cores",
            "uptime",
            "temperature",
        ]
    );
}

#[test]
fn windows_cpu_panel_has_no_temperature_without_a_thermal_reading() {
    // A thermal reading that is an error, or whose hottest value is not a number, gives no temperature number on
    // Windows. The other numbers and the frequency stay.
    let cases = [
        ("error", Err(Reason::NoSensor)),
        (
            "nan",
            Ok(ThermalReading {
                hottest_c: f32::NAN,
                zones: Vec::new(),
                zone_names: Vec::new(),
                zone_kinds: Vec::new(),
                cpu_c: None,
            }),
        ),
    ];
    for (name, thermal) in cases {
        let dir = TempDir::new(&format!("panel-cpu-no-temp-{name}"));
        let fake = SharedFake::new();
        script_cpu(&fake);
        // The thermal script replaces the one of `script_cpu`, which gives a valid temperature.
        fake.with(|f| {
            f.script_thermal(vec![thermal]);
        });
        let mut core = core_in(&dir, &fake, ",", ".");
        let details = details_after(&mut core, Module::Cpu, 2);

        assert_eq!(
            keys_of(&details["numbers"]),
            vec![
                "user",
                "system",
                "frequency",
                "efficiency_cores",
                "performance_cores"
            ],
            "{name}"
        );
        assert!(keys_of(&details["subtitle"]).is_empty(), "{name}");
    }
}

#[test]
fn cpu_panel_keeps_the_temperature_in_the_subtitle_on_macos() {
    // macOS keeps its wire format: the temperature is a subtitle entry and no number.
    let dir = TempDir::new("panel-cpu-temp-macos");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(keys_of(&details["subtitle"]), vec!["temperature"]);
    assert_eq!(
        text_of(&details["subtitle"], "temperature").as_deref(),
        Some("79°")
    );
    assert_eq!(
        keys_of(&details["numbers"]),
        vec![
            "user",
            "system",
            "frequency",
            "efficiency_cores",
            "performance_cores"
        ]
    );
}

#[test]
fn cpu_panel_uses_dot_decimals_in_the_en_locale() {
    let dir = TempDir::new("panel-cpu-en");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = core_in(&dir, &fake, ".", ",");
    set_visible(&mut core, "tmp", true);
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("3.82 GHz")
    );
    assert_eq!(text_of(&details["numbers"], "user").as_deref(), Some("16%"));
    assert_eq!(
        details["processes"][0]["text"],
        json!("17.7%"),
        "the process share follows the locale"
    );
    assert_eq!(details["hero"]["text"], json!("53%"));
}

#[test]
fn cpu_processes_are_the_top_four_by_cpu_and_sorted() {
    let dir = TempDir::new("panel-cpu-procs");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    // Pinned, so that the test does not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 4 }));
    let details = details_after(&mut core, Module::Cpu, 2);

    let processes = details["processes"].as_array().expect("a list");
    let names: Vec<&str> = processes
        .iter()
        .map(|entry| entry["name"].as_str().expect("a name"))
        .collect();
    assert_eq!(
        names,
        ["Navegador", "Editor de código", "Indexador", "Serviço"]
    );
    let values: Vec<f64> = processes
        .iter()
        .map(|entry| entry["value"].as_f64().expect("a value"))
        .collect();
    assert_eq!(values, [17.7, 14.1, 6.5, 3.0]);
    assert_eq!(processes[3]["text"], json!("3,0%"));
}

#[test]
fn cpu_efficiency_and_performance_are_left_out_on_one_kind_of_core() {
    let dir = TempDir::new("panel-cpu-one-kind");
    let fake = SharedFake::new();
    fake.with(|f| {
        // All four cores are efficiency cores (class 0): there is no second kind to report.
        let same_kind = |busy: u64, idle: u64| {
            let mut list = cores((busy, idle), (busy, idle));
            for core in &mut list {
                core.efficiency_class = 0;
            }
            list
        };
        f.script_cpu(vec![
            Ok(cpu_reading(1000, 2000, 500, same_kind(0, 0), None)),
            Ok(cpu_reading(1047, 2084, 516, same_kind(58, 42), None)),
        ]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    // The clock row stays with the unavailable text when the reading has no clock.
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["user", "system", "frequency"]
    );
    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("\u{2014}")
    );
    assert_eq!(
        details["subtitle"],
        json!([]),
        "no frequency and no thermal reading"
    );
}

/// A CPU script whose second reading carries the per-class clocks `classes` and the average
/// `average_mhz`. The cores are the same as in `script_cpu`.
fn script_cpu_classes(fake: &SharedFake, classes: Vec<(u8, f32)>, average_mhz: Option<f32>) {
    fake.with(|f| {
        let mut reading = cpu_reading(1047, 2084, 516, cores((58, 42), (51, 49)), average_mhz);
        reading.class_frequency_mhz = classes;
        f.script_cpu(vec![
            Ok(cpu_reading(1000, 2000, 500, cores((0, 0), (0, 0)), None)),
            Ok(reading),
        ]);
    });
}

#[test]
fn cpu_frequency_row_shows_the_performance_class_clock() {
    // FR-031: with two classes the row is the clock of the class with the highest id, not the
    // average of the processor.
    let dir = TempDir::new("panel-cpu-freq-two");
    let fake = SharedFake::new();
    script_cpu_classes(&fake, vec![(0, 2100.0), (1, 3200.0)], Some(2650.0));
    let mut core = core_in(&dir, &fake, ".", ",");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert!(keys_of(&details["subtitle"]).is_empty());
    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("3.20 GHz")
    );
}

#[test]
fn cpu_frequency_row_shows_the_highest_class_of_three() {
    let dir = TempDir::new("panel-cpu-freq-three");
    let fake = SharedFake::new();
    script_cpu_classes(
        &fake,
        vec![(0, 1000.0), (1, 2000.0), (2, 4100.0)],
        Some(2366.0),
    );
    let mut core = core_in(&dir, &fake, ".", ",");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("4.10 GHz")
    );
}

#[test]
fn cpu_frequency_row_shows_the_single_class_clock() {
    let dir = TempDir::new("panel-cpu-freq-one");
    let fake = SharedFake::new();
    script_cpu_classes(&fake, vec![(0, 3200.0)], Some(3200.0));
    let mut core = core_in(&dir, &fake, ".", ",");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("3.20 GHz")
    );
}

#[test]
fn cpu_frequency_row_is_unavailable_without_a_clock() {
    let dir = TempDir::new("panel-cpu-freq-none");
    let fake = SharedFake::new();
    script_cpu_classes(&fake, Vec::new(), None);
    let mut core = core_in(&dir, &fake, ".", ",");
    let details = details_after(&mut core, Module::Cpu, 2);

    // The row stays with the unavailable text and has no chart (FR-032): it does not come and go with the clock.
    assert_eq!(
        text_of(&details["numbers"], "frequency").as_deref(),
        Some("\u{2014}")
    );
    assert_eq!(row_history(&details["numbers"], "frequency"), None);
    assert!(keys_of(&details["subtitle"]).is_empty());
}

/// One logical processor with the given usage and class, for the per-processor readings.
fn logical(usage_percent: f32, class: CoreClass) -> CoreReading {
    CoreReading {
        usage_percent,
        class,
    }
}

/// Scripts the per-processor readings of `CPU_CORES`: one entry that repeats.
fn script_cpu_cores(fake: &SharedFake, cores: Vec<CoreReading>) {
    fake.with(|f| {
        f.script_cpu_cores(vec![Ok(cores)]);
    });
}

#[test]
fn cpu_rings_follow_processor_order_and_average_each_class() {
    // A 14-thread hybrid: six performance and eight efficiency processors, mixed in processor order. The
    // performance usages average 35.0. The efficiency usages 1.25 to 8.25 average 4.75, which rounds to 4.8.
    let dir = TempDir::new("panel-cpu-rings-hybrid");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let perf = |usage| logical(usage, CoreClass::Performance);
    let eff = |usage| logical(usage, CoreClass::Efficiency);
    script_cpu_cores(
        &fake,
        vec![
            perf(10.0),
            eff(1.25),
            perf(20.0),
            eff(2.25),
            perf(30.0),
            eff(3.25),
            perf(40.0),
            eff(4.25),
            perf(50.0),
            eff(5.25),
            perf(60.0),
            eff(6.25),
            eff(7.25),
            eff(8.25),
        ],
    );
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    let cores = details["cores"].as_array().expect("the rings");
    assert_eq!(cores.len(), 14, "one ring per logical processor");
    assert_eq!(cores[0], json!({"usage": 10.0, "class": "performance"}));
    assert_eq!(
        cores[1],
        json!({"usage": 1.3, "class": "efficiency"}),
        "one decimal"
    );
    assert_eq!(cores[13], json!({"usage": 8.3, "class": "efficiency"}));
    assert_eq!(
        details["core_groups"],
        json!({"performance": 35.0, "efficiency": 4.8})
    );
    assert!(
        details.get("cores_reason").is_none(),
        "no reason when available"
    );
}

#[test]
fn symmetric_cpu_has_one_group_and_no_efficiency_average() {
    // Sixteen performance processors, as on the reference machine (one class): one legend line.
    let dir = TempDir::new("panel-cpu-rings-symmetric");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let cores: Vec<CoreReading> = (0..16)
        .map(|index| logical(index as f32 * 5.0, CoreClass::Performance))
        .collect();
    script_cpu_cores(&fake, cores);
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    let rings = details["cores"].as_array().expect("the rings");
    assert_eq!(rings.len(), 16);
    assert!(
        rings
            .iter()
            .all(|ring| ring["class"] == json!("performance")),
        "every ring is a performance ring"
    );
    let groups = details["core_groups"].as_object().expect("the groups");
    assert_eq!(groups.len(), 1, "only the performance group is present");
    assert!(groups.get("efficiency").is_none());
    // The average of 0, 5, ... 75 is 37.5.
    assert_eq!(details["core_groups"]["performance"].as_f64(), Some(37.5));
}

#[test]
fn cpu_rings_name_the_three_classes_of_a_three_level_chip() {
    // Two efficiency, two performance and two super processors, in processor order from the lowest level up.
    // The class averages are 20.0, 50.0 and 90.0.
    let dir = TempDir::new("panel-cpu-rings-three-classes");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_cpu_cores(
        &fake,
        vec![
            logical(10.0, CoreClass::Efficiency),
            logical(30.0, CoreClass::Efficiency),
            logical(40.0, CoreClass::Performance),
            logical(60.0, CoreClass::Performance),
            logical(80.0, CoreClass::Super),
            logical(100.0, CoreClass::Super),
        ],
    );
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    let rings = details["cores"].as_array().expect("the rings");
    assert_eq!(rings[0], json!({"usage": 10.0, "class": "efficiency"}));
    assert_eq!(rings[2], json!({"usage": 40.0, "class": "performance"}));
    assert_eq!(rings[4], json!({"usage": 80.0, "class": "super"}));
    assert_eq!(rings[5], json!({"usage": 100.0, "class": "super"}));
    assert_eq!(
        details["core_groups"],
        json!({"efficiency": 20.0, "performance": 50.0, "super": 90.0})
    );
}

#[test]
fn super_and_performance_only_have_no_efficiency_group() {
    // An M5 Pro: two performance processors, then two super processors, and no efficiency level.
    let dir = TempDir::new("panel-cpu-rings-super-performance");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_cpu_cores(
        &fake,
        vec![
            logical(20.0, CoreClass::Performance),
            logical(40.0, CoreClass::Performance),
            logical(60.0, CoreClass::Super),
            logical(80.0, CoreClass::Super),
        ],
    );
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    let groups = details["core_groups"].as_object().expect("the groups");
    assert_eq!(groups.len(), 2, "the super and performance groups only");
    assert!(groups.get("efficiency").is_none());
    assert_eq!(
        details["core_groups"],
        json!({"performance": 30.0, "super": 70.0})
    );
}

#[test]
fn unavailable_cpu_rings_send_the_reason_and_no_rings() {
    let dir = TempDir::new("panel-cpu-rings-unavailable");
    let fake = SharedFake::new();
    script_cpu(&fake);
    fake.with(|f| {
        f.script_cpu_cores(vec![Err(Reason::NoSensor)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert!(details.get("cores").is_none(), "no rings when unavailable");
    assert!(details.get("core_groups").is_none());
    assert_eq!(
        details["cores_reason"],
        json!(Reason::NoSensor.code()),
        "the reason code, not text"
    );
    assert_eq!(
        details["hero"]["state"],
        json!(0),
        "the rest of the panel is still there"
    );
}

#[test]
fn the_first_ring_reading_after_a_pause_is_a_gap_with_no_averages() {
    let dir = TempDir::new("panel-cpu-rings-gap");
    let fake = SharedFake::new();
    script_cpu(&fake);
    fake.with(|f| {
        f.script_cpu_cores(vec![Ok(Vec::new())]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 1);

    assert_eq!(details["cores"], json!([]), "a gap, not a value");
    assert_eq!(details["core_groups"], json!({}), "no class has cores");
    assert!(details.get("cores_reason").is_none());
}

#[test]
fn ring_data_is_produced_and_requested_only_while_the_cpu_panel_is_open() {
    let dir = TempDir::new("panel-cpu-rings-open-only");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_cpu_cores(&fake, vec![logical(50.0, CoreClass::Performance)]);
    let mut core = core_in(&dir, &fake, ",", ".");

    // The first tick is due for the background read, which takes the per-processor reading too. The
    // checks start after it.
    tick_at(&mut core, 0);
    let primed = fake.requests().len();

    // The memory panel is open: the per-processor reading is not requested and the panel has no rings.
    let memory = details_after(&mut core, Module::Mem, 2);
    assert!(memory.get("cores").is_none());
    assert!(memory.get("core_groups").is_none());
    assert!(memory.get("cores_reason").is_none());
    assert!(
        fake.requests()
            .iter()
            .skip(primed)
            .all(|sources| !sources.contains(SourceSet::CPU_CORES)),
        "no request while another panel is open"
    );

    // No panel: nothing is requested.
    core.set_panel(None);
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::CPU_CORES)),
        "no request with no panel open"
    );

    // The CPU panel is open: the rings come with the request.
    core.set_panel(Some(Module::Cpu));
    tick_at(&mut core, 4);
    assert!(details(&core)["cores"].is_array());
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::CPU_CORES)),
        "the CPU panel requests the rings"
    );
}

/// Scripts the processor model of `CPU_MODEL`: one entry that repeats.
fn script_cpu_model(fake: &SharedFake, model: Sampled<String>) {
    fake.with(|f| {
        f.script_cpu_model(vec![model]);
    });
}

#[test]
fn cpu_model_is_the_normalized_name_when_it_is_readable() {
    let dir = TempDir::new("panel-cpu-model");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_cpu_model(&fake, Ok("AMD Ryzen 7 9800X3D".to_owned()));
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(details["model"], json!("AMD Ryzen 7 9800X3D"));
}

#[test]
fn cpu_model_is_omitted_when_it_is_unreadable_or_empty() {
    // No placeholder text: an unreadable or empty name leaves the field out.
    for model in [Err(Reason::NoSensor), Ok(String::new())] {
        let dir = TempDir::new("panel-cpu-model-omitted");
        let fake = SharedFake::new();
        script_cpu(&fake);
        script_cpu_model(&fake, model.clone());
        let mut core = core_in(&dir, &fake, ",", ".");
        let details = details_after(&mut core, Module::Cpu, 2);

        assert!(details.get("model").is_none(), "{model:?}: no model field");
        assert_eq!(
            details["hero"]["state"],
            json!(0),
            "the rest is still there"
        );
    }
}

#[test]
fn cpu_model_is_requested_only_while_the_cpu_panel_is_open() {
    let dir = TempDir::new("panel-cpu-model-open-only");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_cpu_model(&fake, Ok("AMD Ryzen 7 9800X3D".to_owned()));
    let mut core = core_in(&dir, &fake, ",", ".");

    details_after(&mut core, Module::Mem, 1);
    assert!(
        fake.requests()
            .iter()
            .all(|sources| !sources.contains(SourceSet::CPU_MODEL)),
        "no request while another panel is open"
    );
    core.set_panel(Some(Module::Cpu));
    tick_at(&mut core, 2);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::CPU_MODEL)),
        "the CPU panel requests the model"
    );
    assert_eq!(details(&core)["model"], json!("AMD Ryzen 7 9800X3D"));
}

/// Scripts the system uptime of `UPTIME` in seconds: one entry that repeats.
fn script_uptime(fake: &SharedFake, uptime: Sampled<u64>) {
    fake.with(|f| {
        f.script_uptime(vec![uptime]);
    });
}

#[test]
fn uptime_number_is_the_formatted_uptime_when_readable() {
    let dir = TempDir::new("panel-cpu-uptime");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_uptime(&fake, Ok(166_520));
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(
        text_of(&details["numbers"], "uptime").as_deref(),
        Some("1:22:15:20")
    );
}

#[test]
fn uptime_number_is_omitted_when_unreadable_or_not_scripted() {
    // No placeholder text: an unreadable uptime leaves the number out, and so does one that is never scripted.
    let dir = TempDir::new("panel-cpu-uptime-unreadable");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_uptime(&fake, Err(Reason::NoSensor));
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert!(
        text_of(&details["numbers"], "uptime").is_none(),
        "an unreadable uptime"
    );
    assert_eq!(
        details["hero"]["state"],
        json!(0),
        "the rest is still there"
    );

    let dir = TempDir::new("panel-cpu-uptime-unscripted");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 2);

    assert!(
        text_of(&details["numbers"], "uptime").is_none(),
        "an unscripted uptime"
    );
}

#[test]
fn uptime_is_requested_only_while_the_cpu_panel_is_open() {
    let dir = TempDir::new("panel-cpu-uptime-open-only");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_uptime(&fake, Ok(166_520));
    let mut core = core_in(&dir, &fake, ",", ".");

    details_after(&mut core, Module::Mem, 1);
    assert!(
        fake.requests()
            .iter()
            .all(|sources| !sources.contains(SourceSet::UPTIME)),
        "no request while another panel is open"
    );
    core.set_panel(Some(Module::Cpu));
    tick_at(&mut core, 2);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::UPTIME)),
        "the CPU panel requests the uptime"
    );
    assert_eq!(
        text_of(&details(&core)["numbers"], "uptime").as_deref(),
        Some("1:22:15:20")
    );
    core.set_panel(None);
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::UPTIME)),
        "the panel is closed again"
    );
}

#[test]
fn memory_panel_numbers_without_commit_and_swap_when_the_platform_has_none() {
    let dir = TempDir::new("panel-mem");
    let fake = SharedFake::new();
    let used = (14.4 * GIB as f64) as u64;
    fake.with(|f| {
        f.script_memory(vec![Ok(MemoryReading {
            total_bytes: 20 * GIB,
            used_bytes: used,
            available_bytes: 20 * GIB - used,
            cached_bytes: 3 * GIB,
            commit_used_bytes: 0,
            commit_limit_bytes: 0,
            swap_used_bytes: 0,
            swap_total_bytes: 0,
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Mem, 1);

    assert_eq!(details["hero"]["text"], json!("72%"));
    assert_eq!(
        details["hero"]["state"],
        json!(1),
        "72 percent is a warning"
    );
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["app", "cached", "free"],
        "commit and swap are absent when the platform reports none"
    );
    assert_eq!(
        text_of(&details["numbers"], "app").as_deref(),
        Some("14,4 GiB")
    );
    assert_eq!(
        text_of(&details["numbers"], "cached").as_deref(),
        Some("3 GiB")
    );
    assert_eq!(
        text_of(&details["numbers"], "free").as_deref(),
        Some("5,6 GiB")
    );
    assert_eq!(details["subtitle"], json!([]));
}

#[test]
fn memory_panel_commit_swap_and_top_four_processes_by_memory() {
    let dir = TempDir::new("panel-mem-full");
    let fake = SharedFake::new();
    let used = (14.4 * GIB as f64) as u64;
    fake.with(|f| {
        f.script_memory(vec![Ok(MemoryReading {
            total_bytes: 20 * GIB,
            used_bytes: used,
            available_bytes: 20 * GIB - used,
            cached_bytes: 3 * GIB,
            commit_used_bytes: 22 * GIB,
            commit_limit_bytes: 40 * GIB,
            swap_used_bytes: (1.2 * GIB as f64) as u64,
            swap_total_bytes: 2 * GIB,
        })]);
        f.script_processes(vec![Ok(ProcessReading {
            top: vec![
                process("Sistema", 0.0, GIB / 10, 0.0),
                process("Servidor gráfico", 0.0, 5 * GIB / 2, 0.0),
                process("Editor de código", 0.0, (22.5 * GIB as f64) as u64, 0.0),
                process("Navegador", 0.0, 4 * GIB, 0.0),
                process("Contêineres", 0.0, (4.4 * GIB as f64) as u64, 0.0),
            ],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // Pinned, so that the test does not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 4 }));
    let details = details_after(&mut core, Module::Mem, 1);

    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["app", "cached", "free", "commit", "swap"]
    );
    assert_eq!(
        text_of(&details["numbers"], "commit").as_deref(),
        Some("22 GiB / 40 GiB")
    );
    assert_eq!(
        text_of(&details["numbers"], "swap").as_deref(),
        Some("1,2 GiB / 2 GiB")
    );
    let names: Vec<&str> = details["processes"]
        .as_array()
        .expect("a list")
        .iter()
        .map(|entry| entry["name"].as_str().expect("a name"))
        .collect();
    assert_eq!(
        names,
        [
            "Editor de código",
            "Contêineres",
            "Navegador",
            "Servidor gráfico"
        ]
    );
    assert_eq!(details["processes"][0]["text"], json!("22,5 GiB"));
    assert_eq!(
        details["processes"][0]["value"].as_f64(),
        Some((22.5 * GIB as f64) as u64 as f64)
    );
}

/// Scripts the installed-memory summary of `MEMORY_INFO`: one entry that repeats.
fn script_memory_info(fake: &SharedFake, info: Sampled<MemoryInfo>) {
    fake.with(|f| {
        f.script_memory_info(vec![info]);
    });
}

/// Scripts a memory reading of 10 GiB used out of 20 GiB, so the memory hero is 50 percent.
fn script_memory_reading(fake: &SharedFake) {
    fake.with(|f| {
        f.script_memory(vec![Ok(MemoryReading {
            total_bytes: 20 * GIB,
            used_bytes: 10 * GIB,
            available_bytes: 10 * GIB,
            cached_bytes: 3 * GIB,
            commit_used_bytes: 0,
            commit_limit_bytes: 0,
            swap_used_bytes: 0,
            swap_total_bytes: 0,
        })]);
    });
}

/// Two 32 GiB DDR5 modules, configured at 6000 MT/s.
fn ddr5_two_by_32_gib() -> MemoryInfo {
    MemoryInfo {
        installed_bytes: 64 * GIB,
        module_count: 2,
        kind: Some(MemoryKind::Ddr5),
        speed_mts: Some(6000),
    }
}

#[test]
fn memory_panel_hardware_gives_the_installed_size_type_and_configured_speed() {
    let dir = TempDir::new("panel-mem-hardware");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    script_memory_info(&fake, Ok(ddr5_two_by_32_gib()));
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Mem, 1);

    assert_eq!(
        details["hardware"],
        json!({
            "installed_bytes": 64 * GIB,
            "modules": 2,
            "type": "DDR5",
            "speed_mts": 6000,
        })
    );
    assert!(
        details.get("hardware_reason").is_none(),
        "no reason when the hardware is known"
    );
    assert_eq!(
        details["hero"]["text"],
        json!("50%"),
        "the rest of the panel is there"
    );
}

#[test]
fn memory_panel_hardware_leaves_out_what_is_unknown() {
    // No module reports its size, and the speed and type are unknown: only the module count is left. The
    // shell then shows the total memory it already has.
    let dir = TempDir::new("panel-mem-hardware-partial");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    script_memory_info(
        &fake,
        Ok(MemoryInfo {
            installed_bytes: 0,
            module_count: 1,
            kind: None,
            speed_mts: None,
        }),
    );
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Mem, 1);

    assert_eq!(details["hardware"], json!({ "modules": 1 }));
    assert!(details.get("hardware_reason").is_none());
}

#[test]
fn memory_panel_hardware_unavailable_sends_the_reason_code_and_no_hardware() {
    let dir = TempDir::new("panel-mem-hardware-unavailable");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    script_memory_info(&fake, Err(Reason::NoSensor));
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Mem, 1);

    assert!(
        details.get("hardware").is_none(),
        "no hardware without a reading"
    );
    assert_eq!(
        details["hardware_reason"],
        json!(Reason::NoSensor.code()),
        "the reason code, not text"
    );
    assert_eq!(
        details["hero"]["text"],
        json!("50%"),
        "the rest of the panel is there"
    );
}

#[test]
fn memory_hardware_is_requested_and_produced_only_while_the_memory_panel_is_open() {
    let dir = TempDir::new("panel-mem-hardware-open-only");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_memory_info(&fake, Ok(ddr5_two_by_32_gib()));
    let mut core = core_in(&dir, &fake, ",", ".");

    let cpu = details_after(&mut core, Module::Cpu, 1);
    assert!(
        cpu.get("hardware").is_none() && cpu.get("hardware_reason").is_none(),
        "no memory hardware on the CPU panel"
    );
    assert!(
        fake.requests()
            .iter()
            .all(|sources| !sources.contains(SourceSet::MEMORY_INFO)),
        "no request while another panel is open"
    );

    core.set_panel(Some(Module::Mem));
    tick_at(&mut core, 2);
    assert_eq!(details(&core)["hardware"]["modules"], json!(2));
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::MEMORY_INFO)),
        "the Memory panel requests the hardware"
    );

    core.set_panel(None);
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::MEMORY_INFO)),
        "no request with no panel open"
    );
}

#[test]
fn disk_panel_hero_subtitle_rates_processes_and_every_monitored_disk() {
    let dir = TempDir::new("panel-disk");
    let fake = SharedFake::new();
    // The system volume is 40 percent used; the second volume has been disconnected.
    let volumes = vec![
        VolumeInfo {
            id: "vol-sys".to_owned(),
            mount: "C:\\".to_owned(),
            name: "Sistema".to_owned(),
            system: true,
            connected: true,
            total_bytes: 100 * GIB,
            free_bytes: Some(60 * GIB),
            physical_disk: Some(0),
        },
        VolumeInfo {
            id: "vol-d".to_owned(),
            mount: "D:\\".to_owned(),
            name: "Dados".to_owned(),
            system: false,
            connected: false,
            total_bytes: 500 * GIB,
            free_bytes: None,
            physical_disk: Some(1),
        },
    ];
    let io = |read_bytes: u64, write_bytes: u64| {
        vec![DiskIoCounters {
            physical_disk: 0,
            read_bytes,
            write_bytes,
        }]
    };
    fake.with(|f| {
        f.script_disk(vec![
            Ok(DiskReading {
                volumes: volumes.clone(),
                io: io(0, 0),
            }),
            Ok(DiskReading {
                volumes: volumes.clone(),
                io: io(30 * MIB, 2 * MIB),
            }),
        ]);
        f.script_processes(vec![Ok(ProcessReading {
            top: vec![
                process("Sistema", 0.0, 0, 4.0 * KIB_F),
                process("Editor de código", 0.0, 0, 541.0 * KIB_F),
                process("Sincronização", 0.0, 0, 104.0 * KIB_F),
                process("Gerenciador de arquivos", 0.0, 0, 338.0 * KIB_F),
                process("Indexador", 0.0, 0, 8.0 * KIB_F),
            ],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // Pinned, so that the test does not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 4 }));
    patch(
        &mut core,
        json!({"disks": [
            {"slot": 0, "id": "", "label": "SSD"},
            {"slot": 1, "id": "vol-d", "label": "HD"}
        ]}),
    );
    let details = details_after(&mut core, Module::Disk, 2);

    assert_eq!(details["hero"]["value"].as_f64(), Some(40.0));
    assert_eq!(details["hero"]["text"], json!("40%"));
    assert_eq!(details["hero"]["state"], json!(0));
    assert_eq!(
        text_of(&details["subtitle"], "free").as_deref(),
        Some("60 GiB")
    );
    assert_eq!(
        text_of(&details["numbers"], "read").as_deref(),
        Some("30 MiB/s")
    );
    assert_eq!(
        text_of(&details["numbers"], "write").as_deref(),
        Some("2 MiB/s")
    );

    let processes = details["processes"].as_array().expect("a list");
    let names: Vec<&str> = processes
        .iter()
        .map(|entry| entry["name"].as_str().expect("a name"))
        .collect();
    assert_eq!(
        names,
        [
            "Editor de código",
            "Gerenciador de arquivos",
            "Sincronização",
            "Indexador"
        ]
    );
    assert_eq!(processes[0]["text"], json!("541 KiB/s"));

    let disks = details["disks"].as_array().expect("a list");
    assert_eq!(disks.len(), 2, "every monitored disk is listed");
    assert_eq!(disks[0]["id"], json!(""));
    assert_eq!(disks[0]["label"], json!("SSD"));
    assert_eq!(disks[0]["used_pct"].as_f64(), Some(40.0));
    assert_eq!(disks[0]["free_text"], json!("60 GiB"));
    assert_eq!(disks[0]["read_text"], json!("30 MiB/s"));
    assert_eq!(disks[0]["write_text"], json!("2 MiB/s"));
    assert_eq!(disks[0]["state"], json!(0));
    assert_eq!(disks[1]["id"], json!("vol-d"));
    assert_eq!(disks[1]["used_pct"], json!(null));
    assert_eq!(
        disks[1]["state"],
        json!(3),
        "a disconnected disk is unavailable"
    );
    assert_eq!(disks[1]["reason"], json!(Reason::DiskDisconnected.code()));
    assert!(
        disks[1].get("free_text").is_none(),
        "hidden values are absent"
    );
}

#[test]
fn disk_panel_system_disk_carries_the_volume_id_of_its_history_series() {
    // The system disk has the empty id in settings, but its history series is keyed by the volume id that
    // the sampler reports (frame.rs resolves the empty id to the system volume). The panel must send that id.
    let dir = TempDir::new("panel-disk-volume-id");
    let fake = SharedFake::new();
    const SYSTEM_VOLUME: &str = "\\\\?\\Volume{0b1c2d3e-0000-4000-8000-000000000001}\\";
    let volumes = vec![
        VolumeInfo {
            id: SYSTEM_VOLUME.to_owned(),
            mount: "C:\\".to_owned(),
            name: "Windows".to_owned(),
            system: true,
            connected: true,
            total_bytes: 100 * GIB,
            free_bytes: Some(60 * GIB),
            physical_disk: Some(0),
        },
        VolumeInfo {
            id: "vol-d".to_owned(),
            mount: "D:\\".to_owned(),
            name: "Dados".to_owned(),
            system: false,
            connected: true,
            total_bytes: 500 * GIB,
            free_bytes: Some(400 * GIB),
            physical_disk: Some(1),
        },
    ];
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes: volumes.clone(),
            io: vec![DiskIoCounters {
                physical_disk: 0,
                read_bytes: 0,
                write_bytes: 0,
            }],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(
        &mut core,
        json!({"disks": [
            {"slot": 0, "id": "", "label": "SSD"},
            {"slot": 1, "id": "vol-d", "label": "HD"}
        ]}),
    );
    let details = details_after(&mut core, Module::Disk, 2);

    let disks = details["disks"].as_array().expect("a list");
    assert_eq!(
        disks[0]["id"],
        json!(""),
        "the system disk keeps the empty id"
    );
    assert_eq!(
        disks[0]["volume_id"],
        json!(SYSTEM_VOLUME),
        "the system disk sends the volume id of its history series"
    );
    assert_eq!(disks[1]["id"], json!("vol-d"), "an extra disk keeps its id");
    assert_eq!(disks[1]["volume_id"], json!("vol-d"));

    // The keys built from the volume ids are the keys the history writer records under.
    let system_key = catalog::series_disk(SYSTEM_VOLUME, "used");
    assert!(
        history_has_samples(&core, &system_key, 2),
        "{system_key} has the system volume's samples"
    );
    assert!(history_has_samples(
        &core,
        &catalog::series_disk("vol-d", "used"),
        2
    ));
}

/// One KiB as f64, for the I/O rates of the process list.
const KIB_F: f64 = 1024.0;

#[test]
fn gpu_panel_compares_two_gpus_and_leaves_out_the_missing_fan() {
    let dir = TempDir::new("panel-gpu");
    let fake = SharedFake::new();
    let integrated = GpuInfo {
        slot: 0,
        name: "Gráfica integrada".to_owned(),
        kind: GpuKind::Integrated,
        usage_pct: Some(12.0),
        vram_used_bytes: Some((1.6 * GIB as f64) as u64),
        vram_total_bytes: Some(2 * GIB),
        temperature_c: Some(52.0),
        clock_mhz: Some(350.0),
        power_w: Some(3.0),
        fan_rpm: None,
    };
    let dedicated = GpuInfo {
        slot: 1,
        name: "Placa dedicada".to_owned(),
        kind: GpuKind::Discrete,
        usage_pct: Some(74.0),
        vram_used_bytes: Some((5.1 * GIB as f64) as u64),
        vram_total_bytes: Some(8 * GIB),
        temperature_c: Some(71.0),
        clock_mhz: Some(1850.0),
        power_w: Some(96.0),
        fan_rpm: Some(2150.0),
    };
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![integrated, dedicated],
        })]);
        f.script_processes(vec![Ok(ProcessReading {
            top: vec![
                gpu_process("Jogo", 68.0, 1),
                gpu_process("Navegador", 9.0, 0),
                gpu_process("Editor de vídeo", 6.0, 1),
                gpu_process("Servidor gráfico", 3.0, 0),
                gpu_process("Sistema", 0.5, 0),
            ],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Gpu, 1);

    assert_eq!(details["hero"]["value"].as_f64(), Some(74.0));
    assert_eq!(details["hero"]["text"], json!("74%"));
    assert_eq!(
        details["hero"]["state"],
        json!(1),
        "74 percent is a warning"
    );
    assert_eq!(details["busiest_slot"], json!(1));

    let gpus = details["gpus"].as_array().expect("a list");
    assert_eq!(gpus.len(), 2);
    assert_eq!(gpus[0]["slot"], json!(0));
    assert_eq!(gpus[0]["kind"], json!("integrated"));
    assert_eq!(gpus[0]["usage_text"], json!("12%"));
    assert_eq!(gpus[0]["vram_used_text"], json!("1,6 GiB"));
    assert_eq!(gpus[0]["vram_total_text"], json!("2 GiB"));
    assert_eq!(gpus[0]["temperature_text"], json!("52°"));
    assert_eq!(gpus[0]["clock_text"], json!("350 MHz"));
    assert_eq!(gpus[0]["power_text"], json!("3 W"));
    assert!(
        gpus[0].get("fan_text").is_none(),
        "the missing fan is absent"
    );
    assert_eq!(
        gpus[0]["fields"],
        json!(["usage", "vram", "temperature", "clock", "power"])
    );

    assert_eq!(gpus[1]["kind"], json!("discrete"));
    assert_eq!(gpus[1]["vram_used_text"], json!("5,1 GiB"));
    assert_eq!(gpus[1]["clock_text"], json!("1,85 GHz"));
    assert_eq!(gpus[1]["fan_text"], json!("2.150 rpm"));
    assert_eq!(
        gpus[1]["fields"],
        json!(["usage", "vram", "temperature", "clock", "power", "fan"])
    );
}

/// A process that uses the GPU `gpu_pct` percent in slot `slot`.
fn gpu_process(name: &str, gpu_pct: f32, slot: u8) -> ProcessUsage {
    ProcessUsage {
        gpu_pct: Some(gpu_pct),
        gpu_slot: Some(slot),
        ..process(name, 0.0, 0, 0.0)
    }
}

#[test]
fn gpu_processes_are_the_top_four_across_gpus_with_their_slot() {
    let dir = TempDir::new("panel-gpu-procs");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![GpuInfo {
                usage_pct: Some(74.0),
                ..gpu_info_for_test(0)
            }],
        })]);
        f.script_processes(vec![Ok(ProcessReading {
            top: vec![
                gpu_process("Jogo", 68.0, 1),
                gpu_process("Navegador", 9.0, 0),
                gpu_process("Editor de vídeo", 6.0, 1),
                gpu_process("Servidor gráfico", 3.0, 0),
                gpu_process("Sistema", 0.5, 0),
            ],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // Pinned, so that the test does not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 4 }));
    let details = details_after(&mut core, Module::Gpu, 1);

    let processes = details["processes"].as_array().expect("a list");
    assert_eq!(processes.len(), 4, "at most four processes");
    let names: Vec<&str> = processes
        .iter()
        .map(|entry| entry["name"].as_str().expect("a name"))
        .collect();
    assert_eq!(
        names,
        ["Jogo", "Navegador", "Editor de vídeo", "Servidor gráfico"]
    );
    assert_eq!(processes[0]["gpu_slot"], json!(1));
    assert_eq!(processes[0]["text"], json!("68,0%"));
    assert_eq!(processes[1]["gpu_slot"], json!(0));
}

/// A plain GPU in `slot` with 10 percent usage and no other field.
fn gpu_info_for_test(slot: u8) -> GpuInfo {
    GpuInfo {
        slot,
        name: format!("GPU {slot}"),
        kind: GpuKind::Discrete,
        usage_pct: Some(10.0),
        vram_used_bytes: None,
        vram_total_bytes: None,
        temperature_c: None,
        clock_mhz: None,
        power_w: None,
        fan_rpm: None,
    }
}

#[test]
fn gpu_frame_rate_line_appears_only_when_frame_rate_is_enabled() {
    let dir = TempDir::new("panel-gpu-fps");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![gpu_info_for_test(0)],
        })]);
        f.script_fps(vec![Ok(FpsReading { fps: 27.0 })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let disabled = details_after(&mut core, Module::Gpu, 1);
    assert!(
        text_of(&disabled["numbers"], "fps").is_none(),
        "frame rate is off by default"
    );

    patch(&mut core, json!({"fps": {"enabled": true}}));
    tick_at(&mut core, 2);
    let enabled = details(&core);
    assert_eq!(
        text_of(&enabled["numbers"], "fps").as_deref(),
        Some("27 fps")
    );
}

#[test]
fn gpu_panel_sends_the_reason_when_frame_rate_is_on_and_unavailable() {
    let dir = TempDir::new("panel-gpu-fps-reason");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![gpu_info_for_test(0)],
        })]);
        f.script_fps(vec![Err(Reason::NeedsPerfLogUsers)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let off = details_after(&mut core, Module::Gpu, 1);
    assert!(
        off.get("fps_reason").is_none(),
        "no reason while frame rate is off"
    );

    patch(&mut core, json!({"fps": {"enabled": true}}));
    tick_at(&mut core, 2);
    let needs_group = details(&core);
    assert_eq!(
        needs_group["fps_reason"],
        json!(Reason::NeedsPerfLogUsers.code()),
        "frame rate on and unavailable: the reason code"
    );
    assert!(
        text_of(&needs_group["numbers"], "fps").is_none(),
        "no frame rate number without a reading"
    );

    fake.with(|f| {
        f.script_fps(vec![Err(Reason::UnsupportedOs)]);
    });
    tick_at(&mut core, 3);
    assert_eq!(
        details(&core)["fps_reason"],
        json!(Reason::UnsupportedOs.code())
    );

    fake.with(|f| {
        f.script_fps(vec![Ok(FpsReading { fps: 27.0 })]);
    });
    tick_at(&mut core, 4);
    let working = details(&core);
    assert!(
        working.get("fps_reason").is_none(),
        "no reason while the reading works"
    );
    assert_eq!(
        text_of(&working["numbers"], "fps").as_deref(),
        Some("27 fps")
    );
}

#[test]
fn network_panel_has_day_totals_and_connection() {
    let dir = TempDir::new("panel-net");
    let fake = SharedFake::new();
    let network = |rx_bytes: u64, tx_bytes: u64| {
        Ok(NetworkReading {
            interfaces: vec![InterfaceCounters {
                id: 1,
                rx_bytes,
                tx_bytes,
            }],
            connection: ConnectionKind::Wifi,
            connected: true,
            interface_changed: false,
        })
    };
    fake.with(|f| {
        f.script_network(vec![
            network(0, 0),
            network(MIB, 512 * 1024),
            network(3 * MIB, MIB),
        ]);
        f.script_net_processes(vec![Ok(Vec::new())]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // The automatic unit, so that the rate texts are the byte texts (a fresh file reads bit/s).
    set_net_units(&mut core, None, None);
    let details = details_after(&mut core, Module::Net, 3);

    // Day totals are the sums of the deltas: 1 MiB + 2 MiB received, 512 KiB + 512 KiB sent.
    assert_eq!(details["hero"]["value"].as_f64(), Some((2 * MIB) as f64));
    assert_eq!(details["hero"]["text"], json!("2 MiB/s"));
    assert_eq!(
        details["hero"]["state"],
        json!(4),
        "network has no thresholds"
    );
    assert_eq!(
        details["subtitle"][0],
        json!({"key": "connection", "code": "wifi"})
    );
    assert_eq!(
        details["subtitle"][1],
        json!({"key": "connected", "value": true})
    );
    assert_eq!(
        text_of(&details["numbers"], "down").as_deref(),
        Some("2 MiB/s")
    );
    assert_eq!(
        text_of(&details["numbers"], "up").as_deref(),
        Some("512 KiB/s")
    );
    assert_eq!(
        text_of(&details["numbers"], "today_down").as_deref(),
        Some("3 MiB")
    );
    assert_eq!(
        text_of(&details["numbers"], "today_up").as_deref(),
        Some("1 MiB")
    );
    assert_eq!(
        details["processes"],
        json!([]),
        "no process rows were scripted, so the list is a gap"
    );
}

/// Scripts a Wi-Fi link for three ticks: the download is 2 MiB/s and the upload 512 KiB/s at the third tick, and no
/// process uses the network.
fn script_wifi_rates(fake: &SharedFake) {
    let network = |rx_bytes: u64, tx_bytes: u64| {
        Ok(NetworkReading {
            interfaces: vec![InterfaceCounters {
                id: 1,
                rx_bytes,
                tx_bytes,
            }],
            connection: ConnectionKind::Wifi,
            connected: true,
            interface_changed: false,
        })
    };
    fake.with(|f| {
        f.script_network(vec![
            network(0, 0),
            network(MIB, 512 * 1024),
            network(3 * MIB, MIB),
        ]);
        f.script_net_processes(vec![Ok(Vec::new())]);
    });
}

/// The Network panel of [`script_wifi_rates`] after three ticks. `decimal` and `group` are the separators of the locale,
/// and `unit` is the network unit of `net.down` and `net.up` (`None` removes the member, the automatic unit).
fn network_rates(name: &str, decimal: &str, group: &str, unit: Option<&str>) -> Value {
    let dir = TempDir::new(name);
    let fake = SharedFake::new();
    script_wifi_rates(&fake);
    let mut core = core_in(&dir, &fake, decimal, group);
    set_net_units(&mut core, unit, unit);
    details_after(&mut core, Module::Net, 3)
}

#[test]
fn network_panel_total_is_the_sum_of_the_download_and_the_upload() {
    let pt = network_rates("panel-net-total-pt", ",", ".", None);
    assert_eq!(text_of(&pt["numbers"], "down").as_deref(), Some("2 MiB/s"));
    assert_eq!(text_of(&pt["numbers"], "up").as_deref(), Some("512 KiB/s"));
    assert_eq!(
        text_of(&pt["numbers"], "total").as_deref(),
        Some("2,5 MiB/s"),
        "2 MiB/s and 512 KiB/s together"
    );
    assert_eq!(
        pt["hero"]["text"],
        json!("2 MiB/s"),
        "the hero of the core keeps the download"
    );
    let keys = keys_of(&pt["numbers"]);
    assert_eq!(keys.first().map(String::as_str), Some("down"));
    assert_eq!(keys.get(1).map(String::as_str), Some("up"));
    assert_eq!(
        keys.get(2).map(String::as_str),
        Some("total"),
        "the total follows the two rates"
    );

    let en = network_rates("panel-net-total-en", ".", ",", None);
    assert_eq!(
        text_of(&en["numbers"], "total").as_deref(),
        Some("2.5 MiB/s"),
        "the en-US separators"
    );
}

#[test]
fn network_total_is_the_sum_and_a_missing_rate_counts_as_zero_when_the_other_is_finite() {
    use vitalis_core::panel::network_total;
    assert_eq!(network_total(Some(2.0), Some(0.5)), Some(2.5));
    assert_eq!(
        network_total(Some(2.0), None),
        Some(2.0),
        "a missing upload counts as zero"
    );
    assert_eq!(
        network_total(None, Some(0.5)),
        Some(0.5),
        "a missing download counts as zero"
    );
    assert_eq!(
        network_total(Some(f64::NAN), Some(0.5)),
        Some(0.5),
        "a rate that is not finite counts as zero"
    );
    assert_eq!(network_total(Some(2.0), Some(f64::INFINITY)), Some(2.0));
}

#[test]
fn network_total_is_absent_when_neither_rate_is_known() {
    use vitalis_core::panel::network_total;
    assert_eq!(network_total(None, None), None);
    assert_eq!(network_total(Some(f64::NAN), None), None);
    assert_eq!(network_total(Some(f64::INFINITY), Some(f64::NAN)), None);
}

#[test]
fn network_panel_reads_in_bit_per_second_when_the_unit_is_bit() {
    // 2 MiB/s is 16,8 Mbit/s, 512 KiB/s is 4,2 Mbit/s and their sum, 2,5 MiB/s, is 21 Mbit/s. The hero keeps the
    // download in bytes per second, and the day volumes stay in bytes.
    let pt = network_rates("panel-net-bit-pt", ",", ".", Some("bit"));
    assert_eq!(pt["hero"]["value"].as_f64(), Some((2 * MIB) as f64));
    assert_eq!(pt["hero"]["text"], json!("16,8 Mbit/s"));
    assert_eq!(
        text_of(&pt["numbers"], "down").as_deref(),
        Some("16,8 Mbit/s")
    );
    assert_eq!(text_of(&pt["numbers"], "up").as_deref(), Some("4,2 Mbit/s"));
    assert_eq!(
        text_of(&pt["numbers"], "total").as_deref(),
        Some("21 Mbit/s")
    );
    assert_eq!(
        text_of(&pt["numbers"], "today_down").as_deref(),
        Some("3 MiB")
    );
    assert_eq!(
        text_of(&pt["numbers"], "today_up").as_deref(),
        Some("1 MiB")
    );

    let en = network_rates("panel-net-bit-en", ".", ",", Some("bit"));
    assert_eq!(en["hero"]["text"], json!("16.8 Mbit/s"));
    assert_eq!(
        text_of(&en["numbers"], "total").as_deref(),
        Some("21 Mbit/s")
    );
}

#[test]
fn network_process_rates_read_in_kbit_and_mbit_per_second_when_the_unit_is_bit() {
    // Navegador moves 2 MiB/s down and 1 MiB/s up; Cache moves 106 250 bytes per second down, which is 850 kbit/s.
    let rows = vec![
        net_row(10, "Navegador", 2 * MIB, MIB),
        net_row(3, "Cache", 106_250, 0),
    ];
    let details = net_details_in("panel-net-bit-rows", Ok(rows), Some("bit"));
    let processes = &details["processes"];
    assert_eq!(names_of(processes), vec!["Navegador", "Cache"]);
    assert_eq!(processes[0]["text"], json!("25,2 Mbit/s"));
    assert_eq!(processes[0]["down_text"], json!("16,8 Mbit/s"));
    assert_eq!(processes[0]["up_text"], json!("8,4 Mbit/s"));
    assert_eq!(processes[1]["text"], json!("850 kbit/s"));
    assert_eq!(processes[1]["down_text"], json!("850 kbit/s"));
    assert_eq!(processes[1]["up_text"], json!("0 bit/s"));
    assert_eq!(
        processes[1]["value"].as_f64(),
        Some(106_250.0),
        "the value that ranks a row stays in bytes per second"
    );
}

#[test]
fn network_texts_keep_the_byte_rates_for_the_automatic_kib_and_mib_units() {
    for unit in [None, Some("kib"), Some("mib")] {
        let name = format!("panel-net-units-{}", unit.unwrap_or("auto"));
        let details = network_rates(&name, ",", ".", unit);
        assert_eq!(details["hero"]["text"], json!("2 MiB/s"), "{name}");
        assert_eq!(
            text_of(&details["numbers"], "down").as_deref(),
            Some("2 MiB/s"),
            "{name}"
        );
        assert_eq!(
            text_of(&details["numbers"], "up").as_deref(),
            Some("512 KiB/s"),
            "{name}"
        );
        assert_eq!(
            text_of(&details["numbers"], "total").as_deref(),
            Some("2,5 MiB/s"),
            "{name}"
        );
        assert_eq!(
            text_of(&details["numbers"], "today_down").as_deref(),
            Some("3 MiB"),
            "{name}"
        );
    }
    for unit in [None, Some("kib"), Some("mib")] {
        let name = format!("panel-net-rows-{}", unit.unwrap_or("auto"));
        let rows = vec![net_row(10, "Navegador", 2 * MIB, MIB)];
        let details = net_details_in(&name, Ok(rows), unit);
        let entry = &details["processes"][0];
        assert_eq!(entry["text"], json!("3 MiB/s"), "{name}");
        assert_eq!(entry["down_text"], json!("2 MiB/s"), "{name}");
        assert_eq!(entry["up_text"], json!("1 MiB/s"), "{name}");
    }
}

#[test]
fn network_panel_unit_is_the_visible_net_down_unit_and_falls_back_to_net_up() {
    // The unit comes from the visible net.down. When net.down is hidden, the visible net.up decides. The one unit
    // reads the hero and the rates alike.
    let cases = [
        (true, "16,8 Mbit/s", "4,2 Mbit/s"),
        (false, "2 MiB/s", "512 KiB/s"),
    ];
    for (hide_down, hero, up) in cases {
        let name = format!("panel-net-fallback-{hide_down}");
        let dir = TempDir::new(&name);
        let fake = SharedFake::new();
        script_wifi_rates(&fake);
        let mut core = core_in(&dir, &fake, ",", ".");
        // net.down is in KiB/s and net.up in bit/s.
        set_net_units(&mut core, Some("kib"), Some("bit"));
        if hide_down {
            set_visible(&mut core, "net.down", false);
        }
        let details = details_after(&mut core, Module::Net, 3);

        assert_eq!(details["hero"]["text"], json!(hero), "{name}");
        assert_eq!(
            text_of(&details["numbers"], "up").as_deref(),
            Some(up),
            "{name}"
        );
    }
}

#[test]
fn network_unit_with_both_net_indicators_hidden_uses_the_net_down_unit() {
    // With net.down and net.up both hidden, the unit is the stored unit of net.down. Each case stores the other unit
    // on net.up, so a panel that read net.up would show the wrong unit.
    let cases = [
        ("bit", "kib", "16,8 Mbit/s", "4,2 Mbit/s"),
        ("kib", "bit", "2 MiB/s", "512 KiB/s"),
    ];
    for (down, up, hero, up_text) in cases {
        let name = format!("panel-net-both-hidden-{down}");
        let dir = TempDir::new(&name);
        let fake = SharedFake::new();
        script_wifi_rates(&fake);
        let mut core = core_in(&dir, &fake, ",", ".");
        set_net_units(&mut core, Some(down), Some(up));
        set_visible(&mut core, "net.down", false);
        set_visible(&mut core, "net.up", false);
        let details = details_after(&mut core, Module::Net, 3);

        assert_eq!(details["hero"]["text"], json!(hero), "{name}");
        assert_eq!(
            text_of(&details["numbers"], "up").as_deref(),
            Some(up_text),
            "{name}"
        );
    }
}

#[test]
fn a_fresh_settings_file_reads_the_network_panel_in_bit_per_second() {
    // The defaults read both network indicators in bit/s, so the panel does too without any unit setting.
    let dir = TempDir::new("panel-net-fresh");
    let fake = SharedFake::new();
    script_wifi_rates(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Net, 3);

    assert_eq!(details["hero"]["text"], json!("16,8 Mbit/s"));
    assert_eq!(
        text_of(&details["numbers"], "down").as_deref(),
        Some("16,8 Mbit/s")
    );
}

/// A per-process network row with the given down and up rates, in bytes per second.
fn net_row(pid: u32, name: &str, down: u64, up: u64) -> NetProcessRow {
    NetProcessRow {
        pid,
        name: name.to_owned(),
        down_bytes_per_s: down as f64,
        up_bytes_per_s: up as f64,
    }
}

/// The names of a process list, in order.
fn names_of(list: &Value) -> Vec<String> {
    list.as_array()
        .expect("a process list")
        .iter()
        .map(|entry| entry["name"].as_str().expect("a name").to_owned())
        .collect()
}

/// The details of the Network panel, open at second 1, when the per-process reading gives `rows`, with the network
/// unit `unit` (`None` is the automatic unit). The network counters are scripted with one interface, so the rest of
/// the panel is present.
fn net_details_in(name: &str, rows: Sampled<Vec<NetProcessRow>>, unit: Option<&str>) -> Value {
    let dir = TempDir::new(name);
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Ok(NetworkReading {
            interfaces: vec![InterfaceCounters {
                id: 1,
                rx_bytes: 0,
                tx_bytes: 0,
            }],
            connection: ConnectionKind::Ethernet,
            connected: true,
            interface_changed: false,
        })]);
        f.script_net_processes(vec![rows]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // Pinned, so that the rows of the list do not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 4 }));
    set_net_units(&mut core, unit, unit);
    details_after(&mut core, Module::Net, 1)
}

/// [`net_details_in`] in the automatic unit, the unit of the byte texts.
fn net_details(name: &str, rows: Sampled<Vec<NetProcessRow>>) -> Value {
    net_details_in(name, rows, None)
}

#[test]
fn network_processes_rank_by_total_then_name_and_keep_four() {
    // Six rows with traffic and one without. The order is the total, then the name without case, so
    // "alfa" and "beta" come before "Zeta" at the same total, and the fifth and sixth rows are left out.
    let kib = 1024;
    let rows = vec![
        net_row(5, "Zeta", 512 * kib, 512 * kib),
        net_row(10, "Navegador", 2 * MIB, MIB),
        net_row(2, "beta", 512 * kib, 512 * kib),
        net_row(4, "Parado", 0, 0),
        net_row(9, "alfa", 512 * kib, 512 * kib),
        net_row(11, "Sincronia", MIB, MIB),
        net_row(3, "Cache", 256 * kib, 0),
    ];
    let details = net_details("panel-net-rank", Ok(rows));
    assert_eq!(
        names_of(&details["processes"]),
        vec!["Navegador", "Sincronia", "alfa", "beta"]
    );
}

#[test]
fn network_process_entry_has_the_total_and_both_directions() {
    let details = net_details(
        "panel-net-entry",
        Ok(vec![net_row(10, "Navegador", 2 * MIB, MIB)]),
    );
    let entry = &details["processes"][0];
    assert_eq!(entry["name"], json!("Navegador"));
    assert_eq!(entry["value"].as_f64(), Some((3 * MIB) as f64));
    assert_eq!(entry["text"], json!("3 MiB/s"));
    assert_eq!(entry["down_text"], json!("2 MiB/s"));
    assert_eq!(entry["up_text"], json!("1 MiB/s"));
}

#[test]
fn network_processes_without_traffic_are_dropped() {
    let details = net_details("panel-net-zero", Ok(vec![net_row(4, "Parado", 0, 0)]));
    assert_eq!(details["processes"], json!([]));
}

#[test]
fn network_processes_send_the_reason_and_omit_the_list_without_elevation() {
    // The shell hides the process card for reason 9 (needs_elevation).
    let details = net_details("panel-net-reason", Err(Reason::NeedsElevation));
    assert!(details.get("processes").is_none(), "the list is omitted");
    assert_eq!(details["processes_reason"], json!(9));
    assert_eq!(details["module"], json!("net"));
}

#[test]
fn network_processes_gap_is_an_empty_list_without_a_reason() {
    let details = net_details("panel-net-gap", Ok(Vec::new()));
    assert_eq!(details["processes"], json!([]));
    assert!(details.get("processes_reason").is_none());
}

#[test]
fn network_processes_are_absent_while_the_network_panel_is_closed() {
    let dir = TempDir::new("panel-net-closed");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_net_processes(vec![Ok(vec![net_row(10, "Navegador", MIB, MIB)])]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    tick_at(&mut core, 1);
    assert_eq!(details_json(&core), r#"{"module":null}"#);
}

#[test]
fn a_failed_network_session_is_logged_once_and_not_on_every_tick() {
    // ADR 0009: a start that fails after elevation writes one diagnostic when it begins. The list stays empty
    // because of the reason, and the log is not repeated on each tick while the same failure lasts.
    let dir = TempDir::new("panel-net-log");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_net_processes(vec![Err(Reason::UnsupportedOs)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    core.set_panel(Some(Module::Net));
    for second in 1..=3 {
        tick_at(&mut core, second);
    }
    let log = String::from_utf8(core.diagnostics_drain()).expect("diagnostic lines are UTF-8");
    assert_eq!(log.matches("net_processes_failed").count(), 1, "{log}");
    assert_eq!(
        details(&core)["processes_reason"],
        json!(Reason::UnsupportedOs.code())
    );
}

#[test]
fn latency_line_appears_only_when_latency_is_enabled() {
    let dir = TempDir::new("panel-latency");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Ok(NetworkReading {
            interfaces: vec![InterfaceCounters {
                id: 1,
                rx_bytes: 0,
                tx_bytes: 0,
            }],
            connection: ConnectionKind::Ethernet,
            connected: true,
            interface_changed: false,
        })]);
        f.script_latency(vec![Ok(LatencyReading { ms: 18.5 })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let disabled = details_after(&mut core, Module::Net, 1);
    assert!(text_of(&disabled["numbers"], "latency").is_none());

    patch(&mut core, json!({"latency": {"enabled": true}}));
    tick_at(&mut core, 2);
    let enabled = details(&core);
    assert_eq!(
        text_of(&enabled["numbers"], "latency").as_deref(),
        Some("18,5 ms")
    );
}

/// Scripts the link of the active interface of `NET_LINK`: one entry that repeats.
fn script_net_link(fake: &SharedFake, link: Sampled<NetLink>) {
    fake.with(|f| {
        f.script_net_link(vec![link]);
    });
}

/// The details of the Network panel, open at second 1, when the link reading is `link`. The counters of
/// one interface are scripted, so the rest of the panel is present.
fn net_link_details(name: &str, link: Sampled<NetLink>) -> Value {
    let dir = TempDir::new(name);
    let fake = SharedFake::new();
    script_net_link(&fake, link);
    fake.with(|f| {
        f.script_network_counters(1, &[(0, 0)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    details_after(&mut core, Module::Net, 1)
}

#[test]
fn network_link_ethernet_speed_is_text_in_pt_br() {
    let gigabit = net_link_details(
        "panel-net-link-1g",
        Ok(NetLink::Ethernet {
            speed_bps: Some(1_000_000_000),
        }),
    );
    assert_eq!(
        gigabit["link"],
        json!({"kind": "ethernet", "speed_text": "1 Gbps"})
    );

    let two_and_a_half = net_link_details(
        "panel-net-link-2-5g",
        Ok(NetLink::Ethernet {
            speed_bps: Some(2_500_000_000),
        }),
    );
    assert_eq!(
        two_and_a_half["link"],
        json!({"kind": "ethernet", "speed_text": "2,5 Gbps"})
    );
}

#[test]
fn network_link_ethernet_without_a_known_speed_has_no_speed_text() {
    for speed_bps in [None, Some(0)] {
        let details = net_link_details(
            "panel-net-link-ethernet-speed",
            Ok(NetLink::Ethernet { speed_bps }),
        );
        assert_eq!(
            details["link"],
            json!({"kind": "ethernet"}),
            "speed {speed_bps:?}"
        );
    }
}

#[test]
fn network_link_wifi_sends_the_standard_band_and_channel_codes() {
    let details = net_link_details(
        "panel-net-link-wifi",
        Ok(NetLink::Wifi {
            standard: Some(WifiStandard::Wifi6E),
            band: Some(WifiBand::Ghz6),
            channel: Some(37),
        }),
    );
    assert_eq!(
        details["link"],
        json!({"kind": "wifi", "standard": "wifi6e", "band": "6", "channel": 37})
    );
}

#[test]
fn network_link_wifi_codes_cover_every_standard_and_band() {
    let standards = [
        (WifiStandard::Legacy, "legacy"),
        (WifiStandard::Wifi4, "wifi4"),
        (WifiStandard::Wifi5, "wifi5"),
        (WifiStandard::Wifi6, "wifi6"),
        (WifiStandard::Wifi6E, "wifi6e"),
        (WifiStandard::Wifi7, "wifi7"),
    ];
    for (standard, code) in standards {
        let details = net_link_details(
            "panel-net-link-standards",
            Ok(NetLink::Wifi {
                standard: Some(standard),
                band: None,
                channel: None,
            }),
        );
        assert_eq!(details["link"]["standard"], json!(code));
    }
    let bands = [
        (WifiBand::Ghz2_4, "2.4"),
        (WifiBand::Ghz5, "5"),
        (WifiBand::Ghz6, "6"),
    ];
    for (band, code) in bands {
        let details = net_link_details(
            "panel-net-link-bands",
            Ok(NetLink::Wifi {
                standard: None,
                band: Some(band),
                channel: None,
            }),
        );
        assert_eq!(details["link"]["band"], json!(code));
    }
}

#[test]
fn network_link_wifi_with_unknown_parts_omits_those_keys() {
    let band_only = net_link_details(
        "panel-net-link-wifi-band",
        Ok(NetLink::Wifi {
            standard: None,
            band: Some(WifiBand::Ghz5),
            channel: None,
        }),
    );
    assert_eq!(band_only["link"], json!({"kind": "wifi", "band": "5"}));

    let nothing_known = net_link_details(
        "panel-net-link-wifi-unknown",
        Ok(NetLink::Wifi {
            standard: None,
            band: None,
            channel: None,
        }),
    );
    assert_eq!(nothing_known["link"], json!({"kind": "wifi"}));
}

#[test]
fn network_link_is_left_out_when_unknown_or_unreadable() {
    let unknown = net_link_details("panel-net-link-none", Ok(NetLink::None));
    assert!(unknown.get("link").is_none(), "an unknown link");

    let unreadable = net_link_details("panel-net-link-error", Err(Reason::NoSensor));
    assert!(unreadable.get("link").is_none(), "an unreadable link");
    assert_eq!(
        unreadable["module"],
        json!("net"),
        "the rest of the panel is there"
    );
}

#[test]
fn network_link_is_requested_only_while_the_network_panel_is_open() {
    let dir = TempDir::new("panel-net-link-open-only");
    let fake = SharedFake::new();
    script_net_link(
        &fake,
        Ok(NetLink::Ethernet {
            speed_bps: Some(1_000_000_000),
        }),
    );
    let mut core = core_in(&dir, &fake, ",", ".");

    details_after(&mut core, Module::Mem, 1);
    assert!(
        fake.requests()
            .iter()
            .all(|sources| !sources.contains(SourceSet::NET_LINK)),
        "no request while another panel is open"
    );

    core.set_panel(Some(Module::Net));
    tick_at(&mut core, 2);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::NET_LINK)),
        "the Network panel requests the link"
    );
    assert_eq!(details(&core)["link"]["speed_text"], json!("1 Gbps"));

    core.set_panel(None);
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::NET_LINK)),
        "the panel is closed again"
    );
}

/// The details of the Network panel, open at second 1, of a Wi-Fi connection: the link reading is `link` and the
/// Wi-Fi module temperature reading is `wifi`. The network reading is scripted, so the rest of the panel is present.
fn network_wifi_temperature_details(
    name: &str,
    link: Sampled<NetLink>,
    wifi: Sampled<f32>,
) -> Value {
    let dir = TempDir::new(name);
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Ok(NetworkReading {
            interfaces: vec![InterfaceCounters {
                id: 1,
                rx_bytes: 0,
                tx_bytes: 0,
            }],
            connection: ConnectionKind::Wifi,
            connected: true,
            interface_changed: false,
        })]);
        f.script_net_link(vec![link]);
        f.script_wifi_temp(vec![wifi]);
    });
    let mut core = macos_core_in(&dir, &fake);
    details_after(&mut core, Module::Net, 1)
}

/// The link of a Wi-Fi interface that is connected, on the 5 GHz band.
fn connected_wifi_link() -> Sampled<NetLink> {
    Ok(NetLink::Wifi {
        standard: Some(WifiStandard::Wifi6),
        band: Some(WifiBand::Ghz5),
        channel: Some(36),
    })
}

#[test]
fn network_panel_lists_the_wifi_module_temperature_as_the_last_number_on_a_wifi_link() {
    let details =
        network_wifi_temperature_details("panel-net-wifi-temp", connected_wifi_link(), Ok(54.0));
    assert_eq!(
        text_of(&details["numbers"], "wifi_temp").as_deref(),
        Some("54°"),
        "the same text format as the zones"
    );
    // The entry is additive: it comes after the existing numbers, so their keys and order do not change.
    assert_eq!(
        keys_of(&details["numbers"]).last().map(String::as_str),
        Some("wifi_temp")
    );
    assert!(
        text_of(&details["numbers"], "down").is_some(),
        "the rates stay in the panel"
    );
}

#[test]
fn network_panel_has_no_wifi_temperature_without_a_reading_or_outside_its_range() {
    for (name, wifi) in [
        ("absent", Err(Reason::NoSensor)),
        ("not-a-number", Ok(f32::NAN)),
        ("zero", Ok(0.0)),
        ("at-150", Ok(150.0)),
        ("above-150", Ok(160.0)),
    ] {
        let details = network_wifi_temperature_details(
            &format!("panel-net-wifi-{name}"),
            connected_wifi_link(),
            wifi,
        );
        assert_eq!(
            text_of(&details["numbers"], "wifi_temp"),
            None,
            "{name}: no entry"
        );
        assert_eq!(
            details["module"],
            json!("net"),
            "{name}: the rest of the panel is there"
        );
    }
}

#[test]
fn network_panel_has_no_wifi_temperature_on_an_ethernet_or_a_non_wifi_link() {
    // Ethernet, and neither Ethernet nor Wi-Fi, are link types the panel knows, so the Wi-Fi reading is left out.
    let ethernet = network_wifi_temperature_details(
        "panel-net-wifi-ethernet",
        Ok(NetLink::Ethernet {
            speed_bps: Some(1_000_000_000),
        }),
        Ok(54.0),
    );
    assert_eq!(
        text_of(&ethernet["numbers"], "wifi_temp"),
        None,
        "an Ethernet link"
    );
    let none =
        network_wifi_temperature_details("panel-net-wifi-no-link", Ok(NetLink::None), Ok(54.0));
    assert_eq!(
        text_of(&none["numbers"], "wifi_temp"),
        None,
        "no Wi-Fi link"
    );
}

#[test]
fn network_panel_sends_the_wifi_temperature_when_the_link_type_is_unreadable() {
    // An unreadable link does not tell the panel the type, so the entry is sent whenever the reading exists and the
    // shell decides from the connection it shows.
    let details = network_wifi_temperature_details(
        "panel-net-wifi-link-unreadable",
        Err(Reason::NoSensor),
        Ok(54.0),
    );
    assert_eq!(
        text_of(&details["numbers"], "wifi_temp").as_deref(),
        Some("54°")
    );
}

#[test]
fn temperature_panel_hero_is_the_hottest_zone_and_lists_each_zone() {
    let dir = TempDir::new("panel-tmp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![52.0, 61.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);

    assert_eq!(details["hero"]["value"].as_f64(), Some(61.0));
    assert_eq!(details["hero"]["text"], json!("61°"));
    assert_eq!(details["hero"]["state"], json!(0));
    assert_eq!(keys_of(&details["numbers"]), vec!["zone_0", "zone_1"]);
    // Hottest first: the 61° zone is zone_0, the 52° zone is zone_1.
    assert_eq!(
        text_of(&details["numbers"], "zone_0").as_deref(),
        Some("61°")
    );
    assert_eq!(
        text_of(&details["numbers"], "zone_1").as_deref(),
        Some("52°")
    );
    assert_eq!(details["subtitle"], json!([]));
    assert_eq!(details["processes"], json!([]));
}

#[test]
fn temperature_panel_zone_entries_carry_the_sensor_name_as_label_when_known() {
    let dir = TempDir::new("panel-tmp-names");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![52.0, 61.0],
            zone_names: vec!["PMU tdie1".to_string(), "PMU tdie2".to_string()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    let numbers = details["numbers"].as_array().expect("a list");
    // The label travels with its reading: the 61° sensor is tdie2 and comes first.
    assert_eq!(numbers[0]["label"], json!("PMU tdie2"));
    assert_eq!(numbers[0]["text"], json!("61°"));
    assert_eq!(numbers[1]["label"], json!("PMU tdie1"));
    assert_eq!(numbers[1]["text"], json!("52°"));
}

#[test]
fn temperature_panel_zone_entries_have_no_label_without_names() {
    let dir = TempDir::new("panel-tmp-nonames");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![52.0, 61.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);
    for entry in details["numbers"].as_array().expect("a list") {
        assert!(entry.get("label").is_none(), "{entry}");
    }
}

#[test]
fn temperature_panel_zone_with_an_empty_name_has_no_label() {
    // Windows names the thermal zones, and a zone with an empty name must not get a `label` key. The zone that
    // is hottest is zone_0 and has the empty name; zone_1 keeps its name.
    let dir = TempDir::new("panel-tmp-empty-name");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![61.0, 52.0],
            zone_names: vec![String::new(), "TZ01".to_string()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);
    let numbers = details["numbers"].as_array().expect("a list");

    assert_eq!(keys_of(&details["numbers"]), vec!["zone_0", "zone_1"]);
    assert!(numbers[0].get("label").is_none(), "{}", numbers[0]);
    assert_eq!(numbers[1]["label"], json!("TZ01"));
}

/// The temperature panel of a core that lists two processor zones and reads the Wi-Fi module temperature `wifi`.
fn temperature_details_with_wifi(wifi: Sampled<f32>) -> Value {
    let dir = TempDir::new("panel-tmp-wifi");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![52.0, 61.0],
            zone_names: vec!["PMU tdie1".to_string(), "PMU tdie2".to_string()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
        f.script_wifi_temp(vec![wifi]);
    });
    let mut core = macos_core_in(&dir, &fake);
    details_after(&mut core, Module::Tmp, 1)
}

/// The entries of the numbers whose label is the Wi-Fi module's raw name `TW0P`.
fn wifi_entries(details: &Value) -> Vec<Value> {
    details["numbers"]
        .as_array()
        .expect("a list")
        .iter()
        .filter(|entry| entry["label"] == json!("TW0P"))
        .cloned()
        .collect()
}

#[test]
fn temperature_panel_lists_the_wifi_module_after_the_zones_with_its_raw_name() {
    let details = temperature_details_with_wifi(Ok(44.0));
    let wifi = wifi_entries(&details);
    assert_eq!(wifi.len(), 1, "one Wi-Fi row");
    // 44 degrees is the coldest reading, so the Wi-Fi zone sorts last, after the 61 and 52 degree zones.
    assert_eq!(wifi[0]["key"], json!("zone_2"));
    assert_eq!(wifi[0]["text"], json!("44°"));
}

#[test]
fn temperature_panel_has_no_wifi_row_when_the_sensor_is_absent_or_out_of_range() {
    for (name, reading) in [
        ("absent", Err(Reason::NoSensor)),
        ("not a number", Ok(f32::NAN)),
        ("zero", Ok(0.0)),
        ("negative", Ok(-3.0)),
        ("150 C", Ok(150.0)),
        ("160 C", Ok(160.0)),
    ] {
        let details = temperature_details_with_wifi(reading);
        assert!(wifi_entries(&details).is_empty(), "{name}");
        // The processor zones are still listed, the hottest first.
        assert_eq!(
            text_of(&details["numbers"], "zone_0").as_deref(),
            Some("61°"),
            "{name}"
        );
    }
}

/// Scripts the fans of `FANS`: one entry that repeats.
fn script_fans(fake: &SharedFake, fans: Sampled<Vec<FanReading>>) {
    fake.with(|f| {
        f.script_fans(vec![fans]);
    });
}

fn fan(name: Option<&str>, rpm: f32) -> FanReading {
    FanReading {
        name: name.map(str::to_owned),
        rpm,
        min_rpm: Some(1200.0),
        max_rpm: Some(6000.0),
    }
}

fn two_zones() -> Sampled<ThermalReading> {
    Ok(ThermalReading {
        hottest_c: 61.0,
        zones: vec![52.0, 61.0],
        zone_names: Vec::new(),
        zone_kinds: Vec::new(),
        cpu_c: None,
    })
}

#[test]
fn temperature_panel_lists_the_fans_after_the_zones_as_rpm_numbers() {
    let dir = TempDir::new("panel-tmp-fans");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_fans(&fake, Ok(vec![fan(None, 2150.0), fan(None, 1457.0)]));
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);

    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "fan_0", "fan_1"]
    );
    // The locale of the test uses the comma as the decimal separator and the dot as the group separator.
    assert_eq!(
        text_of(&details["numbers"], "fan_0").as_deref(),
        Some("2.150 rpm")
    );
    assert_eq!(
        text_of(&details["numbers"], "fan_1").as_deref(),
        Some("1.457 rpm")
    );
    for entry in details["numbers"].as_array().expect("a list") {
        if entry["key"].as_str().is_some_and(|k| k.starts_with("fan_")) {
            assert!(entry.get("label").is_none(), "no name, no label: {entry}");
        }
    }
    // The hero is still the hottest zone, and the history is untouched.
    assert_eq!(details["hero"]["value"].as_f64(), Some(61.0));
    assert_eq!(details["hero"]["text"], json!("61°"));
}

#[test]
fn temperature_panel_fan_entries_carry_the_fan_name_as_label_when_known() {
    let dir = TempDir::new("panel-tmp-fan-names");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_fans(
        &fake,
        Ok(vec![fan(Some("Left"), 2150.0), fan(None, 1457.0)]),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    let numbers = details["numbers"].as_array().expect("a list");
    assert_eq!(numbers[2]["label"], json!("Left"));
    assert!(numbers[3].get("label").is_none());
}

#[test]
fn temperature_panel_has_no_fan_entry_without_fans() {
    // A machine without fans, a machine whose SMC cannot be read, and a fan with a value that is not a number.
    let cases: [(&str, Sampled<Vec<FanReading>>); 3] = [
        ("none", Ok(Vec::new())),
        ("error", Err(Reason::NoSensor)),
        ("nan", Ok(vec![fan(None, f32::NAN)])),
    ];
    for (name, fans) in cases {
        let dir = TempDir::new(&format!("panel-tmp-nofans-{name}"));
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_thermal(vec![two_zones()]);
        });
        script_fans(&fake, fans);
        let mut core = macos_core_in(&dir, &fake);
        let details = details_after(&mut core, Module::Tmp, 1);
        assert_eq!(
            keys_of(&details["numbers"]),
            vec!["zone_0", "zone_1"],
            "{name}"
        );
    }
}

#[test]
fn temperature_panel_keeps_the_fans_when_the_zones_are_unavailable() {
    let dir = TempDir::new("panel-tmp-fans-nozones");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Err(Reason::NoSensor)]);
    });
    script_fans(&fake, Ok(vec![fan(None, 2150.0)]));
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    assert_eq!(keys_of(&details["numbers"]), vec!["fan_0"]);
}

#[test]
fn the_fans_are_requested_only_while_the_temperature_panel_is_open() {
    let dir = TempDir::new("panel-tmp-fans-requests");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_fans(&fake, Ok(vec![fan(None, 2150.0)]));
    let mut core = macos_core_in(&dir, &fake);
    // The first tick is due for the background read, which takes the fans too. The checks start after it.
    tick_at(&mut core, 0);
    let primed = fake.requests().len();
    details_after(&mut core, Module::Cpu, 2);
    assert!(
        fake.requests()
            .iter()
            .skip(primed)
            .all(|sources| !sources.contains(SourceSet::FANS)),
        "the CPU panel asks for no fan"
    );

    core.set_panel(Some(Module::Tmp));
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::FANS)),
        "the Temperature panel asks for the fans"
    );

    core.set_panel(None);
    tick_at(&mut core, 4);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::FANS)),
        "the panel is closed again"
    );
}

/// Sets the warning and critical thresholds of indicator `id`. The whole list is sent, as the shells do.
fn set_thresholds(core: &mut Core, id: &str, warn: f64, crit: f64) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    for item in settings["indicators"]
        .as_array_mut()
        .expect("indicators array")
    {
        if item["id"] == id {
            item["warn"] = json!(warn);
            item["crit"] = json!(crit);
        }
    }
    patch(core, json!({ "indicators": settings["indicators"] }));
}

/// A volume of `id` with `free` bytes free, which is `None` while the value is unknown.
fn volume_free(id: &str, system: bool, connected: bool, free: Option<u64>) -> VolumeInfo {
    VolumeInfo {
        id: id.to_owned(),
        mount: "D:\\".to_owned(),
        name: id.to_owned(),
        system,
        connected,
        total_bytes: 500 * GIB,
        free_bytes: free,
        physical_disk: Some(0),
    }
}

/// The disk panel of a core whose sampler lists `volumes`, with the monitored disks `disks`.
fn disk_details_with(volumes: Vec<VolumeInfo>, disks: Value) -> Value {
    let dir = TempDir::new("panel-disk-free");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({ "disks": disks }));
    details_after(&mut core, Module::Disk, 1)
}

#[test]
fn disk_panel_free_total_sums_the_listed_disks_and_flags_a_disk_without_free_space() {
    let two_disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    // The second disk is disconnected, so its free space is unknown and the sum covers the first.
    let details = disk_details_with(
        vec![
            volume_free("vol-sys", true, true, Some(60 * GIB)),
            volume_free("vol-d", false, false, None),
        ],
        two_disks.clone(),
    );
    assert_eq!(details["free_total_bytes"], json!(60 * GIB));
    assert_eq!(details["free_total_partial"], json!(true));
    assert_eq!(
        details["hero"]["warn"].as_f64(),
        Some(70.0),
        "the disk hero thresholds"
    );

    // Both disks report free space: the sum covers both and no partial flag is sent.
    let details = disk_details_with(
        vec![
            volume_free("vol-sys", true, true, Some(60 * GIB)),
            volume_free("vol-d", false, true, Some(100 * GIB)),
        ],
        two_disks,
    );
    assert_eq!(details["free_total_bytes"], json!(160 * GIB));
    assert!(details.get("free_total_partial").is_none());
}

#[test]
fn disk_panel_free_total_is_left_out_when_no_listed_disk_has_free_space() {
    let details = disk_details_with(
        vec![volume_free("vol-sys", true, true, None)],
        json!([{"slot": 0, "id": "", "label": "SSD"}]),
    );
    assert!(details.get("free_total_bytes").is_none());
    assert!(details.get("free_total_partial").is_none());
}

/// The numbers entry `pressure` of the Memory panel, or `None` when the panel has none.
fn pressure_entry(details: &Value) -> Option<Value> {
    details["numbers"]
        .as_array()
        .expect("a list")
        .iter()
        .find(|entry| entry["key"] == "pressure")
        .cloned()
}

/// The Memory panel details of a core whose sampler scripts `pressure`, in the `,` and `.` separators.
fn memory_details_with_pressure(name: &str, pressure: Sampled<MemoryPressure>) -> Value {
    let dir = TempDir::new(name);
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    fake.with(|f| {
        f.script_memory_pressure(vec![pressure]);
    });
    let mut core = macos_core_in(&dir, &fake);
    details_after(&mut core, Module::Mem, 1)
}

#[test]
fn memory_panel_pressure_entry_carries_the_state_code_and_the_percent_text() {
    let cases = [
        (0u8, 37u8, json!(0), "37%"),
        (1, 82, json!(1), "82%"),
        (2, 96, json!(2), "96%"),
    ];
    for (level, percent, state, text) in cases {
        let details = memory_details_with_pressure(
            &format!("panel-mem-pressure-{level}"),
            Ok(MemoryPressure {
                level,
                percent: Some(percent),
            }),
        );
        let entry = pressure_entry(&details).expect("the pressure entry");
        assert_eq!(entry["state"], state, "level {level}");
        assert_eq!(entry["text"], json!(text), "level {level}");
    }
}

#[test]
fn memory_panel_pressure_entry_has_an_empty_text_without_a_percent() {
    let details = memory_details_with_pressure(
        "panel-mem-pressure-nopct",
        Ok(MemoryPressure {
            level: 1,
            percent: None,
        }),
    );
    let entry = pressure_entry(&details).expect("the pressure entry");
    assert_eq!(entry["state"], json!(1));
    assert_eq!(entry["text"], json!(""));
}

#[test]
fn memory_panel_pressure_percent_is_capped_at_100() {
    let dir = TempDir::new("panel-mem-pressure-cap");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    fake.with(|f| {
        f.script_memory_pressure(vec![Ok(MemoryPressure {
            level: 2,
            percent: Some(200),
        })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Mem, 1);
    let entry = pressure_entry(&details).expect("the pressure entry");
    assert_eq!(
        entry["text"],
        json!("100%"),
        "a percent above 100 is capped"
    );
}

#[test]
fn memory_panel_has_no_pressure_entry_when_the_platform_gives_none() {
    // Windows never fills the pressure: the sampler leaves the field `None` (here, nothing is scripted and the
    // fake reports an error) and a failed reading is `Err`. Neither adds a member, so the panel is the one it was
    // before the entry existed, byte for byte.
    let render = |failed: bool| {
        let dir = TempDir::new("panel-mem-nopressure");
        let fake = SharedFake::new();
        script_memory_reading(&fake);
        if failed {
            fake.with(|f| {
                f.script_memory_pressure(vec![Err(Reason::NoSensor)]);
            });
        }
        let mut core = core_in(&dir, &fake, ",", ".");
        details_after(&mut core, Module::Mem, 1)
    };
    let unscripted = render(false);
    let failed = render(true);
    assert_eq!(unscripted.to_string(), failed.to_string());
    assert!(pressure_entry(&unscripted).is_none());
    assert!(
        !unscripted.to_string().contains("pressure"),
        "no member mentions the pressure"
    );
    assert_eq!(
        keys_of(&unscripted["numbers"]),
        vec!["app", "cached", "free"]
    );
}

#[test]
fn memory_pressure_is_requested_only_while_the_memory_panel_is_open() {
    let dir = TempDir::new("panel-mem-pressure-requests");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    fake.with(|f| {
        f.script_memory_pressure(vec![Ok(MemoryPressure {
            level: 0,
            percent: Some(10),
        })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    // The first tick is due for the background read, which takes the pressure too. The checks start after it.
    tick_at(&mut core, 0);
    let primed = fake.requests().len();
    details_after(&mut core, Module::Cpu, 2);
    assert!(
        fake.requests()
            .iter()
            .skip(primed)
            .all(|sources| !sources.contains(SourceSet::MEMORY_PRESSURE)),
        "the CPU panel asks for no pressure"
    );

    core.set_panel(Some(Module::Mem));
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::MEMORY_PRESSURE)),
        "the Memory panel asks for the pressure"
    );

    core.set_panel(None);
    tick_at(&mut core, 4);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::MEMORY_PRESSURE)),
        "the panel is closed again"
    );
}

#[test]
fn memory_panel_total_bytes_is_the_installed_total_and_left_out_when_unavailable() {
    let dir = TempDir::new("panel-mem-total");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Mem, 1);
    assert_eq!(details["total_bytes"], json!(20 * GIB));
    assert_eq!(
        details["hero"]["warn"].as_f64(),
        Some(70.0),
        "the memory hero thresholds"
    );

    let dir = TempDir::new("panel-mem-total-none");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Err(Reason::NoSensor)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Mem, 1);
    assert!(details.get("total_bytes").is_none());
    assert!(
        details["hero"].get("warn").is_none(),
        "an unavailable hero has no thresholds"
    );
}

#[test]
fn cpu_hero_carries_the_thresholds_and_its_state_uses_the_same_ones() {
    let dir = TempDir::new("panel-cpu-thresholds");
    let fake = SharedFake::new();
    script_cpu(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    // The catalog defaults apply while the settings hold no other values.
    let before = details_after(&mut core, Module::Cpu, 2);
    assert_eq!(before["hero"]["warn"].as_f64(), Some(70.0));
    assert_eq!(before["hero"]["crit"].as_f64(), Some(90.0));
    assert_eq!(before["hero"]["state"], json!(0));

    // The usage is 53 percent: a warning at 50 makes the state a warning, and the hero shows that threshold.
    set_thresholds(&mut core, "cpu", 50.0, 60.0);
    let after = details(&core);
    assert_eq!(after["hero"]["value"].as_f64(), Some(53.0));
    assert_eq!(after["hero"]["warn"].as_f64(), Some(50.0));
    assert_eq!(after["hero"]["crit"].as_f64(), Some(60.0));
    assert_eq!(after["hero"]["state"], json!(1));
}

#[test]
fn gpu_and_temperature_heroes_carry_their_indicator_thresholds() {
    let dir = TempDir::new("panel-gpu-thresholds");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![gpu_info_for_test(0)],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let gpu = details_after(&mut core, Module::Gpu, 1);
    assert_eq!(gpu["hero"]["warn"].as_f64(), Some(70.0));
    assert_eq!(gpu["hero"]["crit"].as_f64(), Some(90.0));

    let dir = TempDir::new("panel-tmp-thresholds");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![61.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let tmp = details_after(&mut core, Module::Tmp, 1);
    assert_eq!(tmp["hero"]["value"].as_f64(), Some(61.0));
    assert_eq!(tmp["hero"]["warn"].as_f64(), Some(80.0));
    assert_eq!(tmp["hero"]["crit"].as_f64(), Some(95.0));

    let dir = TempDir::new("panel-tmp-unavailable");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Err(Reason::NoSensor)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let unavailable = details_after(&mut core, Module::Tmp, 1);
    assert!(unavailable["hero"].get("warn").is_none());
    assert!(unavailable["hero"].get("crit").is_none());
}

#[test]
fn network_hero_has_no_thresholds_because_the_rates_have_none() {
    let dir = TempDir::new("panel-net-thresholds");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network_counters(7, &[(0, 0), (1_048_576, 0)]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Net, 2);
    assert_eq!(
        details["hero"]["state"],
        json!(4),
        "rates have no thresholds"
    );
    assert!(details["hero"].get("warn").is_none());
    assert!(details["hero"].get("crit").is_none());
}

/// `count` processes with long names, for the size bound at 50 rows. Each one has a CPU, memory, I/O and GPU value,
/// so that every process panel ranks it.
fn long_processes(count: u32) -> Vec<ProcessUsage> {
    (0..count)
        .map(|index| {
            let rank = f64::from(count - index);
            ProcessUsage {
                pid: index,
                name: format!("Processo longo número {index:02}"),
                cpu_pct: (rank / 2.0) as f32,
                memory_bytes: rank as u64 * MIB,
                io_bytes_per_s: rank * 1_000.0,
                gpu_pct: Some((rank / 2.0) as f32),
                gpu_slot: Some((index % 4) as u8),
            }
        })
        .collect()
}

/// `count` network rows with long names, for the size bound at 50 rows.
fn long_net_rows(count: u32) -> Vec<NetProcessRow> {
    (0..count)
        .map(|index| {
            let rank = f64::from(count - index);
            NetProcessRow {
                pid: index,
                name: format!("Processo longo número {index:02}"),
                down_bytes_per_s: rank * 1_000.0,
                up_bytes_per_s: rank * 500.0,
            }
        })
        .collect()
}

/// The process-heavy panels at 50 rows, with sixty long process names scripted for each. Every panel lists fifty
/// rows, and its JSON stays under 16 KiB. The bound is a chosen limit for this check, not a measured size.
#[test]
fn process_heavy_panels_at_fifty_rows_stay_under_16_kib() {
    const BOUND: usize = 16 * 1024;
    for module in [
        Module::Cpu,
        Module::Mem,
        Module::Disk,
        Module::Gpu,
        Module::Net,
    ] {
        let dir = TempDir::new(&format!("panel-size-rows-50-{module:?}"));
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_processes(vec![Ok(ProcessReading {
                top: long_processes(60),
            })]);
            f.script_network(vec![Ok(NetworkReading {
                interfaces: vec![InterfaceCounters {
                    id: 1,
                    rx_bytes: 0,
                    tx_bytes: 0,
                }],
                connection: ConnectionKind::Ethernet,
                connected: true,
                interface_changed: false,
            })]);
            f.script_net_processes(vec![Ok(long_net_rows(60))]);
        });
        let mut core = core_in(&dir, &fake, ",", ".");
        patch(&mut core, json!({ "process_rows": 50 }));
        let details = details_after(&mut core, module, 2);
        let text = details_json(&core);
        assert!(
            text.len() < BOUND,
            "{module:?} panel is {} bytes",
            text.len()
        );
        let rows = details["processes"]
            .as_array()
            .expect("a process list")
            .len();
        assert_eq!(rows, 50, "{module:?} lists fifty rows");
    }
}

#[test]
fn largest_panels_stay_under_8_kib() {
    // Four GPUs with every field and sixteen processes.
    let dir = TempDir::new("panel-size-gpu");
    let fake = SharedFake::new();
    fake.with(|f| {
        let gpus = (0..4)
            .map(|slot| GpuInfo {
                usage_pct: Some(40.0),
                vram_used_bytes: Some(3 * GIB),
                vram_total_bytes: Some(8 * GIB),
                temperature_c: Some(60.0),
                clock_mhz: Some(1500.0),
                power_w: Some(120.0),
                fan_rpm: Some(1800.0),
                ..gpu_info_for_test(slot)
            })
            .collect();
        f.script_gpu(vec![Ok(GpuReading { gpus })]);
        f.script_processes(vec![Ok(ProcessReading {
            top: (0..16)
                .map(|index| {
                    gpu_process(
                        &format!("Processo longo número {index}"),
                        50.0,
                        (index % 4) as u8,
                    )
                })
                .collect(),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let text = {
        core.set_panel(Some(Module::Gpu));
        tick_at(&mut core, 1);
        details_json(&core)
    };
    assert!(text.len() < 8 * 1024, "GPU panel is {} bytes", text.len());

    // Eight monitored disks, each with a volume.
    let dir = TempDir::new("panel-size-disk");
    let fake = SharedFake::new();
    let volumes: Vec<VolumeInfo> = (0..8)
        .map(|slot| VolumeInfo {
            id: format!("vol-{slot}"),
            mount: format!("{slot}:\\"),
            name: format!("Volume {slot}"),
            system: slot == 0,
            connected: true,
            total_bytes: 100 * GIB,
            free_bytes: Some(30 * GIB),
            physical_disk: Some(slot),
        })
        .collect();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let disks: Vec<Value> = (0..8)
        .map(|slot| json!({"slot": slot, "id": format!("vol-{slot}"), "label": format!("D{slot}")}))
        .collect();
    patch(&mut core, json!({ "disks": disks }));
    core.set_panel(Some(Module::Disk));
    tick_at(&mut core, 1);
    let text = details_json(&core);
    assert!(text.len() < 8 * 1024, "disk panel is {} bytes", text.len());
    assert_eq!(details(&core)["disks"].as_array().expect("a list").len(), 8);

    // A temperature panel with sixty-four zones, and one with 128: each zone row carries its `history` member.
    for zones in [64usize, 128] {
        let dir = TempDir::new("panel-size-tmp");
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_thermal(vec![Ok(ThermalReading {
                hottest_c: 90.0,
                zones: (0..zones).map(|zone| 40.0 + zone as f32 / 10.0).collect(),
                zone_names: Vec::new(),
                zone_kinds: Vec::new(),
                cpu_c: None,
            })]);
        });
        let mut core = core_in(&dir, &fake, ",", ".");
        core.set_panel(Some(Module::Tmp));
        tick_at(&mut core, 1);
        let text = details_json(&core);
        let with_history = text.matches("\"history\"").count();
        println!(
            "temperature panel, {zones} zones: {} bytes, {with_history} history members",
            text.len()
        );
        assert!(
            with_history >= zones,
            "every zone row charts: {with_history}"
        );
        // 64 zones are far beyond a real machine and must stay within the budget with a margin of 15 percent. The
        // 128 zones are a ceiling for a misbehaving driver: the payload grows linearly and stays below twice the budget.
        let budget = if zones == 64 {
            8 * 1024 * 85 / 100
        } else {
            16 * 1024
        };
        assert!(
            text.len() < budget,
            "temperature panel of {zones} zones is {} bytes, budget {budget}",
            text.len()
        );
    }
}

/// The disk panel of a core whose sampler lists `volumes` and reports `health`, with the monitored `disks`.
fn disk_details_with_health(
    volumes: Vec<VolumeInfo>,
    disks: Value,
    health: Sampled<Vec<DiskHealth>>,
) -> Value {
    let dir = TempDir::new("panel-disk-health");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
        f.script_disk_health(vec![health]);
    });
    let mut core = macos_core_in(&dir, &fake);
    patch(&mut core, json!({ "disks": disks }));
    details_after(&mut core, Module::Disk, 1)
}

fn volume_on(id: &str, system: bool, connected: bool, disk: u32) -> VolumeInfo {
    VolumeInfo {
        physical_disk: Some(disk),
        ..volume_free(id, system, connected, Some(60 * GIB))
    }
}

fn health_of(disk: u32, status: DiskHealthStatus, pct_used: Option<u8>) -> DiskHealth {
    DiskHealth {
        physical_disk: disk,
        status,
        pct_used,
    }
}

#[test]
fn disk_panel_sends_the_health_code_and_the_wear_of_each_disk_that_reports_them() {
    let two_disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    let details = disk_details_with_health(
        vec![
            volume_on("vol-sys", true, true, 0),
            volume_on("vol-d", false, true, 1),
        ],
        two_disks,
        Ok(vec![
            health_of(0, DiskHealthStatus::Verified, Some(3)),
            health_of(1, DiskHealthStatus::Failing, None),
        ]),
    );
    let disks = details["disks"].as_array().expect("a list");
    assert_eq!(disks[0]["health"], json!(1));
    assert_eq!(disks[0]["health_pct_used"], json!(3));
    assert_eq!(disks[1]["health"], json!(2));
    assert!(
        disks[1].get("health_pct_used").is_none(),
        "an unknown wear is absent, never zero"
    );
}

#[test]
fn disk_panel_leaves_the_health_out_when_the_disk_reports_none_or_is_disconnected() {
    let two_disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    // Disk 1 has no entry, and its volume is also disconnected. Disk 0 has an entry that names another disk.
    let details = disk_details_with_health(
        vec![
            volume_on("vol-sys", true, true, 0),
            volume_on("vol-d", false, false, 1),
        ],
        two_disks.clone(),
        Ok(vec![
            health_of(1, DiskHealthStatus::Verified, Some(1)),
            health_of(7, DiskHealthStatus::Verified, Some(1)),
        ]),
    );
    let disks = details["disks"].as_array().expect("a list");
    assert!(disks[0].get("health").is_none(), "no entry for disk 0");
    assert!(
        disks[1].get("health").is_none(),
        "a disconnected disk shows no health"
    );

    // A source that cannot be read, and a machine whose disks report nothing, send no member at all.
    for health in [Err(Reason::NoSensor), Ok(Vec::new())] {
        let details = disk_details_with_health(
            vec![volume_on("vol-sys", true, true, 0)],
            two_disks.clone(),
            health,
        );
        let disks = details["disks"].as_array().expect("a list");
        assert!(disks[0].get("health").is_none());
        assert!(disks[0].get("health_pct_used").is_none());
    }
}

#[test]
fn disk_panel_leaves_the_health_out_of_a_volume_with_no_known_physical_disk() {
    let details = disk_details_with_health(
        vec![VolumeInfo {
            physical_disk: None,
            ..volume_free("vol-sys", true, true, Some(60 * GIB))
        }],
        json!([{"slot": 0, "id": "", "label": "SSD"}]),
        Ok(vec![health_of(0, DiskHealthStatus::Verified, Some(1))]),
    );
    assert!(details["disks"][0].get("health").is_none());
}

#[test]
fn the_disk_health_is_requested_only_while_the_disk_panel_is_open() {
    let dir = TempDir::new("panel-disk-health-requests");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes: vec![volume_on("vol-sys", true, true, 0)],
            io: Vec::new(),
        })]);
        f.script_disk_health(vec![Ok(vec![health_of(
            0,
            DiskHealthStatus::Verified,
            Some(1),
        )])]);
    });
    let mut core = macos_core_in(&dir, &fake);
    details_after(&mut core, Module::Cpu, 2);
    assert!(
        fake.requests()
            .iter()
            .all(|sources| !sources.contains(SourceSet::DISK_HEALTH)),
        "the CPU panel and the tray ask for no disk health"
    );

    core.set_panel(Some(Module::Disk));
    tick_at(&mut core, 3);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| sources.contains(SourceSet::DISK_HEALTH)),
        "the Disk panel asks for the health"
    );

    core.set_panel(None);
    tick_at(&mut core, 4);
    assert!(
        fake.requests()
            .last()
            .is_some_and(|sources| !sources.contains(SourceSet::DISK_HEALTH)),
        "the panel is closed again"
    );
}

/// The disk panel of a Windows core whose sampler lists `volumes` and reports `health`, with the monitored `disks`.
fn windows_disk_details_with_health(
    volumes: Vec<VolumeInfo>,
    disks: Value,
    health: Sampled<Vec<DiskHealth>>,
) -> Value {
    let dir = TempDir::new("panel-windows-disk-health");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
        f.script_disk_health(vec![health]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({ "disks": disks }));
    details_after(&mut core, Module::Disk, 1)
}

/// The disk panel of a Windows core whose sampler lists `volumes` and reads the disk temperature `temperature`.
fn windows_disk_details_with_temperature(
    volumes: Vec<VolumeInfo>,
    disks: Value,
    temperature: Sampled<f32>,
) -> Value {
    let dir = TempDir::new("panel-windows-disk-temp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
        f.script_disk_temp(vec![temperature]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({ "disks": disks }));
    details_after(&mut core, Module::Disk, 1)
}

#[test]
fn windows_disk_panel_sends_the_health_and_the_wear_of_each_disk_that_reports_them() {
    let two_disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    let details = windows_disk_details_with_health(
        vec![
            volume_on("vol-sys", true, true, 0),
            volume_on("vol-d", false, true, 1),
        ],
        two_disks,
        Ok(vec![
            health_of(0, DiskHealthStatus::Verified, Some(11)),
            health_of(1, DiskHealthStatus::Failing, None),
        ]),
    );
    let disks = details["disks"].as_array().expect("a list");
    assert_eq!(disks[0]["health"], json!(1));
    assert_eq!(disks[0]["health_pct_used"], json!(11));
    assert_eq!(disks[1]["health"], json!(2));
    assert!(
        disks[1].get("health_pct_used").is_none(),
        "an unknown wear is absent, never zero"
    );
}

#[test]
fn windows_disk_panel_leaves_the_health_out_when_the_disk_reports_none_or_is_disconnected() {
    let two_disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    // Disk 0 has no entry. Disk 1 has one, but its volume is disconnected. Entry 7 names no listed disk.
    let details = windows_disk_details_with_health(
        vec![
            volume_on("vol-sys", true, true, 0),
            volume_on("vol-d", false, false, 1),
        ],
        two_disks.clone(),
        Ok(vec![
            health_of(1, DiskHealthStatus::Verified, Some(1)),
            health_of(7, DiskHealthStatus::Verified, Some(1)),
        ]),
    );
    let disks = details["disks"].as_array().expect("a list");
    assert!(disks[0].get("health").is_none(), "no entry for disk 0");
    assert!(
        disks[1].get("health").is_none(),
        "a disconnected disk shows no health"
    );

    // A source that cannot be read, and a machine whose disks report nothing, send no member at all.
    for health in [Err(Reason::NoSensor), Ok(Vec::new())] {
        let details = windows_disk_details_with_health(
            vec![volume_on("vol-sys", true, true, 0)],
            two_disks.clone(),
            health,
        );
        let disks = details["disks"].as_array().expect("a list");
        assert!(disks[0].get("health").is_none());
        assert!(disks[0].get("health_pct_used").is_none());
    }
}

#[test]
fn windows_disk_panel_leaves_the_health_out_of_a_volume_with_no_known_physical_disk() {
    let details = windows_disk_details_with_health(
        vec![VolumeInfo {
            physical_disk: None,
            ..volume_free("vol-sys", true, true, Some(60 * GIB))
        }],
        json!([{"slot": 0, "id": "", "label": "SSD"}]),
        Ok(vec![health_of(0, DiskHealthStatus::Verified, Some(1))]),
    );
    assert!(details["disks"][0].get("health").is_none());
}

#[test]
fn windows_disk_panel_shows_the_temperature_of_the_system_volume_only() {
    let volumes = vec![
        volume_free("vol-sys", true, true, Some(60 * GIB)),
        volume_free("vol-usb", false, true, Some(10 * GIB)),
    ];
    let disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-usb", "label": "USB"}
    ]);
    let details = windows_disk_details_with_temperature(volumes, disks, Ok(41.4));
    let entries = details["disks"].as_array().expect("a list");
    assert_eq!(entries[0]["temp_text"], json!("41°"));
    assert!(
        entries[1].get("temp_text").is_none(),
        "an external volume has no temperature"
    );
    assert_eq!(
        text_of(&details["numbers"], "temperature").as_deref(),
        Some("41°"),
        "the hero disk is the internal one"
    );
}

#[test]
fn windows_disk_panel_has_no_temperature_without_a_reading() {
    for reading in [Err(Reason::NoSensor), Ok(f32::NAN)] {
        let details = windows_disk_details_with_temperature(
            vec![volume_free("vol-sys", true, true, Some(60 * GIB))],
            json!([{"slot": 0, "id": "", "label": "SSD"}]),
            reading,
        );
        assert!(details["disks"][0].get("temp_text").is_none());
        assert_eq!(text_of(&details["numbers"], "temperature"), None);
    }
}

// ---------------------------------------------------------------------------------------------
// Power, memory temperature and disk temperature (ADR 0007 amendment of 2026-12-07).
// ---------------------------------------------------------------------------------------------

/// Scripts the energy reading of `ENERGY`: one entry that repeats.
fn script_energy(fake: &SharedFake, energy: Sampled<vitalis_sensors::EnergyReading>) {
    fake.with(|f| {
        f.script_energy(vec![energy]);
    });
}

fn component(name: &str, watts: f32) -> vitalis_sensors::PowerComponent {
    vitalis_sensors::PowerComponent {
        name: name.to_owned(),
        watts,
    }
}

fn energy(
    components: Vec<vitalis_sensors::PowerComponent>,
    system_w: Option<f32>,
) -> Sampled<vitalis_sensors::EnergyReading> {
    Ok(vitalis_sensors::EnergyReading {
        components,
        system_w,
    })
}

#[test]
fn cpu_panel_shows_the_processor_power_as_watts_with_one_decimal() {
    let dir = TempDir::new("panel-cpu-power");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_energy(
        &fake,
        energy(
            vec![component("CPU Energy", 4.53), component("GPU Energy", 0.9)],
            Some(18.5),
        ),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Cpu, 2);
    assert_eq!(
        text_of(&details["numbers"], "power").as_deref(),
        Some("4,5 W")
    );
    // The CPU panel shows the processor only: no component or system rows.
    assert!(keys_of(&details["numbers"])
        .iter()
        .all(|key| !key.starts_with("power_")));

    let dir = TempDir::new("panel-cpu-power-en");
    // The en-US separators: the dot is the decimal separator and the comma the group separator.
    let options = CoreOptions {
        os: Os::Macos,
        decimal_sep: ".".to_string(),
        group_sep: ",".to_string(),
        ..resident_options(dir.path())
    };
    let mut core = Core::new(options, fake.handle()).expect("resident core");
    let details = details_after(&mut core, Module::Cpu, 2);
    assert_eq!(
        text_of(&details["numbers"], "power").as_deref(),
        Some("4.5 W")
    );
}

#[test]
fn cpu_panel_has_no_power_row_without_a_processor_reading() {
    // Fail closed: no CPU component, an unavailable source or a value that is not a number leaves the row out,
    // and none of them shows zero.
    let cases: Vec<(&str, Sampled<vitalis_sensors::EnergyReading>)> = vec![
        (
            "gpu-only",
            energy(vec![component("GPU Energy", 0.9)], Some(18.5)),
        ),
        ("none", energy(Vec::new(), None)),
        ("error", Err(Reason::NoSensor)),
        ("nan", energy(vec![component("CPU Energy", f32::NAN)], None)),
    ];
    for (name, reading) in cases {
        let dir = TempDir::new(&format!("panel-cpu-nopower-{name}"));
        let fake = SharedFake::new();
        script_cpu(&fake);
        script_energy(&fake, reading);
        let mut core = macos_core_in(&dir, &fake);
        let details = details_after(&mut core, Module::Cpu, 2);
        assert_eq!(text_of(&details["numbers"], "power"), None, "{name}");
    }
}

#[test]
fn temperature_panel_lists_each_component_its_total_and_the_system_power() {
    let dir = TempDir::new("panel-tmp-power");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_fans(&fake, Ok(vec![fan(None, 2150.0)]));
    script_energy(
        &fake,
        energy(
            vec![
                component("CPU Energy", 4.5),
                component("GPU Energy", 0.9),
                component("ANE", 0.0),
                component("DRAM", 1.2),
            ],
            Some(18.5),
        ),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    assert_eq!(
        keys_of(&details["numbers"]),
        vec![
            "zone_0",
            "zone_1",
            "fan_0",
            "power_system",
            "power_total",
            "power_0",
            "power_1",
            "power_2",
            "power_3"
        ]
    );
    let numbers = details["numbers"].as_array().expect("a list");
    // All the power entries are ordered by value, largest first, the system power and the total included, so the
    // sampler's order does not show here. Each component carries its raw channel name as the label, and the shell
    // maps it to a word.
    assert_eq!(numbers[5]["label"], json!("CPU Energy"));
    assert_eq!(numbers[6]["label"], json!("DRAM"));
    assert_eq!(numbers[7]["label"], json!("GPU Energy"));
    assert_eq!(numbers[8]["label"], json!("ANE"));
    assert_eq!(
        text_of(&details["numbers"], "power_0").as_deref(),
        Some("4,5 W")
    );
    assert_eq!(
        text_of(&details["numbers"], "power_1").as_deref(),
        Some("1,2 W")
    );
    assert_eq!(
        text_of(&details["numbers"], "power_2").as_deref(),
        Some("0,9 W")
    );
    assert_eq!(
        text_of(&details["numbers"], "power_3").as_deref(),
        Some("0 W")
    );
    assert_eq!(
        text_of(&details["numbers"], "power_total").as_deref(),
        Some("6,6 W"),
        "the sum of the components"
    );
    assert_eq!(
        text_of(&details["numbers"], "power_system").as_deref(),
        Some("18,5 W")
    );
    assert!(
        numbers[3].get("label").is_none(),
        "the system power has no raw name"
    );
    assert!(
        numbers[4].get("label").is_none(),
        "the total has no raw name"
    );
}

#[test]
fn temperature_panel_puts_the_system_power_first_when_it_is_the_largest() {
    // A lone GPU component of 1.2 W with a system power of 20 W: the system power comes first, and the component
    // is still `power_0`, because it is the only component.
    let dir = TempDir::new("panel-tmp-power-system-first");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_energy(
        &fake,
        energy(vec![component("GPU Energy", 1.2)], Some(20.0)),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "power_system", "power_0"]
    );
    assert_eq!(
        text_of(&details["numbers"], "power_system").as_deref(),
        Some("20 W")
    );
    assert_eq!(
        text_of(&details["numbers"], "power_0").as_deref(),
        Some("1,2 W")
    );
}

#[test]
fn temperature_panel_breaks_a_tie_with_the_system_power_first_then_the_total() {
    // Equal watts keep the priority of the system power, then the total, then the components: a processor of 5 W,
    // a total of 5 W and a system power of 5 W give the system power, the total and then the processor as `power_0`.
    let dir = TempDir::new("panel-tmp-power-tie");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_energy(&fake, energy(vec![component("CPU Energy", 5.0)], Some(5.0)));
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "power_system", "power_total", "power_0"]
    );
}

#[test]
fn temperature_panel_has_no_total_without_the_processor() {
    // A sum that leaves out the processor is not the total of the machine, so it is not shown. The components
    // that do report stay, and so does the system power.
    let dir = TempDir::new("panel-tmp-power-nocpu");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_energy(
        &fake,
        energy(vec![component("GPU Energy", 0.9)], Some(18.5)),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "power_system", "power_0"]
    );
}

#[test]
fn temperature_panel_has_no_power_entries_when_nothing_is_readable() {
    let cases: Vec<(&str, Sampled<vitalis_sensors::EnergyReading>)> = vec![
        ("none", energy(Vec::new(), None)),
        ("error", Err(Reason::NoSensor)),
        (
            "nan",
            energy(vec![component("CPU Energy", f32::NAN)], Some(f32::NAN)),
        ),
        ("zero-system", energy(Vec::new(), Some(0.0))),
    ];
    for (name, reading) in cases {
        let dir = TempDir::new(&format!("panel-tmp-nopower-{name}"));
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_thermal(vec![two_zones()]);
        });
        script_energy(&fake, reading);
        let mut core = macos_core_in(&dir, &fake);
        let details = details_after(&mut core, Module::Tmp, 1);
        assert_eq!(
            keys_of(&details["numbers"]),
            vec!["zone_0", "zone_1"],
            "{name}"
        );
    }
}

#[test]
fn energy_is_requested_only_while_the_cpu_or_temperature_panel_is_open() {
    let dir = TempDir::new("panel-energy-requests");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_energy(&fake, energy(vec![component("CPU Energy", 4.5)], None));
    let mut core = macos_core_in(&dir, &fake);
    // The first tick is due for the background read, which takes the energy too: it comes first, so
    // the ticks below are not due and read the source only for the panels that ask for it.
    tick_at(&mut core, 0);
    for (module, wanted) in [
        (Module::Gpu, false),
        (Module::Mem, false),
        (Module::Disk, false),
        (Module::Net, false),
        (Module::Cpu, true),
        (Module::Tmp, true),
    ] {
        core.set_panel(Some(module));
        tick_at(&mut core, 1);
        let last = *fake.requests().last().expect("a tick ran");
        assert_eq!(last.contains(SourceSet::ENERGY), wanted, "{module:?}");
    }
    core.set_panel(None);
    tick_at(&mut core, 2);
    assert!(
        !fake
            .requests()
            .last()
            .expect("a tick ran")
            .contains(SourceSet::ENERGY),
        "closing the panel stops the reads"
    );
    assert!(
        fake.keeps()
            .last()
            .expect("a tick ran")
            .contains(SourceSet::ENERGY),
        "the Temperature indicator is visible, so the source stays open for the background read"
    );
}

#[test]
fn memory_panel_shows_the_temperature_after_the_swap() {
    let dir = TempDir::new("panel-mem-temp");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    fake.with(|f| {
        f.script_memory_temp(vec![Ok(41.6)]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Mem, 1);
    assert_eq!(
        text_of(&details["numbers"], "temperature").as_deref(),
        Some("42°")
    );
    let keys = keys_of(&details["numbers"]);
    assert_eq!(keys.last().map(String::as_str), Some("temperature"));
}

#[test]
fn memory_panel_lists_the_temperature_before_the_pressure_last() {
    let dir = TempDir::new("panel-mem-temp-pressure");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    fake.with(|f| {
        f.script_memory_temp(vec![Ok(41.6)]);
        f.script_memory_pressure(vec![Ok(MemoryPressure {
            level: 0,
            percent: Some(37),
        })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Mem, 1);
    let keys = keys_of(&details["numbers"]);
    let tail: Vec<&str> = keys.iter().rev().take(2).map(String::as_str).collect();
    assert_eq!(tail, vec!["pressure", "temperature"], "keys {keys:?}");
}

#[test]
fn memory_panel_has_no_temperature_when_the_machine_gives_none() {
    for (name, reading) in [
        ("error", Err(Reason::NoSensor)),
        ("nan", Ok(f32::NAN)),
        ("infinite", Ok(f32::INFINITY)),
    ] {
        let dir = TempDir::new(&format!("panel-mem-notemp-{name}"));
        let fake = SharedFake::new();
        script_memory_reading(&fake);
        fake.with(|f| {
            f.script_memory_temp(vec![reading]);
        });
        let mut core = macos_core_in(&dir, &fake);
        let details = details_after(&mut core, Module::Mem, 1);
        assert_eq!(text_of(&details["numbers"], "temperature"), None, "{name}");
    }
}

#[test]
fn the_memory_temperature_is_requested_only_by_the_memory_and_temperature_panels() {
    let dir = TempDir::new("panel-mem-temp-requests");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    fake.with(|f| {
        f.script_memory_temp(vec![Ok(41.0)]);
    });
    let mut core = macos_core_in(&dir, &fake);
    // The first tick is due for the background read: it comes first, so the ticks below are not due.
    tick_at(&mut core, 0);
    for (module, wanted) in [
        (Module::Cpu, false),
        (Module::Disk, false),
        (Module::Tmp, true),
        (Module::Mem, true),
    ] {
        core.set_panel(Some(module));
        tick_at(&mut core, 1);
        let last = *fake.requests().last().expect("a tick ran");
        assert_eq!(last.contains(SourceSet::MEM_TEMP), wanted, "{module:?}");
    }
    core.set_panel(None);
    tick_at(&mut core, 2);
    assert!(!fake
        .requests()
        .last()
        .expect("a tick ran")
        .contains(SourceSet::MEM_TEMP));
}

/// The disk panel of a core whose sampler lists `volumes` and reads the disk temperature `temperature`.
fn disk_details_with_temperature(
    volumes: Vec<VolumeInfo>,
    disks: Value,
    temperature: Sampled<f32>,
) -> Value {
    let dir = TempDir::new("panel-disk-temp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
        f.script_disk_temp(vec![temperature]);
    });
    let mut core = macos_core_in(&dir, &fake);
    patch(&mut core, json!({ "disks": disks }));
    details_after(&mut core, Module::Disk, 1)
}

#[test]
fn disk_panel_shows_the_temperature_of_the_internal_volume_only() {
    let volumes = vec![
        volume_free("vol-sys", true, true, Some(60 * GIB)),
        volume_free("vol-usb", false, true, Some(10 * GIB)),
    ];
    let disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-usb", "label": "USB"}
    ]);
    let details = disk_details_with_temperature(volumes, disks, Ok(41.4));
    let entries = details["disks"].as_array().expect("a list");
    assert_eq!(entries[0]["temp_text"], json!("41°"));
    assert!(
        entries[1].get("temp_text").is_none(),
        "an external volume has no temperature"
    );
    assert_eq!(
        text_of(&details["numbers"], "temperature").as_deref(),
        Some("41°"),
        "the hero disk is the internal one"
    );
}

#[test]
fn disk_panel_has_no_temperature_without_a_reading_or_for_an_external_hero() {
    let internal = || vec![volume_free("vol-sys", true, true, Some(60 * GIB))];
    let system = json!([{"slot": 0, "id": "", "label": "SSD"}]);
    for (name, reading) in [("error", Err(Reason::NoSensor)), ("nan", Ok(f32::NAN))] {
        let details = disk_details_with_temperature(internal(), system.clone(), reading);
        assert!(details["disks"][0].get("temp_text").is_none(), "{name}");
        assert_eq!(text_of(&details["numbers"], "temperature"), None, "{name}");
    }
    // The first listed disk is external: no temperature in the numbers either.
    let volumes = vec![
        volume_free("vol-usb", false, true, Some(10 * GIB)),
        volume_free("vol-sys", true, true, Some(60 * GIB)),
    ];
    let disks = json!([
        {"slot": 0, "id": "vol-usb", "label": "USB"},
        {"slot": 1, "id": "", "label": "SSD"}
    ]);
    let details = disk_details_with_temperature(volumes, disks, Ok(41.0));
    assert_eq!(text_of(&details["numbers"], "temperature"), None);
    assert_eq!(details["disks"][1]["temp_text"], json!("41°"));
}

#[test]
fn the_disk_temperature_is_requested_only_while_the_disk_panel_is_open() {
    let dir = TempDir::new("panel-disk-temp-requests");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk_temp(vec![Ok(41.0)]);
    });
    let mut core = macos_core_in(&dir, &fake);
    // The first tick is due for the background read: it comes first, so the ticks below are not due.
    tick_at(&mut core, 0);
    for (module, wanted) in [
        (Module::Cpu, false),
        (Module::Mem, false),
        (Module::Tmp, false),
        (Module::Disk, true),
    ] {
        core.set_panel(Some(module));
        tick_at(&mut core, 1);
        let last = *fake.requests().last().expect("a tick ran");
        assert_eq!(last.contains(SourceSet::DISK_TEMP), wanted, "{module:?}");
    }
    core.set_panel(None);
    tick_at(&mut core, 2);
    assert!(!fake
        .requests()
        .last()
        .expect("a tick ran")
        .contains(SourceSet::DISK_TEMP));
}

// The processor temperature, the zone kinds, the Windows power and the physical disk temperatures.

#[test]
fn temperature_panel_hero_is_the_processor_temperature_when_the_platform_gives_one() {
    let dir = TempDir::new("panel-tmp-cpu-hero");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 70.0,
            zones: vec![70.0, 52.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: Some(61.0),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);

    assert_eq!(details["hero"]["value"].as_f64(), Some(61.0));
    assert_eq!(details["hero"]["text"], json!("61°"));
    // The zones are still listed hottest first: the 70 degree zone is zone_0.
    assert_eq!(
        text_of(&details["numbers"], "zone_0").as_deref(),
        Some("70°")
    );
    assert_eq!(
        text_of(&details["numbers"], "zone_1").as_deref(),
        Some("52°")
    );
}

#[test]
fn temperature_panel_zones_carry_their_kind_and_are_other_without_kinds() {
    let dir = TempDir::new("panel-tmp-kinds");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 80.0,
            zones: vec![50.0, 80.0, 60.0, 40.0, 55.0, 45.0],
            zone_names: Vec::new(),
            zone_kinds: vec![
                ZoneKind::Board,
                ZoneKind::Cpu,
                ZoneKind::CpuDie,
                ZoneKind::Memory,
                ZoneKind::Acpi,
                ZoneKind::Other,
            ],
            cpu_c: None,
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);
    // Hottest first: 80 (cpu), 60 (cpu_die), 55 (acpi), 50 (board), 45 (other), 40 (memory).
    let kinds: Vec<&str> = details["numbers"]
        .as_array()
        .expect("a list")
        .iter()
        .filter(|entry| {
            entry["key"]
                .as_str()
                .is_some_and(|key| key.starts_with("zone_"))
        })
        .map(|entry| entry["kind"].as_str().expect("a zone kind"))
        .collect();
    assert_eq!(
        kinds,
        ["cpu", "cpu_die", "acpi", "board", "other", "memory"]
    );

    // Without zone kinds every zone is `other`.
    let dir = TempDir::new("panel-tmp-no-kinds");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);
    let kinds: Vec<&str> = details["numbers"]
        .as_array()
        .expect("a list")
        .iter()
        .filter(|entry| {
            entry["key"]
                .as_str()
                .is_some_and(|key| key.starts_with("zone_"))
        })
        .map(|entry| entry["kind"].as_str().expect("a zone kind"))
        .collect();
    assert_eq!(kinds, ["other", "other"]);
}

#[test]
fn temperature_panel_drops_a_thermal_reading_whose_lists_do_not_match_the_zones() {
    // The zones are 52 and 61 degrees. A list of kinds or of names of another length makes the reading unusable.
    let cases = [
        ("kinds", Vec::new(), vec![ZoneKind::Cpu]),
        ("names", vec!["PMU tdie1".to_string()], Vec::new()),
    ];
    for (name, zone_names, zone_kinds) in cases {
        let dir = TempDir::new(&format!("panel-tmp-mismatch-{name}"));
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_thermal(vec![Ok(ThermalReading {
                hottest_c: 61.0,
                zones: vec![52.0, 61.0],
                zone_names,
                zone_kinds,
                cpu_c: None,
            })]);
        });
        script_fans(&fake, Ok(vec![fan(None, 2150.0)]));
        let mut core = core_in(&dir, &fake, ",", ".");
        let details = details_after(&mut core, Module::Tmp, 1);

        assert!(details["hero"]["value"].is_null(), "{name}");
        assert_eq!(
            details["hero"]["reason"],
            json!(Reason::NoSensor.code()),
            "{name}"
        );
        // The fans do not depend on the zones, so they are still listed.
        assert_eq!(keys_of(&details["numbers"]), vec!["fan_0"], "{name}");
    }
}

#[test]
fn temperature_panel_hero_reason_is_needs_elevation_when_the_probe_says_the_sensor_needs_it() {
    // The zones cannot be read and the probe reports that the processor temperature needs an elevated
    // process (ADR 0010): the hero gives that reason, code 9, instead of no sensor.
    let dir = TempDir::new("panel-tmp-needs-elevation");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Err(Reason::NoSensor)]);
        f.script_sensor_statuses(SensorStatuses {
            cpu_temperature: Some(SensorStatus::NeedsElevation),
            ..SensorStatuses::default()
        });
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);

    assert!(details["hero"]["value"].is_null());
    assert_eq!(details["hero"]["reason"], json!(9));
}

#[test]
fn temperature_panel_hero_reason_stays_no_sensor_for_every_other_sensor_status() {
    // Only `needs elevation` changes the reason: a missing or blocked driver, an unsupported source or no
    // probe status keeps `no sensor` (code 2).
    let statuses = [
        None,
        Some(SensorStatus::Ok),
        Some(SensorStatus::DriverMissing),
        Some(SensorStatus::DriverBlocked),
        Some(SensorStatus::Unsupported),
        Some(SensorStatus::NoSensor),
    ];
    for (index, status) in statuses.into_iter().enumerate() {
        let dir = TempDir::new(&format!("panel-tmp-status-{index}"));
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_thermal(vec![Err(Reason::NoSensor)]);
            f.script_sensor_statuses(SensorStatuses {
                cpu_temperature: status,
                ..SensorStatuses::default()
            });
        });
        let mut core = core_in(&dir, &fake, ",", ".");
        let details = details_after(&mut core, Module::Tmp, 1);

        assert!(details["hero"]["value"].is_null(), "{status:?}");
        assert_eq!(
            details["hero"]["reason"],
            json!(Reason::NoSensor.code()),
            "{status:?}"
        );
    }
}

#[test]
fn temperature_panel_on_windows_sums_the_package_dram_and_gpus_and_keeps_the_cores_out() {
    let dir = TempDir::new("panel-tmp-power-windows");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_energy(
        &fake,
        energy(
            vec![
                component("cpu:package", 60.6),
                component("cpu:cores", 38.2),
                component("cpu:dram", 5.0),
                component("gpu:1", 212.0),
            ],
            None,
        ),
    );
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);

    // Largest first: the total (60.6 + 5.0 + 212.0), then the GPU, the package, the cores and the DRAM.
    assert_eq!(
        keys_of(&details["numbers"]),
        vec![
            "zone_0",
            "zone_1",
            "power_total",
            "power_0",
            "power_1",
            "power_2",
            "power_3"
        ]
    );
    let numbers = details["numbers"].as_array().expect("a list");
    assert_eq!(numbers[2]["text"], json!("277,6 W"));
    assert_eq!(numbers[2]["sum"], json!(true));
    assert_eq!(numbers[3]["label"], json!("gpu:1"));
    assert_eq!(numbers[3]["text"], json!("212 W"));
    assert_eq!(numbers[4]["label"], json!("cpu:package"));
    assert_eq!(numbers[4]["text"], json!("60,6 W"));
    assert_eq!(numbers[5]["label"], json!("cpu:cores"));
    assert_eq!(numbers[6]["label"], json!("cpu:dram"));
    assert!(
        numbers[3].get("sum").is_none(),
        "only the total carries sum"
    );
}

#[test]
fn temperature_panel_leaves_out_the_windows_total_with_fewer_than_two_parts() {
    let cases = [
        (
            "a gpu and the cores",
            vec![component("gpu:0", 30.0), component("cpu:cores", 20.0)],
        ),
        (
            "the package and the cores",
            vec![component("cpu:package", 10.0), component("cpu:cores", 8.0)],
        ),
    ];
    for (index, (name, components)) in cases.into_iter().enumerate() {
        let dir = TempDir::new(&format!("panel-tmp-total-{index}"));
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_thermal(vec![two_zones()]);
        });
        script_energy(&fake, energy(components, None));
        let mut core = core_in(&dir, &fake, ",", ".");
        let details = details_after(&mut core, Module::Tmp, 1);

        assert!(
            text_of(&details["numbers"], "power_total").is_none(),
            "{name}"
        );
        assert!(
            text_of(&details["numbers"], "power_0").is_some(),
            "{name}: the parts are still listed"
        );
    }
}

#[test]
fn temperature_panel_power_total_on_macos_keeps_the_rule_and_has_no_sum_flag() {
    let dir = TempDir::new("panel-tmp-power-macos-sum");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_energy(
        &fake,
        energy(
            vec![component("CPU Energy", 4.5), component("GPU Energy", 0.9)],
            None,
        ),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);

    let numbers = details["numbers"].as_array().expect("a list");
    let total = numbers
        .iter()
        .find(|entry| entry["key"] == json!("power_total"))
        .expect("the macOS total with the processor");
    assert_eq!(total["text"], json!("5,4 W"));
    assert!(total.get("sum").is_none(), "no sum flag on macOS");
}

#[test]
fn cpu_panel_shows_the_windows_package_power_as_its_power_number() {
    let dir = TempDir::new("panel-cpu-power-windows");
    let fake = SharedFake::new();
    script_cpu(&fake);
    script_energy(
        &fake,
        energy(
            vec![component("cpu:package", 60.6), component("cpu:cores", 38.2)],
            None,
        ),
    );
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 1);
    assert_eq!(
        text_of(&details["numbers"], "power").as_deref(),
        Some("60,6 W")
    );
}

#[test]
fn windows_cpu_temperature_is_the_processor_reading_when_the_platform_gives_one() {
    let dir = TempDir::new("panel-cpu-temp-cpu-c");
    let fake = SharedFake::new();
    script_cpu(&fake);
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 70.0,
            zones: vec![70.0, 52.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: Some(61.0),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Cpu, 1);
    assert_eq!(
        text_of(&details["numbers"], "temperature").as_deref(),
        Some("61°")
    );
}

/// The disk panel of a Windows core whose sampler lists `volumes`, reads the temperatures `temps` of the physical
/// disks and the system disk temperature `system`.
fn windows_disk_details_with_temps(
    volumes: Vec<VolumeInfo>,
    disks: Value,
    temps: Vec<DiskTemp>,
    system: Sampled<f32>,
) -> Value {
    let dir = TempDir::new("panel-windows-disk-temps");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_disk(vec![Ok(DiskReading {
            volumes,
            io: Vec::new(),
        })]);
        f.script_disk_temp(vec![system]);
        f.script_disk_temps(temps);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({ "disks": disks }));
    details_after(&mut core, Module::Disk, 1)
}

#[test]
fn windows_disk_panel_takes_each_disks_temperature_from_its_own_physical_disk() {
    let disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    let details = windows_disk_details_with_temps(
        vec![
            volume_on("vol-sys", true, true, 0),
            volume_on("vol-d", false, true, 1),
        ],
        disks,
        vec![
            DiskTemp {
                physical_disk: 0,
                celsius: 41.0,
            },
            DiskTemp {
                physical_disk: 1,
                celsius: 47.0,
            },
        ],
        Err(Reason::NoSensor),
    );
    let entries = details["disks"].as_array().expect("a list");
    assert_eq!(entries[0]["temp_text"], json!("41°"));
    assert_eq!(entries[1]["temp_text"], json!("47°"));
}

#[test]
fn windows_disk_panel_has_no_temperature_for_a_disk_without_an_entry_except_the_system_disk() {
    let disks = json!([
        {"slot": 0, "id": "", "label": "SSD"},
        {"slot": 1, "id": "vol-d", "label": "HD"}
    ]);
    // The system volume is on disk 3 and the other volume on disk 1. Neither has an entry, and the entry of
    // disk 0 belongs to no listed disk. The system volume keeps its own sensor value; the other has no temperature.
    let details = windows_disk_details_with_temps(
        vec![
            volume_on("vol-sys", true, true, 3),
            volume_on("vol-d", false, true, 1),
        ],
        disks,
        vec![DiskTemp {
            physical_disk: 0,
            celsius: 90.0,
        }],
        Ok(38.0),
    );
    let entries = details["disks"].as_array().expect("a list");
    assert_eq!(entries[0]["temp_text"], json!("38°"));
    assert!(
        entries[1].get("temp_text").is_none(),
        "no entry and not the system volume"
    );
}

#[test]
fn windows_disk_panel_prefers_the_physical_disk_entry_over_the_system_sensor() {
    let details = windows_disk_details_with_temps(
        vec![volume_on("vol-sys", true, true, 0)],
        json!([{"slot": 0, "id": "", "label": "SSD"}]),
        vec![DiskTemp {
            physical_disk: 0,
            celsius: 41.0,
        }],
        Ok(38.0),
    );
    assert_eq!(details["disks"][0]["temp_text"], json!("41°"));
}

// The process lists and the temperature rows

/// Thirty processes whose rank is 1 to 30 in a scrambled order (`pid * 7 mod 30`), so that the list order is never
/// the pid order. Every process has a GPU share, so each module can rank all of them.
fn scrambled_processes() -> Vec<ProcessUsage> {
    (0..30u32)
        .map(|pid| {
            let rank = (pid * 7) % 30 + 1;
            ProcessUsage {
                pid,
                name: format!("p{pid}"),
                cpu_pct: rank as f32,
                memory_bytes: u64::from(rank) * MIB,
                io_bytes_per_s: f64::from(rank) * 1_000.0,
                gpu_pct: Some(rank as f32),
                gpu_slot: Some(0),
            }
        })
        .collect()
}

/// The names of the first `limit` processes when they are sorted by `key`, largest first.
fn largest_first(
    mut processes: Vec<ProcessUsage>,
    key: fn(&ProcessUsage) -> f64,
    limit: usize,
) -> Vec<String> {
    processes.sort_by(|a, b| key(b).total_cmp(&key(a)));
    processes
        .into_iter()
        .take(limit)
        .map(|process| process.name)
        .collect()
}

/// The `value` of each entry of a process list: `None` where the value is null.
fn values_of(list: &Value) -> Vec<Option<f64>> {
    list.as_array()
        .expect("a process list")
        .iter()
        .map(|entry| entry["value"].as_f64())
        .collect()
}

/// The key that ranks the process rows of one module, largest first.
type ModuleSortKey = fn(&ProcessUsage) -> f64;

#[test]
fn macos_process_lists_show_process_rows_largest_first_for_each_module() {
    let modules: [(Module, ModuleSortKey); 4] = [
        (Module::Cpu, |process: &ProcessUsage| {
            f64::from(process.cpu_pct)
        }),
        (Module::Mem, |process: &ProcessUsage| {
            process.memory_bytes as f64
        }),
        (Module::Disk, |process: &ProcessUsage| {
            process.io_bytes_per_s
        }),
        (Module::Gpu, |process: &ProcessUsage| {
            f64::from(process.gpu_pct.unwrap_or(0.0))
        }),
    ];
    for (module, key) in modules {
        for rows in [10_usize, 25, 50] {
            let dir = TempDir::new(&format!("mac-lists-{module:?}-{rows}"));
            let fake = SharedFake::new();
            fake.with(|f| {
                f.script_processes(vec![Ok(ProcessReading {
                    top: scrambled_processes(),
                })]);
            });
            let mut core = macos_core_in(&dir, &fake);
            patch(&mut core, json!({ "process_rows": rows }));
            let details = details_after(&mut core, module, 1);

            // Thirty processes exist, so a limit of 50 still shows thirty.
            let shown = rows.min(30);
            let expected = largest_first(scrambled_processes(), key, shown);
            assert_eq!(
                names_of(&details["processes"]),
                expected,
                "{module:?} with {rows} rows"
            );
        }
    }
}

#[test]
fn macos_network_process_list_is_largest_first_up_to_process_rows() {
    let dir = TempDir::new("mac-lists-net");
    let fake = SharedFake::new();
    let rows: Vec<NetProcessRow> = (0..30u32)
        .map(|pid| {
            let rank = (pid * 7) % 30 + 1;
            NetProcessRow {
                pid,
                name: format!("n{pid}"),
                down_bytes_per_s: f64::from(rank) * 1_000.0,
                up_bytes_per_s: 0.0,
            }
        })
        .collect();
    let mut sorted = rows.clone();
    sorted.sort_by(|a, b| b.down_bytes_per_s.total_cmp(&a.down_bytes_per_s));
    let expected: Vec<String> = sorted.into_iter().take(12).map(|row| row.name).collect();
    fake.with(|f| {
        f.script_net_processes(vec![Ok(rows)]);
    });
    let mut core = macos_core_in(&dir, &fake);
    patch(&mut core, json!({ "process_rows": 12 }));
    let details = details_after(&mut core, Module::Net, 1);
    assert_eq!(names_of(&details["processes"]), expected);
}

#[test]
fn macos_process_rows_without_a_rate_come_after_every_number_with_no_value() {
    let dir = TempDir::new("mac-lists-nan");
    let fake = SharedFake::new();
    let mut processes = scrambled_processes();
    processes.truncate(6);
    // pid 1 and pid 4 have no CPU rate yet, as on the first reading after the panel opens.
    processes[1].cpu_pct = f32::NAN;
    processes[4].cpu_pct = f32::NAN;
    fake.with(|f| {
        f.script_processes(vec![Ok(ProcessReading { top: processes })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    // The macOS default, set here so that the test does not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 10 }));
    let details = details_after(&mut core, Module::Cpu, 1);

    let list = details["processes"].as_array().expect("a process list");
    assert_eq!(list.len(), 6, "the rows without a rate are listed too");
    let values = values_of(&details["processes"]);
    assert!(values[..4].iter().all(Option::is_some), "{values:?}");
    assert!(values[4..].iter().all(Option::is_none), "{values:?}");
    assert!(
        values[..4].windows(2).all(|pair| pair[0] >= pair[1]),
        "{values:?}"
    );
    assert_eq!(list[4]["text"], json!("\u{2014}"));
    assert_eq!(list[5]["text"], json!("\u{2014}"));
}

#[test]
fn a_fresh_core_lists_the_default_process_rows() {
    // Nothing is patched. The default comes from the compile target (4 on Windows, 10 on macOS), not from the OS
    // of the core, so both fixtures list the same number of rows.
    let expected = vitalis_core::settings::DEFAULT_PROCESS_ROWS as usize;
    for macos in [true, false] {
        let name = if macos {
            "fresh-rows-macos"
        } else {
            "fresh-rows-windows"
        };
        let dir = TempDir::new(name);
        let fake = SharedFake::new();
        fake.with(|f| {
            f.script_processes(vec![Ok(ProcessReading {
                top: scrambled_processes(),
            })]);
        });
        let mut core = if macos {
            macos_core_in(&dir, &fake)
        } else {
            core_in(&dir, &fake, ",", ".")
        };
        let details = details_after(&mut core, Module::Cpu, 1);
        assert_eq!(
            details["processes"]
                .as_array()
                .expect("a process list")
                .len(),
            expected,
            "{name}: thirty processes, the list keeps the default of {expected}"
        );
    }
}

#[test]
fn the_process_rows_limit_is_the_sampler_limit() {
    // The core's setting range and the sampler's row cap must agree: the sampler returns at most this many rows.
    assert_eq!(
        vitalis_core::settings::MAX_PROCESS_ROWS as usize,
        vitalis_sensors::MAX_PROCESS_ROWS
    );
}

#[test]
fn windows_process_lists_follow_process_rows() {
    // The Windows list holds `process_rows` rows, the largest by CPU first: ten rows at 10, then one row at 1.
    let dir = TempDir::new("win-lists-follow");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_processes(vec![Ok(ProcessReading {
            top: scrambled_processes(),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let by_cpu: ModuleSortKey = |process: &ProcessUsage| f64::from(process.cpu_pct);
    patch(&mut core, json!({ "process_rows": 10 }));
    let ten = details_after(&mut core, Module::Cpu, 1);
    assert_eq!(
        names_of(&ten["processes"]),
        largest_first(scrambled_processes(), by_cpu, 10)
    );
    patch(&mut core, json!({ "process_rows": 1 }));
    tick_at(&mut core, 2);
    let one = details(&core);
    assert_eq!(
        names_of(&one["processes"]),
        largest_first(scrambled_processes(), by_cpu, 1)
    );
}

#[test]
fn windows_process_lists_list_a_row_without_a_rate_last_with_a_null_value() {
    // Six rows: pid 0, 2 and 4 have a rate of 1, 15 and 29 per cent, and pid 1, 3 and 5 have no rate yet. The rated
    // rows come first, largest first, and the first row without a rate takes the fourth place of the four-row limit.
    let dir = TempDir::new("win-lists-nan");
    let fake = SharedFake::new();
    let mut processes = scrambled_processes();
    processes.truncate(6);
    for pid in [1, 3, 5] {
        processes[pid].cpu_pct = f32::NAN;
    }
    fake.with(|f| {
        f.script_processes(vec![Ok(ProcessReading { top: processes })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // Pinned, so that the test does not depend on the default of the host.
    patch(&mut core, json!({ "process_rows": 4 }));
    let details = details_after(&mut core, Module::Cpu, 1);

    let list = details["processes"].as_array().expect("a process list");
    assert_eq!(list.len(), 4, "the limit of four rows holds");
    assert_eq!(names_of(&details["processes"]), ["p4", "p2", "p0", "p1"]);
    assert_eq!(
        values_of(&details["processes"]),
        [Some(29.0), Some(15.0), Some(1.0), None]
    );
    assert_eq!(list[3]["value"], json!(null));
    assert_eq!(list[3]["text"], json!("\u{2014}"));
}

#[test]
fn temperature_zones_are_listed_hottest_first_and_fans_fastest_first() {
    let dir = TempDir::new("panel-tmp-order");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 70.0,
            zones: vec![48.0, 70.0, 55.0],
            zone_names: vec!["A".to_string(), "B".to_string(), "C".to_string()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    script_fans(
        &fake,
        Ok(vec![
            fan(Some("Left"), 1500.0),
            fan(Some("Right"), 2600.0),
            fan(None, 900.0),
        ]),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);

    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "zone_2", "fan_0", "fan_1", "fan_2"]
    );
    let numbers = details["numbers"].as_array().expect("a list");
    // Each label travels with its reading.
    assert_eq!(numbers[0]["text"], json!("70°"));
    assert_eq!(numbers[0]["label"], json!("B"));
    assert_eq!(numbers[1]["text"], json!("55°"));
    assert_eq!(numbers[1]["label"], json!("C"));
    assert_eq!(numbers[2]["text"], json!("48°"));
    assert_eq!(numbers[2]["label"], json!("A"));
    assert_eq!(numbers[3]["label"], json!("Right"));
    assert_eq!(numbers[3]["text"], json!("2.600 rpm"));
    assert_eq!(numbers[4]["label"], json!("Left"));
    assert_eq!(numbers[4]["text"], json!("1.500 rpm"));
    assert!(numbers[5].get("label").is_none(), "no name, no label");
}

#[test]
fn temperature_zones_with_equal_readings_keep_the_sensor_order() {
    let dir = TempDir::new("panel-tmp-ties");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 50.0,
            zones: vec![50.0, 50.0],
            zone_names: vec!["first".to_string(), "second".to_string()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);
    let numbers = details["numbers"].as_array().expect("a list");
    assert_eq!(numbers[0]["label"], json!("first"));
    assert_eq!(numbers[1]["label"], json!("second"));
}

#[test]
fn macos_temperature_panel_sorts_the_wifi_zone_among_the_processor_zones() {
    // The Wi-Fi module temperature (66 degrees) is one more zone, so it sorts between the 70 and the 55 degree zones.
    let dir = TempDir::new("panel-tmp-mac-wifi-sort");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 70.0,
            zones: vec![48.0, f32::NAN, 70.0, 55.0],
            zone_names: vec![
                "A".to_string(),
                "B".to_string(),
                "C".to_string(),
                "D".to_string(),
            ],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
        f.script_wifi_temp(vec![Ok(66.0)]);
    });
    script_fans(
        &fake,
        Ok(vec![
            fan(Some("Left"), 1500.0),
            fan(None, f32::NAN),
            fan(Some("Right"), 2600.0),
        ]),
    );
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Tmp, 1);

    // Hottest first, with the Wi-Fi zone among the zones, then the fans fastest first.
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "zone_2", "zone_3", "fan_0", "fan_1"]
    );
    let numbers = details["numbers"].as_array().expect("a list");
    assert_eq!(numbers[0]["text"], json!("70°"));
    assert_eq!(numbers[0]["label"], json!("C"));
    assert_eq!(numbers[1]["text"], json!("66°"));
    assert_eq!(numbers[1]["label"], json!("TW0P"));
    assert_eq!(numbers[2]["text"], json!("55°"));
    assert_eq!(numbers[2]["label"], json!("D"));
    assert_eq!(numbers[3]["text"], json!("48°"));
    assert_eq!(numbers[3]["label"], json!("A"));
    assert_eq!(numbers[4]["text"], json!("2.600 rpm"));
    assert_eq!(numbers[4]["label"], json!("Right"));
    assert_eq!(numbers[5]["text"], json!("1.500 rpm"));
    assert_eq!(numbers[5]["label"], json!("Left"));
}

#[test]
fn windows_temperature_zones_are_listed_hottest_first_with_their_names_and_the_hottest_hero() {
    // The zone B gave no number, so it is left out. Zones 48 (A), 70 (C) and 55 (D) list as 70, 55 and 48 degrees,
    // and each label follows its zone. The fans list fastest first, and the fan without a reading is left out.
    let dir = TempDir::new("panel-tmp-windows-order");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 70.0,
            zones: vec![48.0, f32::NAN, 70.0, 55.0],
            zone_names: vec![
                "A".to_string(),
                "B".to_string(),
                "C".to_string(),
                "D".to_string(),
            ],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
    });
    script_fans(
        &fake,
        Ok(vec![
            fan(Some("Left"), 1500.0),
            fan(None, f32::NAN),
            fan(Some("Right"), 2600.0),
        ]),
    );
    // The default test core runs as Windows.
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);

    assert_eq!(details["hero"]["value"].as_f64(), Some(70.0));
    assert_eq!(details["hero"]["text"], json!("70°"));
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["zone_0", "zone_1", "zone_2", "fan_0", "fan_1"]
    );
    let numbers = details["numbers"].as_array().expect("a list");
    assert_eq!(numbers[0]["text"], json!("70°"));
    assert_eq!(numbers[0]["label"], json!("C"));
    assert_eq!(numbers[1]["text"], json!("55°"));
    assert_eq!(numbers[1]["label"], json!("D"));
    assert_eq!(numbers[2]["text"], json!("48°"));
    assert_eq!(numbers[2]["label"], json!("A"));
    assert_eq!(numbers[3]["text"], json!("2.600 rpm"));
    assert_eq!(numbers[3]["label"], json!("Right"));
    assert_eq!(numbers[4]["text"], json!("1.500 rpm"));
    assert_eq!(numbers[4]["label"], json!("Left"));
}

#[test]
fn a_windows_core_lists_no_power_fan_health_or_component_temperature() {
    // Windows has no source for the processor and system power, the fans or the memory temperature
    // (crates/vitalis-sensors/src/lib.rs), so its sampler never fills them. The disk health and the disk temperature
    // are read on Windows (ADR 0017), but this test scripts neither, so the fake leaves them unscripted and the
    // panels leave those entries out, as they do for a disk that reports nothing.
    for module in [Module::Cpu, Module::Tmp, Module::Mem, Module::Disk] {
        let dir = TempDir::new(&format!("panel-windows-no-mac-{module:?}"));
        let fake = SharedFake::new();
        script_cpu(&fake);
        script_memory_reading(&fake);
        fake.with(|f| {
            f.script_thermal(vec![two_zones()]);
            f.script_disk(vec![Ok(DiskReading {
                volumes: vec![volume_on("vol-sys", true, true, 0)],
                io: Vec::new(),
            })]);
        });
        let mut core = core_in(&dir, &fake, ",", ".");
        let details = details_after(&mut core, module, 1);
        if module == Module::Disk {
            for entry in details["disks"].as_array().expect("a list") {
                assert!(
                    entry.get("health").is_none() && entry.get("temp_text").is_none(),
                    "{entry}"
                );
            }
        } else {
            // The CPU panel lists its own processor temperature on Windows (see the CPU tests), so only the memory
            // panel is checked for a `temperature` number.
            assert!(
                keys_of(&details["numbers"]).iter().all(|key| {
                    !key.starts_with("power")
                        && !key.starts_with("fan_")
                        && (module == Module::Cpu || key.as_str() != "temperature")
                }),
                "{module:?}: {details}"
            );
        }
    }
}

// ---------------------------------------------------------------------------------------------
// The `history` member of the rows and of the card instances (popup row history, contracts 1 and 2).
// ---------------------------------------------------------------------------------------------

/// Makes the indicator `id` monitored (visible, and keeping its history while hidden) or not monitored at all. A fresh
/// settings file keeps the history of every hidden indicator, so a hidden indicator is not enough.
fn set_monitored(core: &mut Core, id: &str, monitored: bool) {
    let mut settings: Value = serde_json::from_str(&core.settings_json()).expect("settings JSON");
    let indicators = settings["indicators"]
        .as_array_mut()
        .expect("indicators array");
    // A disk indicator has no entry until the settings list one: a disk without an entry is monitored. A new entry
    // copies the first disk's entry, which has the styles of a disk.
    if !indicators.iter().any(|item| item["id"] == id) {
        let mut item = indicators
            .iter()
            .find(|item| item["id"] == "disk:0")
            .expect("the settings list disk:0")
            .clone();
        item["id"] = json!(id);
        indicators.push(item);
    }
    for item in indicators.iter_mut().filter(|item| item["id"] == id) {
        item["visible"] = json!(monitored);
        item["keep_history_hidden"] = json!(monitored);
    }
    patch(core, json!({ "indicators": settings["indicators"] }));
}

/// A `history` member as `(unit code, [(series key, role)])`.
type HistoryMember = (u64, Vec<(String, Option<u64>)>);

/// The `history` member of an entry, or `None` without one.
fn history_member(entry: &Value) -> Option<HistoryMember> {
    history_at(entry, "history")
}

/// The member `name` of an entry, read as a `history` member.
fn history_at(entry: &Value, name: &str) -> Option<HistoryMember> {
    let member = entry.get(name)?;
    let unit = member["unit"].as_u64().expect("a unit code");
    let series = member["series"].as_array().expect("a series list");
    assert!(
        (1..=4).contains(&series.len()),
        "one to four series: {member}"
    );
    let series = series
        .iter()
        .map(|item| {
            (
                item["key"].as_str().expect("a key").to_owned(),
                item.get("role").map(|role| role.as_u64().expect("a role")),
            )
        })
        .collect();
    Some((unit, series))
}

/// The `history` member of the row `key` of a `numbers` list.
fn row_history(list: &Value, key: &str) -> Option<HistoryMember> {
    let row = list
        .as_array()
        .expect("a list")
        .iter()
        .find(|entry| entry["key"] == key)
        .unwrap_or_else(|| panic!("no row {key} in {list}"));
    history_member(row)
}

/// The expected series of a `history` member.
fn expect_series(unit: u64, series: &[(&str, Option<u64>)]) -> Option<HistoryMember> {
    Some((
        unit,
        series
            .iter()
            .map(|(key, role)| ((*key).to_owned(), *role))
            .collect(),
    ))
}

/// True when no row of the list and no entry of `processes` carries a `history` member.
///
/// A list that is present must be a list, and at least one must be present, so a panel that lost its rows does not
/// pass for one that has none with a history.
fn no_row_has_history(details: &Value) -> bool {
    let lists: Vec<&Value> = ["numbers", "processes"]
        .iter()
        .map(|list| &details[list])
        .filter(|list| !list.is_null())
        .collect();
    assert!(
        !lists.is_empty(),
        "the details have no list of rows: {details}"
    );
    lists.iter().all(|list| {
        list.as_array()
            .unwrap_or_else(|| panic!("a list of rows, not {list}"))
            .iter()
            .all(|row| row.get("history").is_none())
    })
}

/// A Windows CPU core with two clock classes, the processor power, the uptime and a processor temperature.
fn cpu_history_core(dir: &TempDir, classes: Vec<(u8, f32)>) -> Core {
    let fake = SharedFake::new();
    script_cpu_classes(&fake, classes, Some(2650.0));
    script_uptime(&fake, Ok(3_600));
    script_energy(
        &fake,
        energy(
            vec![component("cpu:package", 60.6), component("cpu:cores", 38.2)],
            None,
        ),
    );
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 79.0,
            zones: vec![70.0, 79.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: Some(75.0),
        })]);
        f.script_processes(vec![Ok(ProcessReading {
            top: vec![process("Navegador", 17.7, GIB, 4.0)],
        })]);
    });
    core_in(dir, &fake, ",", ".")
}

#[test]
fn cpu_rows_name_their_history_series_with_one_clock_per_class() {
    let dir = TempDir::new("panel-history-cpu");
    let mut core = cpu_history_core(&dir, vec![(0, 2100.0), (1, 3200.0)]);
    let details = details_after(&mut core, Module::Cpu, 2);
    let numbers = &details["numbers"];

    assert_eq!(
        row_history(numbers, "user"),
        expect_series(1, &[("cpu.user", None)])
    );
    assert_eq!(
        row_history(numbers, "system"),
        expect_series(1, &[("cpu.system", None)])
    );
    // Two clock classes: one series each, the performance cores first.
    assert_eq!(
        row_history(numbers, "frequency"),
        expect_series(5, &[("cpu.freq.p", Some(1)), ("cpu.freq.e", Some(2))])
    );
    assert_eq!(
        row_history(numbers, "efficiency_cores"),
        expect_series(1, &[("cpu.class.e", None)])
    );
    assert_eq!(
        row_history(numbers, "performance_cores"),
        expect_series(1, &[("cpu.class.p", None)])
    );
    // The processor rail has the key of the Temperature panel row (its label as the sensor reports it).
    assert_eq!(
        row_history(numbers, "power"),
        expect_series(6, &[("pwr.cpu:package", None)])
    );
    assert_eq!(
        row_history(numbers, "temperature"),
        expect_series(4, &[("tmp.max", None)])
    );
    // The up time and the process rows have no chart (FR-010a, FR-011).
    assert_eq!(row_history(numbers, "uptime"), None);
    assert!(
        !details["processes"].as_array().expect("a list").is_empty(),
        "the processes are listed"
    );
    assert!(no_row_has_history(
        &json!({"processes": details["processes"]})
    ));
}

#[test]
fn cpu_frequency_has_one_series_without_a_role_for_one_clock() {
    // A single class, and no class at all (the average of the processor), both use `cpu.freq`.
    for (name, classes) in [
        ("one-class", vec![(1u8, 3200.0f32)]),
        ("no-class", Vec::new()),
    ] {
        let dir = TempDir::new(&format!("panel-history-cpu-{name}"));
        let mut core = cpu_history_core(&dir, classes);
        let details = details_after(&mut core, Module::Cpu, 2);
        assert_eq!(
            row_history(&details["numbers"], "frequency"),
            expect_series(5, &[("cpu.freq", None)]),
            "{name}"
        );
    }
}

#[test]
fn cpu_rows_have_no_history_when_the_cpu_module_is_not_monitored() {
    let dir = TempDir::new("panel-history-cpu-hidden");
    let mut core = cpu_history_core(&dir, vec![(0, 2100.0), (1, 3200.0)]);
    // A fresh file keeps the history of every hidden indicator, so both are switched off.
    set_monitored(&mut core, "cpu", false);
    set_monitored(&mut core, "tmp", false);
    let details = details_after(&mut core, Module::Cpu, 2);
    assert!(
        !keys_of(&details["numbers"]).is_empty(),
        "the panel still lists its rows"
    );
    assert!(no_row_has_history(&details), "{details}");

    // The temperature indicator monitors the temperature and the power rail, not the CPU rows.
    set_monitored(&mut core, "tmp", true);
    tick_at(&mut core, 3);
    let details = crate::details(&core);
    let numbers = &details["numbers"];
    assert_eq!(
        row_history(numbers, "temperature"),
        expect_series(4, &[("tmp.max", None)])
    );
    assert_eq!(
        row_history(numbers, "power"),
        expect_series(6, &[("pwr.cpu:package", None)])
    );
    assert_eq!(row_history(numbers, "user"), None);
    assert_eq!(row_history(numbers, "frequency"), None);
}

#[test]
fn memory_rows_store_percent_and_name_their_series() {
    let dir = TempDir::new("panel-history-mem");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Ok(MemoryReading {
            total_bytes: 20 * GIB,
            used_bytes: 10 * GIB,
            available_bytes: 10 * GIB,
            cached_bytes: 3 * GIB,
            commit_used_bytes: 22 * GIB,
            commit_limit_bytes: 40 * GIB,
            swap_used_bytes: GIB,
            swap_total_bytes: 2 * GIB,
        })]);
        f.script_memory_temp(vec![Ok(41.0)]);
        f.script_memory_pressure(vec![Ok(MemoryPressure {
            level: 0,
            percent: Some(37),
        })]);
        f.script_memory_info(vec![Ok(ddr5_two_by_32_gib())]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Mem, 2);
    let numbers = &details["numbers"];

    // The text of the rows is in bytes, the stored values are a percentage of the total.
    for (row, key) in [
        ("app", "mem.used"),
        ("cached", "mem.cached"),
        ("free", "mem.free"),
        ("commit", "mem.commit"),
        ("swap", "mem.swap"),
        ("pressure", "mem.pressure"),
    ] {
        assert_eq!(
            row_history(numbers, row),
            expect_series(1, &[(key, None)]),
            "{row}"
        );
    }
    assert_eq!(
        row_history(numbers, "temperature"),
        expect_series(4, &[("mem.temp", None)])
    );
    // The memory type and size are fields of the panel, not rows: nothing carries a history there.
    assert!(details
        .get("hardware")
        .map_or(true, |hardware| hardware.get("history").is_none()));
    assert!(no_row_has_history(
        &json!({"processes": details["processes"]})
    ));
}

#[test]
fn memory_pressure_given_as_a_level_only_has_no_history() {
    let details = memory_details_with_pressure(
        "panel-history-mem-level",
        Ok(MemoryPressure {
            level: 1,
            percent: None,
        }),
    );
    assert_eq!(row_history(&details["numbers"], "pressure"), None);
    assert!(row_history(&details["numbers"], "app").is_some());
}

#[test]
fn memory_rows_have_no_history_when_the_memory_module_is_not_monitored() {
    let dir = TempDir::new("panel-history-mem-hidden");
    let fake = SharedFake::new();
    script_memory_reading(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    set_monitored(&mut core, "mem", false);
    let details = details_after(&mut core, Module::Mem, 2);
    assert!(!keys_of(&details["numbers"]).is_empty());
    assert!(no_row_has_history(&details), "{details}");
}

/// Two volumes and the I/O counters of two ticks: the system volume reads 30 MiB/s and writes 2 MiB/s.
fn script_disk_history(fake: &SharedFake) {
    let volumes = vec![
        volume_on("vol-sys", true, true, 0),
        volume_on("vol-d", false, true, 1),
    ];
    let io = |read_bytes: u64, write_bytes: u64| {
        vec![
            DiskIoCounters {
                physical_disk: 0,
                read_bytes,
                write_bytes,
            },
            DiskIoCounters {
                physical_disk: 1,
                read_bytes,
                write_bytes,
            },
        ]
    };
    fake.with(|f| {
        f.script_disk(vec![
            Ok(DiskReading {
                volumes: volumes.clone(),
                io: io(0, 0),
            }),
            Ok(DiskReading {
                volumes: volumes.clone(),
                io: io(30 * MIB, 2 * MIB),
            }),
        ]);
        f.script_disk_temp(vec![Ok(44.0)]);
        f.script_disk_health(vec![Ok(vec![health_of(
            0,
            DiskHealthStatus::Verified,
            Some(3),
        )])]);
    });
}

#[test]
fn disk_rows_and_cards_name_the_series_of_their_volume() {
    let dir = TempDir::new("panel-history-disk");
    let fake = SharedFake::new();
    script_disk_history(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(
        &mut core,
        json!({"disks": [
            {"slot": 0, "id": "", "label": "SSD"},
            {"slot": 1, "id": "vol-d", "label": "HD"}
        ]}),
    );
    // The second disk is monitored once its indicator is visible.
    set_monitored(&mut core, "disk:1", true);
    let details = details_after(&mut core, Module::Disk, 2);
    let numbers = &details["numbers"];

    assert_eq!(
        row_history(numbers, "read"),
        expect_series(3, &[("disk.vol-sys.read", None)])
    );
    assert_eq!(
        row_history(numbers, "write"),
        expect_series(3, &[("disk.vol-sys.write", None)])
    );
    assert_eq!(
        row_history(numbers, "temperature"),
        expect_series(4, &[("disk.vol-sys.temp", None)])
    );

    let disks = details["disks"].as_array().expect("a list");
    assert_eq!(
        history_at(&disks[0], "history_used"),
        expect_series(1, &[("disk.vol-sys.used", None)])
    );
    assert_eq!(
        history_at(&disks[0], "history_read"),
        expect_series(3, &[("disk.vol-sys.read", None)])
    );
    assert_eq!(
        history_at(&disks[0], "history_write"),
        expect_series(3, &[("disk.vol-sys.write", None)])
    );
    assert_eq!(
        history_at(&disks[0], "history_temp"),
        expect_series(4, &[("disk.vol-sys.temp", None)])
    );
    assert_eq!(
        history_at(&disks[1], "history_used"),
        expect_series(1, &[("disk.vol-d.used", None)])
    );
    assert_eq!(
        history_at(&disks[1], "history_read"),
        expect_series(3, &[("disk.vol-d.read", None)])
    );
    // The health, the free space and the label are not numeric history fields.
    for entry in disks {
        for name in ["history_health", "history_free", "history_label", "history"] {
            assert!(entry.get(name).is_none(), "{name} in {entry}");
        }
    }
}

#[test]
fn a_disk_that_is_not_monitored_has_no_history() {
    let dir = TempDir::new("panel-history-disk-hidden");
    let fake = SharedFake::new();
    script_disk_history(&fake);
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(
        &mut core,
        json!({"disks": [
            {"slot": 0, "id": "", "label": "SSD"},
            {"slot": 1, "id": "vol-d", "label": "HD"}
        ]}),
    );
    set_monitored(&mut core, "disk:1", false);
    let details = details_after(&mut core, Module::Disk, 2);
    let disks = details["disks"].as_array().expect("a list");
    assert!(history_at(&disks[0], "history_used").is_some());
    for entry in &disks[1..] {
        let object = entry.as_object().expect("an entry");
        assert!(
            object.keys().all(|name| !name.starts_with("history")),
            "{entry}"
        );
    }

    // No monitored disk: the rows of the hero disk have none either.
    set_monitored(&mut core, "disk:0", false);
    tick_at(&mut core, 3);
    let details = crate::details(&core);
    assert!(no_row_has_history(&details), "{details}");
}

#[test]
fn gpu_cards_name_their_series_by_slot_and_the_frame_rate_row_has_one() {
    let dir = TempDir::new("panel-history-gpu");
    let fake = SharedFake::new();
    let integrated = GpuInfo {
        slot: 0,
        name: "Integrada".to_owned(),
        kind: GpuKind::Integrated,
        usage_pct: Some(12.0),
        vram_used_bytes: Some(GIB),
        vram_total_bytes: Some(2 * GIB),
        temperature_c: Some(52.0),
        clock_mhz: Some(350.0),
        power_w: Some(3.0),
        fan_rpm: None,
    };
    let dedicated = GpuInfo {
        slot: 1,
        name: "Dedicada".to_owned(),
        kind: GpuKind::Discrete,
        usage_pct: Some(74.0),
        vram_used_bytes: Some(5 * GIB),
        vram_total_bytes: Some(8 * GIB),
        temperature_c: Some(71.0),
        clock_mhz: Some(1850.0),
        power_w: Some(96.0),
        fan_rpm: Some(2150.0),
    };
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![integrated, dedicated],
        })]);
        f.script_fps(vec![Ok(FpsReading { fps: 27.0 })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({"fps": {"enabled": true}}));
    // The video memory and the temperature indicators are hidden by default and keep their history.
    let details = details_after(&mut core, Module::Gpu, 2);

    assert_eq!(
        row_history(&details["numbers"], "fps"),
        expect_series(8, &[("gpu.fps", None)])
    );
    let gpus = details["gpus"].as_array().expect("a list");
    for (slot, gpu) in gpus.iter().enumerate() {
        for (field, unit, key) in [
            ("usage", 1, "usage"),
            ("vram", 1, "vram"),
            ("temperature", 4, "temp"),
            ("clock", 5, "clock"),
            ("power", 6, "power"),
        ] {
            assert_eq!(
                history_at(gpu, &format!("history_{field}")),
                expect_series(unit, &[(&format!("gpu.{slot}.{key}"), None)]),
                "gpu {slot} {field}"
            );
        }
    }
    assert_eq!(
        history_at(&gpus[1], "history_fan"),
        expect_series(7, &[("gpu.1.fan", None)])
    );
    // The first GPU reports no fan, so its card has no fan field and no history for it.
    assert!(gpus[0].get("history_fan").is_none());
    assert!(no_row_has_history(
        &json!({"processes": details["processes"]})
    ));
}

#[test]
fn gpu_history_follows_the_monitored_gpu_indicators() {
    let dir = TempDir::new("panel-history-gpu-gate");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_gpu(vec![Ok(GpuReading {
            gpus: vec![GpuInfo {
                vram_used_bytes: Some(GIB),
                vram_total_bytes: Some(2 * GIB),
                temperature_c: Some(60.0),
                clock_mhz: Some(1500.0),
                ..gpu_info_for_test(0)
            }],
        })]);
        f.script_fps(vec![Ok(FpsReading { fps: 27.0 })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({"fps": {"enabled": true}}));
    set_monitored(&mut core, "vram", false);
    set_monitored(&mut core, "gtp", false);
    let details = details_after(&mut core, Module::Gpu, 2);
    assert_eq!(
        row_history(&details["numbers"], "fps"),
        expect_series(8, &[("gpu.fps", None)]),
        "the frame rate row charts while a GPU indicator is monitored"
    );
    let gpu = &details["gpus"][0];
    assert!(history_at(gpu, "history_usage").is_some());
    assert!(history_at(gpu, "history_clock").is_some());
    assert!(gpu.get("history_vram").is_none(), "vram is off: {gpu}");
    assert!(
        gpu.get("history_temperature").is_none(),
        "gtp is off: {gpu}"
    );

    // With every GPU indicator off the module is not monitored.
    set_monitored(&mut core, "gpu", false);
    tick_at(&mut core, 3);
    let details = crate::details(&core);
    let object = details["gpus"][0].as_object().expect("a card");
    assert!(
        object.keys().all(|name| !name.starts_with("history")),
        "{}",
        details["gpus"][0]
    );
    // The frame rate row is still listed, with no chart.
    assert!(
        text_of(&details["numbers"], "fps").is_some(),
        "the fps row stays: {details}"
    );
    assert_eq!(row_history(&details["numbers"], "fps"), None);
}

#[test]
fn network_rows_name_the_rate_series_and_the_total_has_both_directions() {
    let dir = TempDir::new("panel-history-net");
    let fake = SharedFake::new();
    script_wifi_rates(&fake);
    fake.with(|f| {
        f.script_net_link(vec![connected_wifi_link()]);
        f.script_wifi_temp(vec![Ok(54.0)]);
        f.script_latency(vec![Ok(LatencyReading { ms: 18.5 })]);
    });
    let mut core = macos_core_in(&dir, &fake);
    patch(&mut core, json!({"latency": {"enabled": true}}));
    let details = details_after(&mut core, Module::Net, 3);
    let numbers = &details["numbers"];

    assert_eq!(
        row_history(numbers, "down"),
        expect_series(3, &[("net.rx", None)])
    );
    assert_eq!(
        row_history(numbers, "up"),
        expect_series(3, &[("net.tx", None)])
    );
    assert_eq!(
        row_history(numbers, "total"),
        expect_series(3, &[("net.rx", Some(3)), ("net.tx", Some(4))])
    );
    assert_eq!(
        row_history(numbers, "latency"),
        expect_series(9, &[("net.latency", None)])
    );
    assert_eq!(
        row_history(numbers, "wifi_temp"),
        expect_series(4, &[("net.wifi_temp", None)])
    );
    // The day totals have no chart.
    assert_eq!(row_history(numbers, "today_down"), None);
    assert_eq!(row_history(numbers, "today_up"), None);
    assert!(no_row_has_history(
        &json!({"processes": details["processes"]})
    ));
    // The link is a text field: no history there either.
    assert!(details
        .get("link")
        .map_or(true, |link| link.get("history").is_none()));
}

#[test]
fn network_history_follows_the_monitored_directions_and_the_latency_setting() {
    let dir = TempDir::new("panel-history-net-gate");
    let fake = SharedFake::new();
    script_wifi_rates(&fake);
    fake.with(|f| {
        f.script_latency(vec![Ok(LatencyReading { ms: 18.5 })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    // The latency reading is off: its row is not listed, so it has no chart.
    set_monitored(&mut core, "net.up", false);
    let details = details_after(&mut core, Module::Net, 3);
    let numbers = &details["numbers"];
    assert_eq!(
        row_history(numbers, "down"),
        expect_series(3, &[("net.rx", None)])
    );
    assert_eq!(row_history(numbers, "up"), None);
    // The total charts both directions or none: with the upload not kept, a chart of the download would sit under a
    // readout of the sum.
    assert_eq!(row_history(numbers, "total"), None);

    // The same with only the upload monitored: the up row charts, the total does not.
    set_monitored(&mut core, "net.up", true);
    set_monitored(&mut core, "net.down", false);
    tick_at(&mut core, 4);
    let details = crate::details(&core);
    let numbers = &details["numbers"];
    assert_eq!(row_history(numbers, "down"), None);
    assert_eq!(
        row_history(numbers, "up"),
        expect_series(3, &[("net.tx", None)])
    );
    assert_eq!(row_history(numbers, "total"), None);

    set_monitored(&mut core, "net.up", false);
    tick_at(&mut core, 5);
    let details = crate::details(&core);
    assert!(no_row_has_history(&details), "{details}");
}

#[test]
fn the_memory_temperature_row_does_not_depend_on_the_memory_reading() {
    // The temperature has its own source and its series is recorded whenever it is read, so its row must be
    // reachable when the memory reading fails.
    let dir = TempDir::new("panel-history-mem-temp-no-memory");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_memory(vec![Err(Reason::DriverMissingField)]);
        f.script_memory_temp(vec![Ok(41.0)]);
    });
    let mut core = macos_core_in(&dir, &fake);
    let details = details_after(&mut core, Module::Mem, 3);
    assert!(text_of(&details["numbers"], "temperature").is_some());
    assert_eq!(
        row_history(&details["numbers"], "temperature"),
        expect_series(4, &[("mem.temp", None)])
    );
    assert!(history_has_samples(&core, "mem.temp", 3));
}

#[test]
fn the_latency_row_does_not_depend_on_the_network_reading() {
    let dir = TempDir::new("panel-history-latency-no-network");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_network(vec![Err(Reason::NoSensor)]);
        f.script_latency(vec![Ok(LatencyReading { ms: 18.5 })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    patch(&mut core, json!({"latency": {"enabled": true}}));
    let details = details_after(&mut core, Module::Net, 3);
    assert_eq!(
        row_history(&details["numbers"], "latency"),
        expect_series(9, &[("net.latency", None)])
    );
    assert!(history_has_samples(&core, "net.latency", 3));
}

#[test]
fn temperature_rows_name_zone_fan_and_power_series_by_label() {
    let dir = TempDir::new("panel-history-tmp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![52.0, 61.0, 40.0],
            zone_names: vec!["SoC".to_owned(), String::new(), "SoC".to_owned()],
            zone_kinds: Vec::new(),
            cpu_c: None,
        })]);
        f.script_wifi_temp(vec![Ok(54.0)]);
    });
    script_fans(
        &fake,
        Ok(vec![fan(None, 2150.0), fan(Some("Left, side"), 1800.0)]),
    );
    script_energy(
        &fake,
        energy(
            vec![
                component("CPU Energy", 4.5),
                component("GPU Energy", 0.9),
                component("total", 1.2),
            ],
            Some(18.5),
        ),
    );
    let mut core = macos_core_in(&dir, &fake);
    set_monitored(&mut core, "tmp", true);
    let details = details_after(&mut core, Module::Tmp, 2);
    let numbers = &details["numbers"];

    // Hottest first: Zone 2 (61), SoC (52), the Wi-Fi module (54) sorted among them, SoC#2 (40).
    let zone = |key: &str| row_history(numbers, key);
    let order: Vec<String> = keys_of(numbers);
    assert_eq!(
        order,
        vec![
            "zone_0",
            "zone_1",
            "zone_2",
            "zone_3",
            "fan_0",
            "fan_1",
            "power_system",
            "power_total",
            "power_0",
            "power_1",
            "power_2"
        ]
    );
    assert_eq!(
        zone("zone_0"),
        expect_series(4, &[("tmp.zone.Zone 2", None)])
    );
    assert_eq!(zone("zone_1"), expect_series(4, &[("net.wifi_temp", None)]));
    assert_eq!(zone("zone_2"), expect_series(4, &[("tmp.zone.SoC", None)]));
    assert_eq!(
        zone("zone_3"),
        expect_series(4, &[("tmp.zone.SoC#2", None)])
    );
    // The fans are labelled by position in the reading, and a comma in a name becomes an underscore.
    assert_eq!(zone("fan_0"), expect_series(7, &[("fan.Fan 1", None)]));
    assert_eq!(zone("fan_1"), expect_series(7, &[("fan.Left_ side", None)]));
    assert_eq!(
        zone("power_system"),
        expect_series(6, &[("pwr.system", None)])
    );
    assert_eq!(
        zone("power_total"),
        expect_series(6, &[("pwr.total", None)])
    );
    // A rail named `total` becomes `total#2`, so it never takes the key of the total.
    assert_eq!(
        zone("power_0"),
        expect_series(6, &[("pwr.CPU Energy", None)])
    );
    assert_eq!(zone("power_1"), expect_series(6, &[("pwr.total#2", None)]));
    assert_eq!(
        zone("power_2"),
        expect_series(6, &[("pwr.GPU Energy", None)])
    );
}

#[test]
fn temperature_rows_have_no_history_when_the_temperature_module_is_not_monitored() {
    let dir = TempDir::new("panel-history-tmp-hidden");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![two_zones()]);
    });
    script_fans(&fake, Ok(vec![fan(None, 2150.0)]));
    script_energy(
        &fake,
        energy(
            vec![component("CPU Energy", 4.5), component("GPU Energy", 0.9)],
            Some(18.5),
        ),
    );
    let mut core = macos_core_in(&dir, &fake);
    set_monitored(&mut core, "tmp", false);
    let details = details_after(&mut core, Module::Tmp, 2);
    let numbers = details["numbers"].as_array().expect("a list");
    assert!(numbers.len() > 4);
    // The processor rail is also kept by the CPU indicator, which is on; no other row is monitored.
    for row in numbers {
        let kept = row["label"] == "CPU Energy";
        assert_eq!(row.get("history").is_some(), kept, "{row}");
    }

    set_monitored(&mut core, "cpu", false);
    tick_at(&mut core, 3);
    let details = crate::details(&core);
    assert!(no_row_has_history(&details), "{details}");
}
