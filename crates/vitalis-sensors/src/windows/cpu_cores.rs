//! Usage and efficiency class of every logical processor for the CPU panel (`CPU_CORES`, T148).
//!
//! The usage of a processor is the change of its idle, kernel and user times between two reads of
//! `NtQuerySystemInformation(SystemProcessorPerformanceInformation)`. `cpu.rs` makes that same call on
//! a tick that asks for the per-core detail or for `CPU_CORES`, and both use one read. The classes come from
//! `GetLogicalProcessorInformationEx(RelationProcessorCore)`: they are read once, when the source is
//! first requested, and kept (hot-plug is out of scope). The previous counters are kept only while the
//! source is requested, so the first reading after a pause is a gap, not a spike.

use std::collections::BTreeMap;
use std::mem::{offset_of, size_of};
use std::ptr::null_mut;

use windows_sys::Win32::Foundation::{GetLastError, ERROR_INSUFFICIENT_BUFFER};
use windows_sys::Win32::System::SystemInformation::{
    GetLogicalProcessorInformationEx, RelationProcessorCore, GROUP_AFFINITY,
    PROCESSOR_RELATIONSHIP, SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX,
};

use super::cpu::ProcessorTimes;
use crate::{CoreClass, CoreReading, CoreReadings, Reason, Sampled};

/// Busy share in percent of one logical processor between two readings. Busy time is kernel plus user
/// minus idle, since kernel time includes idle time: the rule of the total in `frame.rs`. `None` when a
/// counter went backwards or no time passed.
pub(super) fn usage_percent(before: ProcessorTimes, now: ProcessorTimes) -> Option<f32> {
    let idle = now.idle.checked_sub(before.idle)?;
    let kernel = now.kernel.checked_sub(before.kernel)?;
    let user = now.user.checked_sub(before.user)?;
    let total = kernel.checked_add(user)?;
    if total == 0 {
        return None;
    }
    let busy = total.saturating_sub(idle);
    Some((100.0 * busy as f64 / total as f64).clamp(0.0, 100.0) as f32)
}

/// The class of every logical processor, in processor-number order, from `(class value, group, mask)`
/// entries: one entry per group affinity of each core.
///
/// The processors of a group are the union of the masks of that group. The processor numbers run group
/// by group, and inside a group they follow the set bits from the lowest, so a processor's index is the
/// first index of its group plus the number of group processors below its bit. A core of the highest
/// class value is `Performance`, every lower one is `Efficiency`, and a machine with one class has only
/// `Performance`.
pub(super) fn classes_from_masks(entries: &[(u8, u16, u64)]) -> Vec<CoreClass> {
    let mut unions: BTreeMap<u16, u64> = BTreeMap::new();
    for &(_, group, mask) in entries {
        *unions.entry(group).or_default() |= mask;
    }
    let mut first_index: BTreeMap<u16, usize> = BTreeMap::new();
    let mut total = 0usize;
    for (&group, &union) in &unions {
        first_index.insert(group, total);
        total += union.count_ones() as usize;
    }

    let mut class_values = vec![0u8; total];
    for &(class, group, mask) in entries {
        let union = unions[&group];
        let first = first_index[&group];
        let mut bits = mask;
        while bits != 0 {
            let bit = bits.trailing_zeros();
            // The processors of the group below this bit: the rank of the bit in the group's union.
            let rank = (union & ((1u64 << bit) - 1)).count_ones() as usize;
            class_values[first + rank] = class;
            bits &= bits - 1;
        }
    }

    let highest = entries.iter().map(|entry| entry.0).max();
    let lowest = entries.iter().map(|entry| entry.0).min();
    let single_class = highest == lowest;
    class_values
        .into_iter()
        .map(|class| {
            if single_class || Some(class) == highest {
                CoreClass::Performance
            } else {
                CoreClass::Efficiency
            }
        })
        .collect()
}

/// The class of every logical processor, read once when the CPU panel first asks for the usage. `None`
/// when the system gives no topology.
pub(super) fn read_core_classes() -> Option<Vec<CoreClass>> {
    let classes = classes_from_masks(&read_core_entries()?);
    (!classes.is_empty()).then_some(classes)
}

