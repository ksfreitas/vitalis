# ADR-0007: Use private IOReport and IOHIDEventSystemClient APIs for macOS GPU and temperature readings

**Status:** Proposed (set 2026-12-07: the owner has to confirm the trade-off, see the amendment below)
**Date:** 2026-12-05
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md)

## Context

Architecture Decision 13 lists public macOS sources for CPU, memory, disk, network, free space, battery and processes. It names no public source for Apple Silicon GPU usage, GPU frequency and GPU power, nor for processor and GPU temperatures. Q1 puts GPU and Temperature among the modules, and FR-007 asks for public platform sources only.

telaviva-oled ADR 0007 already made the same kind of decision for built-in display brightness: private macOS frameworks, isolated in one file, with a fail-closed fallback. Its rationale was that no public, stable API does the job on Apple Silicon. The same holds here for these readings.

## Decision

Vitalis uses two private macOS interfaces, and only for these readings:

- **IOReport**, the private reporting library, for Apple Silicon GPU usage, GPU frequency and GPU power. Decision 13 also plans it for the CPU frequency shown in the CPU panel (plan T118).
- **IOHIDEventSystemClient**, a private IOKit HID API, for its temperature services: processor and GPU temperatures.

Rules that follow from the decision:

1. **Optional sources.** A reading that depends on either interface has an unavailable state with a reason, as FR-028 requires. A missing service, a changed or absent channel, or a failing call makes the reading unavailable (its value is NaN, with a reason code, as in the contracts). It is never reported as zero.
2. **Isolated code.** The private calls live only in the macOS sampler modules of `vitalis-sensors` (`crates/vitalis-sensors/src/macos/`). The core and the Swift shell receive values and unavailable reasons, never the private symbols.
3. **Checked per macOS version.** Each macOS version that Vitalis supports (macOS 14 or later on Apple Silicon, Q7) gets its own checklist entry before these readings are called verified. A version where a channel or service changes shows the reading as unavailable, with its reason, until the code is updated and the checklist passes on that version.
4. **macOS phases run later, on a Mac.** The macOS phases (M1 to M3) are executed on a Mac, not on the Windows development machine. Until then their checklists stay "Not run", and no macOS reading in this ADR is verified.

Sampling follows architecture Decision 11: only readings that are visible are sampled. The CPU frequency through IOReport is sampled only while the CPU panel is open (plan T118).

## Alternatives Considered

- Public sources only, leaving GPU and temperature readings unavailable on macOS: this is the only option that meets FR-007 as written. It was not adopted, because Decision 13 chose private sources, and without them the GPU and temperature modules (Q1) would show unavailable on every Apple Silicon Mac. The owner has to confirm this trade-off; see Non-Obvious Constraints.
- Other sources: the specs record no other candidate for these readings.

## Consequences

- Mac App Store distribution is excluded by the private API use (App Review guideline 2.5.1, as telaviva-oled ADR 0007 records). Distribution stays an ad-hoc signed zip (Q14).
- Whether notarization accepts these private interfaces is unverified. Q14 defers notarization for now.
- A macOS update can break these readings. They then show as unavailable with a reason, which is the designed failure. The rest of the app is unaffected.
- The units and types of the IOReport and IOHID values are fixed by no documented contract. Each one is checked on hardware in the macOS checklist.

## Non-Obvious Constraints

- FR-007 says Temperature uses "public platform sources only". The macOS processor and GPU temperatures come from a private API, which contradicts FR-007 as written. This ADR records the exception as Decision 13 states it. The owner must accept the exception, or FR-007 must be amended, before the macOS sampler phase (M1) is built.
- Per-process GPU usage on macOS is unavailable with a reason (plan T124). Frame rate on macOS is unavailable (F3).

## Amendment 2026-12-07: status set to Proposed

The status changed from Accepted to Proposed on 2026-12-07. The owner has not yet confirmed the trade-off this ADR records: private macOS interfaces, against FR-007, which allows public platform sources only. The Non-Obvious Constraints above say that the owner must accept the exception, or FR-007 must be amended, before the macOS sampler phase (M1) is built. Until the owner confirms, this ADR is a proposal. The readings it covers stay unverified, as Decision 4 says. The owner's confirmation is recorded in a new amendment, and the status then returns to Accepted. The original text above is kept unchanged.
</content>
