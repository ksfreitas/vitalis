//! DDR5 module temperatures from SPD5118 hubs (architecture Decision 10, contracts.md "Register formulas").
//!
//! The SMBus module of PawnIO (`SmbusPIIX4` on AMD, `SmbusI801` on Intel) reaches the hubs at 0x50 to 0x57. The
//! temperature layout follows the Linux `spd5118` hwmon driver (`drivers/hwmon/spd5118.c`): register 0x31 holds an
//! 11-bit two's-complement field in bits 12:2, at 0.25 C per count. The byte order of the hubs is to be confirmed on
//! hardware (plan T006, not run).
//!
//! Callers must hold the `Access_SMBUS.HTP.Method` mutex around [`Spd5118::detect`] and [`Spd5118::read`]
//! (contracts.md "Shared mutexes"). [`Spd5118::read`] runs only while the Memory or Temperature panel is open,
//! because the planner adds MEM_TEMP only then. This module makes reads only: word reads of registers 0x00 and 0x31,
//! and port selects that keep or restore the port.

// hw_sensors.rs (Tier B) uses this module.
#![allow(dead_code)]

use super::{ModuleCalls, PawnError};
use crate::SensorStatus;

/// The first and last SMBus address of an SPD5118 hub.
const FIRST_ADDR: u8 = 0x50;
const LAST_ADDR: u8 = 0x57;

/// The module functions this file calls (contracts.md "Allowed module functions").
const SMBUS_XFER: &str = "ioctl_smbus_xfer";
const PORT_SELECT: &str = "ioctl_piix4_port_sel";

/// The arguments of `ioctl_smbus_xfer` are [address, 1 = read, register, protocol]. Only reads are built here.
const SMBUS_READ: u64 = 1;
/// The SMBus WORD_DATA protocol. The module returns the word in out[0], with the first byte of the transfer in the
/// low byte.
const PROTOCOL_WORD_DATA: u64 = 3;

/// Register 0x00 holds the device type, which the probe reads as a word.
const REG_DEVICE_TYPE: u64 = 0x00;
/// Register 0x31 holds the temperature word.
const REG_TEMPERATURE: u64 = 0x31;

/// The device-type word of a hub whose bytes are not swapped, as the module returns it (register 0x00 in the low
/// byte).
const TYPE_AS_READ: u16 = 0x5118;
/// The same two bytes in reverse order. A hub that answers with this word has its bytes swapped, so every word read
/// from it is byte-swapped back before decoding.
const TYPE_SWAPPED: u16 = 0x1851;

/// `ioctl_piix4_port_sel` with -1 (`u64::MAX` as the module reads it) changes nothing and returns the selected port.
const KEEP_PORT: u64 = u64::MAX;

/// The range of a valid reading, in degrees Celsius.
const TEMP_MIN_C: f32 = -40.0;
const TEMP_MAX_C: f32 = 125.0;

/// The failure of [`Spd5118::detect`]. A failed module call keeps its own status, and a bus with no hub is `NoSensor`,
/// as the board path does (`superio_ite::DetectError::NotFound`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DetectError {
    /// A module call failed.
    Module(PawnError),
    /// No SPD5118 hub answered on 0x50 to 0x57.
    NotFound,
}

impl DetectError {
    /// The sensor status of this failure.
    pub fn status(&self) -> SensorStatus {
        match self {
            DetectError::Module(error) => error.status(),
            DetectError::NotFound => SensorStatus::NoSensor,
        }
    }
}

/// The SPD5118 hubs found on the bus, and the byte order of their words.
pub struct Spd5118 {
    /// The addresses of the hubs that answered the probe, in ascending order.
    present: Vec<u8>,
    /// True when the hubs' words are byte-swapped. It comes from the device-type word: 0x1851 is swapped and 0x5118
    /// is not. All hubs on the bus must agree, or `detect` fails.
    byte_order_swapped: bool,
}

