//! Smoke tests of the macOS sampler (T126, phase M1).
//!
//! The tests read the real sources of the machine they run on, so they check the shape and the
//! invariants of the results rather than exact values. A source may be unavailable on a virtual
//! machine, so each value source is accepted as a value or as one of the reasons that its source
//! documents. No test asserts a hardware number, and no test needs the network: the latency tests use
//! no target or an invalid one. The tests that sample take the same lock, so the reads of one test
//! never slow the timing of another.

#![cfg(target_os = "macos")]

use std::fmt::Debug;
use std::sync::{Mutex, MutexGuard, PoisonError};
use std::thread::sleep;
use std::time::{Duration, Instant};

use vitalis_sensors::macos::MacSampler;
use vitalis_sensors::{
    NetLink, Reason, Sample, Sampled, Sampler, SourceSet, WifiBand, WifiStandard,
};

/// Gap between two samples, so that the rate sources (CPU, network and disk I/O) have an interval.
const INTERVAL: Duration = Duration::from_millis(300);

/// Budget of the second call of a per-tick source.
const SECOND_CALL_BUDGET: Duration = Duration::from_millis(50);

/// The per-tick sources, each with its name for the messages.
const PER_TICK: [(&str, SourceSet); 5] = [
    ("CPU", SourceSet::CPU),
    ("MEMORY", SourceSet::MEMORY),
    ("NETWORK", SourceSet::NETWORK),
    ("DISK_IO", SourceSet::DISK_IO),
    ("DISK_SPACE", SourceSet::DISK_SPACE),
];

/// Every source that reads a value on a call, the panel sources included. The optional reading (latency)
/// and the sources that macOS does not provide (frame rate and the per-process network list) are left out.
const VALUE_SOURCES: SourceSet = SourceSet::CPU
    .union(SourceSet::CPU_DETAIL)
    .union(SourceSet::CPU_CORES)
    .union(SourceSet::CPU_MODEL)
    .union(SourceSet::UPTIME)
    .union(SourceSet::MEMORY)
    .union(SourceSet::MEMORY_INFO)
    .union(SourceSet::MEMORY_PRESSURE)
    .union(SourceSet::DISK_SPACE)
    .union(SourceSet::DISK_IO)
    .union(SourceSet::DISK_HEALTH)
    .union(SourceSet::NETWORK)
    .union(SourceSet::NET_LINK)
    .union(SourceSet::GPU)
    .union(SourceSet::GPU_VRAM)
    .union(SourceSet::GPU_TEMP)
    .union(SourceSet::GPU_DETAIL)
    .union(SourceSet::THERMAL)
    .union(SourceSet::PROCESSES);

/// The reasons that a source documents on macOS.
const NO_SENSOR: &[Reason] = &[Reason::NoSensor];
const NO_HARDWARE: &[Reason] = &[Reason::NoHardware];
const NETWORK_REASONS: &[Reason] = &[Reason::NoSensor, Reason::NoHardware];
/// A source that cannot fail: only a value is accepted.
const NO_REASON: &[Reason] = &[];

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
            "disk_health",
            sample.disk_health.is_some(),
            wants(wanted, &[SourceSet::DISK_HEALTH]),
        ),
        (
            "network",
            sample.network.is_some(),
            wants(wanted, &[SourceSet::NETWORK]),
        ),
        (
            "net_link",
            sample.net_link.is_some(),
            wants(wanted, &[SourceSet::NET_LINK]),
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
            "memory_pressure",
            sample.memory_pressure.is_some(),
            wants(wanted, &[SourceSet::MEMORY_PRESSURE]),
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
            "energy",
            sample.energy.is_some(),
            wants(wanted, &[SourceSet::ENERGY]),
        ),
        (
            "disk_temp_c",
            sample.disk_temp_c.is_some(),
            wants(wanted, &[SourceSet::DISK_TEMP]),
        ),
        (
            "wifi_temp_c",
            sample.wifi_temp_c.is_some(),
            wants(wanted, &[SourceSet::WIFI_TEMP]),
        ),
        (
            "memory_temp_c",
            sample.memory_temp_c.is_some(),
            wants(wanted, &[SourceSet::MEM_TEMP]),
        ),
    ];
    for (field, present, requested) in fields {
        assert_eq!(
            present, requested,
            "field `{field}`: present = {present}, requested = {requested}"
        );
    }
}

