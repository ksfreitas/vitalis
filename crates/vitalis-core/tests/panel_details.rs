//! Tests of `vt_panel_details`: the JSON of each module panel, built from scripted readings through a
//! resident core. The panel-only sources run while a panel is open, so each test opens the panel and
//! ticks before it reads the details; the scripts repeat their last entry once they run out.

mod common;

use common::{resident_options, SharedFake, TempDir, BASE_WALL_MS};
use serde_json::{json, Value};
use vitalis_core::catalog::{self, Module};
use vitalis_core::history::query::decode;
use vitalis_core::panel::details_json;
use vitalis_core::{Core, CoreOptions};
use vitalis_sensors::{
    ConnectionKind, CoreClass, CoreReading, CoreTimes, CpuReading, DiskIoCounters, DiskReading,
    FpsReading, GpuInfo, GpuKind, GpuReading, InterfaceCounters, LatencyReading, MemoryInfo,
    MemoryKind, MemoryReading, NetLink, NetProcessRow, NetworkReading, ProcessReading,
    ProcessUsage, Reason, Sampled, SourceSet, ThermalReading, VolumeInfo, WifiBand, WifiStandard,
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
    // The temperature subtitle needs the thermal source, which the Temperature indicator requests.
    set_visible(&mut core, "tmp", true);
    let details = details_after(&mut core, Module::Cpu, 2);

    assert_eq!(details["module"], json!("cpu"));
    assert_eq!(details["hero"]["value"].as_f64(), Some(53.0));
    assert_eq!(details["hero"]["unit"], json!(1));
    assert_eq!(details["hero"]["text"], json!("53%"));
    assert_eq!(details["hero"]["state"], json!(0));
    assert_eq!(
        keys_of(&details["subtitle"]),
        vec!["frequency", "temperature"]
    );
    assert_eq!(
        text_of(&details["subtitle"], "frequency").as_deref(),
        Some("3,82 GHz")
    );
    assert_eq!(
        text_of(&details["subtitle"], "temperature").as_deref(),
        Some("79°")
    );
    assert_eq!(
        keys_of(&details["numbers"]),
        vec!["user", "system", "efficiency_cores", "performance_cores"]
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
    // FR-002: the panel requests the thermal source itself, so the temperature subtitle needs no
    // visible Tmp indicator. The Tmp indicator is hidden here, as it is by default.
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

    assert_eq!(
        keys_of(&details["subtitle"]),
        vec!["frequency", "temperature"]
    );
    assert_eq!(
        text_of(&details["subtitle"], "temperature").as_deref(),
        Some("79°")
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
        text_of(&details["subtitle"], "frequency").as_deref(),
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

    assert_eq!(keys_of(&details["numbers"]), vec!["user", "system"]);
    assert_eq!(
        details["subtitle"],
        json!([]),
        "no frequency and no thermal reading"
    );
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

    // The memory panel is open: the per-processor reading is not requested and the panel has no rings.
    let memory = details_after(&mut core, Module::Mem, 2);
    assert!(memory.get("cores").is_none());
    assert!(memory.get("core_groups").is_none());
    assert!(memory.get("cores_reason").is_none());
    assert!(
        fake.requests()
            .iter()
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

/// The details of the Network panel, open at second 1, when the per-process reading gives `rows`. The
/// network counters are scripted with one interface, so the rest of the panel is present.
fn net_details(name: &str, rows: Sampled<Vec<NetProcessRow>>) -> Value {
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
    details_after(&mut core, Module::Net, 1)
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

#[test]
fn temperature_panel_hero_is_the_hottest_zone_and_lists_each_zone() {
    let dir = TempDir::new("panel-tmp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 61.0,
            zones: vec![52.0, 61.0],
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    let details = details_after(&mut core, Module::Tmp, 1);

    assert_eq!(details["hero"]["value"].as_f64(), Some(61.0));
    assert_eq!(details["hero"]["text"], json!("61°"));
    assert_eq!(details["hero"]["state"], json!(0));
    assert_eq!(keys_of(&details["numbers"]), vec!["zone_0", "zone_1"]);
    assert_eq!(
        text_of(&details["numbers"], "zone_0").as_deref(),
        Some("52°")
    );
    assert_eq!(
        text_of(&details["numbers"], "zone_1").as_deref(),
        Some("61°")
    );
    assert_eq!(details["subtitle"], json!([]));
    assert_eq!(details["processes"], json!([]));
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

    // A temperature panel with sixty-four zones.
    let dir = TempDir::new("panel-size-tmp");
    let fake = SharedFake::new();
    fake.with(|f| {
        f.script_thermal(vec![Ok(ThermalReading {
            hottest_c: 90.0,
            zones: (0..64).map(|zone| 40.0 + zone as f32 / 10.0).collect(),
        })]);
    });
    let mut core = core_in(&dir, &fake, ",", ".");
    core.set_panel(Some(Module::Tmp));
    tick_at(&mut core, 1);
    let text = details_json(&core);
    assert!(
        text.len() < 8 * 1024,
        "temperature panel is {} bytes",
        text.len()
    );
}
