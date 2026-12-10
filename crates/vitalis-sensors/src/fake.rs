//! Fake samplers that return scripted readings for tests and the core.
//!
//! [`FakeSampler`] is deterministic. Each source has a script of entries, and one entry is consumed
//! per tick in which that source is requested; when a script runs out, its last entry repeats. A
//! source that is not requested is `None` in the result and its script does not advance.

use crate::{
    ConnectionKind, CoreReadings, CpuReading, DiskHealth, DiskReading, DiskTemp, EnergyReading,
    FanReading, FpsReading, GpuInfo, GpuReading, InterfaceCounters, LatencyReading, MemoryInfo,
    MemoryPressure, MemoryReading, NetLink, NetProcessRow, NetworkReading, ProbeResult,
    ProcessReading, Reason, Sample, Sampled, Sampler, SensorStatuses, SourceSet, ThermalReading,
    VolumeInfo, ZoneKind,
};

/// What a source reports when nothing was scripted for it. A test that forgets a script sees this
/// error rather than zero values.
const UNSCRIPTED: Reason = Reason::NoSensor;

/// The entries of one source, consumed one per requested tick.
#[derive(Debug)]
struct Script<T> {
    entries: Vec<Sampled<T>>,
    cursor: usize,
}

impl<T> Default for Script<T> {
    fn default() -> Self {
        Script {
            entries: Vec::new(),
            cursor: 0,
        }
    }
}

impl<T: Clone> Script<T> {
    /// Replaces the entries and restarts from the first one.
    fn replace(&mut self, entries: Vec<Sampled<T>>) {
        self.entries = entries;
        self.cursor = 0;
    }

    /// Returns the next entry, repeating the last one once the script is exhausted. Returns `None`
    /// when nothing was scripted.
    fn next_entry(&mut self) -> Option<Sampled<T>> {
        let last = self.entries.len().checked_sub(1)?;
        let entry = self.entries[self.cursor.min(last)].clone();
        self.cursor = self.cursor.saturating_add(1);
        Some(entry)
    }

    /// The next entry, or the unscripted error when nothing was scripted.
    fn next_or_unscripted(&mut self) -> Sampled<T> {
        self.next_entry().unwrap_or(Err(UNSCRIPTED))
    }
}

/// A scripted [`Sampler`].
///
/// Build it with the `script_*` methods, change the devices with the `add_*` and `remove_*` methods
/// between ticks, and check what the core asked for with [`FakeSampler::requests`]. The `script_*`
/// methods replace the script of their source. The scripted reading is returned whole, so a test
/// scripts the fields it expects; the only exception is the network reading, which drops the
/// interfaces removed with [`FakeSampler::remove_interface`].
#[derive(Debug, Default)]
pub struct FakeSampler {
    probe: ProbeResult,
    cpu: Script<CpuReading>,
    cpu_cores: Script<CoreReadings>,
    cpu_model: Script<String>,
    memory: Script<MemoryReading>,
    memory_info: Script<MemoryInfo>,
    memory_pressure: Script<MemoryPressure>,
    disk: Script<DiskReading>,
    network: Script<NetworkReading>,
    gpu: Script<GpuReading>,
    thermal: Script<ThermalReading>,
    processes: Script<ProcessReading>,
    net_processes: Script<Vec<NetProcessRow>>,
    uptime: Script<u64>,
    net_link: Script<NetLink>,
    fans: Script<Vec<FanReading>>,
    disk_health: Script<Vec<DiskHealth>>,
    energy: Script<EnergyReading>,
    disk_temp: Script<f32>,
    memory_temp: Script<f32>,
    wifi_temp: Script<f32>,
    latency: Script<LatencyReading>,
    fps: Script<FpsReading>,
    /// Zone kinds set with `script_zone_kinds`, applied to every scripted thermal reading. `None` until set.
    zone_kinds: Option<Vec<ZoneKind>>,
    /// Processor temperature set with `script_cpu_c`, applied to every scripted thermal reading. `None` until set.
    cpu_c: Option<Option<f32>>,
    /// Per-class clocks set with `script_cpu_class_frequency`, applied to every scripted successful CPU reading of a
    /// call that requests `CPU_DETAIL`. `None` until set.
    class_frequency_mhz: Option<Vec<(u8, f32)>>,
    /// Physical disk temperatures returned on every requested `DISK_TEMP` tick.
    disk_temps: Vec<DiskTemp>,
    /// Interfaces removed with `remove_interface` and not yet added back.
    removed_interfaces: Vec<u64>,
    /// Set by `add_interface` and `remove_interface`; reported on the next network reading.
    interface_changed: bool,
    requests: Vec<SourceSet>,
    /// The `keep` set of each `sample` call, in call order. It is recorded only; the fake releases nothing.
    keeps: Vec<SourceSet>,
    latency_target: Option<String>,
    fps_enabled: bool,
    /// Number of `suspend_optional` calls received.
    suspend_calls: usize,
    /// The last row count received with `set_process_rows`. `None` until it is set.
    process_rows: Option<usize>,
}

impl FakeSampler {
    /// A fake with every source available, no devices and no scripts. A requested source without a
    /// script reports `Reason::NoSensor`.
    pub fn new() -> Self {
        Self::default()
    }

    /// Replaces what `probe` reports.
    pub fn set_probe(&mut self, probe: ProbeResult) -> &mut Self {
        self.probe = probe;
        self
    }

    /// Scripts the CPU readings, one entry per requested tick.
    pub fn script_cpu(&mut self, entries: Vec<Sampled<CpuReading>>) -> &mut Self {
        self.cpu.replace(entries);
        self
    }

    /// Scripts the per-class clocks, `(class id, MHz)` pairs as `CpuReading::class_frequency_mhz` documents them.
    /// They replace the value of every scripted successful CPU reading of a call that requests `CPU_DETAIL`, as the
    /// real samplers read the clocks only for the detail. A non-empty list also sets `frequency_mhz` to the mean of
    /// the classes and `max_frequency_mhz` to their highest clock, unless the reading has its own, because the list is
    /// empty whenever `frequency_mhz` is `None`. Without this call each reading keeps its own value, which is empty by
    /// default.
    pub fn script_cpu_class_frequency(&mut self, classes: Vec<(u8, f32)>) -> &mut Self {
        self.class_frequency_mhz = Some(classes);
        self
    }

    /// Scripts the per-logical-processor readings of `CPU_CORES`, one entry per requested tick.
    pub fn script_cpu_cores(&mut self, entries: Vec<Sampled<CoreReadings>>) -> &mut Self {
        self.cpu_cores.replace(entries);
        self
    }

