//! The Tier B sources of the Windows sampler: the processor, the board and the memory (architecture Decisions 7 to 10
//! and 17, contracts.md "Sensor ids").
//!
//! [`HwSensors`] owns one [`TierBSource`] per group. A source opens on the first tick whose plan bit asks for it, and
//! closes on the first tick without the bit and in `suspend_optional`. Nothing opens without an elevated process. A
//! failed open or a failed read is kept until the source is released. Each module comes from a [`ModuleOpener`] and
//! each shared mutex from a [`HwMutexes`], so the tests inject fakes: no PawnIO device is opened and no `Global\Access_*`
//! mutex is taken by a test. A busy mutex keeps the last value for up to three ticks, and a mutex that the system gives
//! no handle for makes its source unavailable (architecture Decision 7).

use super::pawnio::amd_cpu::{AmdCpuReader, CpuIdent, RaplReader};
use super::pawnio::executor::{PawnExecutor, WinDevice};
use super::pawnio::hwmutex::{HwMutex, NAME_ISA, NAME_PCI, NAME_SMBUS, WAIT_MS};
use super::pawnio::intel_cpu::{package_celsius, IntelRapl};
use super::pawnio::modules::{self, Module};
use super::pawnio::spd5118::Spd5118;
use super::pawnio::superio_ite::{IteReading, IteSuperIo};
use super::pawnio::{ModuleCalls, PawnError, TierBSource, TierBState};
use crate::{FanReading, Reason, Sampled, SensorStatus, SensorStatuses};

/// The most ticks a value is kept while its mutex is busy (architecture Decision 7).
const MAX_STALE_TICKS: u32 = 3;

/// Opens the signed modules of the Tier B sources. [`WinOpener`] is the real one. The tests use a fake.
pub trait ModuleOpener {
    /// The calls of one open module.
    type Calls: ModuleCalls;

    /// Opens one module on its own handle, or reports the status that keeps the source unavailable.
    fn open(&mut self, module: Module) -> Result<Self::Calls, SensorStatus>;
}

/// The real opener: each module is loaded from the app folder through the PawnIO device (see `modules::open`).
pub struct WinOpener;

impl ModuleOpener for WinOpener {
    type Calls = PawnExecutor<WinDevice>;

    fn open(&mut self, module: Module) -> Result<Self::Calls, SensorStatus> {
        modules::open(module)
    }
}

/// One shared access group of the Tier B sources (architecture Decision 7). Each group has one named mutex.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AccessGroup {
    /// The SMN registers of the AMD processor (`Global\Access_PCI`).
    Pci,
    /// The Super I/O chip (`Global\Access_ISABUS.HTP.Method`).
    Isa,
    /// The SPD5118 hubs (`Global\Access_SMBUS.HTP.Method`).
    Smbus,
}

/// What the take of an access group gave to one tick.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum GroupAccess {
    /// The mutex was taken within the wait, so the reads of the group may run.
    Taken,
    /// The mutex was not taken within the wait, so the tick keeps its last value.
    Busy,
    /// The system gave no handle for the mutex, so the source is unavailable until it is released.
    Missing,
}

/// Takes the shared hardware mutexes around the reads of an access group. [`NamedMutexes`] takes the real named
/// mutexes. The tests use a fake that can be busy or missing.
pub trait HwMutexes {
    /// Takes the mutex of `group` and runs `body` with what the take gave. `body` runs in every case, so that a tick
    /// without the mutex can still run the reads that need none. A body that needs the mutex checks the answer.
    fn with_group<T>(&mut self, group: AccessGroup, body: impl FnOnce(GroupAccess) -> T) -> T;
}

/// The real hardware mutexes. Each group's mutex is opened on its first take and its handle is kept. A failed open
/// leaves the handle empty, so the next take opens it again. A source that sees `Missing` stays unavailable until it is
/// released, so the open is retried after a release.
#[derive(Default)]
pub struct NamedMutexes {
    pci: Option<HwMutex>,
    isa: Option<HwMutex>,
    smbus: Option<HwMutex>,
}

impl HwMutexes for NamedMutexes {
    fn with_group<T>(&mut self, group: AccessGroup, body: impl FnOnce(GroupAccess) -> T) -> T {
        let (cell, name) = match group {
            AccessGroup::Pci => (&mut self.pci, NAME_PCI),
            AccessGroup::Isa => (&mut self.isa, NAME_ISA),
            AccessGroup::Smbus => (&mut self.smbus, NAME_SMBUS),
        };
        if cell.is_none() {
            *cell = HwMutex::open(name);
        }
        match cell.as_ref() {
            None => body(GroupAccess::Missing),
            Some(mutex) => match mutex.lock(WAIT_MS) {
                Some(_guard) => body(GroupAccess::Taken),
                None => body(GroupAccess::Busy),
            },
        }
    }
}

/// The processor readings of one tick. A field stays empty when its source did not read in this tick.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct CpuHw {
    /// Tctl (AMD) or the package temperature (Intel) in degrees Celsius. It becomes `cpu_c` of the reading.
    pub tctl_or_package_c: Option<f32>,
    /// The sensor id of `tctl_or_package_c`: `amd:tctl` or `intel:package`. Empty when no processor source is open.
    pub temperature_name: &'static str,
    /// The valid CCD temperatures as (1-based index, degrees Celsius). AMD only.
    pub ccds: Vec<(u32, f32)>,
    /// Package power in watts, from the RAPL package domain.
    pub package_w: Option<f32>,
    /// Cores power in watts, from the RAPL PP0 domain on Intel. AMD gives none (per-core MSRs need thread affinity).
    pub cores_w: Option<f32>,
    /// DRAM power in watts, from the RAPL DRAM domain on Intel.
    pub dram_w: Option<f32>,
    /// Platform power in watts, from the RAPL PSYS domain on Intel. It becomes `system_w` when the Energy Meter has none.
    pub psys_w: Option<f32>,
}

/// The processor source: its module handle and the readers that keep state between ticks.
struct CpuDevice<C> {
    calls: C,
    readers: CpuReaders,
}

