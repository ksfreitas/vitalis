//! Planner matrix tests (T028): which sources a tick requests for visible and hidden indicators, for
//! the open panel, for the optional readings and for disk space. Each test names the rule it checks.
//! They use only the public API.

use vitalis_core::catalog::{default_indicator_ids, Module};
use vitalis_core::planner::{sources_for_indicator, Planner};
use vitalis_core::settings::{DiskSetting, IndicatorSetting, Settings};
use vitalis_sensors::SourceSet;

/// Every module, in catalog order.
const ALL_MODULES: [Module; 7] = [
    Module::Cpu,
    Module::Gpu,
    Module::Mem,
    Module::Disk,
    Module::Net,
    Module::Tmp,
    Module::Bat,
];

/// Every panel choice: no panel, then each module.
const PANELS: [Option<Module>; 8] = [
    None,
    Some(Module::Cpu),
    Some(Module::Gpu),
    Some(Module::Mem),
    Some(Module::Disk),
    Some(Module::Net),
    Some(Module::Tmp),
    Some(Module::Bat),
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
        "bat" => SourceSet::BATTERY,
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
            SourceSet::PROCESSES,
            SourceSet::THERMAL,
        ]),
        Module::Gpu => set(&[
            SourceSet::GPU,
            SourceSet::GPU_VRAM,
            SourceSet::GPU_TEMP,
            SourceSet::GPU_DETAIL,
            SourceSet::PROCESSES,
        ]),
        Module::Mem => set(&[SourceSet::MEMORY, SourceSet::PROCESSES]),
        Module::Disk => set(&[
            SourceSet::DISK_SPACE,
            SourceSet::DISK_IO,
            SourceSet::PROCESSES,
        ]),
        Module::Net => SourceSet::NETWORK,
        Module::Tmp => SourceSet::THERMAL,
        Module::Bat => SourceSet::BATTERY,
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
            SourceSet::PROCESSES,
            SourceSet::THERMAL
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
            SourceSet::PROCESSES,
            SourceSet::THERMAL
        ])
    );
    assert_eq!(
        sources_for_indicator("disk:0", false),
        set(&[SourceSet::DISK_SPACE, SourceSet::DISK_IO])
    );
    assert_eq!(
        sources_for_indicator("net.up", true),
        SourceSet::NETWORK,
        "network has no process list"
    );
    // `weather` was removed from the catalog, so it is an unknown id that needs no source.
    for unknown in ["", "sensors", "disk:8", "disk:", "CPU", "weather"] {
        assert_eq!(
            sources_for_indicator(unknown, true),
            SourceSet::empty(),
            "unknown {unknown:?}"
        );
    }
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
            SourceSet::PROCESSES
        ]),
        "opening the panel requests disk space at once"
    );
    assert_eq!(
        planner.plan(&hidden, Some(Module::Disk), 2_000),
        set(&[SourceSet::DISK_IO, SourceSet::PROCESSES]),
        "the open panel does not repeat disk space within a minute"
    );
    assert!(planner.plan(&hidden, None, 3_000).is_empty());
    assert_eq!(
        planner.plan(&hidden, Some(Module::Disk), 4_000),
        set(&[
            SourceSet::DISK_SPACE,
            SourceSet::DISK_IO,
            SourceSet::PROCESSES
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
    // 10 indicators visible in every combination, 8 panel choices and the 2 optional readings on
    // or off: 2^10 x 8 x 2^2 settings. A plan may ask only for what the enabled things need, and a
    // fresh planner on its first tick asks for all of it.
    let ids = default_indicator_ids();
    assert_eq!(ids.len(), 10);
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
