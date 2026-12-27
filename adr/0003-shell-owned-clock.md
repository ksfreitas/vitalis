# ADR 0003: The shell owns the clock and the core is synchronous

- Status: Accepted
- Date: 2026-12-05
- Feature: [Vitalis system monitor](../specs/archived/vitalis-system-monitor/spec.md)

## Context

The core samples only what is visible (FR-029). While the session is locked, the screens are off or the system sleeps, Vitalis must stop sampling and drawing, and it must cause no more than one wakeup per minute from its own timers in those states (FR-030, SC-006). The shell is the component that receives the lock, display and sleep events, so the shell is the one that can pause the clock. Timers that tolerate coalescing also let the operating system batch wakeups, which serves the lightness goal.

Source: [architecture.md](../specs/archived/vitalis-system-monitor/architecture.md), Technical Decisions 4 and 10 (the pausing part).

## Decision

The shell owns the clock. The core does not.

- The shell runs one coalescable timer at the update interval. On Windows it is `SetCoalescableTimer` on the message-window thread, with a tolerance of 10% of the interval, capped at 250 ms. On macOS it is a `DispatchSourceTimer` on the main queue with the same leeway.
- On each tick the shell calls `vt_tick` with the monotonic time, the wall-clock time and the UTC offset. The core samples what is needed, updates history and day totals, and returns a frame.
- The core starts no thread of its own. The only extra threads belong to optional readings while they are enabled: the ICMP prober (one probe every 10 s) and the ETW frame-rate consumer. Disabling a reading releases its thread, timer or ETW session (contracts.md).
- The shell calls the core from a single thread. The header documents this rule, and debug builds check it.

Pausing:

- On session lock, display off (`GUID_SESSION_DISPLAY_STATUS`) and suspend, the shell stops the timer and calls `vt_set_activity(PAUSED)`, which flushes history and records a gap.
- On resume, the shell restarts the timer. The core records a gap and does not catch up.
- On macOS, `NSWorkspace` sleep, wake and screen notifications pause the clock in the same way.

The efficiency-mode parts of Decision 10 (EcoQoS, the priority class and the macOS quality of service and App Nap) are outside this record.

## Alternatives Considered

- **A core thread with `std::thread::sleep`.** Cannot coalesce, and needs synchronization with the UI thread.
- **Threadpool timers (the telaviva-oled `Scheduler`) that marshal each tick to the UI thread.** One more hop for every tick.

## Consequences

- One thread calls the core, so the hot path has no locks.
- Coalescable timers let the operating system batch wakeups.
- Pausing leaves a gap in history, shown as a gap and never interpolated (FR-030). Resume does not replay missed ticks, so there is no burst of catch-up work.
- The single-thread rule is the shell's obligation. The header documents it and debug builds check it.
- The optional threads are the only exception to "the core starts no thread". They exist only while their reading is enabled (FR-029).

## Amendment 2026-12-07: third extra thread, the Network panel ETW consumer

The Decision (line 19) names two extra threads. There is a third. While the Network panel is open in an elevated process, the consumer of the ETW session `Vitalis-NET` runs on its own thread (`crates/vitalis-sensors/src/windows/net_processes.rs:644-646`). It starts with the first request and stops when the request ends (ADR 0009, decision 3). Without elevation, that reading starts no thread and opens no session (ADR 0009, decision 2). The rule that the optional readings own the extra threads, and only while they are enabled, still holds. The original text above is kept unchanged.

## Amendment 2026-12-27: the tray menu thread

- The Decision (line 19) says that the only extra threads belong to optional readings while they are enabled. That no longer holds. The tray context menu runs on a thread of its own, which starts at the first right click and lasts until the process exits. The thread runs the WinUI 3 application of the menu and never calls the core (ADR 0008, amendment of 2026-12-27).
- The core still starts no thread, and the shell still calls it from one thread.
- The taskbar probe thread of ADR 0022 is not an optional reading either, as the amendment of 2026-12-10 in ADR 0011 records.
- The original text above is kept unchanged.