/// The readers of one processor vendor.
enum CpuReaders {
    /// AMD: Tctl and the CCDs through SMN under `Access_PCI`, and the package power through the RAPL MSRs.
    Amd {
        temperature: AmdCpuReader,
        rapl: RaplReader,
    },
    /// Intel: the package temperature through the thermal MSRs, and the RAPL power.
    Intel { rapl: IntelRapl },
}

/// The board source: the LpcIO handle and the ITE chip found when it opened.
struct BoardDevice<C> {
    calls: C,
    chip: IteSuperIo,
}

/// The memory source: the SMBus handle and the SPD5118 hubs found when it opened.
struct MemoryDevice<C> {
    calls: C,
    hubs: Spd5118,
}

/// Counts the ticks on which a group's mutex was busy, so that the last value is kept for [`MAX_STALE_TICKS`] ticks.
#[derive(Default)]
struct StaleCount(u32);

impl StaleCount {
    /// Counts one busy tick. True while the last value may still be used.
    fn missed(&mut self) -> bool {
        self.0 = self.0.saturating_add(1);
        self.0 <= MAX_STALE_TICKS
    }

    /// Called after a reading, so that the count starts again.
    fn reset(&mut self) {
        self.0 = 0;
    }
}

/// The value of a group whose mutex was busy in this tick: the last value while the count allows it, else nothing.
fn held<T: Clone>(last: &Option<T>, stale: &mut StaleCount) -> Option<T> {
    if stale.missed() {
        last.clone()
    } else {
        None
    }
}

/// The Tier B hardware sensors of the Windows sampler (architecture Decision 1). The module comment says how they open
/// and close.
pub struct HwSensors<O: ModuleOpener, X: HwMutexes = NamedMutexes> {
    opener: O,
    /// The shared hardware mutexes (Decision 7). The real ones take named mutexes, and the tests inject a fake.
    mutexes: X,
    /// The elevation of the process, read once by the caller. Without it no source opens.
    elevated: bool,
    /// The processor of this machine, which selects the modules and the readers.
    ident: CpuIdent,
    cpu: TierBSource<CpuDevice<O::Calls>>,
    board: TierBSource<BoardDevice<O::Calls>>,
    memory: TierBSource<MemoryDevice<O::Calls>>,
    /// The last board reading, kept while the Super I/O mutex is busy.
    board_last: Option<IteReading>,
    board_stale: StaleCount,
    /// The last memory reading, kept while the SMBus mutex is busy.
    memory_last: Option<Vec<(u8, f32)>>,
    memory_stale: StaleCount,
}

/// True for the processors that the Tier B sources read: AMD families 17h to 1Ah (architecture Decision 8), and Intel.
/// `CpuIdent` has no Intel flag, so Intel is any processor of another vendor that reports family 6.
fn cpu_supported(ident: CpuIdent) -> bool {
    if ident.vendor_amd {
        (0x17..=0x1A).contains(&ident.family)
    } else {
        ident.family == 6
    }
}

/// The module of the processor source: `AMDFamily17` for AMD and `IntelMSR` for Intel.
fn processor_module(ident: CpuIdent) -> Module {
    if ident.vendor_amd {
        Module::AmdFamily17
    } else {
        Module::IntelMsr
    }
}

/// The SMBus module of the memory source: `SmbusPIIX4` for AMD and `SmbusI801` for Intel.
fn smbus_module(ident: CpuIdent) -> Module {
    if ident.vendor_amd {
        Module::SmbusPiix4
    } else {
        Module::SmbusI801
    }
}

/// Opens the processor module and its readers. Nothing is read here.
fn open_cpu<O: ModuleOpener>(
    opener: &mut O,
    ident: CpuIdent,
) -> Result<CpuDevice<O::Calls>, SensorStatus> {
    let calls = opener.open(processor_module(ident))?;
    let readers = if ident.vendor_amd {
        CpuReaders::Amd {
            temperature: AmdCpuReader::new(ident.family, ident.model),
            rapl: RaplReader::default(),
        }
    } else {
        CpuReaders::Intel {
            rapl: IntelRapl::default(),
        }
    };
    Ok(CpuDevice { calls, readers })
}

/// Opens the LpcIO module and finds the ITE chip on it. The caller holds `Global\Access_ISABUS.HTP.Method`.
fn open_board<O: ModuleOpener>(opener: &mut O) -> Result<BoardDevice<O::Calls>, SensorStatus> {
    let mut calls = opener.open(Module::LpcIo)?;
    let chip = IteSuperIo::detect(&mut calls).map_err(|error| error.status())?;
    Ok(BoardDevice { calls, chip })
}

/// Opens the SMBus module and finds the SPD5118 hubs on it. The caller holds `Global\Access_SMBUS.HTP.Method`. A bus
/// with no hub is `NoSensor`.
fn open_memory<O: ModuleOpener>(
    opener: &mut O,
    ident: CpuIdent,
) -> Result<MemoryDevice<O::Calls>, SensorStatus> {
    let mut calls = opener.open(smbus_module(ident))?;
    let hubs = Spd5118::detect(&mut calls).map_err(|error| error.status())?;
    Ok(MemoryDevice { calls, hubs })
}