    /// Scripts the processor model of `CPU_MODEL`, one entry per requested tick. `Err` is an unreadable name
    /// and `Ok("")` an empty one.
    pub fn script_cpu_model(&mut self, entries: Vec<Sampled<String>>) -> &mut Self {
        self.cpu_model.replace(entries);
        self
    }

    /// Scripts the memory readings, one entry per requested tick.
    pub fn script_memory(&mut self, entries: Vec<Sampled<MemoryReading>>) -> &mut Self {
        self.memory.replace(entries);
        self
    }

    /// Scripts the installed-memory summary of `MEMORY_INFO`, one entry per requested tick.
    pub fn script_memory_info(&mut self, entries: Vec<Sampled<MemoryInfo>>) -> &mut Self {
        self.memory_info.replace(entries);
        self
    }

    /// Scripts the memory pressure of `MEMORY_PRESSURE`, one entry per requested tick.
    pub fn script_memory_pressure(&mut self, entries: Vec<Sampled<MemoryPressure>>) -> &mut Self {
        self.memory_pressure.replace(entries);
        self
    }

    /// Scripts the disk readings, one entry per requested tick.
    pub fn script_disk(&mut self, entries: Vec<Sampled<DiskReading>>) -> &mut Self {
        self.disk.replace(entries);
        self
    }

    /// Scripts the network readings, one entry per requested tick.
    pub fn script_network(&mut self, entries: Vec<Sampled<NetworkReading>>) -> &mut Self {
        self.network.replace(entries);
        self
    }

    /// Scripts the GPU readings, one entry per tick in which any GPU flag is requested.
    pub fn script_gpu(&mut self, entries: Vec<Sampled<GpuReading>>) -> &mut Self {
        self.gpu.replace(entries);
        self
    }

    /// Scripts the thermal readings, one entry per requested tick.
    pub fn script_thermal(&mut self, entries: Vec<Sampled<ThermalReading>>) -> &mut Self {
        self.thermal.replace(entries);
        self
    }

    /// Scripts the zone kinds of the thermal readings. They are applied to every scripted `ThermalReading` that
    /// `THERMAL` returns, so the call may come before or after `script_thermal`.
    pub fn script_zone_kinds(&mut self, kinds: Vec<ZoneKind>) -> &mut Self {
        self.zone_kinds = Some(kinds);
        self
    }

    /// Scripts the processor temperature of the thermal readings. It is applied to every scripted `ThermalReading`
    /// that `THERMAL` returns, and `None` scripts a reading without a processor temperature.
    pub fn script_cpu_c(&mut self, cpu_c: Option<f32>) -> &mut Self {
        self.cpu_c = Some(cpu_c);
        self
    }

    /// Scripts the sensor statuses that `probe` reports, in its `sensors` field.
    pub fn script_sensor_statuses(&mut self, statuses: SensorStatuses) -> &mut Self {
        self.probe.sensors = statuses;
        self
    }

    /// Scripts the process readings, one entry per requested tick.
    pub fn script_processes(&mut self, entries: Vec<Sampled<ProcessReading>>) -> &mut Self {
        self.processes.replace(entries);
        self
    }

    /// Scripts the per-process network lists (`NET_PROCESSES`), one entry per requested tick. `Err` is a reason, such
    /// as `NeedsElevation`, and `Ok(vec![])` is a gap.
    pub fn script_net_processes(&mut self, entries: Vec<Sampled<Vec<NetProcessRow>>>) -> &mut Self {
        self.net_processes.replace(entries);
        self
    }

    /// Scripts the system uptime of `UPTIME` in seconds, one entry per requested tick.
    pub fn script_uptime(&mut self, entries: Vec<Sampled<u64>>) -> &mut Self {
        self.uptime.replace(entries);
        self
    }

    /// Scripts the link of the active network interface (`NET_LINK`), one entry per requested tick.
    pub fn script_net_link(&mut self, entries: Vec<Sampled<NetLink>>) -> &mut Self {
        self.net_link.replace(entries);
        self
    }

    /// Scripts the disk health of `DISK_HEALTH`, one entry per requested tick. `Ok(vec![])` is a machine whose
    /// disks report no health.
    pub fn script_disk_health(&mut self, entries: Vec<Sampled<Vec<DiskHealth>>>) -> &mut Self {
        self.disk_health.replace(entries);
        self
    }

    /// Scripts the fans of `FANS`, one entry per requested tick. `Ok(vec![])` is a machine without fans.
    pub fn script_fans(&mut self, entries: Vec<Sampled<Vec<FanReading>>>) -> &mut Self {
        self.fans.replace(entries);
        self
    }

    /// Scripts the energy readings of `ENERGY`, one entry per requested tick.
    pub fn script_energy(&mut self, entries: Vec<Sampled<EnergyReading>>) -> &mut Self {
        self.energy.replace(entries);
        self
    }

    /// Scripts the internal disk temperature of `DISK_TEMP`, in Celsius, one entry per requested tick.
    pub fn script_disk_temp(&mut self, entries: Vec<Sampled<f32>>) -> &mut Self {
        self.disk_temp.replace(entries);
        self
    }

    /// Scripts the temperature of every physical disk for `DISK_TEMP`. The same list is returned on every requested tick.
    pub fn script_disk_temps(&mut self, temps: Vec<DiskTemp>) -> &mut Self {
        self.disk_temps = temps;
        self
    }

    /// Scripts the memory temperature of `MEM_TEMP`, in Celsius, one entry per requested tick.
    pub fn script_memory_temp(&mut self, entries: Vec<Sampled<f32>>) -> &mut Self {
        self.memory_temp.replace(entries);
        self
    }

    /// Scripts the Wi-Fi module temperature of `WIFI_TEMP`, in Celsius, one entry per requested tick.
    pub fn script_wifi_temp(&mut self, entries: Vec<Sampled<f32>>) -> &mut Self {
        self.wifi_temp.replace(entries);
        self
    }

    /// Scripts the latency readings, one entry per requested tick.
    pub fn script_latency(&mut self, entries: Vec<Sampled<LatencyReading>>) -> &mut Self {
        self.latency.replace(entries);
        self
    }

    /// Scripts the frame-rate readings, one entry per requested tick.
    pub fn script_fps(&mut self, entries: Vec<Sampled<FpsReading>>) -> &mut Self {
        self.fps.replace(entries);
        self
    }

    /// Scripts the network counters of one interface, one `(rx_bytes, tx_bytes)` pair per requested
    /// tick. This replaces the network script with that single interface. The values may decrease;
    /// that models a counter reset or a wrap, which the core must never turn into a negative rate.
    pub fn script_network_counters(
        &mut self,
        interface: u64,
        counters: &[(u64, u64)],
    ) -> &mut Self {
        let entries: Vec<Sampled<NetworkReading>> = counters
            .iter()
            .map(|&(rx_bytes, tx_bytes)| {
                Ok(NetworkReading {
                    interfaces: vec![InterfaceCounters {
                        id: interface,
                        rx_bytes,
                        tx_bytes,
                    }],
                    connection: ConnectionKind::Ethernet,
                    connected: true,
                    interface_changed: false,
                })
            })
            .collect();
        self.script_network(entries)
    }