impl Spd5118 {
    /// Probes 0x50 to 0x57, once each. One WORD_DATA read of register 0x00 must return 0x5118 or 0x1851. A failed
    /// transfer, any other word or a missing word means no hub at that address. The port is saved with a -1 call and
    /// restored on every path, success or error. A bus with no hub is [`DetectError::NotFound`].
    pub fn detect<M: ModuleCalls>(module: &mut M) -> Result<Self, DetectError> {
        let spd = with_port_restored(module, |module| {
            let mut present = Vec::new();
            let mut byte_order_swapped: Option<bool> = None;
            for addr in FIRST_ADDR..=LAST_ADDR {
                let Some(device_type) = probe(module, addr) else {
                    continue;
                };
                let swapped = device_type == TYPE_SWAPPED;
                if byte_order_swapped.is_some_and(|known| known != swapped) {
                    // The hubs on one bus must agree. A split result fails, so no reading is guessed.
                    return Err(PawnError::BadOutput);
                }
                byte_order_swapped = Some(swapped);
                present.push(addr);
            }
            Ok(Self {
                present,
                byte_order_swapped: byte_order_swapped.unwrap_or(false),
            })
        })
        .map_err(DetectError::Module)?;
        if spd.present.is_empty() {
            return Err(DetectError::NotFound);
        }
        Ok(spd)
    }

    /// Reads register 0x31 of each hub that `detect` found. Returns (address, degrees Celsius) for each value within
    /// -40 to 125 C. A failed transfer fails the whole read, and the port is restored on every path. Call it only
    /// while the Memory or Temperature panel is open.
    pub fn read<M: ModuleCalls>(&mut self, module: &mut M) -> Result<Vec<(u8, f32)>, PawnError> {
        let swapped = self.byte_order_swapped;
        let present = &self.present;
        with_port_restored(module, |module| {
            let mut temps = Vec::with_capacity(present.len());
            for &addr in present {
                let word = read_word(module, addr, REG_TEMPERATURE)?;
                if let Some(celsius) = decode_temperature(word, swapped) {
                    temps.push((addr, celsius));
                }
            }
            Ok(temps)
        })
    }
}

/// The sensor id of the hub at `addr`, as contracts.md names it: `spd:<addr hex>`, for example `spd:50`.
pub fn zone_name(addr: u8) -> String {
    format!("spd:{addr:x}")
}

/// Saves the selected SMBus port, runs `body`, and restores the port. The restore runs on success and on every error
/// path. When `body` and the restore both fail, the error of `body` is returned.
fn with_port_restored<M: ModuleCalls, T>(
    module: &mut M,
    body: impl FnOnce(&mut M) -> Result<T, PawnError>,
) -> Result<T, PawnError> {
    let previous = module
        .call(PORT_SELECT, &[KEEP_PORT], 1)?
        .first()
        .copied()
        .ok_or(PawnError::BadOutput)?;
    let result = body(module);
    let restored = module.call(PORT_SELECT, &[previous], 1).map(|_| ());
    match (result, restored) {
        (Ok(value), Ok(())) => Ok(value),
        (Err(error), _) | (Ok(_), Err(error)) => Err(error),
    }
}

/// The device-type word of the hub at `addr`, when it is one of the two known words. Any failure is `None`, which
/// means that no hub answers at that address.
fn probe<M: ModuleCalls>(module: &mut M, addr: u8) -> Option<u16> {
    let word = read_word(module, addr, REG_DEVICE_TYPE).ok()?;
    matches!(word, TYPE_AS_READ | TYPE_SWAPPED).then_some(word)
}

/// One WORD_DATA read of `register` at `addr`. The module returns the word in out[0], so the reply is one value.
fn read_word<M: ModuleCalls>(module: &mut M, addr: u8, register: u64) -> Result<u16, PawnError> {
    let args = [u64::from(addr), SMBUS_READ, register, PROTOCOL_WORD_DATA];
    let values = module.call(SMBUS_XFER, &args, 1)?;
    values
        .first()
        .and_then(|&value| u16::try_from(value).ok())
        .ok_or(PawnError::BadOutput)
}

