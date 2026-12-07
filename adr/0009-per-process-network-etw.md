# ADR-0009: Per-process network usage from ETW, only while the Network panel is open and only elevated

**Status:** Accepted
**Date:** 2026-12-06
**Feature:** vitalis-system-monitor
**Spec:** [spec](../specs/archived/vitalis-system-monitor/spec.md), FR-018, FR-029, FR-032
**Tasks:** T149
**Related:** ADR 0010 (optional elevated mode), [ADR 0006](0006-network-uses.md) (network uses)

## Context

FR-018 asks the four panels for the processes that use their resource most. The Network panel had no list: the spec said so, because Windows gave no per-process traffic to an unelevated process. A feasibility probe on 2026-12-06 (Windows 11 build 26300, an account in Performance Log Users) found:

- `Microsoft-Windows-Kernel-Network` ({7DD42A49-5329-4832-8DFD-43D979153A88}): `StartTraceW` succeeds, `EnableTraceEx2` returns 5 (access denied).
- The NT Kernel Logger is denied as well.
- `Microsoft-Windows-TCPIP` enables, but its events do not attribute bytes to a process reliably.

The owner then ran `net_probe` elevated on the same machine. The Kernel-Network provider delivers the send and receive events, and the properties are named `PID`, `size`, `daddr`, `saddr`, `dport`, `sport`, `startime`, `endtime`, `seqnum` and `connid`. The `PID` property is the owner. The process ID of the event header is not: for many receives it is the System process. IPv6 events decode `PID` and `size`, and their addresses are 16 bytes long.

The owner decided (2026-12-06) on an optional elevated mode (ADR 0010): Vitalis may register a logon task with the highest privileges and start elevated. When Vitalis is not elevated, the per-process list is not shown.

## Decision

1. The Network panel shows up to four processes, ranked by download plus upload bytes per second. Each row has its name, its total and the texts of the download and the upload. The rows come from the events of `Microsoft-Windows-Kernel-Network`: sends 10 (TCPv4), 26 (TCPv6), 42 (UDPv4), 58 (UDPv6); receives 11, 27, 43, 59.
2. The reading runs only in an elevated process. Without elevation the sampler reads the process token and returns `NeedsElevation` (reason 9, `needs_elevation`). It makes no ETW call, opens no session and starts no thread. The shell hides the list card for that reason.
3. The reading runs only while the Network panel is open. The planner requests `NET_PROCESSES` for that panel and for nothing else. The session `Vitalis-NET` (real-time, keywords IPv4 `0x10` and IPv6 `0x20`, level Informational) and its consumer thread start with the first request. They stop and the thread is joined when the request ends, and again on `Drop`.
4. Bytes belong to the `PID` property. Loopback destinations (127.0.0.0/8, `::1`, and the IPv4-mapped 127.x form) are skipped, because they are not network traffic. Properties are read by name with `TdhGetPropertySize` and `TdhGetProperty`; no offset of the event is assumed. An address is IPv4 when it is 4 bytes long and IPv6 when it is 16.
5. Rates are the difference between two totals over the shell's monotonic clock. The first reading after a start is a gap, an empty list. A clock that goes back is also a gap.
6. A process is named by the file name of its image, read with `OpenProcess` (query limited) and `QueryFullProcessImageNameW`, as the other process lists name theirs. The system process (ID 4) is `System`. A process whose image cannot be read is named by its ID as text. Names are cached until the request ends.
7. Ties are ordered by total, then by name without case, then by process ID. The core applies the same order (`vitalis_sensors::net_process_order`).
8. Any failure after elevation (start, enable, open, a consumer thread that ended, access denied) reports `UnsupportedOs`. The core writes one Warn diagnostic (`net_processes_failed`) when a failure begins. Nothing is shown in the list, and the failure is never an empty list.
9. The panel details carry `processes` for the Network panel with the same row shape as the other panels, plus `down_text` and `up_text`. When the source is unavailable the `processes` key is left out and `processes_reason` carries the reason code. A gap gives `"processes": []`.
10. The owner's self-check: `net_probe.exe --sampler --seconds 8`, in an elevated PowerShell after `cargo build -p vitalis-sensors --example net_probe --locked`. It runs this sampler, prints the list each second, the event counts by ID and the decoded fields. It uses its own session name, so a running Vitalis session is never stopped.

## Alternatives Considered