    /// Adds a GPU to the probe, replacing any GPU in the same slot. The GPU readings still come from
    /// `script_gpu`.
    pub fn add_gpu(&mut self, gpu: GpuInfo) -> &mut Self {
        self.probe.gpus.retain(|existing| existing.slot != gpu.slot);
        self.probe.gpus.push(gpu);
        self.probe.gpus.sort_by_key(|existing| existing.slot);
        self
    }

    /// Removes the GPU in `slot` from the probe.
    pub fn remove_gpu(&mut self, slot: u8) -> &mut Self {
        self.probe.gpus.retain(|existing| existing.slot != slot);
        self
    }

    /// Adds a volume to the probe, replacing any volume with the same id. The disk readings still
    /// come from `script_disk`.
    pub fn add_volume(&mut self, volume: VolumeInfo) -> &mut Self {
        self.probe
            .volumes
            .retain(|existing| existing.id != volume.id);
        self.probe.volumes.push(volume);
        self
    }

    /// Removes the volume with `id` from the probe.
    pub fn remove_volume(&mut self, id: &str) -> &mut Self {
        self.probe.volumes.retain(|existing| existing.id != id);
        self
    }

    /// Reports an interface arrival. The next network reading has `interface_changed` set, and the
    /// interface's counters are reported again if it had been removed.
    pub fn add_interface(&mut self, id: u64) -> &mut Self {
        self.removed_interfaces.retain(|removed| *removed != id);
        self.interface_changed = true;
        self
    }

    /// Reports an interface removal. The next network reading has `interface_changed` set, and the
    /// interface is left out of the network readings until it is added back.
    pub fn remove_interface(&mut self, id: u64) -> &mut Self {
        if !self.removed_interfaces.contains(&id) {
            self.removed_interfaces.push(id);
        }
        self.interface_changed = true;
        self
    }

    /// Every `read` set that `sample` received, in call order.
    pub fn requests(&self) -> &[SourceSet] {
        &self.requests
    }

    /// Every `keep` set that `sample` received, in call order.
    pub fn keeps(&self) -> &[SourceSet] {
        &self.keeps
    }

    /// The last host set with `set_latency_target`, if any.
    pub fn latency_target(&self) -> Option<&str> {
        self.latency_target.as_deref()
    }

    /// The last value set with `set_fps_enabled`. `false` until it is set.
    pub fn fps_enabled(&self) -> bool {
        self.fps_enabled
    }

    /// How many times `suspend_optional` was called.
    pub fn suspend_calls(&self) -> usize {
        self.suspend_calls
    }

    /// The last value set with `set_process_rows`. `None` until it is set.
    pub fn process_rows(&self) -> Option<usize> {
        self.process_rows
    }

    /// Takes the next network reading. Removed interfaces are dropped, and a pending interface change
    /// is reported once, on the first reading that is returned.
    fn next_network(&mut self) -> Sampled<NetworkReading> {
        let mut reading = self.network.next_or_unscripted();
        if let Ok(network) = &mut reading {
            let removed = &self.removed_interfaces;
            network
                .interfaces
                .retain(|interface| !removed.contains(&interface.id));
            network.interface_changed |= self.interface_changed;
            self.interface_changed = false;
        }
        reading
    }

    /// Takes the next thermal reading. The zone kinds and the processor temperature replace the scripted ones
    /// when they were scripted.
    fn next_thermal(&mut self) -> Sampled<ThermalReading> {
        let mut reading = self.thermal.next_or_unscripted();
        if let Ok(thermal) = &mut reading {
            if let Some(kinds) = &self.zone_kinds {
                thermal.zone_kinds = kinds.clone();
            }
            if let Some(cpu_c) = self.cpu_c {
                thermal.cpu_c = cpu_c;
            }
        }
        reading
    }
}

/// Puts scripted class clocks into a CPU reading and keeps the invariant of `CpuReading::class_frequency_mhz`: a
/// non-empty list comes with `frequency_mhz` (the mean of the classes) and `max_frequency_mhz` (the highest class),
/// each left alone when the reading already has one.
fn apply_class_frequency(cpu: &mut CpuReading, classes: &[(u8, f32)]) {
    cpu.class_frequency_mhz = classes.to_vec();
    if classes.is_empty() {
        return;
    }
    let mean = classes.iter().map(|(_, mhz)| *mhz).sum::<f32>() / classes.len() as f32;
    let highest = classes.iter().map(|(_, mhz)| *mhz).fold(f32::MIN, f32::max);
    cpu.frequency_mhz.get_or_insert(mean);
    cpu.max_frequency_mhz.get_or_insert(highest);
}

impl Sampler for FakeSampler {
    fn probe(&mut self) -> ProbeResult {
        self.probe.clone()
    }

