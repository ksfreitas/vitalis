#pragma once
// UI Automation probe of the taskbar widget (ADR 0022; architecture Decision 7). TaskbarProbe starts one thread while
// taskbar mode is on. The thread initializes COM as MTA, reads the taskbar elements through one cache request and keeps
// each reading in a mailbox. It never touches UI objects and never calls the core.
//
// Reads run on events only: structure changes of the taskbar and bounding-rectangle changes of the elements it found,
// changes of the TaskbarAl or TaskbarDa registry values (a change raises no UI Automation event), debounced for 100 ms,
// and RequestProbe. The Windows 11 taskbar keeps moving its elements for about 300 ms after its last structure change
// and raises no event for that motion, so each such reading is followed by settle readings every 150 ms until two in a
// row give the same rectangles, at most 8 readings per run counting the first (ProbeSettle; ADR 0022, amendment of
// 2026-12-21). No timer runs while idle; the thread sleeps until an event, RequestProbe or Stop.
//
// Statuses are the ones of TaskbarProbeModel.h (ok, no_taskbar, element_missing, timeout, com_error). There is no
// taskbar_hidden status. While auto-hide hides the taskbar, the tree may be reduced and the probe may report
// element_missing. The host decides taskbar_hidden from the appbar state and the taskbar rectangle (the watcher), and it
// ignores probe failures while the taskbar is hidden.
//
// Host contract (the host side is changed by another worker):
// - Each reading is stored in the mailbox, which keeps only the newest one. The notify window then receives one
//   snapshotMessage with wParam = 0 and lParam = 0. The message is a wake-up only; it carries no pointer.
// - The UI thread calls Take() when that message arrives. Take() returns the newest pending snapshot, or null when none
//   is waiting (an earlier message already took it, or the probe is stopped). A snapshot is read only through Take(), and
//   the caller owns the snapshot it returns.
// - Sequence numbers increase within one probe thread. Each thread has its own mailbox, so a reading of a stopped thread
//   never reaches a later Start().
//
// Lifetime: Stop() signals the thread and returns at once; nothing is joined on the UI thread. The thread removes its
// UI Automation handlers and releases COM on its own thread, then it exits. The thread holds its state through a
// shared pointer, so this object may be destroyed first. The Log object must outlive that thread, which ends after its
// current UI Automation call.
//
// Setup failure: a COM or UI Automation setup failure posts one com_error snapshot and the thread ends; Alive() is then
// false. RequestProbe() starts a fresh thread when the thread is dead, at most three times until a snapshot whose status
// is not com_error is taken. Start() after Stop() starts a fresh thread.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdint>
#include <memory>
#include <thread>

#include "Platform/TaskbarProbeModel.h"

namespace vitalis {

class Log;

}  // namespace vitalis

namespace vitalis::host {

namespace detail {

// State of one probe thread, shared by the thread, its UI Automation handlers and the TaskbarProbe object. Defined in
// TaskbarProbe.cpp.
struct ProbeSignal;

}  // namespace detail

// One reading of the taskbar, in screen pixels. Returned by TaskbarProbe::Take(); the caller owns it.
struct ProbeSnapshot {
    std::uint32_t sequence = 0;                 // increases within one probe thread; the host drops older ones
    vitalis::ProbeStatus status = vitalis::ProbeStatus::ElementMissing;
    vitalis::ProbeRect startRect;               // Start button
    vitalis::ProbeRect appAreaRect;             // union of the task buttons; with none, the Start button alone
    vitalis::ProbeRect trayStartRect;           // bounding rectangle of the tray start element (SystemTrayIcon)
    vitalis::ProbeRect widgetsRect;             // the Widgets button when drawn; else all zero
    bool centered = true;                       // the taskbar alignment read with the reading
};

class TaskbarProbe {
public:
    // notifyWindow receives snapshotMessage (wParam and lParam 0) for each reading; the UI thread then calls Take().
    // log may be null.
    TaskbarProbe(HWND notifyWindow, UINT snapshotMessage, vitalis::Log* log);
    ~TaskbarProbe();

    TaskbarProbe(const TaskbarProbe&) = delete;
    TaskbarProbe& operator=(const TaskbarProbe&) = delete;

    // Creates the probe thread, which takes the first reading at once. Returns false when the thread or its events
    // cannot be created. While a live thread runs, a second call changes nothing and returns true. After Stop(), or
    // when the previous thread has died, it starts a fresh thread with a fresh state.
    bool Start();
    // Signals the thread to stop and returns at once; the thread ends on its own, and nothing is joined. Does nothing
    // when no thread was started.
    void Stop();
    // Asks for a fresh reading now, without the debounce. Does nothing before Start() and after Stop(). When the thread
    // died after a setup failure, starts a fresh one, at most three times until a good snapshot is taken. UI thread only.
    void RequestProbe();
    // Returns the newest reading that no Take() has returned yet, or null when none is waiting. Taking a snapshot whose
    // status is not com_error clears the restart count of RequestProbe(). UI thread only.
    std::unique_ptr<ProbeSnapshot> Take();
    // True while the probe thread runs. False before Start(), after Stop(), and after a setup failure ended the thread.
    bool Alive() const;

private:
    // Starts a thread with a fresh state. A previous thread that is still joinable is detached, never joined. Returns
    // false when the thread or its events cannot be created.
    bool StartThread();

    HWND notifyWindow_;
    UINT snapshotMessage_;
    vitalis::Log* log_;
    std::shared_ptr<detail::ProbeSignal> signal_;  // state of the current thread; null after Stop()
    std::thread thread_;
    std::uint32_t restarts_ = 0;                   // restarts of a dead thread since the last good snapshot
};

}  // namespace vitalis::host
