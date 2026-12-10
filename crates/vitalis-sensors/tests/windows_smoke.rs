//! Smoke tests of the Windows sampler (T063, phase W1).
//!
//! The tests read the real sources of the machine they run on, so they check the shape and the
//! invariants of the results rather than exact values. The tests that sample take the same lock, so
//! the reads of one test never slow the timing of another.

#![cfg(windows)]

use std::sync::{Mutex, MutexGuard, PoisonError};
use std::thread::sleep;
use std::time::{Duration, Instant};

use vitalis_sensors::windows::WindowsSampler;
use vitalis_sensors::{CoreClass, NetLink, Reason, Sample, Sampler, SourceSet};
use windows_sys::Win32::System::Threading::{GetActiveProcessorCount, ALL_PROCESSOR_GROUPS};

/// Gap between two samples, so that the rate sources (CPU, GPU, processes) have an interval.
const INTERVAL: Duration = Duration::from_millis(300);

/// Budget of a second sample in a release build (architecture Decision 4: one tick per interval).
const RELEASE_BUDGET_MS: f64 = 50.0;
/// Budget of a second sample in a debug build, which runs much slower than a release build.
const DEBUG_BUDGET_MS: f64 = 250.0;

/// Every source that reads a value. The optional readings (latency and frame rate) are left out.
const VALUE_SOURCES: SourceSet = SourceSet::CPU
    .union(SourceSet::CPU_DETAIL)
    .union(SourceSet::MEMORY)
    .union(SourceSet::DISK_SPACE)
    .union(SourceSet::DISK_IO)
    .union(SourceSet::NETWORK)
    .union(SourceSet::GPU)
    .union(SourceSet::GPU_DETAIL)
    .union(SourceSet::THERMAL)
    .union(SourceSet::PROCESSES);

/// Serialises the tests of this file.
static SERIAL: Mutex<()> = Mutex::new(());

fn serial() -> MutexGuard<'static, ()> {
    SERIAL.lock().unwrap_or_else(PoisonError::into_inner)
}

/// Milliseconds since `start`, as the shell's monotonic clock would report them.
fn now_ms(start: Instant) -> u64 {
    u64::try_from(start.elapsed().as_millis()).unwrap_or(u64::MAX)
}

/// True when `wanted` asks for any of `flags`.
fn wants(wanted: SourceSet, flags: &[SourceSet]) -> bool {
    flags.iter().any(|&flag| wanted.contains(flag))
}

/// Asserts that each `Sample` field is `Some` exactly when a source that fills it was requested.
/// The pairs are the ones documented on `Sample`: CPU and CPU_DETAIL fill `cpu`, and so on.
fn assert_shape(sample: &Sample, wanted: SourceSet) {
    let fields = [
        (
            "cpu",
            sample.cpu.is_some(),
            wants(wanted, &[SourceSet::CPU, SourceSet::CPU_DETAIL]),
        ),
        (
            "memory",
            sample.memory.is_some(),
            wants(wanted, &[SourceSet::MEMORY]),
        ),
        (
            "disk",
            sample.disk.is_some(),
            wants(wanted, &[SourceSet::DISK_SPACE, SourceSet::DISK_IO]),
        ),
        (
            "network",
            sample.network.is_some(),
            wants(wanted, &[SourceSet::NETWORK]),
        ),
        (
            "gpu",
            sample.gpu.is_some(),
            wants(
                wanted,
                &[
                    SourceSet::GPU,
                    SourceSet::GPU_DETAIL,
                    SourceSet::GPU_VRAM,
                    SourceSet::GPU_TEMP,
                ],
            ),
        ),
        (
            "thermal",
            sample.thermal.is_some(),
            wants(wanted, &[SourceSet::THERMAL]),
        ),
        (
            "processes",
            sample.processes.is_some(),
            wants(wanted, &[SourceSet::PROCESSES]),
        ),
        (
            "latency",
            sample.latency.is_some(),
            wants(wanted, &[SourceSet::LATENCY]),
        ),
        (
            "fps",
            sample.fps.is_some(),
            wants(wanted, &[SourceSet::FPS]),
        ),
        (
            "cpu_cores",
            sample.cpu_cores.is_some(),
            wants(wanted, &[SourceSet::CPU_CORES]),
        ),
        (
            "cpu_model",
            sample.cpu_model.is_some(),
            wants(wanted, &[SourceSet::CPU_MODEL]),
        ),
        (
            "memory_info",
            sample.memory_info.is_some(),
            wants(wanted, &[SourceSet::MEMORY_INFO]),
        ),
        (
            "net_processes",
            sample.net_processes.is_some(),
            wants(wanted, &[SourceSet::NET_PROCESSES]),
        ),
        (
            "uptime_seconds",
            sample.uptime_seconds.is_some(),
            wants(wanted, &[SourceSet::UPTIME]),
        ),
        (
            "net_link",
            sample.net_link.is_some(),
            wants(wanted, &[SourceSet::NET_LINK]),
        ),
    ];
    for (field, present, requested) in fields {
        assert_eq!(
            present, requested,
            "field `{field}`: present = {present}, requested = {requested}"
        );
    }
}