    fn sample(&mut self, wanted: SourceSet, keep: SourceSet, _now_mono_ms: u64) -> Sample {
        self.requests.push(wanted);
        self.keeps.push(keep);
        let mut sample = Sample::default();
        if wanted.contains(SourceSet::CPU) || wanted.contains(SourceSet::CPU_DETAIL) {
            let mut reading = self.cpu.next_or_unscripted();
            if wanted.contains(SourceSet::CPU_DETAIL) {
                if let (Ok(cpu), Some(classes)) = (&mut reading, &self.class_frequency_mhz) {
                    apply_class_frequency(cpu, classes);
                }
            }
            sample.cpu = Some(reading);
        }
        if wanted.contains(SourceSet::CPU_CORES) {
            sample.cpu_cores = Some(self.cpu_cores.next_or_unscripted());
        }
        if wanted.contains(SourceSet::CPU_MODEL) {
            sample.cpu_model = Some(self.cpu_model.next_or_unscripted());
        }
        if wanted.contains(SourceSet::MEMORY) {
            sample.memory = Some(self.memory.next_or_unscripted());
        }
        if wanted.contains(SourceSet::MEMORY_INFO) {
            sample.memory_info = Some(self.memory_info.next_or_unscripted());
        }
        if wanted.contains(SourceSet::MEMORY_PRESSURE) {
            sample.memory_pressure = Some(self.memory_pressure.next_or_unscripted());
        }
        if wanted.contains(SourceSet::DISK_SPACE) || wanted.contains(SourceSet::DISK_IO) {
            sample.disk = Some(self.disk.next_or_unscripted());
        }
        if wanted.contains(SourceSet::NETWORK) {
            sample.network = Some(self.next_network());
        }
        // Any GPU flag fills the one gpu reading, and the script advances once per such tick.
        if wanted.contains(SourceSet::GPU)
            || wanted.contains(SourceSet::GPU_VRAM)
            || wanted.contains(SourceSet::GPU_TEMP)
            || wanted.contains(SourceSet::GPU_DETAIL)
        {
            sample.gpu = Some(self.gpu.next_or_unscripted());
        }
        if wanted.contains(SourceSet::THERMAL) {
            sample.thermal = Some(self.next_thermal());
        }
        if wanted.contains(SourceSet::PROCESSES) {
            sample.processes = Some(self.processes.next_or_unscripted());
        }
        if wanted.contains(SourceSet::NET_PROCESSES) {
            sample.net_processes = Some(self.net_processes.next_or_unscripted());
        }
        if wanted.contains(SourceSet::UPTIME) {
            sample.uptime_seconds = Some(self.uptime.next_or_unscripted());
        }
        if wanted.contains(SourceSet::NET_LINK) {
            sample.net_link = Some(self.net_link.next_or_unscripted());
        }
        if wanted.contains(SourceSet::FANS) {
            sample.fans = Some(self.fans.next_or_unscripted());
        }
        if wanted.contains(SourceSet::DISK_HEALTH) {
            sample.disk_health = Some(self.disk_health.next_or_unscripted());
        }
        if wanted.contains(SourceSet::ENERGY) {
            sample.energy = Some(self.energy.next_or_unscripted());
        }
        if wanted.contains(SourceSet::DISK_TEMP) {
            sample.disk_temp_c = Some(self.disk_temp.next_or_unscripted());
            sample.disk_temps = self.disk_temps.clone();
        }
        if wanted.contains(SourceSet::MEM_TEMP) {
            sample.memory_temp_c = Some(self.memory_temp.next_or_unscripted());
        }
        if wanted.contains(SourceSet::WIFI_TEMP) {
            sample.wifi_temp_c = Some(self.wifi_temp.next_or_unscripted());
        }
        if wanted.contains(SourceSet::LATENCY) {
            sample.latency = Some(self.latency.next_or_unscripted());
        }
        if wanted.contains(SourceSet::FPS) {
            sample.fps = Some(self.fps.next_or_unscripted());
        }
        sample
    }

    fn set_latency_target(&mut self, target: &str) {
        self.latency_target = Some(target.to_owned());
    }

    fn set_fps_enabled(&mut self, enabled: bool) {
        self.fps_enabled = enabled;
    }

    fn set_process_rows(&mut self, rows: usize) {
        self.process_rows = Some(rows);
    }

    fn suspend_optional(&mut self) {
        self.suspend_calls += 1;
    }
}