/// Asserts that a requested field holds a value, or one of the `allowed` reasons of its source.
/// An empty `allowed` list means that only a value is accepted.
fn assert_value_or<T: Debug>(name: &str, field: &Option<Sampled<T>>, allowed: &[Reason]) {
    match field {
        Some(Ok(_)) => {}
        Some(Err(reason)) => assert!(
            allowed.contains(reason),
            "{name}: unexpected reason {reason:?}, allowed {allowed:?}"
        ),
        None => panic!("{name}: not returned although it was requested"),
    }
}

/// Asserts the reading of the one source of `source` in `sample`: a value, or its allowed reason.
fn assert_reading(sample: &Sample, source: SourceSet) {
    match source {
        SourceSet::CPU => assert_value_or("cpu", &sample.cpu, NO_SENSOR),
        SourceSet::MEMORY => assert_value_or("memory", &sample.memory, NO_SENSOR),
        SourceSet::NETWORK => assert_value_or("network", &sample.network, NETWORK_REASONS),
        SourceSet::DISK_IO | SourceSet::DISK_SPACE => {
            assert_value_or("disk", &sample.disk, NO_SENSOR);
        }
        other => panic!("no per-tick source has the flag {other:?}"),
    }
}

#[test]
fn probe_reports_the_sources_of_this_machine() {
    let _serial = serial();
    let mut sampler = MacSampler::new();
    let probe = sampler.probe();

    assert!(
        matches!(probe.cpu, Ok(()) | Err(Reason::NoSensor)),
        "cpu: {:?}",
        probe.cpu
    );
    assert!(
        matches!(probe.memory, Ok(()) | Err(Reason::NoSensor)),
        "memory: {:?}",
        probe.memory
    );
    assert!(
        matches!(probe.disk, Ok(()) | Err(Reason::NoSensor)),
        "disk: {:?}",
        probe.disk
    );
    assert!(
        matches!(
            probe.network,
            Ok(()) | Err(Reason::NoSensor | Reason::NoHardware)
        ),
        "network: {:?}",
        probe.network
    );
    assert!(
        matches!(probe.gpu, Ok(()) | Err(Reason::NoHardware)),
        "gpu: {:?}",
        probe.gpu
    );
    assert!(
        matches!(probe.thermal, Ok(()) | Err(Reason::NoSensor)),
        "thermal: {:?}",
        probe.thermal
    );
    // The process list has no probe and a failed query gives an empty list, so the source is always there.
    assert_eq!(probe.processes, Ok(()), "processes");

    // The GPU status follows the GPU list: a GPU is listed exactly when the status is Ok.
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

    // A new sampler targets the gateway, which is a valid target, so the latency status is Ok. Nothing is
    // sent by the probe call itself.
    assert_eq!(probe.latency, Ok(()), "latency");
    // macOS has no frame-rate source and no per-process network list.
    assert_eq!(probe.fps, Err(Reason::UnsupportedOs), "fps");
    assert_eq!(
        probe.frame_rate_permission,
        Err(Reason::UnsupportedOs),
        "frame-rate permission"
    );
}

#[test]
fn sample_returns_a_value_or_a_reason_for_every_requested_source() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();
    let sample = sampler.sample(VALUE_SOURCES, SourceSet::empty(), now_ms(start));

    assert_shape(&sample, VALUE_SOURCES);
    assert_value_or("cpu", &sample.cpu, NO_SENSOR);
    assert_value_or("cpu_cores", &sample.cpu_cores, NO_SENSOR);
    assert_value_or("cpu_model", &sample.cpu_model, NO_SENSOR);
    assert_value_or("uptime_seconds", &sample.uptime_seconds, NO_SENSOR);
    assert_value_or("memory", &sample.memory, NO_SENSOR);
    assert_value_or("memory_info", &sample.memory_info, NO_SENSOR);
    assert_value_or("memory_pressure", &sample.memory_pressure, NO_SENSOR);
    assert_value_or("disk", &sample.disk, NO_SENSOR);
    assert_value_or("disk_health", &sample.disk_health, NO_SENSOR);
    assert_value_or("network", &sample.network, NETWORK_REASONS);
    assert_value_or("net_link", &sample.net_link, NO_SENSOR);
    assert_value_or("gpu", &sample.gpu, NO_HARDWARE);
    assert_value_or("thermal", &sample.thermal, NO_SENSOR);
    assert_value_or("processes", &sample.processes, NO_REASON);
}

