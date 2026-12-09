//! Planner matrix tests (T028): which sources a tick requests for visible and hidden indicators, for
//! the open panel, for the optional readings and for disk space. Each test names the rule it checks.
//! They use only the public API.

use vitalis_core::catalog::{default_indicator_ids, indicator, Module};
use vitalis_core::planner::{sources_for_indicator, Planner};
use vitalis_core::settings::{DiskSetting, IndicatorSetting, Settings};
use vitalis_sensors::SourceSet;

/// Every module, in catalog order.
const ALL_MODULES: [Module; 6] = [
    Module::Cpu,
    Module::Gpu,
    Module::Mem,
    Module::Disk,
    Module::Net,
    Module::Tmp,
];

/// Every panel choice: no panel, then each module.
const PANELS: [Option<Module>; 7] = [
    None,
    Some(Module::Cpu),
    Some(Module::Gpu),
    Some(Module::Mem),
    Some(Module::Disk),
    Some(Module::Net),
    Some(Module::Tmp),
];

/// The union of `sources`.
fn set(sources: &[SourceSet]) -> SourceSet {
    sources
        .iter()
        .fold(SourceSet::empty(), |all, source| all.union(*source))
}

/// Settings from the defaults. The listed indicators are visible and every other one is hidden;
/// the listed `kept` indicators also keep their history while hidden.
fn settings_with(visible: &[&str], kept: &[&str]) -> Settings {
    let mut settings = Settings::default();
    for item in &mut settings.indicators {
        item.visible = visible.contains(&item.id.as_str());
        item.keep_history_hidden = kept.contains(&item.id.as_str());
    }
    settings
}

/// The sources that a fresh planner requests on its first tick at time 0.
fn first_tick(settings: &Settings, panel: Option<Module>) -> SourceSet {
    Planner::new().plan(settings, panel, 0)
}

/// The value sources of an indicator, as T028 lists them. `disk:0` stands for every disk slot.
fn expected_value(id: &str) -> SourceSet {
    match id {
        "cpu" => SourceSet::CPU,
        "gpu" => SourceSet::GPU,
        "vram" => SourceSet::GPU_VRAM,
        "gtp" => SourceSet::GPU_TEMP,
        "mem" => SourceSet::MEMORY,
        "disk:0" => set(&[SourceSet::DISK_SPACE, SourceSet::DISK_IO]),
        "net.down" | "net.up" => SourceSet::NETWORK,
        "tmp" => SourceSet::THERMAL,
        other => panic!("no expectation for indicator {other}"),
    }
}

/// What an open panel for `module` adds on top of the indicators. Mem also needs its value source,
/// since the panel shows the commit charge from it; the other panels list it explicitly. The CPU
/// panel also needs the thermal source for the temperature subtitle (FR-002), even when Tmp is hidden.
fn expected_panel(module: Module) -> SourceSet {
    match module {
        Module::Cpu => set(&[
            SourceSet::CPU_DETAIL,
            SourceSet::CPU_CORES,
            SourceSet::CPU_MODEL,
            SourceSet::UPTIME,
            SourceSet::PROCESSES,
            SourceSet::THERMAL,
            SourceSet::ENERGY,
        ]),
        Module::Gpu => set(&[
            SourceSet::GPU,
            SourceSet::GPU_VRAM,
            SourceSet::GPU_TEMP,
            SourceSet::GPU_DETAIL,
            SourceSet::PROCESSES,
        ]),
        Module::Mem => set(&[
            SourceSet::MEMORY,
            SourceSet::PROCESSES,
            SourceSet::MEMORY_INFO,
            SourceSet::MEM_TEMP,
            SourceSet::MEMORY_PRESSURE,
        ]),
        Module::Disk => set(&[
            SourceSet::DISK_SPACE,
            SourceSet::DISK_IO,
            SourceSet::PROCESSES,
            SourceSet::DISK_HEALTH,
            SourceSet::DISK_TEMP,
        ]),
        Module::Net => SourceSet::NETWORK
            .union(SourceSet::NET_PROCESSES)
            .union(SourceSet::NET_LINK)
            .union(SourceSet::WIFI_TEMP),
        Module::Tmp => SourceSet::THERMAL
            .union(SourceSet::FANS)
            .union(SourceSet::ENERGY)
            .union(SourceSet::WIFI_TEMP)
            .union(SourceSet::MEM_TEMP),
    }
}

#[test]
fn visible_indicators_select_their_sources() {
    for id in default_indicator_ids() {
        let settings = settings_with(&[id], &[]);
        assert_eq!(
            first_tick(&settings, None),
            expected_value(id),
            "visible {id}"
        );
    }
}