/// Reads the processor source for one tick. `pci_ok` says whether `Global\Access_PCI` was taken for the SMN reads. An
/// error of a Tctl or package read is returned, so that the caller fails the source. A RAPL error is returned only
/// when the tick asks for no temperature. Otherwise the temperature is kept and the power fields stay empty.
fn read_processor<C: ModuleCalls>(
    device: &mut CpuDevice<C>,
    pci_ok: bool,
    want_temperature: bool,
    want_power: bool,
    now_ms: u64,
) -> Result<CpuHw, PawnError> {
    let mut out = CpuHw::default();
    match &mut device.readers {
        CpuReaders::Amd { temperature, rapl } => {
            if want_temperature {
                let reading = temperature.read(&mut device.calls, pci_ok)?;
                out.tctl_or_package_c = reading.tctl_c;
                out.ccds = reading.ccds;
                out.temperature_name = "amd:tctl";
            }
            if want_power {
                match rapl.read(&mut device.calls, now_ms) {
                    Ok(Some(watts)) => {
                        out.package_w = watts.package_w;
                        out.cores_w = watts.cores_w;
                    }
                    Ok(None) => {}
                    // Only a power-only tick fails on a RAPL error. Otherwise the temperature of the tick is kept.
                    Err(error) if !want_temperature => return Err(error),
                    Err(_) => {}
                }
            }
        }
        CpuReaders::Intel { rapl } => {
            if want_temperature {
                out.tctl_or_package_c = package_celsius(&mut device.calls)?;
                out.temperature_name = "intel:package";
            }
            if want_power {
                match rapl.read(&mut device.calls, now_ms) {
                    Ok(watts) => {
                        out.package_w = watts.package_w;
                        out.cores_w = watts.cores_w;
                        out.dram_w = watts.dram_w;
                        out.psys_w = watts.psys_w;
                    }
                    // The same rule as the AMD branch: only a power-only tick fails on a RAPL error.
                    Err(error) if !want_temperature => return Err(error),
                    Err(_) => {}
                }
            }
        }
    }
    Ok(out)
}

/// The status of one source for the probe. An open source is `Ok` and an unavailable one gives its status. A closed one
/// has not been tried: without an elevated process it needs elevation, and otherwise nothing is known yet.
fn status_of<T>(source: &TierBSource<T>, elevated: bool) -> Option<SensorStatus> {
    match source.state() {
        TierBState::Open => Some(SensorStatus::Ok),
        TierBState::Unavailable(status) => Some(status),
        TierBState::Closed => (!elevated).then_some(SensorStatus::NeedsElevation),
    }
}

impl<O: ModuleOpener> HwSensors<O, NamedMutexes> {
    /// Creates the sources with the real hardware mutexes, all closed. `elevated` is the token state of the process,
    /// read once by the caller, and `ident` is the processor of this machine. Nothing is opened here.
    pub fn new(opener: O, elevated: bool, ident: CpuIdent) -> Self {
        Self::with_mutexes(opener, NamedMutexes::default(), elevated, ident)
    }
}

impl<O: ModuleOpener, X: HwMutexes> HwSensors<O, X> {
    /// Creates the sources with the given mutexes, all closed. Nothing is opened here.
    pub fn with_mutexes(opener: O, mutexes: X, elevated: bool, ident: CpuIdent) -> Self {
        HwSensors {
            opener,
            mutexes,
            elevated,
            ident,
            cpu: TierBSource::default(),
            board: TierBSource::default(),
            memory: TierBSource::default(),
            board_last: None,
            board_stale: StaleCount::default(),
            memory_last: None,
            memory_stale: StaleCount::default(),
        }
    }

    /// Reads the processor for one tick. `want_temperature` reads Tctl or the package temperature and the CCDs (THERMAL).
    /// `want_power` reads the RAPL counters, which fill the Energy Meter when it lists no package (ENERGY). With neither
    /// flag nothing is read or opened. The source opens on the first call that asks for it, and AMD takes
    /// `Global\Access_PCI` for the SMN reads only. A failed read fails the source, and a missing mutex fails it too.
    pub fn read_cpu(&mut self, want_temperature: bool, want_power: bool, now_ms: u64) -> CpuHw {
        if !(want_temperature || want_power) {
            return CpuHw::default();
        }
        if !cpu_supported(self.ident) {
            self.cpu.fail(SensorStatus::Unsupported);
            return CpuHw::default();
        }
        if !self.elevated {
            // Nothing opens without elevation. The source reports NeedsElevation, as TierBSource does.
            let _ = self
                .cpu
                .ensure_open(false, || Err(SensorStatus::NeedsElevation));
            return CpuHw::default();
        }
        if matches!(self.cpu.state(), TierBState::Unavailable(_)) {
            return CpuHw::default();
        }
        let ident = self.ident;
        let opener = &mut self.opener;
        let cpu = &mut self.cpu;
        let mut read = |pci: GroupAccess| -> CpuHw {
            if pci == GroupAccess::Missing {
                cpu.fail(SensorStatus::NoSensor);
                return CpuHw::default();
            }
            // Elevated is true here, because the check above returned otherwise.
            let Some(device) = cpu.ensure_open(true, || open_cpu(opener, ident)) else {
                return CpuHw::default();
            };
            let pci_ok = pci == GroupAccess::Taken;
            match read_processor(device, pci_ok, want_temperature, want_power, now_ms) {
                Ok(out) => out,
                Err(error) => {
                    cpu.fail(error.status());
                    CpuHw::default()
                }
            }
        };
        if ident.vendor_amd && want_temperature {
            self.mutexes.with_group(AccessGroup::Pci, read)
        } else {
            read(GroupAccess::Taken)
        }
    }

    /// Reads the Super I/O chip for one tick (FANS, and the board zones of THERMAL). The chip is detected and read under
    /// `Global\Access_ISABUS.HTP.Method`. A busy mutex gives the last reading for up to three ticks. `None` when the
    /// source is unavailable.
    pub fn read_board(&mut self) -> Option<IteReading> {
        if !self.elevated {
            let _ = self
                .board
                .ensure_open(false, || Err(SensorStatus::NeedsElevation));
            return None;
        }
        if matches!(self.board.state(), TierBState::Unavailable(_)) {
            return None;
        }
        let opener = &mut self.opener;
        let board = &mut self.board;
        let take = self
            .mutexes
            .with_group(AccessGroup::Isa, |access| match access {
                GroupAccess::Taken => Ok(board
                    .ensure_open(true, || open_board(opener))
                    .map(|device| device.chip.read(&mut device.calls))),
                other => Err(other),
            });
        match take {
            Ok(Some(Ok(reading))) => {
                self.board_stale.reset();
                self.board_last = Some(reading.clone());
                Some(reading)
            }
            Ok(Some(Err(error))) => {
                self.board.fail(error.status());
                self.board_last = None;
                None
            }
            Ok(None) => None,
            Err(GroupAccess::Busy) => held(&self.board_last, &mut self.board_stale),
            Err(_) => {
                // No mutex handle: the source is unavailable until it is released (architecture Decision 7).
                self.board.fail(SensorStatus::NoSensor);
                self.board_last = None;
                None
            }
        }
    }

