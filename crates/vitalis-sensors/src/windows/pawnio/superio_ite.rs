//! ITE Super I/O board sensors through the PawnIO `LpcIO` module (architecture Decision 9, contracts.md "ITE read
//! sequence" and "Register formulas").
//!
//! [`IteSuperIo::detect`] finds a supported ITE chip on slot 0x2E, then 0x4E, reads the base of its environment
//! controller and leaves configuration mode. [`IteSuperIo::read`] then reads the temperatures and fan tachometers
//! through the controller's address port (base + 5) and data port (base + 6). Vitalis sends only the entry and exit
//! keys, the LDN select and the index writes that contracts.md lists. It never writes a fan control, PWM, limit or
//! EC register.
//!
//! The caller must hold the `Global\Access_ISABUS.HTP.Method` mutex around every call to [`IteSuperIo::detect`] and
//! [`IteSuperIo::read`], as contracts.md "Shared mutexes" requires. This module takes no mutex itself. When the mutex
//! times out, the caller skips the group for that tick.

// hw_sensors.rs (Tier B) uses this module.
#![allow(dead_code)]

use super::{ModuleCalls, PawnError};

/// IT8689E. Its ID is read from registers 0x20 and 0x21 (LibreHardwareMonitor IT87XX.cs, the it87 Linux driver).
const IT8689E: u16 = 0x8689;
/// IT87952E, the second chip with a known register map (LibreHardwareMonitor IT87XX.cs, the it87 Linux driver).
const IT87952E: u16 = 0x8695;

/// The LpcIO module functions that this file calls (contracts.md "Allowed module functions").
const SELECT_SLOT: &str = "ioctl_select_slot";
const PIO_INB: &str = "ioctl_pio_inb";
const PIO_OUTB: &str = "ioctl_pio_outb";
const SUPERIO_INW: &str = "ioctl_superio_inw";
const SUPERIO_OUTB: &str = "ioctl_superio_outb";
const FIND_BARS: &str = "ioctl_find_bars";

/// Chip ID, 16 bits: register 0x20 is the high byte and 0x21 the low byte (LibreHardwareMonitor IT87XX.cs, the it87
/// Linux driver).
const REG_CHIP_ID: u64 = 0x20;
/// Logical device select. Writing `LDN_ENVIRONMENT` here selects the environment controller (IT87XX.cs, it87 driver).
const REG_LDN_SELECT: u64 = 0x07;
/// The logical device number of the environment controller (IT87XX.cs, it87 driver).
const LDN_ENVIRONMENT: u64 = 0x04;
/// Base address of the selected logical device, 16 bits: register 0x60 is the high byte and 0x61 the low byte
/// (IT87XX.cs, it87 driver).
const REG_ENV_BASE: u64 = 0x60;
/// Configuration exit: register 0x02 is written with `CONFIG_EXIT_VALUE` (IT87XX.cs, it87 driver).
const REG_CONFIG_EXIT: u64 = 0x02;
/// The value written to `REG_CONFIG_EXIT` to leave configuration mode (IT87XX.cs, it87 driver).
const CONFIG_EXIT_VALUE: u64 = 0x02;
/// Offset of the environment controller's address (index) port from its base (IT87XX.cs, it87 driver).
const ENV_INDEX_OFFSET: u64 = 5;
/// Offset of the environment controller's data port from its base (IT87XX.cs, it87 driver).
const ENV_DATA_OFFSET: u64 = 6;
/// First temperature register. Temperature i (from 0) is at 0x29 + i, a signed byte (IT87XX.cs, it87 driver).
const REG_TEMP_BASE: u64 = 0x29;
/// Low byte of the tachometer of each fan header, in header order (IT87XX.cs, it87 driver).
static FAN_LOW: [u64; 6] = [0x0D, 0x0E, 0x0F, 0x80, 0x82, 0x4C];
/// High byte of the tachometer of each fan header, in header order (IT87XX.cs, it87 driver).
static FAN_HIGH: [u64; 6] = [0x18, 0x19, 0x1A, 0x81, 0x83, 0x4D];

/// One Super I/O slot as `ioctl_select_slot` numbers it.
#[derive(Clone, Copy)]
struct Slot {
    /// The `ioctl_select_slot` argument: 0 for the index port 0x2E, 1 for the index port 0x4E.
    number: u64,
    /// The index port, where the entry key is written.
    port: u64,
    /// The entry key: 0x87, 0x01, 0x55, then 0x55 on 0x2E or 0xAA on 0x4E (LibreHardwareMonitor IT87XX.cs, it87 driver).
    key: [u64; 4],
}