#[test]
fn each_gpu_indicator_requests_only_its_own_gpu_flag() {
    // A tick reads usage for `gpu`, video memory for `vram` and temperature for `gtp`, and nothing
    // else of the GPU: the usage walk of every engine is the expensive part, so `vram` and `gtp`
    // must not request it.
    let usage = settings_with(&["gpu"], &[]);
    assert_eq!(first_tick(&usage, None), SourceSet::GPU);
    let vram = settings_with(&["vram"], &[]);
    assert_eq!(first_tick(&vram, None), SourceSet::GPU_VRAM);
    let temperature = settings_with(&["gtp"], &[]);
    assert_eq!(first_tick(&temperature, None), SourceSet::GPU_TEMP);
    // Kept history of a hidden indicator asks for the same flag.
    let kept = settings_with(&[], &["vram"]);
    assert_eq!(first_tick(&kept, None), SourceSet::GPU_VRAM);
    // The GPU panel asks for all three and the clock and fan detail.
    let hidden = settings_with(&[], &[]);
    let panel = first_tick(&hidden, Some(Module::Gpu));
    for flag in [
        SourceSet::GPU,
        SourceSet::GPU_VRAM,
        SourceSet::GPU_TEMP,
        SourceSet::GPU_DETAIL,
    ] {
        assert!(panel.contains(flag), "panel misses {flag:?}");
    }
}

#[test]
fn visible_indicators_select_the_union_of_their_sources() {
    let ids = default_indicator_ids();
    for hidden in &ids {
        // Every indicator except `hidden` is visible, so the hidden one must add nothing.
        let visible: Vec<&str> = ids.iter().copied().filter(|id| id != hidden).collect();
        let settings = settings_with(&visible, &[]);
        let expected = set(&visible
            .iter()
            .map(|id| expected_value(id))
            .collect::<Vec<_>>());
        assert_eq!(first_tick(&settings, None), expected, "hidden {hidden}");
    }
}

#[test]
fn hidden_indicators_select_nothing() {
    let settings = settings_with(&[], &[]);
    let mut planner = Planner::new();
    for tick in 0..5u64 {
        assert_eq!(
            planner.plan(&settings, None, tick * 60_000),
            SourceSet::empty(),
            "tick {tick}"
        );
    }
}

#[test]
fn keep_history_hidden_keeps_value_sources_only() {
    for id in default_indicator_ids() {
        let settings = settings_with(&[], &[id]);
        let plan = first_tick(&settings, None);
        assert_eq!(plan, expected_value(id), "kept {id}");
        assert!(!plan.contains(SourceSet::CPU_DETAIL), "detail of {id}");
        assert!(!plan.contains(SourceSet::GPU_DETAIL), "detail of {id}");
        assert!(!plan.contains(SourceSet::PROCESSES), "processes of {id}");
        assert!(
            !plan.contains(SourceSet::CPU_CORES),
            "per-CPU usage of {id}"
        );
        assert!(
            !plan.contains(SourceSet::CPU_MODEL),
            "processor model of {id}"
        );
        assert!(!plan.contains(SourceSet::UPTIME), "uptime of {id}");
        assert!(!plan.contains(SourceSet::NET_LINK), "link of {id}");
        assert!(!plan.contains(SourceSet::FANS), "fans of {id}");
        assert!(!plan.contains(SourceSet::ENERGY), "energy of {id}");
        assert!(
            !plan.contains(SourceSet::DISK_TEMP),
            "disk temperature of {id}"
        );
        assert!(
            !plan.contains(SourceSet::MEM_TEMP),
            "memory temperature of {id}"
        );
    }
}

#[test]
fn open_panel_adds_its_panel_only_sources_and_processes() {
    let hidden = settings_with(&[], &[]);
    for module in ALL_MODULES {
        assert_eq!(
            first_tick(&hidden, Some(module)),
            expected_panel(module),
            "panel {module:?}"
        );
    }
}

#[test]
fn cpu_panel_requests_thermal_only_while_open_with_tmp_hidden() {
    // FR-002: the Processor panel shows the package temperature, so it requests the thermal source
    // although the Tmp indicator is hidden. Without the panel, a hidden Tmp requests nothing.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(!planner.plan(&hidden, None, 0).contains(SourceSet::THERMAL));
    assert!(planner
        .plan(&hidden, Some(Module::Cpu), 1_000)
        .contains(SourceSet::THERMAL));
    assert!(!planner
        .plan(&hidden, None, 2_000)
        .contains(SourceSet::THERMAL));
}

#[test]
fn closing_the_panel_removes_its_sources() {
    let hidden = settings_with(&[], &[]);
    for module in ALL_MODULES {
        let mut planner = Planner::new();
        assert_eq!(
            planner.plan(&hidden, Some(module), 0),
            expected_panel(module),
            "open {module:?}"
        );
        assert_eq!(
            planner.plan(&hidden, None, 1_000),
            SourceSet::empty(),
            "after closing {module:?}"
        );
    }
}