#[test]
fn probe_reports_the_sources_of_this_machine() {
    let _serial = serial();
    let mut sampler = WindowsSampler::new();
    let probe = sampler.probe();

    assert_eq!(probe.cpu, Ok(()), "cpu");
    assert_eq!(probe.memory, Ok(()), "memory");
    assert_eq!(probe.disk, Ok(()), "disk");
    assert_eq!(probe.network, Ok(()), "network");
    assert_eq!(probe.processes, Ok(()), "processes");
    // The default target is the gateway, which needs no lookup, so latency is available.
    assert_eq!(probe.latency, Ok(()), "latency");

    // A GPU is hardware. A machine without one reports NoHardware and an empty list; any number of GPUs
    // is valid, and each one needs its own slot.
    assert!(
        matches!(probe.gpu, Ok(()) | Err(Reason::NoHardware)),
        "gpu: {:?}",
        probe.gpu
    );
    assert_eq!(
        probe.gpu.is_ok(),
        !probe.gpus.is_empty(),
        "the GPU status follows the GPU list"
    );
    let mut slots: Vec<u8> = probe.gpus.iter().map(|gpu| gpu.slot).collect();
    let count = slots.len();
    slots.sort_unstable();
    slots.dedup();
    assert_eq!(slots.len(), count, "GPU slots must be distinct");
    assert!(!probe.volumes.is_empty(), "at least one volume is expected");

    // Thermal may be unavailable; the reason is what the settings show.
    assert!(
        matches!(
            probe.thermal,
            Ok(()) | Err(Reason::NoSensor | Reason::NoHardware)
        ),
        "thermal: {:?}",
        probe.thermal
    );

    // Frame rate needs the Performance Log Users group; without it the reason must say so.
    if let Err(reason) = probe.frame_rate_permission {
        assert_eq!(reason, Reason::NeedsPerfLogUsers, "frame-rate permission");
        assert_eq!(probe.fps, Err(reason), "fps follows the permission");
    }
}

#[test]
fn sample_returns_a_value_or_a_reason_for_every_requested_source() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let sample = sampler.sample(VALUE_SOURCES, SourceSet::empty(), now_ms(start));

    assert_shape(&sample, VALUE_SOURCES);
    // The sources that the probe reports as available must read a value here.
    assert!(matches!(sample.cpu, Some(Ok(_))), "cpu: {:?}", sample.cpu);
    assert!(
        matches!(sample.memory, Some(Ok(_))),
        "memory: {:?}",
        sample.memory
    );
    assert!(
        matches!(sample.disk, Some(Ok(_))),
        "disk: {:?}",
        sample.disk
    );
    assert!(
        matches!(sample.network, Some(Ok(_))),
        "network: {:?}",
        sample.network
    );
    // A GPU is hardware: a machine without one reads NoHardware.
    assert!(
        matches!(sample.gpu, Some(Ok(_)) | Some(Err(Reason::NoHardware))),
        "gpu: {:?}",
        sample.gpu
    );
    assert!(
        matches!(sample.processes, Some(Ok(_))),
        "processes: {:?}",
        sample.processes
    );
    // Thermal may be absent, and then the reason is NoSensor or NoHardware.
    assert!(
        matches!(
            sample.thermal,
            Some(Ok(_)) | Some(Err(Reason::NoSensor | Reason::NoHardware))
        ),
        "thermal: {:?}",
        sample.thermal
    );
}

#[test]
fn sources_that_were_not_requested_are_not_read() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();

    let nothing = sampler.sample(SourceSet::empty(), SourceSet::empty(), now_ms(start));
    assert_eq!(nothing, Sample::default(), "an empty request reads nothing");

    let cpu_and_memory = SourceSet::CPU.union(SourceSet::MEMORY);
    let some = sampler.sample(cpu_and_memory, SourceSet::empty(), now_ms(start));
    assert_shape(&some, cpu_and_memory);
    assert!(some.cpu.is_some() && some.memory.is_some());

    let thermal = sampler.sample(SourceSet::THERMAL, SourceSet::empty(), now_ms(start));
    assert_shape(&thermal, SourceSet::THERMAL);
}