/// The slots, in the order that detection tries them.
const SLOTS: [Slot; 2] = [
    Slot {
        number: 0,
        port: 0x2E,
        key: [0x87, 0x01, 0x55, 0x55],
    },
    Slot {
        number: 1,
        port: 0x4E,
        key: [0x87, 0x01, 0x55, 0xAA],
    },
];

/// The temperature and fan header counts of one supported chip.
#[derive(Clone, Copy, Debug)]
struct ChipMap {
    temps: usize,
    fans: usize,
}

/// The register map of a supported chip, or `None` for any other chip ID.
fn chip_map(chip_id: u16) -> Option<ChipMap> {
    match chip_id {
        IT8689E => Some(ChipMap { temps: 6, fans: 6 }),
        IT87952E => Some(ChipMap { temps: 3, fans: 3 }),
        _ => None,
    }
}

/// Why `IteSuperIo::detect` failed. `Module` is a failed module call, and the other two are the outcomes of the probe.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DetectError {
    /// A module call failed.
    Module(PawnError),
    /// No supported chip answered on slot 0x2E or 0x4E, or the base of its environment controller is not usable.
    NotFound,
    /// A chip answered with an ID that this module does not support.
    Unsupported(u16),
}

impl From<PawnError> for DetectError {
    fn from(error: PawnError) -> Self {
        DetectError::Module(error)
    }
}

impl DetectError {
    /// The sensor status of this failure. A failed module call keeps its own status (contracts.md "State
    /// Transitions"), a missing chip is `NoSensor`, and an unsupported chip is `Unsupported`.
    pub fn status(&self) -> crate::SensorStatus {
        match self {
            DetectError::Module(error) => error.status(),
            DetectError::NotFound => crate::SensorStatus::NoSensor,
            DetectError::Unsupported(_) => crate::SensorStatus::Unsupported,
        }
    }
}

/// One reading of the board. Indexes are 1-based, as the zone and fan ids of contracts.md ("Sensor ids") number them.
#[derive(Clone, Debug, PartialEq)]
pub struct IteReading {
    /// The chip ID, for example 0x8689.
    pub chip_id: u16,
    /// Board temperatures in degrees Celsius, as (index, value). Only valid readings are listed.
    pub temps_c: Vec<(u32, f32)>,
    /// Fan speeds in RPM, as (index, value). A header is listed once it has spun, and reads 0 while it is stopped.
    pub fans_rpm: Vec<(u32, f32)>,
}

/// A Super I/O chip that the board source reads. This is the seam for Nuvoton and Fintek chips, which are not
/// supported yet. The read is generic over the module, so the trait is used with static dispatch only.
pub trait SuperIoChip {
    /// The chip ID read at detection, for example 0x8689.
    fn chip_id(&self) -> u16;

    /// Reads the temperatures and fans of the chip through the module.
    fn read<M: ModuleCalls>(&mut self, module: &mut M) -> Result<IteReading, PawnError>;
}

/// An ITE chip found by `detect`: its slot, its ID, the base of its environment controller, and the fan headers that
/// have spun since detection.
#[derive(Debug)]
pub struct IteSuperIo {
    /// The `ioctl_select_slot` number of the slot (0 or 1).
    slot: u64,
    chip_id: u16,
    /// The base of the environment controller, from LDN 0x04 register 0x60.
    env_base: u16,
    map: ChipMap,
    /// A fan header is listed once it has reported more than 0 rpm since detection, and stays listed afterwards.
    fan_seen: [bool; 6],
}

impl IteSuperIo {
    /// Finds a supported ITE chip on slot 0x2E, then 0x4E, and reads the base of its environment controller.
    ///
    /// A slot whose chip is unsupported, or whose probe fails, does not stop the scan: the next slot is tried, and the
    /// first chip that is supported is returned. The first error is returned only when no slot has a supported chip.
    ///
    /// The caller holds the `Access_ISABUS` mutex around this call. Configuration mode is left on every path after the
    /// entry keys were sent, so a failed call never leaves the chip in it.
    pub fn detect<M: ModuleCalls>(module: &mut M) -> Result<Self, DetectError> {
        let mut first_error: Option<DetectError> = None;
        for slot in SLOTS {
            match probe_slot(module, slot) {
                Ok(Some(chip)) => return Ok(chip),
                Ok(None) => {}
                Err(error) => first_error = first_error.or(Some(error)),
            }
        }
        Err(first_error.unwrap_or(DetectError::NotFound))
    }