#[test]
fn open_panel_adds_to_visible_sources_and_leaves_them_when_closed() {
    let visible_cpu = settings_with(&["cpu"], &[]);
    let mut planner = Planner::new();
    assert_eq!(
        planner.plan(&visible_cpu, Some(Module::Cpu), 0),
        set(&[
            SourceSet::CPU,
            SourceSet::CPU_DETAIL,
            SourceSet::CPU_CORES,
            SourceSet::CPU_MODEL,
            SourceSet::UPTIME,
            SourceSet::PROCESSES,
            SourceSet::THERMAL,
            SourceSet::ENERGY
        ])
    );
    assert_eq!(
        planner.plan(&visible_cpu, None, 1_000),
        SourceSet::CPU,
        "closing keeps the visible indicator only"
    );
}

#[test]
fn sources_for_indicator_adds_panel_sources_only_with_detail() {
    assert_eq!(sources_for_indicator("cpu", false), SourceSet::CPU);
    assert_eq!(
        sources_for_indicator("cpu", true),
        set(&[
            SourceSet::CPU,
            SourceSet::CPU_DETAIL,
            SourceSet::CPU_CORES,
            SourceSet::CPU_MODEL,
            SourceSet::UPTIME,
            SourceSet::PROCESSES,
            SourceSet::THERMAL,
            SourceSet::ENERGY
        ])
    );
    assert_eq!(
        sources_for_indicator("disk:0", false),
        set(&[SourceSet::DISK_SPACE, SourceSet::DISK_IO])
    );
    assert_eq!(
        sources_for_indicator("net.up", true),
        SourceSet::NETWORK
            .union(SourceSet::NET_PROCESSES)
            .union(SourceSet::NET_LINK)
            .union(SourceSet::WIFI_TEMP),
        "the network panel lists its processes (ADR 0009), the active link and the Wi-Fi module temperature"
    );
    // `weather` and `bat` were removed from the catalog, so they are unknown ids that need no source.
    for unknown in ["", "sensors", "disk:8", "disk:", "CPU", "weather", "bat"] {
        assert_eq!(
            sources_for_indicator(unknown, true),
            SourceSet::empty(),
            "unknown {unknown:?}"
        );
    }
}

#[test]
fn removed_battery_entry_selects_no_source() {
    // A settings file written before the battery indicator was removed still lists `bat`, visible and
    // with its history kept. The planner ignores the entry: the plan equals the plan without it.
    let without = settings_with(&["cpu"], &[]);
    let mut with_entry = settings_with(&["cpu"], &[]);
    with_entry.indicators.push(IndicatorSetting {
        id: "bat".to_string(),
        visible: true,
        keep_history_hidden: true,
        ..Default::default()
    });
    assert_eq!(first_tick(&with_entry, None), SourceSet::CPU);
    assert_eq!(first_tick(&with_entry, None), first_tick(&without, None));
    assert_eq!(
        first_tick(&with_entry, Some(Module::Cpu)),
        first_tick(&without, Some(Module::Cpu))
    );
    assert!(sources_for_indicator("bat", true).is_empty());
}

#[test]
fn net_processes_are_requested_only_while_the_network_panel_is_open() {
    // ADR 0009: the per-process network reading runs only while the Network panel is open, so a visible
    // network indicator or another panel does not request it.
    let visible = settings_with(&["net.down", "net.up", "cpu"], &[]);
    let mut planner = Planner::new();
    assert!(!planner
        .plan(&visible, None, 0)
        .contains(SourceSet::NET_PROCESSES));
    assert!(!planner
        .plan(&visible, Some(Module::Cpu), 1_000)
        .contains(SourceSet::NET_PROCESSES));
    assert!(planner
        .plan(&visible, Some(Module::Net), 2_000)
        .contains(SourceSet::NET_PROCESSES));
    assert!(!planner
        .plan(&visible, None, 3_000)
        .contains(SourceSet::NET_PROCESSES));
}

#[test]
fn net_link_is_requested_only_while_the_network_panel_is_open() {
    // The link of the active interface is panel-only: it is read while the Network panel is open, and not
    // for another panel, for a visible network indicator or with no panel.
    let visible = settings_with(&["net.down", "net.up", "cpu"], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner
            .plan(&visible, None, 0)
            .contains(SourceSet::NET_LINK),
        "no panel"
    );
    assert!(
        !planner
            .plan(&visible, Some(Module::Cpu), 1_000)
            .contains(SourceSet::NET_LINK),
        "another panel is open"
    );
    assert!(
        planner
            .plan(&visible, Some(Module::Net), 2_000)
            .contains(SourceSet::NET_LINK),
        "the Network panel is open"
    );
    assert!(
        !planner
            .plan(&visible, None, 3_000)
            .contains(SourceSet::NET_LINK),
        "the panel is closed again"
    );
    assert!(!sources_for_indicator("net.down", false).contains(SourceSet::NET_LINK));
}

