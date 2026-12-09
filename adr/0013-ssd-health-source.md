# ADR-0013: Read the health of a solid-state disk through the public NVMe SMART plug-in of IOKit

**Status:** Proposed
**Date:** 2026-12-08
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md)
**Related:** [ADR 0007](0007-macos-private-sensor-apis.md) (private macOS interfaces: this decision adds none), [ADR 0006](0006-network-uses.md) (network uses)

## Context

The owner asked that the Disk panel show the health of the SSD when it is available. On the development Mac (Apple silicon, internal Apple Fabric NVMe) the system tool `diskutil info disk0` prints `SMART Status: Verified`, and its property list also carries the NVMe SMART counters (`PERCENTAGE_USED`, `AVAILABLE_SPARE`, `AVAILABLE_SPARE_THRESHOLD`). The states of that status are `Verified`, `Failing` and `Not Supported`, and the status is absent for a volume that is not a whole physical disk. `ioreg -r -l | grep -i smart` finds no property that holds the status. The core must stay free of display text and of threads, and nothing may run unless the Disk panel is open (AGENTS.md).

## Decision

1. **Source.** The NVMe SMART plug-in of IOKit (`NVMeSMARTLib`). The headers `IOKit/IOCFPlugIn.h` and `IOKit/storage/nvme/NVMeSMARTLibExternal.h` are in the public macOS SDK. A block storage device that has the plug-in publishes the property `NVMe SMART Capable`. The sampler creates the plug-in for that registry entry (`IOCreatePlugInInterfaceForService` with `kIONVMeSMARTUserClientTypeID`), asks for `kIONVMeSMARTInterfaceID`, calls `SMARTReadData`, and releases both. The call only reads the 512 byte SMART log of the NVMe specification: no vendor command, no write, no elevation.
2. **Verdict.** `Failing` when the critical warning byte has bit 0 (spare capacity below the threshold), bit 2 (reliability degraded), bit 3 (media read-only) or bit 4 (volatile memory backup failed) set, or when the available spare is below its threshold. Bit 1 (temperature outside the range) is not a health verdict and is left out. Otherwise `Verified`. The percentage used is the byte of the log, capped at 100. The verdict is the rule of this ADR, not a copy of the one that `diskutil` prints, which Apple does not document.
3. **Which disks.** Each block storage driver that the disk sampler already numbers as a physical disk is walked up to four parents for the SMART capable entry. A disk image, a network volume and a disk whose bridge does not expose the plug-in (many USB enclosures) have none, and get no health. Nothing is read for them and the panel shows no row.
4. **Where it lives.** A new source `DISK_HEALTH` in `vitalis-sensors` (`crates/vitalis-sensors/src/macos/disk_health.rs`), requested by the planner only while the Disk panel is open. It is read when the panel opens and at most every ten minutes after, because wear changes over months. Nothing stays open between reads, and the cached result is dropped by the first tick that does not request the source. Windows has no source and never fills it.
5. **Core output.** Each entry of `disks` in the panel details may have `health` (the code 1 verified, 2 failing; 0, unknown, is never sent) and `health_pct_used` (0 to 100). Both are left out when the disk reports none. The core sends codes and numbers, and the Swift shell owns the words (`Verificado`, `Falhando`, `Saúde`, `Desgaste`).
6. **Shell.** One row `Health` / `Saúde` in the numbers card of the selected disk: `Verified` or `Failing` (critical color for `Failing`), followed by `Wear: 3%` when the percentage is known. No row when the disk reports nothing.
7. **Failure mode.** A missing plug-in, a refused call or a short log gives no entry for that disk, and the row is simply absent. It is never shown as healthy by default.

## Alternatives Considered

- **`diskutil info -plist` once per panel open, run by the shell on a background queue with a timeout.** It works on this Mac and needs no ADR for a private interface, but it starts a system process for each call and parses a text format that Apple does not document. The measured figures for that call and for the in-process read are in the Measured cost section of `specs/archived/vitalis-system-monitor/validation/macos-sources-spike.md`. It would also need a timeout, a cache, a queue in the shell and a way to resolve the whole disk of a volume in Swift, all of which the sampler already has. It is the fallback if the plug-in stops working in a later macOS version, and it is not built.
- **A property of the IORegistry or DiskArbitration.** Searched: `IOBlockStorageDevice`, `IOEmbeddedNVMeBlockDevice`, the controller entries and the whole IOMedia ancestry carry `Device Characteristics` and the plug-in list (`IOCFPlugInTypes` with `NVMeSMARTLib.plugin`), but no property with the SMART status or the wear.
- **`smartctl` or another SMART tool.** A third-party dependency, and not allowed without asking (AGENTS.md).

## Consequences

- No private interface is added, so ADR 0007 is unchanged. The plug-in interface is declared in the public SDK headers, and it is hand-bound in Rust (about 60 lines of `unsafe`, each block with a safety note).
- The SMART read is not a network use. ADR 0006 is unchanged.
- The Apple SSD reports `AVAILABLE_SPARE_THRESHOLD` equal to `AVAILABLE_SPARE` (99 on the development Mac), so the rule compares with `<`, not `<=`.
- A later macOS version may stop publishing the plug-in or change the log. The disk then reports nothing and the row disappears.

## Non-Obvious Constraints

- **Intended:** the Disk panel shows the SSD health when the disk reports it, and shows nothing when it does not.
- **Implemented:** the sampler, the core members, the planner flag and the shell row, covered by unit tests (the verdict on byte buffers, the cache with an injected reader, the core members with a fake sampler, the row texts and renders) and by one live test that reads the real disk and skips when no disk reports it. On the development Mac the live read returned `Verified` with 0% used for the internal disk. Its timing is in the Measured cost section of `specs/archived/vitalis-system-monitor/validation/macos-sources-spike.md`.
- **Verified:** on the development Mac, the live read of the NVMe SMART log returned a verified status (`cargo test`). The `Failing` path and the VoiceOver reading of the row are done by the owner, 2026-12-09. See `specs/archived/vitalis-system-monitor/validation/macos-checklist.md`, note 7. Other Macs, external disks and other macOS versions are not recorded there.

## Amendment 2026-12-08: the row shows only the remaining health

The owner asked for the row to read `Saúde 100%` and nothing else, without the word Verified and without the wear text. Item 6 of the decision changes: the row `Health` / `Saúde` shows the remaining health in percent, 100 minus `health_pct_used` (for example `97%`), formatted with the locale of the other percent rows. A disk with the verdict `Failing` shows the same row in the critical color, and when it reports no percentage the row shows the word `Failing` / `Falhando` alone, so a failing disk is never hidden. A disk that reports no health, or a healthy disk that reports no percentage, shows no row. The strings for Verified and Wear are removed. VoiceOver reads the label and the value, for example `Saúde, 97%`. The core output (item 5) is unchanged.