#[test]
fn sources_that_were_not_requested_are_not_read() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();

    // A tick that wants no source makes no reading and returns the empty sample.
    let nothing = sampler.sample(SourceSet::empty(), SourceSet::empty(), now_ms(start));
    assert_eq!(nothing, Sample::default(), "an empty request reads nothing");

    let cpu_and_memory = SourceSet::CPU.union(SourceSet::MEMORY);
    let some = sampler.sample(cpu_and_memory, SourceSet::empty(), now_ms(start));
    assert_shape(&some, cpu_and_memory);
    assert_reading(&some, SourceSet::CPU);
    assert_reading(&some, SourceSet::MEMORY);

    let thermal = sampler.sample(SourceSet::THERMAL, SourceSet::empty(), now_ms(start));
    assert_shape(&thermal, SourceSet::THERMAL);
    assert_value_or("thermal", &thermal.thermal, NO_SENSOR);
}

/// Each per-tick source is read twice, one interval apart. Every source is timed on its own call, and its
/// second call completes in under 50 ms and returns a value or its allowed reason.
#[test]
fn second_call_of_each_per_tick_source_is_under_50_ms() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();

    for (name, source) in PER_TICK {
        let first = sampler.sample(source, SourceSet::empty(), now_ms(start));
        assert_shape(&first, source);
        assert_reading(&first, source);
        sleep(INTERVAL);

        let began = Instant::now();
        let second = sampler.sample(source, SourceSet::empty(), now_ms(start));
        let elapsed = began.elapsed();

        assert_shape(&second, source);
        assert_reading(&second, source);
        assert!(
            elapsed < SECOND_CALL_BUDGET,
            "{name}: the second call took {elapsed:?}, budget {SECOND_CALL_BUDGET:?}"
        );
    }
}

/// The link of the active interface: requested gives a value or `NoSensor`, the second call is under 50 ms,
/// and the fields are consistent with the kind of the link. A tick without the source gives `None`.
#[test]
fn net_link_is_read_only_on_request_and_is_consistent() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();

    let first = sampler.sample(SourceSet::NET_LINK, SourceSet::empty(), now_ms(start));
    assert_shape(&first, SourceSet::NET_LINK);
    assert_value_or("net_link", &first.net_link, NO_SENSOR);
    sleep(INTERVAL);

    let began = Instant::now();
    let second = sampler.sample(SourceSet::NET_LINK, SourceSet::empty(), now_ms(start));
    let elapsed = began.elapsed();
    assert_shape(&second, SourceSet::NET_LINK);
    assert_value_or("net_link", &second.net_link, NO_SENSOR);
    assert!(
        elapsed < SECOND_CALL_BUDGET,
        "NET_LINK: the second call took {elapsed:?}, budget {SECOND_CALL_BUDGET:?}"
    );

    if let Some(Ok(link)) = second.net_link {
        match link {
            NetLink::Ethernet { speed_bps } => {
                assert_ne!(speed_bps, Some(0), "an unknown speed is None, never 0");
            }
            NetLink::Wifi {
                standard,
                band,
                channel,
            } => {
                assert_ne!(channel, Some(0), "no channel is None, never 0");
                if band.is_none() {
                    assert_ne!(standard, Some(WifiStandard::Wifi6E));
                }
                if standard == Some(WifiStandard::Wifi6E) {
                    assert_eq!(band, Some(WifiBand::Ghz6));
                }
            }
            NetLink::None => {}
        }
    }

    let off = sampler.sample(SourceSet::CPU, SourceSet::empty(), now_ms(start));
    assert!(off.net_link.is_none(), "not requested gives no reading");
    assert_shape(&off, SourceSet::CPU);
}