#[test]
fn fans_are_requested_only_while_the_temperature_panel_is_open() {
    // The fan speeds are panel-only: the SMC connection exists while the Temperature panel is open, and not
    // for another panel, for the visible temperature indicator or with no panel.
    let visible = settings_with(&["tmp", "cpu", "mem"], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner.plan(&visible, None, 0).contains(SourceSet::FANS),
        "no panel, tmp visible"
    );
    for (tick, module) in [
        Module::Cpu,
        Module::Gpu,
        Module::Mem,
        Module::Disk,
        Module::Net,
    ]
    .into_iter()
    .enumerate()
    {
        assert!(
            !planner
                .plan(&visible, Some(module), 1_000 + tick as u64)
                .contains(SourceSet::FANS),
            "{module:?} panel"
        );
    }
    assert!(
        planner
            .plan(&visible, Some(Module::Tmp), 2_000)
            .contains(SourceSet::FANS),
        "the Temperature panel is open"
    );
    assert!(
        !planner
            .plan(&visible, None, 3_000)
            .contains(SourceSet::FANS),
        "the panel is closed again, so the connection is released"
    );
    assert!(!sources_for_indicator("tmp", false).contains(SourceSet::FANS));
    assert!(sources_for_indicator("tmp", true).contains(SourceSet::FANS));
}

/// Plans `module` as the open panel, then plans with no panel, and returns the two sets.
fn open_then_closed(module: Module) -> (SourceSet, SourceSet) {
    let settings = settings_with(&["tmp", "cpu", "mem", "disk:0"], &[]);
    let mut planner = Planner::new();
    let open = planner.plan(&settings, Some(module), 1_000);
    let closed = planner.plan(&settings, None, 2_000);
    (open, closed)
}

#[test]
fn energy_is_requested_only_by_the_cpu_and_temperature_panels() {
    // One flag serves the two panels, so one reading is shared by them. None of the other panels, the GPU panel
    // (its power comes from GPU_DETAIL), no visible indicator and no open panel asks for it.
    for module in ALL_MODULES {
        let (open, closed) = open_then_closed(module);
        let wants = matches!(module, Module::Cpu | Module::Tmp);
        assert_eq!(open.contains(SourceSet::ENERGY), wants, "{module:?} panel");
        assert!(
            !closed.contains(SourceSet::ENERGY),
            "closed after {module:?}"
        );
    }
    assert!(!sources_for_indicator("cpu", false).contains(SourceSet::ENERGY));
    assert!(!sources_for_indicator("tmp", false).contains(SourceSet::ENERGY));
    assert!(sources_for_indicator("cpu", true).contains(SourceSet::ENERGY));
    assert!(sources_for_indicator("tmp", true).contains(SourceSet::ENERGY));
}

#[test]
fn the_disk_and_memory_temperatures_are_requested_only_by_their_panels() {
    for module in ALL_MODULES {
        let (open, closed) = open_then_closed(module);
        assert_eq!(
            open.contains(SourceSet::DISK_TEMP),
            module == Module::Disk,
            "{module:?} panel"
        );
        assert_eq!(
            open.contains(SourceSet::MEM_TEMP),
            matches!(module, Module::Mem | Module::Tmp),
            "{module:?} panel"
        );
        assert!(
            !closed.contains(SourceSet::DISK_TEMP),
            "closed after {module:?}"
        );
        assert!(
            !closed.contains(SourceSet::MEM_TEMP),
            "closed after {module:?}"
        );
    }
    assert!(!sources_for_indicator("disk:0", false).contains(SourceSet::DISK_TEMP));
    assert!(!sources_for_indicator("mem", false).contains(SourceSet::MEM_TEMP));
}

#[test]
fn the_wifi_temperature_is_requested_only_by_the_network_and_temperature_panels() {
    // "Disabled means free": the Wi-Fi module temperature is read while the Network panel (its popup shows it in the
    // Wi-Fi line) or the Temperature panel is open, and the tick that closes that panel no longer asks for it.
    // Every other panel, no panel and the visible indicators alone leave it out.
    for module in ALL_MODULES {
        let (open, closed) = open_then_closed(module);
        assert_eq!(
            open.contains(SourceSet::WIFI_TEMP),
            matches!(module, Module::Net | Module::Tmp),
            "{module:?} panel"
        );
        assert!(
            !closed.contains(SourceSet::WIFI_TEMP),
            "closed after {module:?}"
        );
    }
    let visible = settings_with(&["tmp", "net.down", "net.up"], &[]);
    assert!(
        !first_tick(&visible, None).contains(SourceSet::WIFI_TEMP),
        "no panel open"
    );
    assert!(!sources_for_indicator("tmp", false).contains(SourceSet::WIFI_TEMP));
    assert!(!sources_for_indicator("net.down", false).contains(SourceSet::WIFI_TEMP));
    assert!(sources_for_indicator("tmp", true).contains(SourceSet::WIFI_TEMP));
    assert!(sources_for_indicator("net.down", true).contains(SourceSet::WIFI_TEMP));
}

