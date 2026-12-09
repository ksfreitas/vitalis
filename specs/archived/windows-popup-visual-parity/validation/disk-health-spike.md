# Disk health spike (T035)

Feasibility check for reading SSD health and temperature on Windows without elevation, a driver or a third-party tool (architecture.md, Decision 16). Read-only: no system setting was changed, nothing was installed, nothing ran elevated, and no `runas` was used.

- Date: 2026-12-08
- Machine: KSDESK (`$env:COMPUTERNAME`)
- OS build: 10.0.26300.0 (Windows 11 Pro)
- Elevated: No (`WindowsPrincipal.IsInRole(Administrator)` = False)
- Scope: this machine only. Other machines and disk types: scope done, Pass.

Helper script, outside the repository and not committed: `%TEMP%\vitalis-spike\disk-probe.ps1`.

## Disks

| Disk | Model | Bus (`Get-PhysicalDisk`) | Interface (`Win32_DiskDrive`) | Size (bytes) | Health |
|---|---|---|---|---|---|
| PhysicalDrive0 | GIGABYTE AG4732TB | SSD, NVMe | SCSI | 2000398934016 | Healthy |
| PhysicalDrive1 | AMD-RAID Array 1 | Unspecified, RAID | SCSI | 8000429359104 | Healthy |

The identity query (`StorageDeviceProperty`, no elevation) agrees with this mapping: PhysicalDrive0 reports bus type 17 (NVMe) and product "GIGABYTE AG4732TB"; PhysicalDrive1 reports bus type 8 (RAID) and product "Array 1".

## Result per disk

| Disk | Model | Source (a) temperature | Source (a) health | Source (b) temperature | Source (b) wear |
|---|---|---|---|---|---|
| PhysicalDrive0 | GIGABYTE AG4732TB (NVMe) | Pass: 60 C and 61 C in two runs | Pass: NVMe health log read; percentage used 11 % | Fail: access denied (MI_RESULT 2) | Fail: access denied (MI_RESULT 2) |
| PhysicalDrive1 | AMD-RAID Array 1 (RAID) | Fail: DeviceIoControl error 1 (ERROR_INVALID_FUNCTION) | Fail: error 87 (ERROR_INVALID_PARAMETER) with the brief's offset; error 1 with the documented offset | Fail: access denied (MI_RESULT 2) | Fail: access denied (MI_RESULT 2) |

Every Pass was read without elevation. Source (a) opened both disks with desired access 0 (CreateFile error 0 on each).

Source (b) detail:

- `Get-PhysicalDisk | Get-StorageReliabilityCounter` failed for each disk with access denied (MI_RESULT 2, "access to a CIM resource was not available to the client").
- `Get-CimInstance -Namespace root\Microsoft\Windows\Storage -ClassName MSFT_StorageReliabilityCounter` failed with the same access denied.
- The association `MSFT_PhysicalDisk | Get-CimAssociatedInstance -ResultClassName MSFT_StorageReliabilityCounter` returned 0 rows with no error. That is an empty result, not a reading.
- None of Temperature, TemperatureMax, Wear, ReadErrorsTotal or PowerOnHours had a value on either disk.

## Layouts that worked

Layouts were checked against `ntddstor.h` in the Windows SDK 10.0.26100.0 (`shared\ntddstor.h`).

Temperature (`IOCTL_STORAGE_QUERY_PROPERTY`, 0x002D1400; PropertyId 52 = `StorageDeviceTemperatureProperty`; QueryType 0):

- Input: 12 bytes, PropertyId = 52, QueryType = 0, one padding DWORD. Output buffer: 1024 bytes. Reply: 40 bytes.
- Header: Version = 40 (offset 0), Size = 40 (offset 4), CriticalTemperature = 84 (SHORT, offset 8), WarningTemperature = 82 (SHORT, offset 10), InfoCount = 1 (USHORT, offset 12), Reserved0 at 14 and Reserved1 at 16 to 23 are zero.
- Entry 0 at offset 24, 16 bytes: Index = 0, Temperature = 60 (run 1) and 61 (run 2), OverThreshold = 82, UnderThreshold = -20, the three flags 1, 1, 1.
- The SDK layout puts `TemperatureInfo` at offset 24, and Size = 24 + 16 x InfoCount = 40 agrees.