/// The counters of the per-tick sources never decrease between two samples: the CPU ticks, the interface
/// bytes and the disk bytes. A counter is compared only when both readings are values, and an interface or a
/// disk is compared only when it is listed in both readings.
#[test]
fn counters_never_decrease_between_two_samples() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();
    let wanted = SourceSet::CPU
        .union(SourceSet::NETWORK)
        .union(SourceSet::DISK_IO);

    let first = sampler.sample(wanted, SourceSet::empty(), now_ms(start));
    assert_shape(&first, wanted);
    sleep(INTERVAL);
    let second = sampler.sample(wanted, SourceSet::empty(), now_ms(start));
    assert_shape(&second, wanted);

    for source in [SourceSet::CPU, SourceSet::NETWORK, SourceSet::DISK_IO] {
        assert_reading(&first, source);
        assert_reading(&second, source);
    }

    if let (Some(Ok(before)), Some(Ok(after))) = (&first.cpu, &second.cpu) {
        assert!(
            after.idle_ticks >= before.idle_ticks,
            "idle ticks went from {} to {}",
            before.idle_ticks,
            after.idle_ticks
        );
        assert!(
            after.kernel_ticks >= before.kernel_ticks,
            "kernel ticks went from {} to {}",
            before.kernel_ticks,
            after.kernel_ticks
        );
        assert!(
            after.user_ticks >= before.user_ticks,
            "user ticks went from {} to {}",
            before.user_ticks,
            after.user_ticks
        );
    }

    if let (Some(Ok(before)), Some(Ok(after))) = (&first.network, &second.network) {
        for old in &before.interfaces {
            if let Some(new) = after.interfaces.iter().find(|item| item.id == old.id) {
                assert!(
                    new.rx_bytes >= old.rx_bytes,
                    "interface {}: received bytes went from {} to {}",
                    old.id,
                    old.rx_bytes,
                    new.rx_bytes
                );
                assert!(
                    new.tx_bytes >= old.tx_bytes,
                    "interface {}: sent bytes went from {} to {}",
                    old.id,
                    old.tx_bytes,
                    new.tx_bytes
                );
            }
        }
    }

    if let (Some(Ok(before)), Some(Ok(after))) = (&first.disk, &second.disk) {
        for old in &before.io {
            if let Some(new) = after
                .io
                .iter()
                .find(|item| item.physical_disk == old.physical_disk)
            {
                assert!(
                    new.read_bytes >= old.read_bytes,
                    "disk {}: read bytes went from {} to {}",
                    old.physical_disk,
                    old.read_bytes,
                    new.read_bytes
                );
                assert!(
                    new.write_bytes >= old.write_bytes,
                    "disk {}: write bytes went from {} to {}",
                    old.physical_disk,
                    old.write_bytes,
                    new.write_bytes
                );
            }
        }
    }
}

#[test]
fn frame_rate_reports_unsupported_os() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();
    // The frame-rate switch on changes nothing: macOS has no frame-rate source.
    sampler.set_fps_enabled(true);

    let sample = sampler.sample(SourceSet::FPS, SourceSet::empty(), now_ms(start));
    assert_shape(&sample, SourceSet::FPS);
    assert_eq!(sample.fps, Some(Err(Reason::UnsupportedOs)), "fps");
}