#[test]
fn the_gpu_temperature_flag_is_unchanged_by_the_smc_fallback() {
    // The SMC keys are a second source of the same GPU_TEMP flag, so the gtp indicator and the GPU panel still
    // request exactly that flag and no new one.
    assert_eq!(sources_for_indicator("gtp", false), SourceSet::GPU_TEMP);
    let (open, closed) = open_then_closed(Module::Gpu);
    assert!(open.contains(SourceSet::GPU_TEMP));
    assert!(!closed.contains(SourceSet::GPU_TEMP));
}

#[test]
fn disabled_optional_readings_select_nothing() {
    let settings = settings_with(&[], &[]);
    assert!(!settings.latency.enabled, "latency is off by default");
    assert!(!settings.fps.enabled, "frame rate is off by default");
    let plan = first_tick(&settings, None);
    assert!(!plan.contains(SourceSet::LATENCY));
    assert!(!plan.contains(SourceSet::FPS));
    assert!(plan.is_empty());
}

#[test]
fn enabled_optional_readings_select_latency_and_fps() {
    let mut settings = settings_with(&[], &[]);
    settings.latency.enabled = true;
    assert_eq!(first_tick(&settings, None), SourceSet::LATENCY);
    settings.fps.enabled = true;
    assert_eq!(
        first_tick(&settings, None),
        set(&[SourceSet::LATENCY, SourceSet::FPS])
    );
}

#[test]
fn disk_io_is_requested_on_every_tick_for_a_visible_disk() {
    let settings = settings_with(&["disk:0"], &[]);
    let mut planner = Planner::new();
    for tick in 0..10u64 {
        let plan = planner.plan(&settings, None, tick * 1_000);
        assert!(plan.contains(SourceSet::DISK_IO), "tick {tick}");
    }
}

#[test]
fn disk_space_is_requested_at_most_once_per_minute() {
    let settings = settings_with(&["disk:0"], &[]);
    let mut planner = Planner::new();
    let space = |plan: SourceSet| plan.contains(SourceSet::DISK_SPACE);
    assert!(space(planner.plan(&settings, None, 0)), "first tick");
    assert!(!space(planner.plan(&settings, None, 1_000)));
    assert!(!space(planner.plan(&settings, None, 59_999)));
    assert!(space(planner.plan(&settings, None, 60_000)), "60 s passed");
    assert!(!space(planner.plan(&settings, None, 60_001)));
    assert!(!space(planner.plan(&settings, None, 119_999)));
    assert!(space(planner.plan(&settings, None, 120_000)));
}

#[test]
fn disk_space_is_requested_again_when_the_disk_panel_opens() {
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(planner.plan(&hidden, None, 0).is_empty());
    assert_eq!(
        planner.plan(&hidden, Some(Module::Disk), 1_000),
        set(&[
            SourceSet::DISK_SPACE,
            SourceSet::DISK_IO,
            SourceSet::PROCESSES,
            SourceSet::DISK_HEALTH,
            SourceSet::DISK_TEMP
        ]),
        "opening the panel requests disk space at once"
    );
    assert_eq!(
        planner.plan(&hidden, Some(Module::Disk), 2_000),
        set(&[
            SourceSet::DISK_IO,
            SourceSet::PROCESSES,
            SourceSet::DISK_HEALTH,
            SourceSet::DISK_TEMP
        ]),
        "the open panel does not repeat disk space within a minute"
    );
    assert!(planner.plan(&hidden, None, 3_000).is_empty());
    assert_eq!(
        planner.plan(&hidden, Some(Module::Disk), 4_000),
        set(&[
            SourceSet::DISK_SPACE,
            SourceSet::DISK_IO,
            SourceSet::PROCESSES,
            SourceSet::DISK_HEALTH,
            SourceSet::DISK_TEMP
        ]),
        "reopening requests disk space again at once"
    );
}

#[test]
fn notify_volume_change_requests_disk_space_on_the_next_tick() {
    let settings = settings_with(&["disk:0"], &[]);
    let mut planner = Planner::new();
    assert!(planner
        .plan(&settings, None, 0)
        .contains(SourceSet::DISK_SPACE));
    assert!(!planner
        .plan(&settings, None, 1_000)
        .contains(SourceSet::DISK_SPACE));
    planner.notify_volume_change();
    assert!(
        planner
            .plan(&settings, None, 2_000)
            .contains(SourceSet::DISK_SPACE),
        "requested at once"
    );
    assert!(
        !planner
            .plan(&settings, None, 3_000)
            .contains(SourceSet::DISK_SPACE),
        "the minute restarts from that request"
    );
}

#[test]
fn disk_space_is_requested_again_when_the_clock_goes_back() {
    let settings = settings_with(&["disk:0"], &[]);
    let mut planner = Planner::new();
    assert!(planner
        .plan(&settings, None, 120_000)
        .contains(SourceSet::DISK_SPACE));
    assert!(
        planner
            .plan(&settings, None, 5_000)
            .contains(SourceSet::DISK_SPACE),
        "a clock that went back must not block the request"
    );
}