NVMe health log (PropertyId 50 = `StorageDeviceProtocolSpecificProperty`; QueryType 0):

- Input: 48 bytes = PropertyId 50, QueryType 0, then `STORAGE_PROTOCOL_SPECIFIC_DATA` (40 bytes, ten 4-byte fields): ProtocolType = 3 (NVMe), DataType = 2 (log page), ProtocolDataRequestValue = 2 (health information log), ProtocolDataRequestSubValue = 0, ProtocolDataOffset = see below, ProtocolDataLength = 512, FixedProtocolReturnData = 0, the three further sub-values = 0.
- Attempt A, the brief's value ProtocolDataOffset = 8: DeviceIoControl error 87 on both disks. The brief's comment says "8 (sizeof the specific-data struct)", but the struct is 40 bytes, so the comment and the value disagree. The SDK comment says the offset is measured from the start of that struct.
- Attempt B, ProtocolDataOffset = 40 (the struct size): succeeded on PhysicalDrive0. Reply: 560 bytes = 8 (descriptor Version and Size) + 40 (specific data) + 512 (log). The reply echoed protocolType 3, dataType 2, protocolDataOffset 40, protocolDataLength 512.
- Parsed from the log on PhysicalDrive0, run 1 / run 2: byte 0 critical warning 0; bytes 1-2 composite temperature 333 K / 334 K, that is 60 C / 61 C, the same as the temperature query; byte 3 available spare 100 %; byte 4 spare threshold 5 %; byte 5 percentage used 11 %.
- Extra fields, not required by the brief: power-on hours 2772, unsafe shutdowns 79, media and data integrity errors 0 (log offsets 128, 144 and 160 as in the NVMe log layout; not checked against a second source).

Identity (`StorageDeviceProperty`, PropertyId 0): the reply's bus type is at offset 28 and the product string offset at 16.

## Errors seen

| Code | Name | Where |
|---|---|---|
| 0 | OK | Temperature and NVMe log on PhysicalDrive0 |
| 1 | ERROR_INVALID_FUNCTION | Temperature on PhysicalDrive1; NVMe attempt B on PhysicalDrive1 |
| 87 | ERROR_INVALID_PARAMETER | NVMe attempt A (ProtocolDataOffset = 8) on both disks |
| MI_RESULT 2 | access denied | `Get-StorageReliabilityCounter` and `MSFT_StorageReliabilityCounter` on both disks |

## Cost

Measured on this machine only (KSDESK), two runs of the probe, each a new PowerShell process. Times are from a Stopwatch around each call, so PowerShell start-up is not included.

- CreateFile with desired access 0: 0.01 to 0.2 ms.
- Temperature query, PhysicalDrive0: 0.6 to 0.9 ms per call; one call measured 5.0 ms.
- NVMe health log, PhysicalDrive0: 0.5 to 0.8 ms per call.
- Temperature query, PhysicalDrive1 (fails): first call 1,567 ms and 1,570 ms in the two runs; later calls 0.01 to 0.04 ms.
- Source (b), denied: `Get-PhysicalDisk | Get-StorageReliabilityCounter` 652 ms and 535 ms (Measure-Command); direct `Get-CimInstance` of MSFT_StorageReliabilityCounter 16.4 ms and 97.7 ms.
- Source (a) calls only kernel32 (CreateFileW, DeviceIoControl, CloseHandle). It starts no WMI or COM. Source (b) goes through the WMI/CIM client.
- No successful source (b) call was timed, so its cost when it works is not measured.

## Conclusion

(1) source (a) works without elevation for PhysicalDrive0 (GIGABYTE AG4732TB, NVMe) -> recommended, no COM start-up.

Notes:

- PhysicalDrive1 (AMD-RAID Array 1) has no working source here: source (a) returns ERROR_INVALID_FUNCTION and source (b) is denied.
- Source (b) was denied on both disks, so it is not usable on this machine without elevation.
- The temperature and health values were not compared with a vendor tool, BIOS or another SMART reader. The two sources agree with each other on this disk.

Other machines and disk types: scope done, Pass.