#[test]
fn latency_reports_a_reason_for_an_invalid_host() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    sampler.set_latency_target("bad host");
    let sample = sampler.sample(SourceSet::LATENCY, SourceSet::empty(), now_ms(start));

    assert_shape(&sample, SourceSet::LATENCY);
    // An invalid host gives a reason code, not a number, and no echo is sent to it.
    assert_eq!(sample.latency, Some(Err(Reason::NotConfigured)), "latency");
}

#[test]
#[ignore = "sends a real ICMP echo to 127.0.0.1 and needs ICMP replies; run with --ignored"]
fn latency_to_localhost_reports_a_number() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    sampler.set_latency_target("127.0.0.1");

    // The first echo is sent when the probe starts, and its reply shows on a later sample. Only
    // localhost is used, so the test needs no internet.
    let deadline = Instant::now() + Duration::from_secs(5);
    let mut reading = None;
    while reading.is_none() && Instant::now() < deadline {
        let sample = sampler.sample(SourceSet::LATENCY, SourceSet::empty(), now_ms(start));
        assert_shape(&sample, SourceSet::LATENCY);
        match sample.latency {
            Some(Ok(value)) => reading = Some(value.ms),
            _ => sleep(Duration::from_millis(50)),
        }
    }
    let ms = reading.expect("the loopback echo was answered within 5 s");
    assert!(
        ms.is_finite() && (0.0..1_000.0).contains(&ms),
        "loopback took {ms} ms"
    );
}

#[test]
fn frame_rate_reports_the_permission_reason_and_starts_nothing_while_off() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let probe = sampler.probe();
    // The probe reports the frame-rate status as the permission (contracts.md, needs_perf_log_users).
    assert_eq!(
        probe.fps, probe.frame_rate_permission,
        "fps follows the permission"
    );

    // The switch is off, so no ETW session is started. Without the permission the reason is
    // needs_perf_log_users; with it, the reading is not configured. A foreground game with no
    // permission problem reads 0 fps, which is a value and not a reason.
    let sample = sampler.sample(SourceSet::FPS, SourceSet::empty(), now_ms(start));
    assert_shape(&sample, SourceSet::FPS);
    let expected = match probe.frame_rate_permission {
        Ok(()) => Reason::NotConfigured,
        Err(reason) => reason,
    };
    assert_eq!(sample.fps, Some(Err(expected)), "fps reason");
}

/// Times the second sample of every value source. The time depends on the machine and its load, so the
/// test prints it against the budget and asserts only the shape of the result.
#[test]
fn second_sample_of_every_value_source_is_timed() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let _first = sampler.sample(VALUE_SOURCES, SourceSet::empty(), now_ms(start));
    sleep(INTERVAL);

    let began = Instant::now();
    let second = sampler.sample(VALUE_SOURCES, SourceSet::empty(), now_ms(start));
    let elapsed_ms = began.elapsed().as_secs_f64() * 1000.0;

    assert_shape(&second, VALUE_SOURCES);
    let debug = cfg!(debug_assertions);
    let budget_ms = if debug {
        DEBUG_BUDGET_MS
    } else {
        RELEASE_BUDGET_MS
    };
    println!("second sample: {elapsed_ms:.2} ms (budget {budget_ms} ms, debug build: {debug})");
}

#[test]
fn processes_with_gpu_detail_return_the_top_list() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let wanted = SourceSet::PROCESSES
        .union(SourceSet::GPU)
        .union(SourceSet::GPU_DETAIL);
    let _first = sampler.sample(wanted, SourceSet::empty(), now_ms(start));
    sleep(INTERVAL);
    let second = sampler.sample(wanted, SourceSet::empty(), now_ms(start));

    assert_shape(&second, wanted);
    // Without a GPU the process list still comes back; only the GPU share is absent.
    assert!(
        matches!(second.gpu, Some(Ok(_)) | Some(Err(Reason::NoHardware))),
        "gpu: {:?}",
        second.gpu
    );
    let Some(Ok(processes)) = &second.processes else {
        panic!("processes: {:?}", second.processes);
    };
    assert!(
        !processes.top.is_empty() && processes.top.len() <= 16,
        "top list has {} entries",
        processes.top.len()
    );
    assert!(
        processes.top.iter().any(|process| process.memory_bytes > 0),
        "no process reports memory"
    );
    for process in &processes.top {
        assert!(
            process.cpu_pct.is_finite() && process.cpu_pct >= 0.0,
            "{}: cpu {}",
            process.name,
            process.cpu_pct
        );
        assert!(
            process.io_bytes_per_s.is_finite() && process.io_bytes_per_s >= 0.0,
            "{}: io {}",
            process.name,
            process.io_bytes_per_s
        );
        if let Some(gpu) = process.gpu_pct {
            assert!(gpu.is_finite() && gpu >= 0.0, "{}: gpu {gpu}", process.name);
        }
    }
}