/// Cumulative counter values that grow by `step` per tick and wrap around `u64::MAX`. Start near
/// `u64::MAX` to exercise a wrap.
pub fn counter_series(start: u64, step: u64, count: usize) -> Vec<u64> {
    (0..count)
        .map(|tick| start.wrapping_add(step.wrapping_mul(tick as u64)))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{CoreClass, CoreReading, CoreTimes, DiskIoCounters, GpuKind, SensorStatus};

    fn cpu(idle: u64) -> CpuReading {
        CpuReading {
            idle_ticks: idle,
            kernel_ticks: idle + 10,
            user_ticks: 5,
            cores: Vec::new(),
            frequency_mhz: None,
            max_frequency_mhz: None,
            class_frequency_mhz: Vec::new(),
        }
    }

    fn gpu(slot: u8, name: &str) -> GpuInfo {
        GpuInfo {
            slot,
            name: name.to_owned(),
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

    fn volume(id: &str, mount: &str) -> VolumeInfo {
        VolumeInfo {
            id: id.to_owned(),
            mount: mount.to_owned(),
            name: "Data".to_owned(),
            system: false,
            connected: true,
            total_bytes: 1_000,
            free_bytes: Some(400),
            physical_disk: Some(0),
        }
    }

    fn interface(id: u64, rx_bytes: u64, tx_bytes: u64) -> InterfaceCounters {
        InterfaceCounters {
            id,
            rx_bytes,
            tx_bytes,
        }
    }

    fn network_of(sample: Sample) -> NetworkReading {
        sample
            .network
            .expect("network was requested")
            .expect("network was scripted")
    }

    fn interface_ids(network: &NetworkReading) -> Vec<u64> {
        network.interfaces.iter().map(|i| i.id).collect()
    }

    #[test]
    fn entries_are_consumed_per_requested_tick_and_the_last_one_repeats() {
        let mut fake = FakeSampler::new();
        fake.script_cpu(vec![Ok(cpu(1)), Err(Reason::NoHardware), Ok(cpu(3))]);

        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 0).cpu,
            Some(Ok(cpu(1)))
        );
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 1_000).cpu,
            Some(Err(Reason::NoHardware))
        );
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 2_000).cpu,
            Some(Ok(cpu(3)))
        );
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 3_000).cpu,
            Some(Ok(cpu(3)))
        );
    }

    #[test]
    fn unwanted_sources_are_none_and_their_scripts_do_not_advance() {
        let mut fake = FakeSampler::new();
        fake.script_cpu(vec![Ok(cpu(1)), Ok(cpu(2))]);

        let sample = fake.sample(SourceSet::MEMORY, SourceSet::empty(), 0);
        assert_eq!(sample.cpu, None);
        assert_eq!(sample.disk, None);

        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 0).cpu,
            Some(Ok(cpu(1)))
        );
    }

    #[test]
    fn wanted_source_without_a_script_reports_no_sensor() {
        let mut fake = FakeSampler::new();

        let sample = fake.sample(
            SourceSet::MEMORY.union(SourceSet::THERMAL),
            SourceSet::empty(),
            0,
        );

        assert_eq!(sample.memory, Some(Err(Reason::NoSensor)));
        assert_eq!(sample.thermal, Some(Err(Reason::NoSensor)));
        assert_eq!(sample.cpu, None);
    }

    #[test]
    fn requests_record_every_wanted_set_in_call_order() {
        let mut fake = FakeSampler::new();
        let panel = SourceSet::CPU
            .union(SourceSet::CPU_DETAIL)
            .union(SourceSet::PROCESSES);

        fake.sample(SourceSet::CPU, SourceSet::empty(), 0);
        fake.sample(SourceSet::empty(), SourceSet::empty(), 1_000);
        fake.sample(panel, SourceSet::empty(), 2_000);

        assert_eq!(
            fake.requests().to_vec(),
            vec![SourceSet::CPU, SourceSet::empty(), panel]
        );
    }

    #[test]
    fn read_and_keep_sets_are_recorded_in_call_order() {
        let mut fake = FakeSampler::new();
        let kept = SourceSet::CPU_DETAIL.union(SourceSet::CPU_CORES);

        fake.sample(SourceSet::CPU, kept, 0);
        fake.sample(SourceSet::empty(), SourceSet::empty(), 1_000);
        fake.sample(SourceSet::MEMORY, kept, 2_000);

        assert_eq!(
            fake.requests().to_vec(),
            vec![SourceSet::CPU, SourceSet::empty(), SourceSet::MEMORY]
        );
        assert_eq!(fake.keeps().to_vec(), vec![kept, SourceSet::empty(), kept]);
    }

    #[test]
    fn a_source_only_in_keep_is_not_read() {
        let mut fake = FakeSampler::new();
        fake.script_cpu(vec![Ok(cpu(1))]);

        let sample = fake.sample(SourceSet::MEMORY, SourceSet::CPU, 0);

        assert_eq!(sample.cpu, None);
    }

    #[test]
    fn detail_and_io_flags_fill_their_parent_fields() {
        let mut fake = FakeSampler::new();
        fake.script_cpu(vec![Ok(cpu(1))])
            .script_disk(vec![Ok(DiskReading {
                volumes: Vec::new(),
                io: vec![DiskIoCounters {
                    physical_disk: 0,
                    read_bytes: 1,
                    write_bytes: 2,
                }],
            })])
            .script_gpu(vec![Ok(GpuReading { gpus: Vec::new() })]);

        let cpu_detail = fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 0);
        assert!(cpu_detail.cpu.is_some());
        assert!(cpu_detail.gpu.is_none());

        let io = fake.sample(SourceSet::DISK_IO, SourceSet::empty(), 0);
        assert!(io.disk.is_some());
        assert!(io.cpu.is_none());

        let gpu_detail = fake.sample(SourceSet::GPU_DETAIL, SourceSet::empty(), 0);
        assert_eq!(gpu_detail.gpu, Some(Ok(GpuReading { gpus: Vec::new() })));
    }

    #[test]
    fn gpu_vram_alone_fills_the_gpu_reading() {
        let mut fake = FakeSampler::new();
        let reading = GpuReading {
            gpus: vec![gpu(0, "Discrete")],
        };
        fake.script_gpu(vec![Ok(reading.clone())]);

        let sample = fake.sample(SourceSet::GPU_VRAM, SourceSet::empty(), 0);

        assert_eq!(sample.gpu, Some(Ok(reading)));
    }

    #[test]
    fn gpu_temp_alone_fills_the_gpu_reading() {
        let mut fake = FakeSampler::new();
        let reading = GpuReading {
            gpus: vec![gpu(0, "Discrete")],
        };
        fake.script_gpu(vec![Ok(reading.clone())]);

        let sample = fake.sample(SourceSet::GPU_TEMP, SourceSet::empty(), 0);

        assert_eq!(sample.gpu, Some(Ok(reading)));
    }

    #[test]
    fn gpu_reading_is_none_when_no_gpu_flag_is_requested() {
        let mut fake = FakeSampler::new();
        fake.script_gpu(vec![Ok(GpuReading { gpus: Vec::new() })]);

        let sample = fake.sample(
            SourceSet::CPU.union(SourceSet::MEMORY),
            SourceSet::empty(),
            0,
        );

        assert_eq!(sample.gpu, None);
    }

    #[test]
    fn gpu_script_advances_once_per_tick_in_which_any_gpu_flag_is_wanted() {
        let mut fake = FakeSampler::new();
        let first = GpuReading {
            gpus: vec![gpu(0, "first")],
        };
        let second = GpuReading {
            gpus: vec![gpu(0, "second")],
        };
        let third = GpuReading {
            gpus: vec![gpu(0, "third")],
        };
        fake.script_gpu(vec![
            Ok(first.clone()),
            Ok(second.clone()),
            Ok(third.clone()),
        ]);

        assert_eq!(
            fake.sample(SourceSet::GPU_VRAM, SourceSet::empty(), 0).gpu,
            Some(Ok(first))
        );
        assert_eq!(
            fake.sample(SourceSet::GPU_TEMP, SourceSet::empty(), 1_000)
                .gpu,
            Some(Ok(second))
        );
        let vram_and_temp = SourceSet::GPU_VRAM.union(SourceSet::GPU_TEMP);
        assert_eq!(
            fake.sample(vram_and_temp, SourceSet::empty(), 2_000).gpu,
            Some(Ok(third.clone()))
        );
        assert_eq!(
            fake.sample(SourceSet::GPU, SourceSet::empty(), 3_000).gpu,
            Some(Ok(third))
        );
    }

    #[test]
    fn device_helpers_change_the_probe() {
        let mut fake = FakeSampler::new();
        assert_eq!(fake.probe(), ProbeResult::default());

        fake.add_gpu(gpu(1, "Discrete"))
            .add_gpu(gpu(0, "Integrated"));
        fake.add_volume(volume("vol-c", "C:\\"))
            .add_volume(volume("vol-d", "D:\\"));

        let probe = fake.probe();
        let slots: Vec<u8> = probe.gpus.iter().map(|g| g.slot).collect();
        assert_eq!(slots, vec![0, 1]);
        assert_eq!(probe.volumes.len(), 2);

        fake.remove_gpu(0).remove_volume("vol-d");

        let probe = fake.probe();
        let slots: Vec<u8> = probe.gpus.iter().map(|g| g.slot).collect();
        assert_eq!(slots, vec![1]);
        let ids: Vec<&str> = probe.volumes.iter().map(|v| v.id.as_str()).collect();
        assert_eq!(ids, vec!["vol-c"]);
    }

    #[test]
    fn adding_a_gpu_replaces_the_one_in_its_slot() {
        let mut fake = FakeSampler::new();
        fake.add_gpu(gpu(0, "old")).add_gpu(gpu(0, "new"));

        let probe = fake.probe();
        assert_eq!(probe.gpus.len(), 1);
        assert_eq!(probe.gpus[0].name, "new");
    }

    #[test]
    fn set_probe_replaces_every_status() {
        let mut fake = FakeSampler::new();
        let probe = ProbeResult {
            fps: Err(Reason::NeedsPerfLogUsers),
            frame_rate_permission: Err(Reason::NeedsPerfLogUsers),
            ..ProbeResult::default()
        };

        fake.set_probe(probe.clone());

        assert_eq!(fake.probe(), probe);
    }

    #[test]
    fn interface_changes_are_reported_once_and_removed_interfaces_are_left_out() {
        let mut fake = FakeSampler::new();
        fake.script_network(vec![Ok(NetworkReading {
            interfaces: vec![interface(1, 10, 20), interface(2, 30, 40)],
            connection: ConnectionKind::Wifi,
            connected: true,
            interface_changed: false,
        })]);

        let first = network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), 0));
        assert_eq!(interface_ids(&first), vec![1, 2]);
        assert!(!first.interface_changed);

        fake.remove_interface(2);
        let removed = network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), 1_000));
        assert_eq!(interface_ids(&removed), vec![1]);
        assert!(removed.interface_changed);

        let next = network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), 2_000));
        assert_eq!(interface_ids(&next), vec![1]);
        assert!(!next.interface_changed);

        fake.add_interface(2);
        let back = network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), 3_000));
        assert_eq!(interface_ids(&back), vec![1, 2]);
        assert!(back.interface_changed);
    }

    #[test]
    fn interface_change_waits_for_a_network_sample() {
        let mut fake = FakeSampler::new();
        fake.script_network(vec![Ok(NetworkReading {
            interfaces: vec![interface(1, 0, 0)],
            connection: ConnectionKind::Ethernet,
            connected: true,
            interface_changed: false,
        })]);

        fake.add_interface(1);
        fake.sample(SourceSet::CPU, SourceSet::empty(), 0);

        let reading = network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), 1_000));
        assert!(reading.interface_changed);
    }

    #[test]
    fn counter_series_wraps_at_u64_max() {
        assert_eq!(
            counter_series(u64::MAX - 100, 60, 4),
            vec![u64::MAX - 100, u64::MAX - 40, 19, 79]
        );
    }

    #[test]
    fn network_counters_that_wrap_are_passed_through_as_decreases() {
        let rx = counter_series(u64::MAX - 100, 60, 4);
        let tx = counter_series(0, 10, 4);
        let counters: Vec<(u64, u64)> = rx.iter().copied().zip(tx.iter().copied()).collect();
        let mut fake = FakeSampler::new();
        fake.script_network_counters(7, &counters);

        let values: Vec<(u64, u64)> = (0..4)
            .map(|tick| {
                let reading =
                    network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), tick * 1_000));
                assert_eq!(interface_ids(&reading), vec![7]);
                (
                    reading.interfaces[0].rx_bytes,
                    reading.interfaces[0].tx_bytes,
                )
            })
            .collect();

        assert_eq!(values, counters);
        assert!(values[2].0 < values[1].0, "the rx counter wrapped");
    }

    #[test]
    fn network_counter_reset_is_scripted_as_a_decrease() {
        let mut fake = FakeSampler::new();
        fake.script_network_counters(3, &[(1_000, 500), (2_000, 900), (50, 10)]);

        let rx: Vec<u64> = (0..3)
            .map(|tick| {
                let reading =
                    network_of(fake.sample(SourceSet::NETWORK, SourceSet::empty(), tick * 1_000));
                reading.interfaces[0].rx_bytes
            })
            .collect();

        assert_eq!(rx, vec![1_000, 2_000, 50]);
    }

    #[test]
    fn scripted_latency_and_fps_follow_their_flags() {
        let mut fake = FakeSampler::new();
        fake.script_latency(vec![Ok(LatencyReading { ms: 12.5 })])
            .script_fps(vec![Err(Reason::NeedsPerfLogUsers)]);

        let none = fake.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(none.latency, None);
        assert_eq!(none.fps, None);

        let both = fake.sample(
            SourceSet::LATENCY.union(SourceSet::FPS),
            SourceSet::empty(),
            1_000,
        );
        assert_eq!(both.latency, Some(Ok(LatencyReading { ms: 12.5 })));
        assert_eq!(both.fps, Some(Err(Reason::NeedsPerfLogUsers)));
    }

    #[test]
    fn latency_target_and_fps_setting_are_recorded() {
        let mut fake = FakeSampler::new();
        assert_eq!(fake.latency_target(), None);
        assert!(!fake.fps_enabled());

        fake.set_latency_target("gateway");
        fake.set_fps_enabled(true);
        assert_eq!(fake.latency_target(), Some("gateway"));
        assert!(fake.fps_enabled());

        fake.set_fps_enabled(false);
        assert!(!fake.fps_enabled());
    }

    #[test]
    fn scripted_core_times_pass_through_unchanged() {
        let mut fake = FakeSampler::new();
        let mut reading = cpu(7);
        reading.cores = vec![CoreTimes {
            idle_ticks: 3,
            busy_ticks: 4,
            efficiency_class: 1,
        }];
        fake.script_cpu(vec![Ok(reading.clone())]);

        assert_eq!(
            fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 0)
                .cpu,
            Some(Ok(reading))
        );
    }

    #[test]
    fn scripted_cpu_cores_follow_their_flag_and_advance_only_when_requested() {
        let mut fake = FakeSampler::new();
        let first = vec![CoreReading {
            usage_percent: 12.5,
            class: CoreClass::Performance,
        }];
        let second = vec![CoreReading {
            usage_percent: 80.0,
            class: CoreClass::Efficiency,
        }];
        fake.script_cpu_cores(vec![Ok(Vec::new()), Ok(first.clone()), Ok(second.clone())]);

        // CPU_DETAIL alone reads no per-processor usage, and the script does not advance.
        assert_eq!(
            fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 0)
                .cpu_cores,
            None
        );
        // The first reading after the flag is requested is a gap: an empty list.
        assert_eq!(
            fake.sample(SourceSet::CPU_CORES, SourceSet::empty(), 1_000)
                .cpu_cores,
            Some(Ok(Vec::new()))
        );
        let both = SourceSet::CPU_DETAIL.union(SourceSet::CPU_CORES);
        assert_eq!(
            fake.sample(both, SourceSet::empty(), 2_000).cpu_cores,
            Some(Ok(first))
        );
        assert_eq!(
            fake.sample(SourceSet::CPU_CORES, SourceSet::empty(), 3_000)
                .cpu_cores,
            Some(Ok(second.clone()))
        );
        assert_eq!(
            fake.sample(SourceSet::CPU_CORES, SourceSet::empty(), 4_000)
                .cpu_cores,
            Some(Ok(second)),
            "the last entry repeats"
        );
    }

    #[test]
    fn scripted_cpu_model_follows_its_flag() {
        let mut fake = FakeSampler::new();
        fake.script_cpu_model(vec![
            Ok("AMD Ryzen 7 9800X3D".to_owned()),
            Err(Reason::NoSensor),
        ]);
        assert_eq!(
            fake.sample(SourceSet::CPU_CORES, SourceSet::empty(), 0)
                .cpu_model,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::CPU_MODEL, SourceSet::empty(), 1_000)
                .cpu_model,
            Some(Ok("AMD Ryzen 7 9800X3D".to_owned()))
        );
        assert_eq!(
            fake.sample(SourceSet::CPU_MODEL, SourceSet::empty(), 2_000)
                .cpu_model,
            Some(Err(Reason::NoSensor)),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_uptime_follows_its_flag() {
        let mut fake = FakeSampler::new();
        fake.script_uptime(vec![Ok(90_061), Err(Reason::NoSensor)]);
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 0)
                .uptime_seconds,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::UPTIME, SourceSet::empty(), 1_000)
                .uptime_seconds,
            Some(Ok(90_061))
        );
        assert_eq!(
            fake.sample(SourceSet::UPTIME, SourceSet::empty(), 2_000)
                .uptime_seconds,
            Some(Err(Reason::NoSensor)),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_net_link_follows_its_flag() {
        let mut fake = FakeSampler::new();
        let ethernet = NetLink::Ethernet {
            speed_bps: Some(1_000_000_000),
        };
        fake.script_net_link(vec![Ok(ethernet), Ok(NetLink::None)]);
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 0).net_link,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::NET_LINK, SourceSet::empty(), 1_000)
                .net_link,
            Some(Ok(ethernet))
        );
        assert_eq!(
            fake.sample(SourceSet::NET_LINK, SourceSet::empty(), 2_000)
                .net_link,
            Some(Ok(NetLink::None)),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_fans_follow_their_flag() {
        let mut fake = FakeSampler::new();
        let fan = FanReading {
            name: None,
            rpm: 1350.0,
            min_rpm: Some(1350.0),
            max_rpm: Some(6250.0),
        };
        fake.script_fans(vec![Ok(vec![fan.clone()]), Ok(Vec::new())]);
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 0).fans,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::FANS, SourceSet::empty(), 1_000).fans,
            Some(Ok(vec![fan]))
        );
        assert_eq!(
            fake.sample(SourceSet::FANS, SourceSet::empty(), 2_000).fans,
            Some(Ok(Vec::new())),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_disk_health_follows_its_flag() {
        let mut fake = FakeSampler::new();
        let health = DiskHealth {
            physical_disk: 0,
            status: crate::DiskHealthStatus::Verified,
            pct_used: Some(3),
        };
        fake.script_disk_health(vec![Ok(vec![health]), Ok(Vec::new())]);
        assert_eq!(
            fake.sample(SourceSet::CPU, SourceSet::empty(), 0)
                .disk_health,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::DISK_HEALTH, SourceSet::empty(), 1_000)
                .disk_health,
            Some(Ok(vec![health]))
        );
        assert_eq!(
            fake.sample(SourceSet::DISK_HEALTH, SourceSet::empty(), 2_000)
                .disk_health,
            Some(Ok(Vec::new())),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_energy_and_temperatures_follow_their_flags() {
        use crate::PowerComponent;
        let mut fake = FakeSampler::new();
        let reading = EnergyReading {
            components: vec![PowerComponent {
                name: "CPU Energy".to_owned(),
                watts: 4.5,
            }],
            system_w: Some(18.0),
        };
        fake.script_energy(vec![Ok(reading.clone())]);
        fake.script_disk_temp(vec![Ok(34.0)]);
        fake.script_memory_temp(vec![Ok(41.5)]);
        let quiet = fake.sample(SourceSet::CPU, SourceSet::empty(), 0);
        assert_eq!(quiet.energy, None);
        assert_eq!(quiet.disk_temp_c, None);
        assert_eq!(quiet.memory_temp_c, None);
        let sample = fake.sample(
            SourceSet::ENERGY
                .union(SourceSet::DISK_TEMP)
                .union(SourceSet::MEM_TEMP),
            SourceSet::empty(),
            1_000,
        );
        assert_eq!(sample.energy, Some(Ok(reading)));
        assert_eq!(sample.disk_temp_c, Some(Ok(34.0)));
        assert_eq!(sample.memory_temp_c, Some(Ok(41.5)));
        // Unscripted sources report no sensor.
        let mut bare = FakeSampler::new();
        let sample = bare.sample(
            SourceSet::ENERGY.union(SourceSet::MEM_TEMP),
            SourceSet::empty(),
            0,
        );
        assert_eq!(sample.energy, Some(Err(Reason::NoSensor)));
        assert_eq!(sample.memory_temp_c, Some(Err(Reason::NoSensor)));
    }

    #[test]
    fn scripted_wifi_temperature_follows_its_flag() {
        let mut fake = FakeSampler::new();
        fake.script_wifi_temp(vec![Ok(44.0), Err(Reason::NoSensor)]);
        let quiet = fake.sample(SourceSet::THERMAL, SourceSet::empty(), 0);
        assert_eq!(quiet.wifi_temp_c, None);
        // Only WIFI_TEMP fills the field; the flag is not part of the memory or disk temperatures.
        let sample = fake.sample(SourceSet::WIFI_TEMP, SourceSet::empty(), 1_000);
        assert_eq!(sample.wifi_temp_c, Some(Ok(44.0)));
        assert_eq!(sample.memory_temp_c, None);
        assert_eq!(sample.disk_temp_c, None);
        let absent = fake.sample(SourceSet::WIFI_TEMP, SourceSet::empty(), 2_000);
        assert_eq!(absent.wifi_temp_c, Some(Err(Reason::NoSensor)));
    }

    #[test]
    fn scripted_memory_info_follows_its_flag() {
        let mut fake = FakeSampler::new();
        let info = crate::MemoryInfo {
            installed_bytes: 64 * (1 << 30),
            module_count: 2,
            kind: Some(crate::MemoryKind::Ddr5),
            speed_mts: Some(6000),
        };
        fake.script_memory_info(vec![Ok(info.clone()), Err(Reason::NoSensor)]);
        assert_eq!(
            fake.sample(SourceSet::MEMORY, SourceSet::empty(), 0)
                .memory_info,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::MEMORY_INFO, SourceSet::empty(), 1_000)
                .memory_info,
            Some(Ok(info))
        );
        assert_eq!(
            fake.sample(SourceSet::MEMORY_INFO, SourceSet::empty(), 2_000)
                .memory_info,
            Some(Err(Reason::NoSensor)),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_memory_pressure_follows_its_flag() {
        let mut fake = FakeSampler::new();
        let pressure = crate::MemoryPressure {
            level: 1,
            percent: Some(82),
        };
        fake.script_memory_pressure(vec![Ok(pressure), Err(Reason::NoSensor)]);
        assert_eq!(
            fake.sample(SourceSet::MEMORY, SourceSet::empty(), 0)
                .memory_pressure,
            None
        );
        assert_eq!(
            fake.sample(SourceSet::MEMORY_PRESSURE, SourceSet::empty(), 1_000)
                .memory_pressure,
            Some(Ok(pressure))
        );
        assert_eq!(
            fake.sample(SourceSet::MEMORY_PRESSURE, SourceSet::empty(), 2_000)
                .memory_pressure,
            Some(Err(Reason::NoSensor)),
            "the script advances only on a requested tick"
        );
    }

    #[test]
    fn scripted_cpu_cores_can_report_a_reason() {
        let mut fake = FakeSampler::new();
        fake.script_cpu_cores(vec![Err(Reason::NoSensor)]);
        assert_eq!(
            fake.sample(SourceSet::CPU_CORES, SourceSet::empty(), 0)
                .cpu_cores,
            Some(Err(Reason::NoSensor))
        );
    }

    #[test]
    fn scripted_zone_kinds_and_processor_temperature_apply_to_the_thermal_reading() {
        let mut fake = FakeSampler::new();
        let reading = ThermalReading {
            hottest_c: 61.0,
            zones: vec![61.0, 50.0],
            zone_names: Vec::new(),
            zone_kinds: Vec::new(),
            cpu_c: None,
        };
        // The order of the calls does not matter: the kinds and the temperature apply to the scripted reading.
        fake.script_cpu_c(Some(58.5))
            .script_zone_kinds(vec![ZoneKind::Cpu, ZoneKind::Board])
            .script_thermal(vec![Ok(reading.clone())]);

        let thermal = fake
            .sample(SourceSet::THERMAL, SourceSet::empty(), 0)
            .thermal
            .expect("thermal was requested")
            .expect("thermal was scripted");
        assert_eq!(thermal.zones, vec![61.0, 50.0]);
        assert_eq!(thermal.zone_kinds, vec![ZoneKind::Cpu, ZoneKind::Board]);
        assert_eq!(thermal.cpu_c, Some(58.5));

        // Without a processor temperature scripted, the reading keeps its own value. A scripted None clears it.
        let mut bare = FakeSampler::new();
        bare.script_thermal(vec![Ok(ThermalReading {
            cpu_c: Some(44.0),
            ..reading
        })]);
        let kept = bare
            .sample(SourceSet::THERMAL, SourceSet::empty(), 0)
            .thermal
            .expect("thermal was requested")
            .expect("thermal was scripted");
        assert_eq!(kept.cpu_c, Some(44.0));
        assert!(kept.zone_kinds.is_empty());

        bare.script_cpu_c(None);
        let cleared = bare
            .sample(SourceSet::THERMAL, SourceSet::empty(), 1_000)
            .thermal
            .expect("thermal was requested")
            .expect("thermal was scripted");
        assert_eq!(cleared.cpu_c, None);
    }

    #[test]
    fn scripted_class_frequencies_replace_the_clock_of_successful_cpu_readings() {
        let mut fake = FakeSampler::new();
        fake.script_cpu(vec![Ok(cpu(1)), Err(Reason::NoSensor), Ok(cpu(3))]);

        // Without a script every reading keeps its own, empty, per-class clock.
        let plain = fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 0);
        assert!(plain.cpu.unwrap().unwrap().class_frequency_mhz.is_empty());

        fake.script_cpu_class_frequency(vec![(0, 2100.0), (1, 4300.0)]);
        // A failed reading stays failed.
        let failed = fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 1_000);
        assert_eq!(failed.cpu, Some(Err(Reason::NoSensor)));
        let scripted = fake
            .sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 2_000)
            .cpu
            .unwrap()
            .unwrap();
        assert_eq!(scripted.class_frequency_mhz, vec![(0, 2100.0), (1, 4300.0)]);
        // The list never comes without the clock: the mean and the highest class stand in for the average.
        assert_eq!(scripted.frequency_mhz, Some(3200.0));
        assert_eq!(scripted.max_frequency_mhz, Some(4300.0));

        // One class is one entry, and an empty script clears the clocks again.
        fake.script_cpu_class_frequency(vec![(1, 3000.0)]);
        let single = fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 3_000);
        assert_eq!(
            single.cpu.unwrap().unwrap().class_frequency_mhz,
            vec![(1, 3000.0)]
        );
        fake.script_cpu_class_frequency(Vec::new());
        let cleared = fake.sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 4_000);
        assert!(cleared.cpu.unwrap().unwrap().class_frequency_mhz.is_empty());
    }

    /// A CPU-only read has no detail, so it carries neither the class clocks nor a frequency, as on a real sampler.
    #[test]
    fn scripted_class_frequencies_reach_only_a_call_that_requests_the_detail() {
        let mut fake = FakeSampler::new();
        fake.script_cpu(vec![Ok(cpu(1)), Ok(cpu(2)), Ok(cpu(3))]);
        fake.script_cpu_class_frequency(vec![(0, 2000.0), (1, 4000.0)]);

        let plain = fake
            .sample(SourceSet::CPU, SourceSet::empty(), 0)
            .cpu
            .unwrap()
            .unwrap();
        assert!(plain.class_frequency_mhz.is_empty());
        assert_eq!(plain.frequency_mhz, None);

        let detail = fake
            .sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 1_000)
            .cpu
            .unwrap()
            .unwrap();
        assert_eq!(detail.class_frequency_mhz.len(), 2);

        // A frequency that the reading already has is kept.
        let mut own = cpu(4);
        own.frequency_mhz = Some(1234.0);
        fake.script_cpu(vec![Ok(own)]);
        let kept = fake
            .sample(SourceSet::CPU_DETAIL, SourceSet::empty(), 2_000)
            .cpu
            .unwrap()
            .unwrap();
        assert_eq!(kept.frequency_mhz, Some(1234.0));
    }

    #[test]
    fn scripted_disk_temps_follow_their_flag_and_sensor_statuses_reach_the_probe() {
        let mut fake = FakeSampler::new();
        let temps = vec![
            DiskTemp {
                physical_disk: 0,
                celsius: 34.0,
            },
            DiskTemp {
                physical_disk: 1,
                celsius: 41.5,
            },
        ];
        let statuses = SensorStatuses {
            cpu_temperature: Some(SensorStatus::DriverMissing),
            board: None,
            memory_temperature: Some(SensorStatus::Ok),
            power: Some(SensorStatus::NeedsElevation),
            gpu_power: Some(SensorStatus::Unsupported),
        };
        fake.script_disk_temps(temps.clone())
            .script_sensor_statuses(statuses);

        assert!(fake
            .sample(SourceSet::CPU, SourceSet::empty(), 0)
            .disk_temps
            .is_empty());
        assert_eq!(
            fake.sample(SourceSet::DISK_TEMP, SourceSet::empty(), 1_000)
                .disk_temps,
            temps
        );
        assert_eq!(fake.probe().sensors, statuses);
    }
}