#[test]
fn all_hidden_and_no_optional_reading_samples_nothing() {
    // FR-029: with nothing enabled the planner asks for no source at all.
    let settings = settings_with(&[], &[]);
    assert!(!settings.latency.enabled && !settings.fps.enabled);
    let mut planner = Planner::new();
    for tick in 0..5u64 {
        assert_eq!(
            planner.plan(&settings, None, tick * 60_000),
            SourceSet::empty(),
            "tick {tick}"
        );
    }
}

#[test]
fn default_settings_keep_the_history_of_every_indicator_in_the_plan() {
    // Owner decision (2026-12-06): every indicator keeps its history while hidden, so the first tick
    // of the default settings reads the value source of every default indicator. Panel-only sources
    // stay out while no panel is open.
    let settings = Settings::default();
    let all: Vec<SourceSet> = default_indicator_ids()
        .iter()
        .map(|id| expected_value(id))
        .collect();
    let plan = first_tick(&settings, None);
    assert_eq!(plan, set(&all));
    for panel_only in [
        SourceSet::CPU_DETAIL,
        SourceSet::CPU_CORES,
        SourceSet::CPU_MODEL,
        SourceSet::UPTIME,
        SourceSet::GPU_DETAIL,
        SourceSet::PROCESSES,
        SourceSet::NET_LINK,
        SourceSet::FANS,
        SourceSet::MEMORY_INFO,
        SourceSet::MEMORY_PRESSURE,
        SourceSet::DISK_HEALTH,
        SourceSet::ENERGY,
        SourceSet::DISK_TEMP,
        SourceSet::MEM_TEMP,
        SourceSet::WIFI_TEMP,
    ] {
        assert!(
            !plan.contains(panel_only),
            "{panel_only:?} needs an open panel"
        );
    }
}

#[test]
fn hidden_by_default_indicators_are_sampled_for_their_history() {
    // gtp, vram and tmp are the catalog indicators with no default visibility.
    let settings = Settings::default();
    let plan = first_tick(&settings, None);
    let mut hidden: Vec<&str> = Vec::new();
    for id in default_indicator_ids() {
        let def = indicator(id).expect("a catalog indicator");
        if def.default_visible {
            continue;
        }
        let item = settings
            .indicators
            .iter()
            .find(|item| item.id == id)
            .expect("a default indicator");
        assert!(!item.visible, "{id} is hidden by default");
        assert!(
            item.keep_history_hidden,
            "{id} keeps its history by default"
        );
        assert!(
            plan.contains(expected_value(id)),
            "{id} is sampled for its history"
        );
        hidden.push(id);
    }
    assert_eq!(
        hidden,
        ["gtp", "vram", "tmp"],
        "the hidden-by-default indicators"
    );
}

#[test]
fn turning_history_off_removes_the_sources_of_a_hidden_indicator() {
    // Disabled means free (FR-022d): with its history off, a hidden indicator asks for no source,
    // and every other default indicator keeps its own.
    for id in ["gtp", "vram", "tmp"] {
        let mut settings = Settings::default();
        for item in &mut settings.indicators {
            if item.id == id {
                item.keep_history_hidden = false;
            }
        }
        let others: Vec<SourceSet> = default_indicator_ids()
            .iter()
            .copied()
            .filter(|other| *other != id)
            .map(expected_value)
            .collect();
        assert_eq!(
            first_tick(&settings, None),
            set(&others),
            "history of {id} off"
        );
    }
}

#[test]
fn turning_history_off_for_every_hidden_indicator_leaves_only_the_visible_sources() {
    let mut settings = Settings::default();
    for item in &mut settings.indicators {
        if !item.visible {
            item.keep_history_hidden = false;
        }
    }
    let visible: Vec<SourceSet> = default_indicator_ids()
        .iter()
        .copied()
        .filter(|id| indicator(id).is_some_and(|def| def.default_visible))
        .map(expected_value)
        .collect();
    assert_eq!(first_tick(&settings, None), set(&visible));
}

#[test]
fn default_settings_keep_history_without_sampling_gpu_fps_or_latency() {
    // The keep rule covers the value sources only. The frame rate and the latency need their own
    // switches, which are off by default.
    let settings = Settings::default();
    assert!(!settings.latency.enabled && !settings.fps.enabled);
    let plan = first_tick(&settings, None);
    assert!(!plan.contains(SourceSet::FPS), "gpu.fps");
    assert!(!plan.contains(SourceSet::LATENCY), "net.latency");
}

#[test]
fn disk_slot_seven_selects_the_same_sources_as_slot_zero() {
    let mut settings = settings_with(&[], &[]);
    settings.disks.push(DiskSetting {
        slot: 7,
        id: "volume-7".to_string(),
        label: "D7".to_string(),
        ..Default::default()
    });
    settings.indicators.push(IndicatorSetting {
        id: "disk:7".to_string(),
        visible: true,
        ..Default::default()
    });
    assert_eq!(
        first_tick(&settings, None),
        set(&[SourceSet::DISK_SPACE, SourceSet::DISK_IO])
    );
}