/// Decodes one word of register 0x31 to degrees Celsius. When `byte_order_swapped` is set, the bytes are swapped
/// first. The temperature is bits 12:2, an 11-bit two's-complement count at 0.25 C per count. Bits 15:13 are outside
/// the field and are ignored. A value outside -40 to 125 C is `None`.
fn decode_temperature(word: u16, byte_order_swapped: bool) -> Option<f32> {
    let raw = if byte_order_swapped {
        word.swap_bytes()
    } else {
        word
    };
    let field = i32::from((raw >> 2) & 0x07FF);
    let counts = if (field & 0x0400) != 0 {
        field - 0x0800
    } else {
        field
    };
    let celsius = counts as f32 * 0.25;
    (TEMP_MIN_C..=TEMP_MAX_C)
        .contains(&celsius)
        .then_some(celsius)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::BTreeMap;

    /// The words that one hub returns, as the module reports them.
    #[derive(Clone, Copy)]
    struct Hub {
        /// Register 0x00 as a word.
        device_type: u16,
        /// Register 0x31 as a word.
        temperature: u16,
    }

    /// A fake SMBus module with a table of hubs. It keeps one selected port and records every call in order.
    #[derive(Default)]
    struct FakeSmbus {
        hubs: BTreeMap<u8, Hub>,
        /// The selected port. `ioctl_piix4_port_sel` returns it and sets the new one.
        port: u64,
        /// Every transfer to this address fails, as it does when nothing answers.
        failing_addr: Option<u8>,
        /// A port call with this argument fails. The save uses `KEEP_PORT` and the restore uses the saved port.
        failing_port_arg: Option<u64>,
        /// Each call in order: the function name and its arguments.
        calls: Vec<(String, Vec<u64>)>,
    }

    impl ModuleCalls for FakeSmbus {
        fn call(
            &mut self,
            name: &str,
            args: &[u64],
            _out_len: usize,
        ) -> Result<Vec<u64>, PawnError> {
            self.calls.push((name.to_string(), args.to_vec()));
            match name {
                PORT_SELECT => self.select_port(args),
                SMBUS_XFER => self.transfer(args),
                _ => Err(PawnError::Failed(0)),
            }
        }
    }

    impl FakeSmbus {
        fn with_hubs(port: u64, hubs: &[(u8, Hub)]) -> Self {
            Self {
                hubs: hubs.iter().copied().collect(),
                port,
                ..Default::default()
            }
        }

        fn select_port(&mut self, args: &[u64]) -> Result<Vec<u64>, PawnError> {
            let requested = *args.first().ok_or(PawnError::Failed(0))?;
            if self.failing_port_arg == Some(requested) {
                return Err(PawnError::Failed(5));
            }
            let previous = self.port;
            if requested != KEEP_PORT {
                self.port = requested;
            }
            Ok(vec![previous])
        }

        fn transfer(&mut self, args: &[u64]) -> Result<Vec<u64>, PawnError> {
            let (addr, rw, register, protocol) = match args {
                &[a, rw, reg, proto, ..] => (a, rw, reg, proto),
                _ => return Err(PawnError::Failed(0)),
            };
            // A write is refused here, and the safety test also fails on the recorded call.
            if rw != SMBUS_READ {
                return Err(PawnError::Refused);
            }
            let addr = u8::try_from(addr).map_err(|_| PawnError::Failed(1))?;
            if self.failing_addr == Some(addr) {
                return Err(PawnError::Failed(1));
            }
            // An address without a hub fails the transfer, as a device that does not answer does.
            let hub = *self.hubs.get(&addr).ok_or(PawnError::Failed(1))?;
            match (protocol, register) {
                (PROTOCOL_WORD_DATA, REG_DEVICE_TYPE) => Ok(vec![u64::from(hub.device_type)]),
                (PROTOCOL_WORD_DATA, REG_TEMPERATURE) => Ok(vec![u64::from(hub.temperature)]),
                _ => Err(PawnError::Failed(1)),
            }
        }
    }

    /// A hub with the normal byte order and `temperature` in register 0x31.
    fn normal(temperature: u16) -> Hub {
        Hub {
            device_type: TYPE_AS_READ,
            temperature,
        }
    }

    /// A hub with swapped bytes. `temperature` is the word as the chip means it, and the fake returns it swapped.
    fn swapped(temperature: u16) -> Hub {
        Hub {
            device_type: TYPE_SWAPPED,
            temperature: temperature.swap_bytes(),
        }
    }

    /// The call that saves or sets the port, as the log records it.
    fn port_call(arg: u64) -> (String, Vec<u64>) {
        (PORT_SELECT.to_string(), vec![arg])
    }

    #[test]
    fn probe_finds_the_hubs_that_answer_with_0x5118() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190)), (0x53, normal(0x0190))]);
        let spd = Spd5118::detect(&mut fake).expect("the probe runs");
        assert_eq!(spd.present, vec![0x50u8, 0x53]);
        assert!(!spd.byte_order_swapped);
    }

    #[test]
    fn probe_accepts_0x1851_and_marks_the_byte_order_swapped() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x51, swapped(0x0190))]);
        let spd = Spd5118::detect(&mut fake).expect("the probe runs");
        assert_eq!(spd.present, vec![0x51u8]);
        assert!(spd.byte_order_swapped);
    }

    #[test]
    fn probe_reads_register_0x00_once_per_address_and_ignores_failed_or_foreign_answers() {
        let foreign = Hub {
            device_type: 0x1234,
            temperature: 0x0190,
        };
        let mut fake = FakeSmbus::with_hubs(
            2,
            &[
                (0x50, normal(0x0190)),
                (0x52, foreign),
                (0x54, normal(0x0190)),
            ],
        );
        fake.failing_addr = Some(0x54);
        let spd = Spd5118::detect(&mut fake).expect("the probe runs");
        assert_eq!(spd.present, vec![0x50u8]);

        let probes: Vec<&(String, Vec<u64>)> = fake
            .calls
            .iter()
            .filter(|call| call.0 == SMBUS_XFER)
            .collect();
        assert_eq!(probes.len(), 8, "one probe per address, with no retry");
        for (_, args) in probes {
            assert_eq!(args[1], SMBUS_READ);
            assert_eq!(args[2], REG_DEVICE_TYPE);
            assert_eq!(args[3], PROTOCOL_WORD_DATA);
        }
    }

    #[test]
    fn detect_saves_the_port_and_restores_it_on_success() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190))]);
        Spd5118::detect(&mut fake).expect("the probe runs");
        assert_eq!(fake.calls.first(), Some(&port_call(KEEP_PORT)));
        assert_eq!(fake.calls.last(), Some(&port_call(2)));
        assert_eq!(fake.port, 2);
    }

    #[test]
    fn hubs_that_disagree_on_byte_order_fail_detect_and_restore_the_port() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190)), (0x51, swapped(0x0190))]);
        assert!(matches!(
            Spd5118::detect(&mut fake),
            Err(DetectError::Module(PawnError::BadOutput))
        ));
        assert_eq!(fake.calls.last(), Some(&port_call(2)));
        assert_eq!(fake.port, 2);
    }

    #[test]
    fn a_failed_port_save_stops_before_any_transfer() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190))]);
        fake.failing_port_arg = Some(KEEP_PORT);
        assert!(matches!(
            Spd5118::detect(&mut fake),
            Err(DetectError::Module(PawnError::Failed(5)))
        ));
        assert_eq!(fake.calls, vec![port_call(KEEP_PORT)]);
    }

    #[test]
    fn a_failed_port_restore_is_reported() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190))]);
        fake.failing_port_arg = Some(2);
        assert!(matches!(
            Spd5118::detect(&mut fake),
            Err(DetectError::Module(PawnError::Failed(5)))
        ));
    }

    #[test]
    fn an_empty_bus_is_not_found_and_still_restores_the_port() {
        let mut fake = FakeSmbus::with_hubs(2, &[]);
        assert!(matches!(
            Spd5118::detect(&mut fake),
            Err(DetectError::NotFound)
        ));
        assert_eq!(fake.calls.last(), Some(&port_call(2)));
        assert_eq!(fake.port, 2);
    }

    #[test]
    fn a_bus_with_no_hub_maps_to_no_sensor() {
        let mut fake = FakeSmbus::with_hubs(2, &[]);
        let error = Spd5118::detect(&mut fake)
            .err()
            .expect("an empty bus is an error");
        assert_eq!(error.status(), SensorStatus::NoSensor);
    }

    #[test]
    fn a_module_failure_keeps_its_own_status() {
        assert_eq!(
            DetectError::Module(PawnError::AccessDenied).status(),
            SensorStatus::NeedsElevation
        );
    }

    #[test]
    fn read_returns_the_hubs_in_range_in_celsius_with_the_byte_order_applied() {
        let mut fake = FakeSmbus::with_hubs(
            2,
            &[
                (0x50, swapped(0x0190)),
                (0x51, swapped(0x07E0)),
                (0x52, swapped(0x1D80)),
            ],
        );
        let mut spd = Spd5118::detect(&mut fake).expect("the probe runs");
        let temps = spd.read(&mut fake).expect("the read runs");
        // 0x07E0 is 126 C, outside the range, so it is dropped.
        let expected: Vec<(u8, f32)> = vec![(0x50, 25.0), (0x52, -40.0)];
        assert_eq!(temps, expected);
        assert_eq!(fake.port, 2);
    }

    #[test]
    fn a_failed_read_restores_the_port() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190))]);
        let mut spd = Spd5118::detect(&mut fake).expect("the probe runs");
        fake.failing_addr = Some(0x50);
        assert!(matches!(spd.read(&mut fake), Err(PawnError::Failed(1))));
        assert_eq!(fake.calls.last(), Some(&port_call(2)));
        assert_eq!(fake.port, 2);
    }

    #[test]
    fn only_reads_and_port_selects_reach_the_module() {
        let mut fake = FakeSmbus::with_hubs(2, &[(0x50, normal(0x0190))]);
        let mut spd = Spd5118::detect(&mut fake).expect("the probe runs");
        spd.read(&mut fake).expect("the read runs");
        assert!(!fake.calls.is_empty());
        for (name, args) in &fake.calls {
            match name.as_str() {
                PORT_SELECT => assert_eq!(args.len(), 1),
                SMBUS_XFER => {
                    assert_eq!(args.len(), 4);
                    assert_eq!(args[1], SMBUS_READ, "no write transfer is ever issued");
                    assert_eq!(args[3], PROTOCOL_WORD_DATA);
                    assert!(
                        args[2] == REG_DEVICE_TYPE || args[2] == REG_TEMPERATURE,
                        "only registers 0x00 and 0x31 are read"
                    );
                }
                other => panic!("unexpected module call {other}"),
            }
        }
    }

    #[test]
    fn decode_reads_zero_positive_and_quarter_degree_steps() {
        assert_eq!(decode_temperature(0x0190, false), Some(25.0));
        assert_eq!(decode_temperature(0x0000, false), Some(0.0));
        assert_eq!(decode_temperature(0x0004, false), Some(0.25));
    }

    #[test]
    fn decode_reads_negative_values_as_eleven_bit_two_complement() {
        assert_eq!(decode_temperature(0x1FFC, false), Some(-0.25));
        assert_eq!(decode_temperature(0x1D80, false), Some(-40.0));
    }

    #[test]
    fn decode_keeps_the_range_from_minus_40_to_125_inclusive() {
        assert_eq!(decode_temperature(0x1D80, false), Some(-40.0));
        // -40.25 C and 126 C are outside the range.
        assert_eq!(decode_temperature(0x1D7C, false), None);
        assert_eq!(decode_temperature(0x07D0, false), Some(125.0));
        assert_eq!(decode_temperature(0x07E0, false), None);
    }

    #[test]
    fn decode_ignores_bits_above_bit_12() {
        // 0xE190 is 0x0190 with bits 15:13 set, which are outside the temperature field.
        assert_eq!(decode_temperature(0xE190, false), Some(25.0));
    }

    #[test]
    fn decode_swaps_the_bytes_only_when_flagged() {
        // Unswapped, 0x9001 reads as -256 C, which is out of range.
        assert_eq!(decode_temperature(0x9001, false), None);
        assert_eq!(decode_temperature(0x9001, true), Some(25.0));
    }

    #[test]
    fn zone_name_is_spd_and_the_lowercase_hex_address() {
        assert_eq!(zone_name(0x50), "spd:50");
        assert_eq!(zone_name(0x57), "spd:57");
    }
}