/// The `(class value, group, mask)` entries of every physical core, from
/// `GetLogicalProcessorInformationEx(RelationProcessorCore)`.
fn read_core_entries() -> Option<Vec<(u8, u16, u64)>> {
    let mut length = 0u32;
    // SAFETY: a null buffer with length zero asks only for the size, which the call writes to `length`.
    let probe =
        unsafe { GetLogicalProcessorInformationEx(RelationProcessorCore, null_mut(), &mut length) };
    // SAFETY: GetLastError reads the calling thread's error value and takes no arguments.
    if probe != 0 || unsafe { GetLastError() } != ERROR_INSUFFICIENT_BUFFER {
        return None;
    }
    // Eight-byte elements keep the buffer aligned for the records.
    let mut buffer = vec![0u64; (length as usize).div_ceil(8)];
    // SAFETY: the buffer is at least `length` bytes long and 8-byte aligned, and the call writes at most
    // `length` bytes into it.
    let ok = unsafe {
        GetLogicalProcessorInformationEx(
            RelationProcessorCore,
            buffer.as_mut_ptr().cast(),
            &mut length,
        )
    };
    if ok == 0 {
        return None;
    }
    let total = (length as usize).min(buffer.len() * 8);
    // SAFETY: every byte of an initialised u64 is a valid u8, and the slice stays inside the buffer.
    let bytes = unsafe { std::slice::from_raw_parts(buffer.as_ptr().cast::<u8>(), total) };
    parse_core_entries(bytes)
}

/// Parses the `RelationProcessorCore` records of a `GetLogicalProcessorInformationEx` buffer. Records of
/// other relationships are skipped. `None` when a record runs past the end of the buffer.
fn parse_core_entries(bytes: &[u8]) -> Option<Vec<(u8, u16, u64)>> {
    let relationship_at = offset_of!(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Relationship);
    let size_at = offset_of!(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Size);
    // The union starts after the two header fields, and its first member is the processor relationship.
    let union_at = offset_of!(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Anonymous);
    let mut entries = Vec::new();
    let mut offset = 0usize;
    while offset < bytes.len() {
        let relationship = read_uint(bytes, offset + relationship_at, 4)? as u32 as i32;
        let size = read_uint(bytes, offset + size_at, 4)? as usize;
        if size == 0 {
            break;
        }
        let end = offset.checked_add(size)?;
        if end > bytes.len() {
            return None;
        }
        if relationship == RelationProcessorCore {
            let processor = offset + union_at;
            let class =
                *bytes.get(processor + offset_of!(PROCESSOR_RELATIONSHIP, EfficiencyClass))?;
            let groups = read_uint(
                bytes,
                processor + offset_of!(PROCESSOR_RELATIONSHIP, GroupCount),
                2,
            )? as usize;
            let first_mask = processor + offset_of!(PROCESSOR_RELATIONSHIP, GroupMask);
            for index in 0..groups {
                let at = first_mask + index * size_of::<GROUP_AFFINITY>();
                if at + size_of::<GROUP_AFFINITY>() > end {
                    return None;
                }
                let mask = read_uint(
                    bytes,
                    at + offset_of!(GROUP_AFFINITY, Mask),
                    size_of::<usize>(),
                )?;
                let group = read_uint(bytes, at + offset_of!(GROUP_AFFINITY, Group), 2)? as u16;
                entries.push((class, group, mask));
            }
        }
        offset = end;
    }
    Some(entries)
}

/// Reads the little-endian unsigned field of `width` bytes (at most eight) at `at`.
fn read_uint(bytes: &[u8], at: usize, width: usize) -> Option<u64> {
    let field = bytes.get(at..at.checked_add(width)?)?;
    let mut word = [0u8; 8];
    word[..width].copy_from_slice(field);
    Some(u64::from_le_bytes(word))
}

/// The per-processor usage of the CPU panel, with the classes read once.
#[derive(Debug, Default)]
pub(super) struct CoreUsage {
    /// Processor times of the last reading. `None` after a pause, so the next reading is a gap.
    previous: Option<Vec<ProcessorTimes>>,
    /// Class of every logical processor. `None` until the topology read succeeds.
    classes: Option<Vec<CoreClass>>,
}

impl CoreUsage {
    /// Drops the previous reading, so that the next one is a gap. The classes are kept.
    pub(super) fn release(&mut self) {
        self.previous = None;
    }