#[test]
fn every_combination_selects_a_subset_of_what_is_enabled() {
    // 9 indicators visible in every combination, 7 panel choices and the 2 optional readings on
    // or off: 2^9 x 7 x 2^2 settings. A plan may ask only for what the enabled things need, and a
    // fresh planner on its first tick asks for all of it.
    let ids = default_indicator_ids();
    assert_eq!(ids.len(), 9);
    for mask in 0u32..(1 << ids.len()) {
        let visible: Vec<&str> = ids
            .iter()
            .enumerate()
            .filter(|&(bit, _)| mask & (1 << bit) != 0)
            .map(|(_, id)| *id)
            .collect();
        let mut settings = settings_with(&visible, &[]);
        for panel in PANELS {
            for flags in 0u8..4 {
                settings.latency.enabled = flags & 1 != 0;
                settings.fps.enabled = flags & 2 != 0;

                let mut needed = SourceSet::empty();
                for id in &visible {
                    needed.insert(expected_value(id));
                }
                if let Some(module) = panel {
                    needed.insert(expected_panel(module));
                }
                if settings.latency.enabled {
                    needed.insert(SourceSet::LATENCY);
                }
                if settings.fps.enabled {
                    needed.insert(SourceSet::FPS);
                }

                let plan = Planner::new().plan(&settings, panel, 0);
                assert!(
                    needed.contains(plan),
                    "visible {visible:?}, panel {panel:?}, flags {flags:#05b}: {plan:?} asks for more than {needed:?}"
                );
                assert_eq!(
                    plan, needed,
                    "visible {visible:?}, panel {panel:?}, flags {flags:#05b}: a fresh tick misses a source"
                );
            }
        }
    }
}

#[test]
fn cpu_cores_is_requested_only_while_the_cpu_panel_is_open() {
    // The per-processor usage is panel-only (FR-021, Decision 11): no panel, no request. The open CPU panel
    // asks on every tick, and closing the panel stops the request.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner
            .plan(&hidden, None, 0)
            .contains(SourceSet::CPU_CORES),
        "no panel"
    );
    assert!(
        planner
            .plan(&hidden, Some(Module::Cpu), 1_000)
            .contains(SourceSet::CPU_CORES),
        "the CPU panel is open"
    );
    assert!(
        planner
            .plan(&hidden, Some(Module::Cpu), 2_000)
            .contains(SourceSet::CPU_CORES),
        "the CPU panel asks on every tick"
    );
    assert!(
        !planner
            .plan(&hidden, None, 3_000)
            .contains(SourceSet::CPU_CORES),
        "the panel is closed again"
    );
}

#[test]
fn cpu_model_is_requested_only_while_the_cpu_panel_is_open() {
    // The processor model is panel-only (FR-021): no request with no panel or another panel, and the open
    // CPU panel asks for it on the tick.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner
            .plan(&hidden, None, 0)
            .contains(SourceSet::CPU_MODEL),
        "no panel"
    );
    assert!(
        planner
            .plan(&hidden, Some(Module::Cpu), 1_000)
            .contains(SourceSet::CPU_MODEL),
        "the CPU panel is open"
    );
    assert!(
        !planner
            .plan(&hidden, None, 2_000)
            .contains(SourceSet::CPU_MODEL),
        "the panel is closed again"
    );
    for module in ALL_MODULES
        .into_iter()
        .filter(|module| *module != Module::Cpu)
    {
        assert!(
            !first_tick(&hidden, Some(module)).contains(SourceSet::CPU_MODEL),
            "panel {module:?}"
        );
    }
    assert!(!sources_for_indicator("cpu", false).contains(SourceSet::CPU_MODEL));
}

#[test]
fn uptime_is_requested_only_while_the_cpu_panel_is_open() {
    // The system uptime is panel-only (FR-021): read while the CPU panel is open, and not for another panel,
    // for a visible CPU indicator or with no panel.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner.plan(&hidden, None, 0).contains(SourceSet::UPTIME),
        "no panel"
    );
    assert!(
        planner
            .plan(&hidden, Some(Module::Cpu), 1_000)
            .contains(SourceSet::UPTIME),
        "the CPU panel is open"
    );
    assert!(
        !planner
            .plan(&hidden, None, 2_000)
            .contains(SourceSet::UPTIME),
        "the panel is closed again"
    );
    for module in ALL_MODULES
        .into_iter()
        .filter(|module| *module != Module::Cpu)
    {
        assert!(
            !first_tick(&hidden, Some(module)).contains(SourceSet::UPTIME),
            "panel {module:?}"
        );
    }
    let visible_cpu = settings_with(&["cpu"], &[]);
    assert!(
        !first_tick(&visible_cpu, None).contains(SourceSet::UPTIME),
        "a visible cpu indicator needs the usage only"
    );
    assert!(!sources_for_indicator("cpu", false).contains(SourceSet::UPTIME));
}

