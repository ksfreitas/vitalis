# ADR 0002: Platform samplers in a separate Rust crate

- Status: Accepted
- Date: 2026-12-05
- Feature: [Vitalis system monitor](../specs/vitalis-system-monitor/spec.md)

## Context

The owner set the core in Rust, with native shells in C++ on Windows and Swift on macOS (Stack decision, 2026-12-05). Most of the work of a system monitor is sampling: processor, graphics, memory, disk, network, temperature, battery, processes, latency and the optional frame rate. The core must still build and pass its tests with no platform code outside the platform modules (SC-013), so the macOS phases start from a working core.

telaviva-oled keeps its OS observations in the native shells. Vitalis deviates from that pattern, and the architecture records the deviation as an ADR.

Source: [architecture.md](../specs/vitalis-system-monitor/architecture.md), Technical Decision 3.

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
