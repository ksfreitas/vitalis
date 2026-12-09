# ADR-0017: Read the health and the temperature of the Windows disks through the storage IOCTL

**Status:** Accepted
**Date:** 2026-12-08
**Feature:** windows-popup-visual-parity
**Spec:** [Feature spec](../specs/archived/windows-popup-visual-parity/spec.md)
**Related:** [ADR 0013](0013-ssd-health-source.md) (the macOS source and the verdict rule that this decision follows), [ADR 0011](0011-vitalis-system-monitor.md) (lightness first). The feature's source choice is architecture Decision 16.

## Context

The Disk panel shows the health of the solid-state disk on macOS (ADR 0013). The Windows panel needs the same row. Architecture Decision 16 of the feature asked for a spike before any code, with two sources:

- (a) `IOCTL_STORAGE_QUERY_PROPERTY` on the physical drive, opened with desired access 0 as `disk.rs` opens its volumes. The queries are the temperature property and the NVMe health log.
- (b) the WMI class `MSFT_StorageReliabilityCounter`.

The spike ran on 2026-12-08 on one machine, unelevated. Its record is `specs/archived/windows-popup-visual-parity/validation/disk-health-spike.md`.

- (a) works on the NVMe disk (GIGABYTE AG4732TB): the temperature property and the health log both answer. The two sources of the spike agree with each other on that disk.
- (a) fails on the RAID virtual disk (AMD-RAID Array 1): the temperature and the health log return error 1 or 87. The first failing call took about 1.5 s, and later calls failed in about 0.01 to 0.04 ms.
- (b) is denied on both disks (access denied), so it gives nothing without elevation.

Architecture Decision 16 says to take (a) when it works without elevation, because it needs no COM start-up in a resident app, and to take (b) only when (a) fails. Here (a) works and (b) does not, so (a) is the source. The resident app keeps the lightness rule of ADR 0011: nothing runs while the Disk panel is closed.

## Decision

1. **Source.** `IOCTL_STORAGE_QUERY_PROPERTY` (0x002D1400) on `\\.\PhysicalDriveN`, opened with desired access 0 and full sharing. No elevation, no driver, no service, no COM and no WMI.
2. **Health.** The NVMe health information log, read through `StorageDeviceProtocolSpecificProperty` with the NVMe protocol, the log page data type and log 02h, 512 bytes at offset 40 of the specific data. The verdict and the percentage used follow ADR 0013: failing when the critical warning has bit 0, 2, 3 or 4 set, or when the available spare is below its threshold. The percentage used is byte 5, capped at 100.
3. **Temperature.** `StorageDeviceTemperatureProperty` of the physical disk that hosts the system volume, which is the connected volume that the volume table marks as the system volume. The value is the hottest entry, in degrees Celsius. The composite temperature in the health log agreed with it on the spike machine, and it is not used.
4. **Which disks.** The physical disks of the connected volumes in the volume table of `disk.rs`. A disk that does not answer its health query gets no row. The volumes are enumerated again at each read, so a volume that came or went is seen at the next read.
5. **When.** Both readings are taken only while the Disk panel asks for them, as the planner decides. The first tick that asks reads at once, the reading is kept for ten minutes, and the first tick that does not ask drops it. Nothing stays open between reads: each query opens and closes its handle.
6. **Unsupported disks.** A disk whose health query fails is unsupported. It is not asked again until the volume table changes, meaning a volume appears, disappears or moves to another disk. The set is kept when the panel closes, so that reopening the panel does not repeat the slow failing call. A failing temperature query alone does not mark a disk. The temperature of an unsupported system disk is not asked.
7. **Output.** The shell gets the same fields as on macOS: a `DiskHealth` for each disk that reports, and `disk_temp_c` for the system disk. The core already writes `health`, `health_pct_used` and `temp_text` from them, so the core is unchanged.
8. **Out of scope.** SATA SMART through ATA pass-through. A disk whose health log does not answer has no health, and no other source is tried.

## Alternatives Considered

- **`MSFT_StorageReliabilityCounter` through WMI (b).** Denied for both disks on the spike machine without elevation. It also needs the COM start-up that the resident app avoids. Rejected.
- **Elevated mode for these reads.** ADR 0010 allows elevation only for the per-process network list. Using it here would make the health depend on a logon task. Rejected.
- **A kernel driver or a SMART tool.** Not allowed: no driver and no service (AGENTS.md), and a third-party tool needs the owner's approval first.
- **Reading the temperature on every tick, as the macOS sensor does.** One query took 0.6 to 0.9 ms on the spike machine, so it would be cheap. Rejected, because architecture Decision 16 sets the cadence to at most every ten minutes. The price is that the temperature on the Disk panel can be up to ten minutes old.

## Consequences

- Each read costs one volume enumeration, and for each disk one open, one or two IOCTLs and one close. The timings above were measured on the spike machine only.
- The unsupported set means that a disk such as the RAID virtual disk is asked at most once per volume table, not once per panel open.
- The health and the temperature are both read when the panel opens and then at most every ten minutes. The macOS health has the same cadence. The macOS disk temperature is read on each tick, so the two platforms differ in that one reading.
- The core needs no change, because it already reads these fields.
- A later Windows version or driver may stop answering the health log. The disk then has no row, as on macOS (fail closed).

## Non-Obvious Constraints

- **Intended:** the Disk panel shows the health of an NVMe disk that reports it, and the temperature of the system disk. It shows nothing for a disk that does not answer.
- **Implemented:** the parsers, the request builders, the cache, the unsupported set and the wiring, covered by unit tests on byte buffers and fake disks. The core members are covered by tests with the fake sampler. One ignored live test reads the physical drives of the machine that runs it. The unit tests prove the logic, not the hardware behavior.
- **Verified:** only on the spike machine, unelevated, with Windows 11 build 10.0.26300. The NVMe disk (PhysicalDrive0) passed for the temperature and the health log. The RAID virtual disk (PhysicalDrive1) failed and gets no row. Other machines and disk types are outside the spike scope, which is this machine only (`specs/archived/windows-popup-visual-parity/validation/disk-health-spike.md`). The Disk panel row on Windows is recorded as Pass (`specs/archived/windows-popup-visual-parity/validation/README.md`).

## Amendment

**Date:** 2026-12-08

- **Temperature cadence.** The temperature is no longer kept for ten minutes. It is read on every sample while the Disk panel is open, so the value shown is current. This amends decision 5 for the temperature, and it adopts the per-tick read that the Alternatives section rejected. The temperature age described in Consequences no longer applies. Each sample costs one temperature query for the kept system disk. The volume table is enumerated only when no system disk is kept: at the first sample, after a release, and after a health read that finds the table changed.
- **Health cadence.** Unchanged: the health is read at most every ten minutes, and the kept health is dropped when the Disk panel closes. Decision 5 stands for the health.
- **Temperature failures.** A failing temperature query is remembered per disk, in a memo separate from the health one. That disk's temperature is not asked again until the volume table changes, which is seen at the next health read or release, because the table is not enumerated on each sample. The memo never hides a health row, and a failing temperature query alone still does not mark a disk unsupported for its health (decision 6 stands).

## Amendment 2026-12-08: the disk list lags when only the temperature is kept

The planner turns the health bit and the temperature bit on together for the Disk panel, so the lag below shows only when the two bits are on separately. It is accepted and documented here. With only the temperature kept, the list of disks changes only at a health read, which happens at most every ten minutes, and a failing temperature query stays remembered until the volume table changes. In that case a volume that appears or moves to another disk is seen up to ten minutes later. The original text above is kept unchanged.