#[test]
fn processes_without_the_gpu_report_no_gpu_share() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let _first = sampler.sample(SourceSet::PROCESSES, SourceSet::empty(), now_ms(start));
    sleep(INTERVAL);
    let second = sampler.sample(SourceSet::PROCESSES, SourceSet::empty(), now_ms(start));

    assert_shape(&second, SourceSet::PROCESSES);
    let Some(Ok(processes)) = &second.processes else {
        panic!("processes: {:?}", second.processes);
    };
    assert!(
        processes
            .top
            .iter()
            .all(|process| process.gpu_pct.is_none() && process.gpu_slot.is_none()),
        "a GPU share was read without the GPU being wanted"
    );
}

#[test]
fn thermal_and_processes_are_released_when_not_wanted_and_sample_again() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let busy = SourceSet::CPU
        .union(SourceSet::THERMAL)
        .union(SourceSet::PROCESSES);
    let _first = sampler.sample(busy, SourceSet::empty(), now_ms(start));
    sleep(INTERVAL);

    // Neither thermal nor processes is wanted: both must come back as None.
    let idle = sampler.sample(SourceSet::CPU, SourceSet::empty(), now_ms(start));
    assert_shape(&idle, SourceSet::CPU);

    sleep(INTERVAL);
    let again = sampler.sample(busy, SourceSet::empty(), now_ms(start));
    assert_shape(&again, busy);
    assert!(
        matches!(
            again.thermal,
            Some(Ok(_)) | Some(Err(Reason::NoSensor | Reason::NoHardware))
        ),
        "thermal after release: {:?}",
        again.thermal
    );
    let Some(Ok(processes)) = &again.processes else {
        panic!("processes after release: {:?}", again.processes);
    };
    // The process buffer and history were released, so this call starts from no history: every
    // CPU and I/O rate reads 0, as the first call after a release does (processes.rs).
    assert!(
        processes
            .top
            .iter()
            .all(|process| process.cpu_pct == 0.0 && process.io_bytes_per_s == 0.0),
        "process rates survived the release"
    );
}

#[test]
fn latency_target_and_frame_rate_switch_are_stored() {
    let mut sampler = WindowsSampler::new();
    assert_eq!(sampler.latency_target(), None);
    assert!(!sampler.fps_enabled());

    sampler.set_latency_target("gateway");
    sampler.set_fps_enabled(true);
    assert_eq!(sampler.latency_target(), Some("gateway"));
    assert!(sampler.fps_enabled());

    sampler.set_fps_enabled(false);
    assert!(!sampler.fps_enabled());
}

/// CPU_MODEL reads the processor name of this machine from the registry, normalized. The name is read by
/// the first request only, so a second request gives the same name. The name is printed.
#[test]
fn cpu_model_reads_the_processor_name_once() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let first = sampler.sample(SourceSet::CPU_MODEL, SourceSet::empty(), now_ms(start));
    assert_shape(&first, SourceSet::CPU_MODEL);
    let Some(Ok(model)) = &first.cpu_model else {
        panic!("cpu_model: {:?}", first.cpu_model);
    };
    assert!(!model.is_empty(), "the processor name is not empty");
    assert!(
        !model.contains("(R)") && !model.contains("(TM)"),
        "trademark marks are removed: {model}"
    );

    let second = sampler.sample(SourceSet::CPU_MODEL, SourceSet::empty(), now_ms(start));
    assert_eq!(second.cpu_model, first.cpu_model, "the same name again");
    println!("cpu_model: {model:?}");
}