    /// Reads the temperature of each DDR5 module for one tick (MEM_TEMP). The hubs are found and read under
    /// `Global\Access_SMBUS.HTP.Method`. A busy mutex gives the last reading for up to three ticks. Empty when the
    /// source is unavailable.
    pub fn read_memory(&mut self) -> Vec<(u8, f32)> {
        if !cpu_supported(self.ident) {
            self.memory.fail(SensorStatus::Unsupported);
            return Vec::new();
        }
        if !self.elevated {
            let _ = self
                .memory
                .ensure_open(false, || Err(SensorStatus::NeedsElevation));
            return Vec::new();
        }
        if matches!(self.memory.state(), TierBState::Unavailable(_)) {
            return Vec::new();
        }
        let ident = self.ident;
        let opener = &mut self.opener;
        let memory = &mut self.memory;
        let take = self
            .mutexes
            .with_group(AccessGroup::Smbus, |access| match access {
                GroupAccess::Taken => Ok(memory
                    .ensure_open(true, || open_memory(opener, ident))
                    .map(|device| device.hubs.read(&mut device.calls))),
                other => Err(other),
            });
        match take {
            Ok(Some(Ok(temps))) => {
                self.memory_stale.reset();
                self.memory_last = Some(temps.clone());
                temps
            }
            Ok(Some(Err(error))) => {
                self.memory.fail(error.status());
                self.memory_last = None;
                Vec::new()
            }
            Ok(None) => Vec::new(),
            Err(GroupAccess::Busy) => {
                held(&self.memory_last, &mut self.memory_stale).unwrap_or_default()
            }
            Err(_) => {
                // No mutex handle: the source is unavailable until it is released (architecture Decision 7).
                self.memory.fail(SensorStatus::NoSensor);
                self.memory_last = None;
                Vec::new()
            }
        }
    }

    /// Closes the processor source and drops its module handle.
    pub fn release_cpu(&mut self) {
        self.cpu.release();
    }

    /// Closes the board source, drops its module handle and forgets its last reading.
    pub fn release_board(&mut self) {
        self.board.release();
        self.board_last = None;
        self.board_stale.reset();
    }

    /// Closes the memory source, drops its module handle and forgets its last reading.
    pub fn release_memory(&mut self) {
        self.memory.release();
        self.memory_last = None;
        self.memory_stale.reset();
    }

    /// Closes every source. Used by `suspend_optional`.
    pub fn release_all(&mut self) {
        self.release_cpu();
        self.release_board();
        self.release_memory();
    }

    /// The status of each Tier B source, for the probe (`ProbeResult::sensors`). These statuses cover the Tier B sources
    /// only: the power entries come from the Tier A readings, so `power` and `gpu_power` are `None` here. An unsupported
    /// processor reports `Unsupported` for the two sources that depend on it.
    pub fn statuses(&self) -> SensorStatuses {
        let processor_supported = cpu_supported(self.ident);
        SensorStatuses {
            cpu_temperature: if processor_supported {
                status_of(&self.cpu, self.elevated)
            } else {
                Some(SensorStatus::Unsupported)
            },
            board: status_of(&self.board, self.elevated),
            memory_temperature: if processor_supported {
                status_of(&self.memory, self.elevated)
            } else {
                Some(SensorStatus::Unsupported)
            },
            power: None,
            gpu_power: None,
        }
    }

    /// The availability of the processor temperature for the probe (FR-016). It opens nothing and reads no module. The
    /// processor must be supported and the file of its module must be in the app folder (`modules_present`). Then an
    /// elevated process can read it (Ok), and any other process needs the elevated mode (NeedsElevation). Without the
    /// file, or on a processor outside the supported families, the reason is NoSensor.
    pub fn thermal_probe(&self, modules_present: impl Fn(Module) -> bool) -> Sampled<()> {
        if !cpu_supported(self.ident) || !modules_present(processor_module(self.ident)) {
            return Err(Reason::NoSensor);
        }
        if self.elevated {
            Ok(())
        } else {
            Err(Reason::NeedsElevation)
        }
    }
}