    /// Reads the temperatures and fan tachometers. Each sensor register is written to the index port (base + 5) and
    /// its value is read from the data port (base + 6).
    ///
    /// The caller holds the `Access_ISABUS` mutex around this call, as it does for [`IteSuperIo::detect`].
    pub fn read<M: ModuleCalls>(&mut self, module: &mut M) -> Result<IteReading, PawnError> {
        let mut temps_c = Vec::new();
        for index in 0..self.map.temps {
            let raw = self.sensor(module, REG_TEMP_BASE + index as u64)?;
            // A temperature is a signed byte, and only 0 < v < 127 is a reading.
            let value = i8::from_ne_bytes([raw]);
            if (1..127).contains(&value) {
                temps_c.push((index as u32 + 1, f32::from(value)));
            }
        }

        let mut fans_rpm = Vec::new();
        let headers = FAN_LOW.iter().zip(FAN_HIGH.iter()).take(self.map.fans);
        for (index, (low_reg, high_reg)) in headers.enumerate() {
            let low = self.sensor(module, *low_reg)?;
            let high = self.sensor(module, *high_reg)?;
            let count = u64::from(low) | (u64::from(high) << 8);
            let rpm = fan_rpm(count);
            if rpm > 0.0 {
                self.fan_seen[index] = true;
            }
            if self.fan_seen[index] {
                fans_rpm.push((index as u32 + 1, rpm));
            }
        }

        Ok(IteReading {
            chip_id: self.chip_id,
            temps_c,
            fans_rpm,
        })
    }

    /// Reads one environment controller register: the register number goes to the index port, then the data port is
    /// read.
    fn sensor<M: ModuleCalls>(&self, module: &mut M, register: u64) -> Result<u8, PawnError> {
        let base = u64::from(self.env_base);
        call_none(module, PIO_OUTB, &[base + ENV_INDEX_OFFSET, register])?;
        let value = call_one(module, PIO_INB, &[base + ENV_DATA_OFFSET])?;
        byte(value)
    }
}

impl SuperIoChip for IteSuperIo {
    fn chip_id(&self) -> u16 {
        self.chip_id
    }

    fn read<M: ModuleCalls>(&mut self, module: &mut M) -> Result<IteReading, PawnError> {
        IteSuperIo::read(self, module)
    }
}

/// Probes one slot. `Ok(None)` means that no chip answered there, so the next slot is tried.
fn probe_slot<M: ModuleCalls>(
    module: &mut M,
    slot: Slot,
) -> Result<Option<IteSuperIo>, DetectError> {
    call_none(module, SELECT_SLOT, &[slot.number])?;
    let body = match enter_config(module, slot) {
        Ok(()) => identify(module, slot),
        Err(error) => Err(error),
    };
    // The exit runs after every path that sent the entry keys, so the chip is never left in configuration mode.
    let exit = call_none(module, SUPERIO_OUTB, &[REG_CONFIG_EXIT, CONFIG_EXIT_VALUE]);
    let chip = body?;
    exit?;
    Ok(chip)
}

/// Reads the chip ID in configuration mode, then the base of the environment controller. `Ok(None)` is an empty slot.
fn identify<M: ModuleCalls>(module: &mut M, slot: Slot) -> Result<Option<IteSuperIo>, DetectError> {
    let raw_id = call_one(module, SUPERIO_INW, &[REG_CHIP_ID])?;
    let chip_id = u16::try_from(raw_id).map_err(|_| PawnError::BadOutput)?;
    // 0x0000, 0xFFFF and 0x00FF mean that no chip answered on this slot.
    if matches!(chip_id, 0x0000 | 0xFFFF | 0x00FF) {
        return Ok(None);
    }
    let map = chip_map(chip_id).ok_or(DetectError::Unsupported(chip_id))?;
    call_none(module, FIND_BARS, &[])?;
    call_none(module, SUPERIO_OUTB, &[REG_LDN_SELECT, LDN_ENVIRONMENT])?;
    let raw_base = call_one(module, SUPERIO_INW, &[REG_ENV_BASE])?;
    let env_base = u16::try_from(raw_base).map_err(|_| PawnError::BadOutput)?;
    // A base below 0x100 is not an I/O port of the chip. LpcIO ignores such BARs as well.
    if env_base < 0x100 {
        return Err(DetectError::NotFound);
    }
    Ok(Some(IteSuperIo {
        slot: slot.number,
        chip_id,
        env_base,
        map,
        fan_seen: [false; 6],
    }))
}

/// Sends the four entry key bytes to the index port of the slot.
fn enter_config<M: ModuleCalls>(module: &mut M, slot: Slot) -> Result<(), DetectError> {
    for key_byte in slot.key {
        call_none(module, PIO_OUTB, &[slot.port, key_byte])?;
    }
    Ok(())
}

