# ADR 0002: Platform samplers in a separate Rust crate

- Status: Accepted
- Date: 2026-12-05
- Feature: [Vitalis system monitor](../specs/archived/vitalis-system-monitor/spec.md)

## Context

The owner set the core in Rust, with native shells in C++ on Windows and Swift on macOS (Stack decision, 2026-12-05). Most of the work of a system monitor is sampling: processor, graphics, memory, disk, network, temperature, battery, processes, latency and the optional frame rate. The core must still build and pass its tests with no platform code outside the platform modules (SC-013), so the macOS phases start from a working core.

telaviva-oled keeps its OS observations in the native shells. Vitalis deviates from that pattern, and the architecture records the deviation as an ADR.

Source: [architecture.md](../specs/archived/vitalis-system-monitor/architecture.md), Technical Decision 3.

## Decision

Samplers live in Rust, one crate per concern.

- `crates/vitalis-sensors` implements a `Sampler` trait for each source. It has `#[cfg(windows)]` and `#[cfg(target_os = "macos")]` modules and a `fake` module for tests.
- `crates/vitalis-core` holds all platform-free logic and the C ABI. It depends on `vitalis-sensors` only through the trait.
- The core's planner decides which sources to read on each tick (architecture Decision 11). The sampler modules perform the reads.
- The sources use public operating-system interfaces that need no administrator rights and no drivers (architecture Decision 13). Windows sampling uses `windows-sys`; macOS sampling uses `libc`, `mach2` and IOKit bindings.
- The core computes rates, states and formatted text from the readings. The shells remain thin and provide only surfaces and events.

## Alternatives Considered

- **Samplers in each shell (telaviva-oled's "shells own OS observations").** Duplicates the hot path in C++ and Swift, and pushes raw data across the ABI every tick.

## Consequences

- The shells carry no duplicated sampling code in C++ or Swift.
- `vitalis-core` builds and tests with fake samplers and a fake clock, with no platform code (SC-013).
- The ABI carries computed readings rather than raw counters, so each tick is one call that returns ready values (ADR 0004).
- `windows-sys` and the IOKit bindings are unsafe code. They must be reviewed with care.
- This is a deliberate deviation from telaviva-oled. Work that copies telaviva-oled's shell-side observation pattern into Vitalis contradicts this record.

## Amendment 2026-12-07: battery source removed

The battery source was removed by owner decision on 2026-12-06. Line 9 lists battery among the sampled sources. It is not a source any more. Its bit stays reserved (`crates/vitalis-sensors/src/lib.rs:95`). The original text above is kept unchanged.

## Amendment 2026-12-07: history gate per indicator, disk sampling per module

The planner decision above holds for the value sources of each indicator. The disk sources are an exception, and the history gate is per indicator:

- Value sources: the planner adds the sources of each visible indicator, and of each hidden indicator that keeps its history (`crates/vitalis-core/src/planner.rs:45-47`).
- Disk sources: `value_sources` maps the disk module to `DISK_SPACE` and `DISK_IO` for all volumes (`planner.rs:130`). The Windows disk sampler reads the free space of all volumes and the counters of all connected disks when those flags are set (`crates/vitalis-sensors/src/windows/disk.rs:101-103`). So when any disk indicator is visible or kept, a hidden volume is read too.
- History gate: `KeptHistory::keeps` records a series only when its indicator is visible or keeps its history while hidden (`crates/vitalis-core/src/frame.rs:422-432`). A disk series is recorded only when the indicator of its own volume is kept (`frame.rs:453-458`, `frame.rs:486-493`). A hidden volume is therefore read but not recorded.

This is a partial gap against "disabled means free" at the volume grain. This amendment does not change the disk flags to one per volume. The original text above is kept unchanged.

## Amendment 2026-12-08: Tier B readings through a driver

Decision line 22 says the sources use public operating-system interfaces that need no administrator rights and no drivers. That still holds for Tier A of ADR 0018: the Energy Meter counters, NVML, D3DKMT and the storage and battery IOCTLs. Tier B, the processor, motherboard and memory temperatures and the motherboard fans, reads through the bundled PawnIO driver. It runs only inside the elevated mode (ADR 0010, amendment of 2026-12-08), and only through the module functions allowed by ADR 0018. Vitalis still ships no driver of its own. The original text above is kept unchanged.

## Amendment 2026-12-09: history sources per module and the keep set

Feature: [popup-history-storage](../specs/archived/popup-history-storage/architecture.md), with ADR 0019. The original text above and the amendments of 2026-12-07 and 2026-12-08 are kept unchanged.

- **Plan and trait.** The planner returns `Plan { read, keep }`, and `Sampler::sample(read, keep, now_mono_ms)` takes both sets and the monotonic time. `keep` holds the history sources of each monitored module while its panel is closed. A sampler releases a source's handles only when the source is in neither set (ADR 0019, Decision 1). The history source table is section 6 of `contracts.md` in the feature.
- **History gate per key family.** The gate of the amendment of 2026-12-07 becomes a gate per key family (`contracts.md` section 4). A series is recorded when the indicator named in its "Monitored by" column (`contracts.md` section 2) is visible, or keeps its history while hidden. A key with two indicators is kept when either one is. An unknown key is not recorded.
- **Disk rule unchanged.** A disk series is recorded only when the indicator of its own disk slot is kept, as the amendment of 2026-12-07 states.
- **Exclusions.** Process sources and text-only sources are never in `keep` (`contracts.md` section 6).
- **Current locations.** The citations of the amendment of 2026-12-07 are now at `crates/vitalis-core/src/planner.rs:70-72` (value sources), `planner.rs:176` (disk sources), `crates/vitalis-core/src/frame.rs:446-462` (history gate) and `frame.rs:485-491` and `frame.rs:549-562` (disk gate).