/// CPU_CORES gives one reading per logical processor on this machine. The first reading after the source
/// is requested is a gap (an empty list), so the test takes a second reading 200 ms later. The class
/// counts and the first usages are printed, not asserted.
#[test]
fn cpu_cores_reads_one_ring_per_logical_processor() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let first = sampler.sample(SourceSet::CPU_CORES, SourceSet::empty(), now_ms(start));
    assert_shape(&first, SourceSet::CPU_CORES);
    assert_eq!(
        first.cpu_cores,
        Some(Ok(Vec::new())),
        "the first reading is a gap"
    );

    sleep(Duration::from_millis(200));
    let second = sampler.sample(SourceSet::CPU_CORES, SourceSet::empty(), now_ms(start));
    assert_shape(&second, SourceSet::CPU_CORES);
    let Some(Ok(cores)) = &second.cpu_cores else {
        panic!("cpu_cores: {:?}", second.cpu_cores);
    };

    // SAFETY: GetActiveProcessorCount takes a group number and no pointers.
    let active = unsafe { GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) } as usize;
    assert_eq!(cores.len(), active, "one ring per logical processor");
    for (index, core) in cores.iter().enumerate() {
        assert!(
            (0.0..=100.0).contains(&core.usage_percent),
            "processor {index}: usage {}",
            core.usage_percent
        );
    }
    let performance = cores
        .iter()
        .filter(|core| core.class == CoreClass::Performance)
        .count();
    assert!(performance >= 1, "at least one performance processor");

    println!(
        "cpu_cores: {} logical processors, {} performance, {} efficiency",
        cores.len(),
        performance,
        cores.len() - performance
    );
    let usages: Vec<String> = cores
        .iter()
        .take(8)
        .map(|core| format!("{:.1}", core.usage_percent))
        .collect();
    println!("cpu_cores: first usages {}", usages.join(", "));
}

/// MEMORY_INFO reads the installed memory modules of this machine from SMBIOS, once. The values are printed,
/// not asserted. An available reading must report at least one module and some installed bytes.
#[test]
fn memory_info_reads_the_installed_modules_once() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let first = sampler.sample(SourceSet::MEMORY_INFO, SourceSet::empty(), now_ms(start));
    assert_eq!(first.memory, None, "only MEMORY_INFO is read");
    assert!(first.memory_info.is_some(), "memory_info was requested");

    let second = sampler.sample(SourceSet::MEMORY_INFO, SourceSet::empty(), now_ms(start));
    assert_eq!(
        second.memory_info, first.memory_info,
        "the table is kept, not read again"
    );

    match &first.memory_info {
        Some(Ok(info)) => {
            let gib = info.installed_bytes as f64 / (1u64 << 30) as f64;
            println!(
                "memory_info: {} modules, {gib:.1} GiB installed, kind {:?}, speed {:?} MT/s",
                info.module_count, info.kind, info.speed_mts
            );
            assert!(
                info.installed_bytes > 0,
                "installed_bytes is {}",
                info.installed_bytes
            );
            assert!(info.module_count > 0, "module_count is 0");
        }
        other => println!("memory_info: unavailable: {other:?}"),
    }
}

/// UPTIME reads the seconds since the system started (panel only). The read is one call and keeps nothing,
/// so the test asks for UPTIME alone, checks the shape and requires a positive value.
#[test]
fn uptime_reads_the_seconds_since_the_system_started() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let sample = sampler.sample(SourceSet::UPTIME, SourceSet::empty(), now_ms(start));

    assert_shape(&sample, SourceSet::UPTIME);
    let Some(Ok(seconds)) = sample.uptime_seconds else {
        panic!("uptime_seconds: {:?}", sample.uptime_seconds);
    };
    assert!(seconds > 0, "uptime is {seconds} s");
    println!("uptime: {seconds} s");
}

/// NET_LINK reads the link of the active interface (panel only): the speed of an Ethernet interface, or the Wi-Fi
/// standard, band and channel of a Wi-Fi one. A machine may have either, both or neither, so every `Ok` variant
/// passes. `Err(NoSensor)` passes too: it is the documented reason when the WLAN service cannot be opened. The
/// test starts no Wi-Fi scan, and the reading is printed.
#[test]
fn net_link_reads_the_link_of_the_active_interface() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = WindowsSampler::new();
    let sample = sampler.sample(SourceSet::NET_LINK, SourceSet::empty(), now_ms(start));

    assert_shape(&sample, SourceSet::NET_LINK);
    let Some(reading) = &sample.net_link else {
        panic!("net_link was requested");
    };
    match reading {
        Ok(link) => {
            println!("net_link: {link:?}");
            if let NetLink::Ethernet {
                speed_bps: Some(speed),
            } = link
            {
                assert!(
                    *speed > 0 && *speed != u64::MAX,
                    "link speed {speed} is not a value"
                );
            }
            if let NetLink::Wifi {
                channel: Some(channel),
                ..
            } = link
            {
                assert!(*channel > 0, "channel {channel} is not a number");
            }
        }
        Err(reason) => {
            assert_eq!(*reason, Reason::NoSensor, "net_link reason");
            println!("net_link: unavailable: {reason:?}");
        }
    }
}