/// Calls a module function that returns nothing.
fn call_none<M: ModuleCalls>(module: &mut M, name: &str, args: &[u64]) -> Result<(), PawnError> {
    module.call(name, args, 0).map(|_| ())
}

/// Calls a module function that returns one value. A reply without a value is a bad output.
fn call_one<M: ModuleCalls>(module: &mut M, name: &str, args: &[u64]) -> Result<u64, PawnError> {
    let values = module.call(name, args, 1)?;
    values.first().copied().ok_or(PawnError::BadOutput)
}

/// A register value as a byte. A value above 0xFF is a bad output.
fn byte(value: u64) -> Result<u8, PawnError> {
    u8::try_from(value).map_err(|_| PawnError::BadOutput)
}

/// The RPM of one tachometer count: 1.35e6 / (count × 2) when 0x3F < count < 0xFFFF, otherwise 0.
fn fan_rpm(count: u64) -> f32 {
    if (0x40..0xFFFF).contains(&count) {
        1_350_000.0 / (count as f32 * 2.0)
    } else {
        0.0
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    // NTSTATUS values that the module returns for the cases that the fake models.
    const STATUS_UNSUCCESSFUL: u32 = 0xC000_0001;
    const STATUS_DEVICE_NOT_READY: u32 = 0xC000_00A3;
    const STATUS_INVALID_PARAMETER: u32 = 0xC000_000D;
    const STATUS_ACCESS_DENIED: u32 = 0xC000_0022;
    const STATUS_NOT_SUPPORTED: u32 = 0xC000_00BB;

    fn denied() -> PawnError {
        PawnError::Failed(STATUS_ACCESS_DENIED)
    }

    /// One chip behind a slot: its ID, the base of its environment controller, and the controller's registers.
    struct FakeChip {
        id: u16,
        env_base: u16,
        env: Vec<u8>,
    }

    fn fake_chip(id: u16, env_base: u16) -> FakeChip {
        FakeChip {
            id,
            env_base,
            env: vec![0; 256],
        }
    }

    /// A fake of the LpcIO module with up to one chip per slot. It keeps the module state (selected slot, configuration
    /// mode, key progress, LDN, BARs and the index of the environment controller) and records every call.
    #[derive(Default)]
    struct FakeLpcIo {
        chips: [Option<FakeChip>; 2],
        /// Every call with its arguments, in order.
        calls: Vec<(String, Vec<u64>)>,
        /// The selected slot, set by `ioctl_select_slot`.
        slot: Option<usize>,
        /// True after the four entry key bytes, until the exit.
        config: bool,
        /// How many entry key bytes have matched so far.
        key_pos: usize,
        /// The logical device selected through register 0x07.
        ldn: u64,
        /// The ports that `ioctl_find_bars` allowed, as 8-byte block bases.
        bars: Vec<u64>,
        /// The register that the environment controller's address port holds.
        env_index: u64,
        /// When set, every call with this name fails with `STATUS_UNSUCCESSFUL`.
        fail_name: Option<&'static str>,
    }

    impl FakeLpcIo {
        /// A fake with one chip on `slot`.
        fn with_chip(slot: usize, id: u16, env_base: u16) -> Self {
            let mut chips: [Option<FakeChip>; 2] = [None, None];
            chips[slot] = Some(fake_chip(id, env_base));
            Self {
                chips,
                ..Self::default()
            }
        }

        /// Sets one register of the environment controller of the chip on `slot`.
        fn set_env(&mut self, slot: usize, register: usize, value: u8) {
            if let Some(chip) = self.chips[slot].as_mut() {
                chip.env[register] = value;
            }
        }

        /// Sets the tachometer of fan header `header` (from 0) on the chip of `slot`.
        fn set_fan(&mut self, slot: usize, header: usize, count: u16) {
            self.set_env(slot, FAN_LOW[header] as usize, (count & 0xFF) as u8);
            self.set_env(slot, FAN_HIGH[header] as usize, (count >> 8) as u8);
        }

        /// The chip of the selected slot, if there is one.
        fn chip(&self) -> Option<&FakeChip> {
            self.slot.and_then(|slot| self.chips.get(slot)?.as_ref())
        }

        /// The base of the selected chip's environment controller.
        fn env_base(&self) -> Option<u64> {
            self.chip().map(|chip| u64::from(chip.env_base))
        }

        /// The index port of the selected slot.
        fn index_port(&self) -> Option<u64> {
            match self.slot {
                Some(0) => Some(0x2E),
                Some(1) => Some(0x4E),
                _ => None,
            }
        }

        /// Whether a port is allowed: its 8-byte block must be a BAR that `ioctl_find_bars` found.
        fn port_allowed(&self, port: u64) -> bool {
            self.bars.contains(&(port & 0xFFF8))
        }

        fn select_slot(&mut self, slot: u64) -> Result<Vec<u64>, PawnError> {
            match slot {
                0 | 1 => {
                    // Like the module's reset(): the BARs go, and the chip of the new slot starts in normal mode.
                    self.slot = Some(slot as usize);
                    self.config = false;
                    self.key_pos = 0;
                    self.bars.clear();
                    self.env_index = 0;
                    Ok(Vec::new())
                }
                _ => Err(PawnError::Failed(STATUS_INVALID_PARAMETER)),
            }
        }

        /// Counts the entry key bytes. The fourth byte switches the chip to configuration mode.
        fn accept_key_byte(&mut self, value: u64) {
            let last = if self.slot == Some(1) { 0xAA } else { 0x55 };
            let key = [0x87, 0x01, 0x55, last];
            if key.get(self.key_pos) == Some(&value) {
                self.key_pos += 1;
            } else {
                self.key_pos = 0;
            }
            if self.key_pos == key.len() {
                self.config = true;
                self.key_pos = 0;
            }
        }

        fn pio_outb(&mut self, port: u64, value: u64) -> Result<Vec<u64>, PawnError> {
            if Some(port) == self.index_port() {
                // On the index port only the entry key counts, and only outside configuration mode.
                if !self.config {
                    self.accept_key_byte(value);
                }
                return Ok(Vec::new());
            }
            let base = self.env_base().ok_or_else(denied)?;
            if !self.port_allowed(port) {
                return Err(denied());
            }
            if port == base + ENV_INDEX_OFFSET {
                self.env_index = value;
            }
            // A write to the data port (base + 6) is accepted here, so that the call log shows it.
            Ok(Vec::new())
        }

        fn pio_inb(&self, port: u64) -> Result<Vec<u64>, PawnError> {
            let base = self.env_base().ok_or_else(denied)?;
            if !self.port_allowed(port) {
                return Err(denied());
            }
            let value = if port == base + ENV_INDEX_OFFSET {
                self.env_index
            } else if port == base + ENV_DATA_OFFSET {
                let register = usize::try_from(self.env_index).unwrap_or(0);
                self.chip()
                    .and_then(|chip| chip.env.get(register).copied())
                    .map_or(0, u64::from)
            } else {
                0
            };
            Ok(vec![value])
        }

        fn superio_inb(&self, register: u64) -> u64 {
            match self.chip() {
                Some(chip) if self.config => match register {
                    0x07 => self.ldn,
                    0x20 => u64::from(chip.id >> 8),
                    0x21 => u64::from(chip.id & 0xFF),
                    0x60 if self.ldn == LDN_ENVIRONMENT => u64::from(chip.env_base >> 8),
                    0x61 if self.ldn == LDN_ENVIRONMENT => u64::from(chip.env_base & 0xFF),
                    _ => 0,
                },
                // Outside configuration mode, or with no chip on the slot, the bus floats and reads 0xFF.
                _ => 0xFF,
            }
        }

        /// Reads a 16-bit value the way the module does: the high byte at `register`, the low byte at `register + 1`.
        fn superio_inw(&self, register: u64) -> u64 {
            (self.superio_inb(register) << 8) | self.superio_inb(register + 1)
        }

        fn superio_outb(&mut self, register: u64, value: u64) -> Result<Vec<u64>, PawnError> {
            if self.slot.is_none() {
                return Err(PawnError::Failed(STATUS_DEVICE_NOT_READY));
            }
            match (register, value) {
                (0x07, ldn) => self.ldn = ldn,
                (0x02, 0x02) => self.config = false,
                _ => {}
            }
            Ok(Vec::new())
        }

        fn find_bars(&mut self) -> Result<Vec<u64>, PawnError> {
            if self.slot.is_none() {
                return Err(PawnError::Failed(STATUS_DEVICE_NOT_READY));
            }
            self.bars.clear();
            let env_base = self.chip().map_or(0, |chip| chip.env_base);
            if (0x100..0xFFFF).contains(&env_base) {
                self.bars.push(u64::from(env_base) & 0xFFF8);
            }
            // The module's scan selects every LDN and leaves the last one (0xFE) selected.
            self.ldn = 0xFE;
            Ok(Vec::new())
        }
    }

    impl ModuleCalls for FakeLpcIo {
        fn call(
            &mut self,
            name: &str,
            args: &[u64],
            out_len: usize,
        ) -> Result<Vec<u64>, PawnError> {
            self.calls.push((name.to_string(), args.to_vec()));
            if self.fail_name.is_some_and(|fail| fail == name) {
                return Err(PawnError::Failed(STATUS_UNSUCCESSFUL));
            }
            let reply = match (name, args) {
                ("ioctl_select_slot", [slot]) => self.select_slot(*slot),
                ("ioctl_pio_outb", [port, val]) => self.pio_outb(*port, *val),
                ("ioctl_pio_inb", [port]) => self.pio_inb(*port),
                ("ioctl_superio_inw", [reg]) => Ok(vec![self.superio_inw(*reg)]),
                ("ioctl_superio_inb", [reg]) => Ok(vec![self.superio_inb(*reg)]),
                ("ioctl_superio_outb", [reg, val]) => self.superio_outb(*reg, *val),
                ("ioctl_find_bars", []) => self.find_bars(),
                _ => Err(PawnError::Failed(STATUS_NOT_SUPPORTED)),
            };
            Ok(reply?.into_iter().take(out_len).collect())
        }
    }

    /// The values that `ioctl_pio_outb` wrote to `port`, in order.
    fn writes_to(calls: &[(String, Vec<u64>)], port: u64) -> Vec<u64> {
        let mut values = Vec::new();
        for (name, args) in calls {
            if name.as_str() == "ioctl_pio_outb" && args.first() == Some(&port) {
                values.extend(args.get(1).copied());
            }
        }
        values
    }

    /// The arguments of the last `ioctl_superio_outb` call.
    fn last_superio_write(calls: &[(String, Vec<u64>)]) -> Option<Vec<u64>> {
        let mut last = None;
        for (name, args) in calls {
            if name.as_str() == "ioctl_superio_outb" {
                last = Some(args.clone());
            }
        }
        last
    }

    /// Asserts that every call is an allowed module function, and that the only writes are the entry key on
    /// `index_port`, index writes to `base + 5`, and the LDN select and exit writes of `ioctl_superio_outb`.
    fn assert_only_allowed(calls: &[(String, Vec<u64>)], index_port: u64, base: u64, key: &[u64]) {
        const ALLOWED: [&str; 7] = [
            "ioctl_select_slot",
            "ioctl_pio_outb",
            "ioctl_pio_inb",
            "ioctl_superio_inw",
            "ioctl_superio_inb",
            "ioctl_superio_outb",
            "ioctl_find_bars",
        ];
        for (name, args) in calls {
            let name = name.as_str();
            assert!(
                ALLOWED.contains(&name),
                "{name} is not an allowed module function"
            );
            if name == "ioctl_pio_outb" {
                let port = args.first().copied();
                assert!(
                    port == Some(index_port) || port == Some(base + 5),
                    "write to {port:?}"
                );
            }
            if name == "ioctl_pio_inb" {
                assert_eq!(
                    args.first().copied(),
                    Some(base + 6),
                    "reads use the data port"
                );
            }
            if name == "ioctl_superio_outb" {
                let allowed = matches!(args.as_slice(), [0x07, 4] | [0x02, 2]);
                assert!(allowed, "superio write {args:?} is not allowed");
            }
        }
        let keys = writes_to(calls, index_port);
        assert_eq!(keys, key, "only the entry key is written to the index port");
    }

    fn assert_close(actual: f32, expected: f32) {
        assert!(
            (actual - expected).abs() < 0.01,
            "{actual} is not {expected}"
        );
    }

    #[test]
    fn chip_on_slot_one_is_found_when_slot_zero_is_empty() {
        let mut module = FakeLpcIo::with_chip(1, 0x8689, 0x0290);
        let chip = IteSuperIo::detect(&mut module).expect("the chip on 0x4E is found");
        assert_eq!(chip.slot, 1);
        assert_eq!(chip.chip_id, 0x8689);
        assert_eq!(chip.env_base, 0x0290);
        assert_eq!(
            writes_to(&module.calls, 0x2E),
            [0x87, 0x01, 0x55, 0x55],
            "slot 0 was probed first"
        );
        assert_eq!(writes_to(&module.calls, 0x4E), [0x87, 0x01, 0x55, 0xAA]);
    }

    #[test]
    fn chip_on_slot_zero_is_found_first_and_slot_one_is_not_tried() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0290);
        let chip = IteSuperIo::detect(&mut module).expect("the chip on 0x2E is found");
        assert_eq!(chip.slot, 0);
        assert_eq!(writes_to(&module.calls, 0x2E), [0x87, 0x01, 0x55, 0x55]);
        assert!(writes_to(&module.calls, 0x4E).is_empty());
    }

    #[test]
    fn a_zero_id_on_slot_zero_moves_on_to_slot_one() {
        let mut module = FakeLpcIo {
            chips: [
                Some(fake_chip(0x0000, 0x0290)),
                Some(fake_chip(0x8689, 0x0A00)),
            ],
            ..Default::default()
        };
        let chip = IteSuperIo::detect(&mut module).expect("the chip on 0x4E is found");
        assert_eq!(chip.slot, 1);
        assert_eq!(writes_to(&module.calls, 0x2E), [0x87, 0x01, 0x55, 0x55]);
        assert_eq!(writes_to(&module.calls, 0x4E), [0x87, 0x01, 0x55, 0xAA]);
        assert!(!module.config, "configuration mode is left");
    }

    #[test]
    fn an_unsupported_chip_on_slot_zero_does_not_stop_the_scan() {
        let mut module = FakeLpcIo {
            chips: [
                Some(fake_chip(0x1234, 0x0290)),
                Some(fake_chip(0x8689, 0x0A00)),
            ],
            ..Default::default()
        };
        let chip = IteSuperIo::detect(&mut module).expect("the chip on 0x4E is found");
        assert_eq!(chip.slot, 1);
        assert_eq!(chip.chip_id, 0x8689);
        assert_eq!(writes_to(&module.calls, 0x4E), [0x87, 0x01, 0x55, 0xAA]);
        assert!(!module.config, "configuration mode is left");
    }

    #[test]
    fn empty_ids_on_both_slots_are_not_found() {
        let mut module = FakeLpcIo::with_chip(0, 0x00FF, 0x0290);
        assert_eq!(
            IteSuperIo::detect(&mut module).err(),
            Some(DetectError::NotFound)
        );
        assert_eq!(
            writes_to(&module.calls, 0x4E),
            [0x87, 0x01, 0x55, 0xAA],
            "slot 1 was probed"
        );
        assert!(!module.config, "configuration mode is left");
    }

    #[test]
    fn no_chip_on_either_slot_is_not_found() {
        let mut module = FakeLpcIo::default();
        assert_eq!(
            IteSuperIo::detect(&mut module).err(),
            Some(DetectError::NotFound)
        );
    }

    #[test]
    fn chips_other_than_the_two_supported_ids_are_unsupported_and_leave_config_mode() {
        for id in [0x8790, 0x8733, 0x1234] {
            let mut module = FakeLpcIo::with_chip(0, id, 0x0290);
            assert_eq!(
                IteSuperIo::detect(&mut module).err(),
                Some(DetectError::Unsupported(id))
            );
            assert!(!module.config, "configuration mode is left");
            assert_eq!(last_superio_write(&module.calls), Some(vec![0x02, 0x02]));
        }
    }

    #[test]
    fn a_base_below_0x100_is_not_found_and_leaves_config_mode() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0080);
        assert_eq!(
            IteSuperIo::detect(&mut module).err(),
            Some(DetectError::NotFound)
        );
        assert!(!module.config, "configuration mode is left");
        assert_eq!(last_superio_write(&module.calls), Some(vec![0x02, 0x02]));
    }

    #[test]
    fn a_failed_call_after_entry_still_leaves_config_mode() {
        let mut module = FakeLpcIo {
            fail_name: Some("ioctl_find_bars"),
            ..FakeLpcIo::with_chip(0, 0x8689, 0x0290)
        };
        let failure = IteSuperIo::detect(&mut module).err();
        assert_eq!(
            failure,
            Some(DetectError::Module(PawnError::Failed(STATUS_UNSUCCESSFUL)))
        );
        assert!(!module.config, "configuration mode is left");
        assert_eq!(last_superio_write(&module.calls), Some(vec![0x02, 0x02]));
    }

    #[test]
    fn detect_and_two_reads_issue_only_the_allowed_calls_and_writes() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0290);
        module.set_env(0, 0x29, 0x2D);
        let mut chip = IteSuperIo::detect(&mut module).expect("the chip is found");
        let detect_calls = module.calls.clone();
        assert!(!module.config, "configuration mode is left by detect");
        assert_eq!(last_superio_write(&detect_calls), Some(vec![0x02, 0x02]));
        chip.read(&mut module).expect("the first read succeeds");
        chip.read(&mut module).expect("the second read succeeds");
        assert_only_allowed(&module.calls, 0x2E, 0x0290, &[0x87, 0x01, 0x55, 0x55]);
        assert!(!module.config, "no read enters configuration mode");
    }

    #[test]
    fn it8689e_reads_valid_temperatures_and_drops_invalid_bytes() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0290);
        module.set_env(0, 0x29, 0x2D); // 45 C, temperature 1
        module.set_env(0, 0x2A, 0x00); // 0: invalid
        module.set_env(0, 0x2B, 0x7F); // 127: invalid
        module.set_env(0, 0x2C, 0xFF); // -1: invalid
        module.set_env(0, 0x2D, 0x32); // 50 C, temperature 5
        module.set_env(0, 0x2E, 0x80); // -128: invalid
        let mut chip = IteSuperIo::detect(&mut module).expect("the chip is found");
        let reading = chip.read(&mut module).expect("the read succeeds");
        assert_eq!(reading.chip_id, 0x8689);
        assert_eq!(reading.temps_c, [(1, 45.0), (5, 50.0)]);
    }

    #[test]
    fn it87952e_reads_three_temperatures_and_three_fans() {
        let mut module = FakeLpcIo::with_chip(0, 0x8695, 0x0290);
        module.set_env(0, 0x29, 0x2A); // 42 C, temperature 1
        module.set_env(0, 0x2C, 0x2A); // a fourth temperature register, not read on this chip
        module.set_fan(0, 3, 0x0200); // a fourth fan header, not read on this chip
        let mut chip = IteSuperIo::detect(&mut module).expect("the chip is found");
        let reading = chip.read(&mut module).expect("the read succeeds");
        assert_eq!(reading.chip_id, 0x8695);
        assert_eq!(reading.temps_c, [(1, 42.0)]);
        assert!(reading.fans_rpm.is_empty());
    }

    #[test]
    fn a_fan_count_converts_to_rpm() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0290);
        module.set_fan(0, 0, 0x0200);
        let mut chip = IteSuperIo::detect(&mut module).expect("the chip is found");
        let reading = chip.read(&mut module).expect("the read succeeds");
        assert_eq!(reading.fans_rpm.len(), 1);
        assert_eq!(reading.fans_rpm[0].0, 1);
        assert_close(reading.fans_rpm[0].1, 1_350_000.0 / 1024.0);
    }

    #[test]
    fn fan_rpm_follows_the_formula_and_its_limits() {
        assert_close(fan_rpm(0x0200), 1_350_000.0 / 1024.0);
        assert_close(fan_rpm(0x40), 1_350_000.0 / 128.0);
        assert_eq!(fan_rpm(0x3F), 0.0);
        assert_eq!(fan_rpm(0xFFFF), 0.0);
    }

    #[test]
    fn a_fan_header_is_listed_once_it_has_spun_and_stays_listed_at_zero() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0290);
        let mut chip = IteSuperIo::detect(&mut module).expect("the chip is found");

        let idle = chip.read(&mut module).expect("the first read succeeds");
        assert!(
            idle.fans_rpm.is_empty(),
            "a header that never spun stays hidden"
        );

        module.set_fan(0, 0, 0x0200);
        let spinning = chip.read(&mut module).expect("the second read succeeds");
        assert_eq!(spinning.fans_rpm.len(), 1);

        module.set_fan(0, 0, 0x0000);
        let stopped = chip.read(&mut module).expect("the third read succeeds");
        assert_eq!(stopped.fans_rpm.len(), 1, "a stopped header stays listed");
        assert_eq!(stopped.fans_rpm[0].1, 0.0);
    }

    #[test]
    fn the_chip_is_read_through_the_superio_chip_trait() {
        let mut module = FakeLpcIo::with_chip(0, 0x8689, 0x0290);
        module.set_env(0, 0x29, 0x2D);
        let mut chip = IteSuperIo::detect(&mut module).expect("the chip is found");
        assert_eq!(SuperIoChip::chip_id(&chip), 0x8689);
        let reading = SuperIoChip::read(&mut chip, &mut module).expect("the read succeeds");
        assert_eq!(reading.temps_c, [(1, 45.0)]);
    }

    #[test]
    fn detect_errors_map_to_sensor_statuses() {
        assert_eq!(
            DetectError::Module(PawnError::AccessDenied).status(),
            crate::SensorStatus::NeedsElevation
        );
        assert_eq!(
            DetectError::NotFound.status(),
            crate::SensorStatus::NoSensor
        );
        assert_eq!(
            DetectError::Unsupported(0x8790).status(),
            crate::SensorStatus::Unsupported
        );
    }
}