- **Per-process I/O counters** (`GetProcessIoCounters`, or the process I/O fields of `NtQuerySystemInformation`). They are available without elevation, but they count disk and network I/O together, and they do not split the network part. Rejected.
- **`Microsoft-Windows-TCPIP` provider.** It enables without elevation, but its events do not attribute bytes to a process reliably (probe, 2026-12-06). Rejected.
- **`GetPerTcpConnectionEStats` and its IPv6 form.** Per-connection byte counters with the owner's process ID. Reading them needs elevation, they cover TCP only, and each reading enumerates every connection. Rejected for this increment; it may serve as a fallback for TCP if the ETW route fails in an elevated run.
- **NT Kernel Logger (`EVENT_TRACE_FLAG_NETWORK_TCPIP`).** It needs elevation (the probe was denied unelevated). It is a system-wide session, shared with other tools, where the provider session is scoped to Vitalis. Rejected.
- **Netstat-like tables** (`GetExtendedTcpTable` and `GetExtendedUdpTable`). They give owner process IDs but no byte counters. Rejected.

## Consequences

- An extra ETW session and a consumer thread exist only while the Network panel is open in an elevated process. This amends the AGENTS.md rule on threads for panel-only readings: see the line that ADR 0009 adds there, and the amendment in architecture.md.
- The rule "no elevation, drivers or services" (FR-032) is amended by ADR 0010, not by this ADR. Without the optional elevated mode nothing in this ADR runs.
- The cost is not measured. The callback reads up to six TDH properties per counted event, keeps a map of totals per process and resolves names once per process. No value goes into any document until a validation record shows one.
- The data stays on the machine. No network request is made, so ADR 0006 does not apply.
- macOS has no such list yet. A macOS equivalent would use `nettop` or the NetworkStatistics framework (a private API, which needs its own ADR under the AGENTS.md rule on private APIs). It is not written.
- The reason code 9 is a new ABI value: `VT_REASON_NEEDS_ELEVATION` in `include/vitalis_core.h`, the Rust `Reason::NeedsElevation`, the header contract test and contracts.md change together.

## Non-Obvious Constraints

- The event header process ID is never used for attribution. A test fixes this with a header that names another process than the `PID` property.
- The owner's elevated probe run of 2026-12-06 (Windows 11 build 26300) is an observation, not a validation record. It showed the IPv4 TCP and UDP events, their property names and the `PID` rule, and the IPv6 `PID` and `size`. The IPv6 address decode follows the same manifest and was not observed.
- The whole sampler, with a real session in an elevated process, has not been run. Its first check is `net_probe --sampler --seconds 8`. No hardware, accuracy or resource value exists yet.
- Not verified: the real NIC attribution (the list does not split traffic by adapter, and the events come from the transport layer), the attribution of traffic through VPN and virtual adapters (the same bytes may be counted once per socket and once per tunnel), QUIC (UDP bytes of its owner), and the behavior after a process ID is reused within one request. Names are cached until the request ends, so a reused ID can show the old name until then.
- Loopback is skipped by destination. A receive from loopback is skipped by the same rule, since its destination is loopback too.
- If a reading fails after elevation, the core writes one diagnostic line. The Win32 code of the failed start is shown by the self-check only, because the core does not carry it.

## Amendment 2026-12-07: stale ETW sessions stopped at resident start

The resident stops the ETW sessions that an earlier crash may have left running. It does this once, when its core handle is created. Before this, a stale session was stopped only when the same reading was enabled again (review item F-B08).

- `platform_sampler` (`crates/vitalis-core/src/ffi.rs:280-285`) runs for the resident role when `vt_create` builds the handle (`ffi.rs:352`), before the sampler is made. It calls `fps_etw::stop_stale_session()` (`crates/vitalis-sensors/src/windows/fps_etw.rs:634-636`), which stops `Vitalis-FPS` by name. It also calls `net_processes::stop_stale_session()` (`crates/vitalis-sensors/src/windows/net_processes.rs:371-375`), which stops `Vitalis-NET` by name only when the process is elevated.
- `Vitalis-FPS` is the session of the frame-rate reading (`fps_etw.rs:63`). The settings role runs neither call (`ffi.rs:279`).
- The resident creates its handle only after the single-instance check. A second start that loses the check returns first (`native/windows/Vitalis/Main.cpp:153-157`; `native/windows/Vitalis/Host/App.cpp:243`). So it does not stop a session that the running copy uses.

The stop is by session name. The code does not check which process created the session. Decision 3 is unchanged: `Vitalis-NET` still runs only while the Network panel is open. The original text above is kept unchanged.