    /// Turns the processor times of this call into one reading per logical processor. `topology` is
    /// called only while no classes are known, so the topology is read once. A failed topology read is
    /// an error, and it is tried again on the next reading.
    pub(super) fn observe(
        &mut self,
        times: Option<Vec<ProcessorTimes>>,
        topology: impl FnOnce() -> Option<Vec<CoreClass>>,
    ) -> Sampled<CoreReadings> {
        let Some(now) = times else {
            self.previous = None;
            return Err(Reason::NoSensor);
        };
        if self.classes.is_none() {
            self.classes = topology();
        }
        let before = self.previous.take();
        let result = match self.classes.as_deref() {
            None => Err(Reason::NoSensor),
            // The first reading after a pause has no earlier reading to take the change from: a gap.
            Some(classes) => Ok(match &before {
                None => Vec::new(),
                Some(before) => readings(before, &now, classes),
            }),
        };
        self.previous = Some(now);
        result
    }
}

/// One reading per logical processor from two lists of processor times and the classes. A change in the
/// number of processors, or a processor with no elapsed time, makes the whole reading a gap. The rings
/// are the shorter of the processor list and the class list.
fn readings(
    before: &[ProcessorTimes],
    now: &[ProcessorTimes],
    classes: &[CoreClass],
) -> CoreReadings {
    if before.len() != now.len() {
        return Vec::new();
    }
    let usage: Option<Vec<f32>> = before
        .iter()
        .zip(now)
        .map(|(old, new)| usage_percent(*old, *new))
        .collect();
    let Some(usage) = usage else {
        return Vec::new();
    };
    usage
        .into_iter()
        .zip(classes)
        .map(|(percent, &class)| CoreReading {
            usage_percent: percent,
            class,
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use std::cell::Cell;

    use super::*;

    const P: CoreClass = CoreClass::Performance;
    const E: CoreClass = CoreClass::Efficiency;

    fn times(idle: u64, kernel: u64, user: u64) -> ProcessorTimes {
        ProcessorTimes { idle, kernel, user }
    }

    /// One `RelationProcessorCore` record with `class` and the `(group, mask)` affinities, laid out as the
    /// API does. The offsets come from the bindings, so the parser is checked against them.
    fn core_record(class: u8, groups: &[(u16, u64)]) -> Vec<u8> {
        let union_at = offset_of!(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Anonymous);
        let group_mask_at = union_at + offset_of!(PROCESSOR_RELATIONSHIP, GroupMask);
        let size = group_mask_at + groups.len() * size_of::<GROUP_AFFINITY>();
        let mut bytes = vec![0u8; size];
        let relationship_at = offset_of!(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Relationship);
        bytes[relationship_at..relationship_at + 4]
            .copy_from_slice(&(RelationProcessorCore as u32).to_le_bytes());
        let size_at = offset_of!(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Size);
        bytes[size_at..size_at + 4].copy_from_slice(&(size as u32).to_le_bytes());
        bytes[union_at + offset_of!(PROCESSOR_RELATIONSHIP, EfficiencyClass)] = class;
        let count_at = union_at + offset_of!(PROCESSOR_RELATIONSHIP, GroupCount);
        bytes[count_at..count_at + 2].copy_from_slice(&(groups.len() as u16).to_le_bytes());
        for (index, (group, mask)) in groups.iter().enumerate() {
            let at = group_mask_at + index * size_of::<GROUP_AFFINITY>();
            let mask_at = at + offset_of!(GROUP_AFFINITY, Mask);
            bytes[mask_at..mask_at + size_of::<usize>()]
                .copy_from_slice(&(*mask as usize).to_le_bytes());
            let group_at = at + offset_of!(GROUP_AFFINITY, Group);
            bytes[group_at..group_at + 2].copy_from_slice(&group.to_le_bytes());
        }
        bytes
    }

    #[test]
    fn usage_is_the_busy_share_of_the_change() {
        // Kernel time includes idle: the change is idle 50, kernel 100 and user 50, so busy is 100 of 150.
        let usage = usage_percent(times(100, 300, 50), times(150, 400, 100)).expect("time passed");
        assert!((usage - 66.666_67).abs() < 0.001, "{usage}");
    }

    #[test]
    fn an_idle_processor_is_zero_and_a_busy_one_is_full() {
        let before = times(0, 0, 0);
        assert_eq!(usage_percent(before, times(100, 100, 0)), Some(0.0));
        assert_eq!(usage_percent(before, times(0, 100, 0)), Some(100.0));
    }

    #[test]
    fn usage_is_none_without_elapsed_time_or_when_a_counter_went_backwards() {
        let before = times(100, 300, 50);
        assert_eq!(usage_percent(before, before), None, "no time passed");
        assert_eq!(
            usage_percent(before, times(90, 400, 100)),
            None,
            "idle went backwards"
        );
    }

    #[test]
    fn usage_clamps_at_zero_when_idle_grew_more_than_the_total() {
        assert_eq!(usage_percent(times(0, 0, 0), times(200, 100, 0)), Some(0.0));
    }

    #[test]
    fn a_symmetric_machine_has_only_performance_cores() {
        // Eight cores of two logical processors each, all of class 1: sixteen performance processors.
        let entries: Vec<(u8, u16, u64)> = (0..8).map(|core| (1, 0, 0b11 << (core * 2))).collect();
        let classes = classes_from_masks(&entries);
        assert_eq!(classes.len(), 16);
        assert!(classes.iter().all(|class| *class == P));
    }

    #[test]
    fn a_hybrid_machine_marks_the_highest_class_as_performance() {
        // Six performance processors (class 1), then eight efficiency processors (class 0).
        let mut entries = Vec::new();
        for lp in 0..6 {
            entries.push((1, 0, 1u64 << lp));
        }
        for lp in 6..14 {
            entries.push((0, 0, 1u64 << lp));
        }
        let classes = classes_from_masks(&entries);
        assert_eq!(classes.len(), 14);
        assert_eq!(classes.iter().filter(|class| **class == P).count(), 6);
        assert_eq!(classes[5], P);
        assert_eq!(classes[6], E);
    }

    #[test]
    fn the_bit_positions_give_the_processor_index_not_the_order_of_the_entries() {
        // Bit 0 and bit 2 are performance (class 1); bits 1 and 3 are efficiency.
        let entries = [(0, 0, 0b1000), (1, 0, 0b0101), (0, 0, 0b0010)];
        assert_eq!(classes_from_masks(&entries), vec![P, E, P, E]);
    }

    #[test]
    fn processor_groups_are_numbered_group_by_group() {
        // Group 0 holds 64 performance processors, group 1 two efficiency processors.
        let entries = [(1, 0, u64::MAX), (0, 1, 0b11)];
        let classes = classes_from_masks(&entries);
        assert_eq!(classes.len(), 66);
        assert!(classes[..64].iter().all(|class| *class == P));
        assert_eq!(classes[64..], [E, E]);
    }

    #[test]
    fn a_smaller_group_moves_the_next_group_by_its_size() {
        // Group 0 holds three processors, so the first processor of group 1 is index 3.
        let entries = [(1, 0, 0b111), (0, 1, 0b1)];
        assert_eq!(classes_from_masks(&entries), vec![P, P, P, E]);
    }

    #[test]
    fn one_class_gives_performance_everywhere() {
        let entries = [(0, 0, 0b11), (0, 0, 0b100)];
        assert_eq!(classes_from_masks(&entries), vec![P, P, P]);
    }

    #[test]
    fn no_entries_give_no_classes() {
        assert!(classes_from_masks(&[]).is_empty());
    }

    #[test]
    fn the_topology_records_give_class_group_and_mask() {
        let mut bytes = core_record(1, &[(0, 0b11)]);
        bytes.extend(core_record(0, &[(1, 0b100)]));
        assert_eq!(
            parse_core_entries(&bytes),
            Some(vec![(1, 0, 0b11), (0, 1, 0b100)])
        );
    }

    #[test]
    fn a_core_with_two_group_masks_gives_one_entry_per_mask() {
        let bytes = core_record(1, &[(0, 0b1), (1, 0b10)]);
        assert_eq!(
            parse_core_entries(&bytes),
            Some(vec![(1, 0, 0b1), (1, 1, 0b10)])
        );
    }

    #[test]
    fn a_record_past_the_end_of_the_buffer_is_rejected() {
        let mut bytes = core_record(1, &[(0, 1)]);
        bytes.truncate(bytes.len() - 4);
        assert_eq!(parse_core_entries(&bytes), None);
    }

    #[test]
    fn the_first_reading_is_a_gap_and_the_next_one_has_usage() {
        let mut usage = CoreUsage::default();
        let first = usage.observe(Some(vec![times(0, 0, 0), times(0, 0, 0)]), || {
            Some(vec![P, E])
        });
        assert_eq!(first, Ok(Vec::new()), "no earlier reading: a gap");

        let second = usage.observe(Some(vec![times(0, 100, 0), times(50, 100, 0)]), || {
            Some(vec![P, E])
        });
        assert_eq!(
            second,
            Ok(vec![
                CoreReading {
                    usage_percent: 100.0,
                    class: P
                },
                CoreReading {
                    usage_percent: 50.0,
                    class: E
                },
            ])
        );
    }

    #[test]
    fn releasing_the_usage_makes_the_next_reading_a_gap() {
        let mut usage = CoreUsage::default();
        let _ = usage.observe(Some(vec![times(0, 0, 0)]), || Some(vec![P]));
        let _ = usage.observe(Some(vec![times(0, 100, 0)]), || Some(vec![P]));
        usage.release();
        let after_pause = usage.observe(Some(vec![times(0, 200, 0)]), || Some(vec![P]));
        assert_eq!(after_pause, Ok(Vec::new()));
    }

    #[test]
    fn a_change_in_the_processor_count_is_a_gap() {
        let mut usage = CoreUsage::default();
        let _ = usage.observe(Some(vec![times(0, 0, 0), times(0, 0, 0)]), || {
            Some(vec![P, E])
        });
        let changed = usage.observe(
            Some(vec![times(0, 1, 0), times(0, 1, 0), times(0, 1, 0)]),
            || Some(vec![P, E]),
        );
        assert_eq!(changed, Ok(Vec::new()));
    }

    #[test]
    fn a_missing_reading_is_an_error_and_the_next_one_is_a_gap() {
        let mut usage = CoreUsage::default();
        let missing = usage.observe(None, || Some(vec![P]));
        assert_eq!(missing, Err(Reason::NoSensor));

        // The earlier reading was dropped with the missing one, so the next reading has no base: a gap.
        let next = usage.observe(Some(vec![times(0, 0, 0)]), || Some(vec![P]));
        assert_eq!(next, Ok(Vec::new()));

        // The reading after that takes its change from the one before it.
        let after = usage.observe(Some(vec![times(0, 100, 0)]), || Some(vec![P]));
        assert_eq!(
            after,
            Ok(vec![CoreReading {
                usage_percent: 100.0,
                class: P
            }])
        );
    }

    #[test]
    fn a_missing_topology_is_an_error_that_is_tried_again() {
        let mut usage = CoreUsage::default();
        let no_topology = usage.observe(Some(vec![times(0, 0, 0), times(0, 0, 0)]), || None);
        assert_eq!(no_topology, Err(Reason::NoSensor));

        let later = usage.observe(Some(vec![times(0, 100, 0), times(0, 100, 0)]), || {
            Some(vec![P, P])
        });
        assert_eq!(
            later,
            Ok(vec![
                CoreReading {
                    usage_percent: 100.0,
                    class: P
                },
                CoreReading {
                    usage_percent: 100.0,
                    class: P
                },
            ])
        );
    }

    #[test]
    fn the_topology_is_read_once() {
        let calls = Cell::new(0);
        let topology = || {
            calls.set(calls.get() + 1);
            Some(vec![P])
        };
        let mut usage = CoreUsage::default();
        let _ = usage.observe(Some(vec![times(0, 0, 0)]), topology);
        let _ = usage.observe(Some(vec![times(0, 10, 0)]), topology);
        let _ = usage.observe(Some(vec![times(0, 20, 0)]), topology);
        assert_eq!(calls.get(), 1);
    }

    #[test]
    fn the_rings_are_the_smaller_of_the_processors_and_the_classes() {
        // The API reports two processors but the topology lists one: report one ring, never more.
        let mut usage = CoreUsage::default();
        let _ = usage.observe(Some(vec![times(0, 0, 0), times(0, 0, 0)]), || Some(vec![P]));
        let readings = usage.observe(Some(vec![times(0, 100, 0), times(0, 100, 0)]), || {
            Some(vec![P])
        });
        assert_eq!(readings.map(|cores| cores.len()), Ok(1));
    }
}