#[test]
fn memory_info_is_requested_only_while_the_memory_panel_is_open() {
    // The installed memory modules are panel-only (FR-021): read while the Memory panel is open, and not
    // for another panel, for a visible memory indicator or with no panel.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner
            .plan(&hidden, None, 0)
            .contains(SourceSet::MEMORY_INFO),
        "no panel"
    );
    assert!(
        planner
            .plan(&hidden, Some(Module::Mem), 1_000)
            .contains(SourceSet::MEMORY_INFO),
        "the Memory panel is open"
    );
    assert!(
        !planner
            .plan(&hidden, None, 2_000)
            .contains(SourceSet::MEMORY_INFO),
        "the panel is closed again"
    );
    for module in ALL_MODULES
        .into_iter()
        .filter(|module| *module != Module::Mem)
    {
        assert!(
            !first_tick(&hidden, Some(module)).contains(SourceSet::MEMORY_INFO),
            "panel {module:?}"
        );
    }
    let visible_mem = settings_with(&["mem"], &[]);
    assert!(
        !first_tick(&visible_mem, None).contains(SourceSet::MEMORY_INFO),
        "a visible memory indicator needs the usage only"
    );
    assert!(!sources_for_indicator("mem", false).contains(SourceSet::MEMORY_INFO));
}

#[test]
fn memory_pressure_is_requested_only_while_the_memory_panel_is_open() {
    // The memory pressure is panel-only: read while the Memory panel is open, and not for another panel, for a
    // visible memory indicator or with no panel. Closing the panel releases it on the next tick.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    assert!(
        !planner
            .plan(&hidden, None, 0)
            .contains(SourceSet::MEMORY_PRESSURE),
        "no panel"
    );
    assert!(
        planner
            .plan(&hidden, Some(Module::Mem), 1_000)
            .contains(SourceSet::MEMORY_PRESSURE),
        "the Memory panel is open"
    );
    assert!(
        !planner
            .plan(&hidden, None, 2_000)
            .contains(SourceSet::MEMORY_PRESSURE),
        "the panel is closed again"
    );
    for module in ALL_MODULES
        .into_iter()
        .filter(|module| *module != Module::Mem)
    {
        assert!(
            !first_tick(&hidden, Some(module)).contains(SourceSet::MEMORY_PRESSURE),
            "panel {module:?}"
        );
    }
    let visible_mem = settings_with(&["mem"], &[]);
    assert!(
        !first_tick(&visible_mem, None).contains(SourceSet::MEMORY_PRESSURE),
        "a visible memory indicator needs the usage only"
    );
    assert!(!sources_for_indicator("mem", false).contains(SourceSet::MEMORY_PRESSURE));
}

#[test]
fn cpu_cores_is_not_requested_by_other_panels_or_by_a_visible_cpu_indicator() {
    let hidden = settings_with(&[], &[]);
    for module in ALL_MODULES
        .into_iter()
        .filter(|module| *module != Module::Cpu)
    {
        assert!(
            !first_tick(&hidden, Some(module)).contains(SourceSet::CPU_CORES),
            "panel {module:?}"
        );
    }
    let visible_cpu = settings_with(&["cpu"], &[]);
    assert!(
        !first_tick(&visible_cpu, None).contains(SourceSet::CPU_CORES),
        "a visible cpu indicator needs the totals only"
    );
    assert!(!sources_for_indicator("cpu", false).contains(SourceSet::CPU_CORES));
}

#[test]
fn the_tmp_indicator_alone_requests_the_thermal_source_only() {
    // The memory temperature and the power belong to the Temperature panel, not to the visible Tmp indicator.
    let visible = settings_with(&["tmp"], &[]);
    assert_eq!(first_tick(&visible, None), SourceSet::THERMAL);
    assert_eq!(sources_for_indicator("tmp", false), SourceSet::THERMAL);
}

#[test]
fn the_gpu_panel_skips_energy_and_the_temperature_panel_requests_the_memory_temperature() {
    // The GPU panel reads its power from GPU_DETAIL, so it adds no ENERGY. The Temperature panel adds the memory
    // temperature (MEM_TEMP). Neither comes from the visible indicators alone.
    let hidden = settings_with(&[], &[]);
    let mut planner = Planner::new();
    let gpu = planner.plan(&hidden, Some(Module::Gpu), 0);
    assert!(!gpu.contains(SourceSet::ENERGY), "GPU panel");
    assert!(!gpu.contains(SourceSet::MEM_TEMP), "GPU panel");
    let temperature = planner.plan(&hidden, Some(Module::Tmp), 1_000);
    assert!(
        temperature.contains(SourceSet::MEM_TEMP),
        "Temperature panel"
    );
    let visible = settings_with(&["gtp", "cpu", "tmp"], &[]);
    let plan = first_tick(&visible, None);
    assert!(!plan.contains(SourceSet::ENERGY), "visible indicators");
    assert!(!plan.contains(SourceSet::MEM_TEMP), "visible indicators");
}