/// The fans of a board reading (FANS), named `ite:<chip>:fan<i>` (contracts.md "Sensor ids").
pub fn board_fans(reading: &IteReading) -> Vec<FanReading> {
    let chip = reading.chip_id;
    reading
        .fans_rpm
        .iter()
        .map(|&(index, rpm)| FanReading {
            name: Some(format!("ite:{chip:x}:fan{index}")),
            rpm,
            min_rpm: None,
            max_rpm: None,
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use std::cell::{Cell, RefCell};
    use std::collections::HashMap;
    use std::rc::Rc;

    use super::super::tier_b_thermal;
    use super::*;

    /// The environment controller base of the fake chip.
    const ENV_BASE: u64 = 0x0A20;

    /// The answers of the fake modules: SMN registers, SMBus words and the ITE chip on the LpcIO module.
    #[derive(Clone, Default)]
    struct Config {
        smn: HashMap<u64, u64>,
        smbus: HashMap<(u64, u64), u64>,
        ite_chip_id: Option<u64>,
        ite_registers: HashMap<u64, u8>,
    }

    /// Counts the drops of the fake handles, so that a test sees when a source closes its device.
    struct DropCount(Rc<Cell<u32>>);

    impl Drop for DropCount {
        fn drop(&mut self) {
            self.0.set(self.0.get() + 1);
        }
    }

    /// One open fake module. It answers the calls of the chip code from its copy of the configuration. `chip_fails` is
    /// shared with the opener, so that a test can make the chip reads fail after the module has opened.
    struct FakeCalls {
        config: Config,
        selected_slot: u64,
        index: u64,
        chip_fails: Rc<Cell<bool>>,
        _drops: DropCount,
    }

    impl ModuleCalls for FakeCalls {
        fn call(
            &mut self,
            name: &str,
            args: &[u64],
            _out_len: usize,
        ) -> Result<Vec<u64>, PawnError> {
            let arg = |index: usize| args.get(index).copied().ok_or(PawnError::BadOutput);
            match name {
                "ioctl_read_smn" => {
                    let value = self
                        .config
                        .smn
                        .get(&arg(0)?)
                        .copied()
                        .ok_or(PawnError::Failed(1))?;
                    Ok(vec![value])
                }
                "ioctl_piix4_port_sel" => Ok(vec![0]),
                "ioctl_smbus_xfer" => {
                    let key = (arg(0)?, arg(2)?);
                    let value = self
                        .config
                        .smbus
                        .get(&key)
                        .copied()
                        .ok_or(PawnError::Failed(1))?;
                    Ok(vec![value])
                }
                "ioctl_select_slot" => {
                    self.selected_slot = arg(0)?;
                    Ok(Vec::new())
                }
                "ioctl_find_bars" | "ioctl_superio_outb" => Ok(Vec::new()),
                "ioctl_superio_inw" => {
                    let chip_id = self.config.ite_chip_id.ok_or(PawnError::Failed(1))?;
                    // Slot 0 holds the chip. Slot 1 answers 0xFFFF, which means that no chip is there.
                    let answer = if self.selected_slot == 0 {
                        chip_id
                    } else {
                        0xFFFF
                    };
                    match arg(0)? {
                        0x20 => Ok(vec![answer]),
                        0x60 => Ok(vec![ENV_BASE]),
                        _ => Err(PawnError::Failed(1)),
                    }
                }
                "ioctl_pio_outb" => {
                    if arg(0)? == ENV_BASE + 5 {
                        self.index = arg(1)?;
                    }
                    Ok(Vec::new())
                }
                "ioctl_pio_inb" => {
                    if self.chip_fails.get() || arg(0)? != ENV_BASE + 6 {
                        return Err(PawnError::Failed(1));
                    }
                    let value = self
                        .config
                        .ite_registers
                        .get(&self.index)
                        .copied()
                        .unwrap_or(0);
                    Ok(vec![u64::from(value)])
                }
                _ => Err(PawnError::Failed(1)),
            }
        }
    }

    /// The fake opener: it records each module it is asked for, refuses with `fail` when set, and hands out fake
    /// handles that count their drops in `drops`.
    struct FakeOpener {
        config: Config,
        fail: Option<SensorStatus>,
        opened: Vec<Module>,
        drops: Rc<Cell<u32>>,
        chip_fails: Rc<Cell<bool>>,
    }

    impl FakeOpener {
        fn with(config: Config) -> Self {
            FakeOpener {
                config,
                fail: None,
                opened: Vec::new(),
                drops: Rc::new(Cell::new(0)),
                chip_fails: Rc::new(Cell::new(false)),
            }
        }
    }

    impl ModuleOpener for FakeOpener {
        type Calls = FakeCalls;

        fn open(&mut self, module: Module) -> Result<FakeCalls, SensorStatus> {
            self.opened.push(module);
            if let Some(status) = self.fail {
                return Err(status);
            }
            Ok(FakeCalls {
                config: self.config.clone(),
                selected_slot: 0,
                index: 0,
                chip_fails: Rc::clone(&self.chip_fails),
                _drops: DropCount(Rc::clone(&self.drops)),
            })
        }
    }

    /// The fake hardware mutexes: every take is `Busy` while `busy` is set, and `Missing` while `missing` is set. Otherwise
    /// it is `Taken`. The groups that were taken are kept in order.
    #[derive(Default)]
    struct FakeMutexes {
        busy: bool,
        missing: bool,
        taken: Vec<AccessGroup>,
    }

    impl HwMutexes for FakeMutexes {
        fn with_group<T>(&mut self, group: AccessGroup, body: impl FnOnce(GroupAccess) -> T) -> T {
            self.taken.push(group);
            let access = if self.missing {
                GroupAccess::Missing
            } else if self.busy {
                GroupAccess::Busy
            } else {
                GroupAccess::Taken
            };
            body(access)
        }
    }

    /// The sensors under test: the fake opener and the fake mutexes, with no real device and no named mutex.
    fn fake_sensors(
        opener: FakeOpener,
        elevated: bool,
        ident: CpuIdent,
    ) -> HwSensors<FakeOpener, FakeMutexes> {
        HwSensors::with_mutexes(opener, FakeMutexes::default(), elevated, ident)
    }

    /// A Zen 5 processor (family 1Ah, model 44h) of AMD.
    fn amd_ident() -> CpuIdent {
        CpuIdent {
            vendor_amd: true,
            family: 0x1A,
            model: 0x44,
        }
    }

    /// An Intel processor of family 6.
    fn intel_ident() -> CpuIdent {
        CpuIdent {
            vendor_amd: false,
            family: 6,
            model: 0x9E,
        }
    }

    /// Tctl reads 60 C, and the first CCD of the family 1Ah model 44h layout (base 0x59B08) reads 70 C.
    fn amd_config() -> Config {
        Config {
            smn: HashMap::from([(0x0005_9800, 0x3C00_0000), (0x0005_9B08, 0x0BB8)]),
            ..Config::default()
        }
    }

    /// An ITE IT8689E on the LpcIO module: temperature 1 reads 45 C, and fan header 1 spins at about 329 rpm.
    fn ite_config() -> Config {
        Config {
            ite_chip_id: Some(0x8689),
            ite_registers: HashMap::from([(0x29, 45), (0x0D, 0x00), (0x18, 0x08)]),
            ..Config::default()
        }
    }

    /// One memory hub at 0x50 that reads 40 C, with the device-type word 0x5118 (not byte-swapped).
    fn smbus_config() -> Config {
        Config {
            smbus: HashMap::from([((0x50, 0x00), 0x5118), ((0x50, 0x31), 0x0280)]),
            ..Config::default()
        }
    }

    /// All three answers at once, for the tests that open every source.
    fn full_config() -> Config {
        let mut config = amd_config();
        config.smbus = smbus_config().smbus;
        config.ite_chip_id = ite_config().ite_chip_id;
        config.ite_registers = ite_config().ite_registers;
        config
    }

    /// Without elevation nothing opens, and each source reports NeedsElevation.
    #[test]
    fn without_elevation_nothing_opens_and_the_processor_reports_needs_elevation() {
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), false, amd_ident());
        assert_eq!(sensors.read_cpu(true, false, 0), CpuHw::default());
        assert_eq!(sensors.read_board(), None);
        assert!(sensors.read_memory().is_empty());
        assert!(
            sensors.opener.opened.is_empty(),
            "no open is tried without elevation"
        );
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::NeedsElevation)
        );
        assert_eq!(sensors.statuses().board, Some(SensorStatus::NeedsElevation));
    }

    /// A tick that asks for nothing opens nothing, even when elevated.
    #[test]
    fn a_tick_without_any_plan_bit_opens_nothing() {
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        assert_eq!(sensors.read_cpu(false, false, 0), CpuHw::default());
        assert!(sensors.opener.opened.is_empty());
    }

    /// A missing device is `DriverMissing`, the open is not retried on each tick, and a release allows one new attempt.
    #[test]
    fn a_missing_device_is_driver_missing_and_is_not_retried_until_release() {
        let mut opener = FakeOpener::with(amd_config());
        opener.fail = Some(SensorStatus::DriverMissing);
        let mut sensors = fake_sensors(opener, true, amd_ident());
        assert_eq!(sensors.read_cpu(true, false, 0), CpuHw::default());
        assert_eq!(sensors.read_cpu(true, false, 1), CpuHw::default());
        assert_eq!(
            sensors.opener.opened.len(),
            1,
            "one attempt, and no retry on the next tick"
        );
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::DriverMissing)
        );

        sensors.release_cpu();
        sensors.opener.fail = None;
        assert_eq!(
            sensors.read_cpu(true, false, 2).tctl_or_package_c,
            Some(60.0)
        );
        assert_eq!(
            sensors.opener.opened.len(),
            2,
            "a release allows one new attempt"
        );
    }

    /// A processor outside the supported families is `Unsupported` and no device is opened for it.
    #[test]
    fn an_unsupported_processor_is_never_opened() {
        let ident = CpuIdent {
            vendor_amd: true,
            family: 0x10,
            model: 0,
        };
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, ident);
        assert_eq!(sensors.read_cpu(true, true, 0), CpuHw::default());
        assert_eq!(sensors.read_memory(), Vec::new());
        assert!(sensors.opener.opened.is_empty());
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::Unsupported)
        );
        assert_eq!(
            sensors.statuses().memory_temperature,
            Some(SensorStatus::Unsupported)
        );
    }

    /// The support rule: AMD families 17h to 1Ah, and any other family 6 processor (Intel).
    #[test]
    fn supported_processors_are_amd_families_17_to_1a_and_family_6() {
        let amd = |family| CpuIdent {
            vendor_amd: true,
            family,
            model: 0,
        };
        assert!(cpu_supported(amd(0x17)));
        assert!(cpu_supported(amd(0x1A)));
        assert!(!cpu_supported(amd(0x16)));
        assert!(!cpu_supported(amd(0x1B)));
        let other = |family| CpuIdent {
            vendor_amd: false,
            family,
            model: 0,
        };
        assert!(cpu_supported(other(6)));
        assert!(!cpu_supported(other(0x18)));
    }

    /// AMD opens the AMD module once, and reads Tctl and the CCD through SMN.
    #[test]
    fn amd_reads_tctl_and_a_ccd_through_the_open_module() {
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        let cpu = sensors.read_cpu(true, false, 0);
        assert_eq!(cpu.tctl_or_package_c, Some(60.0));
        assert_eq!(cpu.temperature_name, "amd:tctl");
        assert_eq!(cpu.ccds, vec![(1, 70.0)]);
        assert_eq!(sensors.opener.opened, vec![Module::AmdFamily17]);
        assert_eq!(sensors.statuses().cpu_temperature, Some(SensorStatus::Ok));
    }

    /// A tick that asks only for power takes no mutex, because the SMN mutex is for the temperature reads.
    #[test]
    fn a_tick_that_asks_only_for_power_takes_no_mutex() {
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        sensors.read_cpu(false, true, 0);
        assert!(
            sensors.mutexes.taken.is_empty(),
            "the SMN mutex is for the temperature reads only"
        );
    }

    /// A failed Tctl read fails the processor source, so that no value is reported as Ok.
    #[test]
    fn a_failed_tctl_read_makes_the_processor_source_fail() {
        // No SMN register answers, so the Tctl read fails.
        let mut sensors = fake_sensors(FakeOpener::with(Config::default()), true, amd_ident());
        assert_eq!(sensors.read_cpu(true, false, 0), CpuHw::default());
        let status = sensors.statuses().cpu_temperature;
        assert_eq!(status, Some(SensorStatus::NoSensor));
        assert_ne!(status, Some(SensorStatus::Ok));
    }

    /// A failed RAPL read in a tick that also asks for the temperature keeps that temperature. The power fields stay
    /// empty, and the processor source stays Ok.
    #[test]
    fn a_failed_rapl_read_keeps_the_temperature_of_the_same_tick() {
        // Tctl and the CCD read through SMN, but the RAPL unit register does not answer.
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        let cpu = sensors.read_cpu(true, true, 0);
        assert_eq!(cpu.tctl_or_package_c, Some(60.0));
        assert_eq!(cpu.temperature_name, "amd:tctl");
        assert_eq!(cpu.ccds, vec![(1, 70.0)]);
        assert_eq!(cpu.package_w, None);
        assert_eq!(cpu.cores_w, None);
        assert_eq!(sensors.statuses().cpu_temperature, Some(SensorStatus::Ok));
    }

    /// A tick that asks only for power fails the processor source when the RAPL read fails, and gives no value.
    #[test]
    fn a_power_only_tick_with_a_failed_rapl_read_makes_the_processor_source_fail() {
        // The RAPL unit register does not answer, and this tick asks for no temperature.
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        assert_eq!(sensors.read_cpu(false, true, 0), CpuHw::default());
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::NoSensor)
        );
    }

    /// A failed package temperature read fails the Intel processor source.
    #[test]
    fn a_failed_package_read_makes_the_intel_processor_source_fail() {
        let mut sensors = fake_sensors(FakeOpener::with(Config::default()), true, intel_ident());
        assert_eq!(sensors.read_cpu(true, false, 0), CpuHw::default());
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::NoSensor)
        );
    }

    /// A missing SMN mutex fails the processor source until it is released, and no module opens for it.
    #[test]
    fn a_missing_pci_mutex_fails_the_processor_source_until_release() {
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        sensors.mutexes.missing = true;
        assert_eq!(sensors.read_cpu(true, false, 0), CpuHw::default());
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::NoSensor)
        );
        assert!(
            sensors.opener.opened.is_empty(),
            "no module opens without the mutex"
        );
    }

    /// The board opens LpcIO, detects the chip and reads its temperatures and fans.
    #[test]
    fn the_board_reads_its_temperatures_and_fans_through_lpcio() {
        let mut sensors = fake_sensors(FakeOpener::with(ite_config()), true, amd_ident());
        let reading = sensors.read_board().expect("the chip answers");
        assert_eq!(reading.chip_id, 0x8689);
        assert_eq!(reading.temps_c, vec![(1, 45.0)]);
        assert_eq!(reading.fans_rpm.len(), 1);
        assert_eq!(sensors.opener.opened, vec![Module::LpcIo]);
        let fans = board_fans(&reading);
        assert_eq!(fans[0].name.as_deref(), Some("ite:8689:fan1"));
        assert_eq!(sensors.statuses().board, Some(SensorStatus::Ok));
    }

    /// A busy Super I/O mutex keeps the last board value for three ticks, and the fourth busy tick gives nothing.
    #[test]
    fn a_busy_mutex_keeps_the_board_reading_for_three_ticks_and_the_fourth_gives_none() {
        let mut sensors = fake_sensors(FakeOpener::with(ite_config()), true, amd_ident());
        let first = sensors.read_board().expect("the chip answers");
        sensors.mutexes.busy = true;
        for _ in 0..3 {
            assert_eq!(
                sensors.read_board(),
                Some(first.clone()),
                "a busy tick keeps the last value"
            );
        }
        assert_eq!(
            sensors.read_board(),
            None,
            "the fourth busy tick gives nothing"
        );
        assert_eq!(
            sensors.statuses().board,
            Some(SensorStatus::Ok),
            "a busy mutex does not fail the source"
        );
        sensors.mutexes.busy = false;
        assert!(sensors.read_board().is_some(), "a free mutex reads again");
    }

    /// A failing chip read leaves the board unavailable with NoSensor until the source is released.
    #[test]
    fn a_failing_chip_read_leaves_the_board_unavailable_until_release() {
        let opener = FakeOpener::with(ite_config());
        let chip_fails = Rc::clone(&opener.chip_fails);
        let mut sensors = fake_sensors(opener, true, amd_ident());
        assert!(sensors.read_board().is_some());
        chip_fails.set(true);
        assert_eq!(sensors.read_board(), None);
        assert_eq!(sensors.statuses().board, Some(SensorStatus::NoSensor));
        // The chip answers again, but the source stays unavailable on the next tick.
        chip_fails.set(false);
        assert_eq!(sensors.read_board(), None);
        assert_eq!(
            sensors.opener.opened.len(),
            1,
            "no reopen before the release"
        );
        sensors.release_board();
        assert!(
            sensors.read_board().is_some(),
            "a release allows one new attempt"
        );
        assert_eq!(sensors.opener.opened.len(), 2);
    }

    /// A release drops the kept board reading, so that a busy tick after it has nothing to keep.
    #[test]
    fn release_board_drops_the_kept_reading() {
        let mut sensors = fake_sensors(FakeOpener::with(ite_config()), true, amd_ident());
        sensors.read_board().expect("the chip answers");
        sensors.release_board();
        sensors.mutexes.busy = true;
        assert_eq!(
            sensors.read_board(),
            None,
            "after a release a busy tick has no value to keep"
        );
    }

    /// A missing Super I/O mutex makes the board NoSensor, and the mutex is tried again only after a release.
    #[test]
    fn a_missing_mutex_reports_no_sensor_and_is_retried_after_release() {
        let mut sensors = fake_sensors(FakeOpener::with(ite_config()), true, amd_ident());
        sensors.mutexes.missing = true;
        assert_eq!(sensors.read_board(), None);
        assert_eq!(sensors.statuses().board, Some(SensorStatus::NoSensor));
        sensors.mutexes.missing = false;
        assert_eq!(
            sensors.read_board(),
            None,
            "the source stays unavailable until a release"
        );
        assert!(
            sensors.opener.opened.is_empty(),
            "no module opens without the mutex"
        );
        sensors.release_board();
        assert!(
            sensors.read_board().is_some(),
            "the release allows one new take"
        );
    }

    /// The memory opens the SMBus module of AMD and reads the hub temperature.
    #[test]
    fn the_memory_hub_is_read_through_the_smbus_module() {
        let mut sensors = fake_sensors(FakeOpener::with(smbus_config()), true, amd_ident());
        assert_eq!(sensors.read_memory(), vec![(0x50, 40.0)]);
        assert_eq!(sensors.opener.opened, vec![Module::SmbusPiix4]);
        assert_eq!(
            sensors.statuses().memory_temperature,
            Some(SensorStatus::Ok)
        );
    }

    /// A bus with no SPD5118 hub is `NoSensor` for the memory source, so the probe is not Ok.
    #[test]
    fn an_smbus_with_no_hub_is_no_sensor_for_memory() {
        let mut sensors = fake_sensors(FakeOpener::with(Config::default()), true, amd_ident());
        assert!(sensors.read_memory().is_empty());
        assert_eq!(
            sensors.statuses().memory_temperature,
            Some(SensorStatus::NoSensor)
        );
    }

    /// Release closes each open handle once, and a second release closes nothing more.
    #[test]
    fn release_closes_each_open_handle_once() {
        let mut sensors = fake_sensors(FakeOpener::with(full_config()), true, amd_ident());
        sensors.read_cpu(true, false, 0);
        sensors.read_board();
        sensors.read_memory();
        let drops = Rc::clone(&sensors.opener.drops);
        assert_eq!(
            drops.get(),
            0,
            "no handle closes while the sources are wanted"
        );
        sensors.release_all();
        assert_eq!(drops.get(), 3, "each open handle closes once");
        sensors.release_all();
        assert_eq!(
            drops.get(),
            3,
            "a release without an open handle closes nothing"
        );
    }

    /// A busy group keeps its last value for three ticks, and then reports nothing until a reading succeeds.
    #[test]
    fn a_busy_group_keeps_the_last_value_for_three_ticks() {
        let last = Some(7u8);
        let mut stale = StaleCount::default();
        assert_eq!(held(&last, &mut stale), Some(7));
        assert_eq!(held(&last, &mut stale), Some(7));
        assert_eq!(held(&last, &mut stale), Some(7));
        assert_eq!(
            held(&last, &mut stale),
            None,
            "the fourth busy tick gives nothing"
        );
        stale.reset();
        assert_eq!(
            held(&last, &mut stale),
            Some(7),
            "a reading starts the count again"
        );
    }

    /// Without a last value a busy group gives nothing at all.
    #[test]
    fn a_busy_group_without_a_last_value_gives_nothing() {
        let mut stale = StaleCount::default();
        assert_eq!(held::<u8>(&None, &mut stale), None);
    }

    /// The thermal probe opens nothing. An elevated process with a supported processor and the module file of that
    /// processor reads the processor temperature, so the source is available (FR-016, ADR 0018).
    #[test]
    fn thermal_probe_is_available_when_elevated_with_the_module_file() {
        let sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        assert_eq!(sensors.thermal_probe(|_| true), Ok(()));
        assert!(
            sensors.opener.opened.is_empty(),
            "the probe opens no module"
        );
    }

    /// Without elevation the processor temperature needs the elevated mode: the reason is NeedsElevation, and no
    /// module is opened.
    #[test]
    fn thermal_probe_asks_for_the_elevated_mode_without_elevation() {
        let sensors = fake_sensors(FakeOpener::with(amd_config()), false, amd_ident());
        assert_eq!(sensors.thermal_probe(|_| true), Err(Reason::NeedsElevation));
        assert!(
            sensors.opener.opened.is_empty(),
            "the probe opens no module"
        );
    }

    /// Without the module file the processor temperature cannot be read, in either mode. The reason is NoSensor, the
    /// closest existing code: no reason means a missing driver.
    #[test]
    fn thermal_probe_without_the_module_file_is_no_sensor_in_either_mode() {
        for elevated in [true, false] {
            let sensors = fake_sensors(FakeOpener::with(amd_config()), elevated, amd_ident());
            assert_eq!(
                sensors.thermal_probe(|_| false),
                Err(Reason::NoSensor),
                "elevated: {elevated}"
            );
        }
    }

    /// The module file that the probe checks is the one of the processor: AMDFamily17 for AMD and IntelMSR for Intel.
    #[test]
    fn thermal_probe_checks_the_module_file_of_the_processor() {
        let asked = RefCell::new(Vec::new());
        let amd = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        assert_eq!(
            amd.thermal_probe(|module| {
                asked.borrow_mut().push(module);
                true
            }),
            Ok(())
        );
        assert_eq!(*asked.borrow(), vec![Module::AmdFamily17]);

        asked.borrow_mut().clear();
        let intel = fake_sensors(FakeOpener::with(ite_config()), true, intel_ident());
        assert_eq!(
            intel.thermal_probe(|module| {
                asked.borrow_mut().push(module);
                true
            }),
            Ok(())
        );
        assert_eq!(*asked.borrow(), vec![Module::IntelMsr]);
    }

    /// A processor outside the supported families has no Tier B temperature: NoSensor, whatever the module files say.
    #[test]
    fn thermal_probe_of_an_unsupported_processor_is_no_sensor() {
        let ident = CpuIdent {
            vendor_amd: true,
            family: 0x10,
            model: 0,
        };
        let sensors = fake_sensors(FakeOpener::with(amd_config()), true, ident);
        assert_eq!(sensors.thermal_probe(|_| true), Err(Reason::NoSensor));
    }

    /// Once the processor source has failed, the thermal probe follows that failure: a DriverMissing source is NoSensor,
    /// although the process is elevated and the module file is there. Before any attempt the module file decides.
    #[test]
    fn a_failed_processor_source_makes_the_thermal_probe_no_sensor() {
        let mut opener = FakeOpener::with(amd_config());
        opener.fail = Some(SensorStatus::DriverMissing);
        let mut sensors = fake_sensors(opener, true, amd_ident());
        let module_file = sensors.thermal_probe(|_| true);
        assert_eq!(
            tier_b_thermal(sensors.statuses().cpu_temperature, module_file),
            Ok(()),
            "never tried: the module file decides"
        );

        assert_eq!(sensors.read_cpu(true, false, 0), CpuHw::default());
        assert_eq!(
            sensors.statuses().cpu_temperature,
            Some(SensorStatus::DriverMissing)
        );
        assert_eq!(
            tier_b_thermal(sensors.statuses().cpu_temperature, module_file),
            Err(Reason::NoSensor),
            "a failed processor source is unavailable"
        );
    }

    /// A processor source that opened keeps the thermal probe available.
    #[test]
    fn an_open_processor_source_keeps_the_thermal_probe_available() {
        let mut sensors = fake_sensors(FakeOpener::with(amd_config()), true, amd_ident());
        assert_eq!(
            sensors.read_cpu(true, false, 0).tctl_or_package_c,
            Some(60.0)
        );
        assert_eq!(sensors.statuses().cpu_temperature, Some(SensorStatus::Ok));
        let module_file = sensors.thermal_probe(|_| true);
        assert_eq!(
            tier_b_thermal(sensors.statuses().cpu_temperature, module_file),
            Ok(())
        );
    }
}