/// The per-process network list is a gap on its first reading, then a list (private NetworkStatistics, ADR 0007)
/// or `UnsupportedOs` when the framework is not available. It is absent from a tick that does not ask for it.
#[test]
fn network_processes_are_a_list_or_unsupported_os() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();

    let first = sampler.sample(SourceSet::NET_PROCESSES, SourceSet::empty(), now_ms(start));
    assert_shape(&first, SourceSet::NET_PROCESSES);
    match first.net_processes {
        Some(Ok(rows)) => assert!(rows.is_empty(), "the first reading is a gap"),
        Some(Err(reason)) => {
            assert_eq!(reason, Reason::UnsupportedOs, "net processes");
            return;
        }
        None => panic!("net_processes was requested"),
    }
    let second = sampler.sample(
        SourceSet::NET_PROCESSES,
        SourceSet::empty(),
        now_ms(start) + 1_000,
    );
    assert_shape(&second, SourceSet::NET_PROCESSES);
    assert!(matches!(second.net_processes, Some(Ok(_))), "{second:?}");

    let idle = sampler.sample(SourceSet::CPU, SourceSet::empty(), now_ms(start) + 2_000);
    assert_eq!(idle.net_processes, None);
}

/// A latency target that is not valid (an empty host, which is what a cleared setting gives) gets
/// `NotConfigured` on every request, and the status says so. No probe is started for it, and the test
/// sends nothing. A new sampler targets the gateway instead, so this empty target is the "no target"
/// case that the test covers. The probe is internal, so the test checks the readings and the stored
/// target rather than whether a thread runs.
#[test]
fn latency_with_an_empty_target_is_not_configured() {
    let _serial = serial();
    let start = Instant::now();
    let mut sampler = MacSampler::new();
    sampler.set_latency_target("");
    assert_eq!(
        sampler.latency_target(),
        Some(""),
        "the empty target is stored"
    );

    let sample = sampler.sample(SourceSet::LATENCY, SourceSet::empty(), now_ms(start));
    assert_shape(&sample, SourceSet::LATENCY);
    assert_eq!(sample.latency, Some(Err(Reason::NotConfigured)), "latency");

    let again = sampler.sample(SourceSet::LATENCY, SourceSet::empty(), now_ms(start));
    assert_eq!(
        again.latency,
        Some(Err(Reason::NotConfigured)),
        "latency again"
    );
    assert_eq!(
        sampler.probe().latency,
        Err(Reason::NotConfigured),
        "the probe status"
    );
}

/// The energy, the disk temperature and the memory temperature are read only while their flag is requested,
/// and each is a plausible value or `NoSensor`.
#[test]
fn energy_and_the_panel_temperatures_are_plausible_or_unavailable() {
    let _serial = serial();
    let mut sampler = MacSampler::new();
    let wanted = SourceSet::ENERGY
        .union(SourceSet::DISK_TEMP)
        .union(SourceSet::MEM_TEMP)
        .union(SourceSet::WIFI_TEMP);
    let start = Instant::now();
    let first = sampler.sample(wanted, SourceSet::empty(), now_ms(start));
    assert_shape(&first, wanted);
    sleep(INTERVAL);
    let sample = sampler.sample(wanted, SourceSet::empty(), now_ms(start));
    assert_shape(&sample, wanted);
    match &sample.energy {
        Some(Ok(reading)) => {
            for component in &reading.components {
                assert!(
                    component.watts.is_finite() && (0.0..=500.0).contains(&component.watts),
                    "{component:?}"
                );
            }
            if let Some(system) = reading.system_w {
                assert!(system > 0.0 && system <= 1_000.0, "{system}");
            }
        }
        other => assert_eq!(other, &Some(Err(Reason::NoSensor))),
    }
    match sample.disk_temp_c {
        Some(Ok(celsius)) => assert!((20.0..=125.0).contains(&celsius), "{celsius}"),
        other => assert_eq!(other, Some(Err(Reason::NoSensor))),
    }
    match sample.memory_temp_c {
        Some(Ok(celsius)) => assert!((10.0..=125.0).contains(&celsius), "{celsius}"),
        other => assert_eq!(other, Some(Err(Reason::NoSensor))),
    }
    match sample.wifi_temp_c {
        Some(Ok(celsius)) => assert!((0.0..=150.0).contains(&celsius), "{celsius}"),
        other => assert_eq!(other, Some(Err(Reason::NoSensor))),
    }
    let quiet = sampler.sample(SourceSet::CPU, SourceSet::empty(), now_ms(start));
    assert_shape(&quiet, SourceSet::CPU);
}
