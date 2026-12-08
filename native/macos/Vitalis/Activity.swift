import AppKit
import Foundation

// The clock and the activity of the resident app (ADR 0003, T131).
//
// The shell owns the clock. One coalescable `DispatchSourceTimer` runs on the main queue, because the
// core handle is single-threaded and the main thread is the thread that owns it. While the system
// sleeps, the screens are off or the session is not active, the timer is cancelled and the core is
// told `PAUSED`. On resume the timer starts again with a fresh deadline: ticks that were missed are
// never replayed.

// MARK: - Timer rule

/// The pure rule of the tick timer.
enum TickTimerRule {
    /// Update interval limits of the settings, in seconds.
    static let intervalRange: ClosedRange<Int> = 1...10
    /// The most the timer may be late, in seconds.
    static let maxLeeway: TimeInterval = 0.25

    /// The interval to use for a settings value. A value outside 1 to 10 is clamped.
    static func interval(forSettingsSeconds seconds: Int) -> TimeInterval {
        TimeInterval(min(max(seconds, intervalRange.lowerBound), intervalRange.upperBound))
    }

    /// The interval while a popover is open, in seconds. The setting paces the menu bar only.
    static let popoverInterval: TimeInterval = 1

    /// The interval the timer uses: `popoverInterval` while a popover is open, otherwise the settings value (clamped).
    static func interval(forSettingsSeconds seconds: Int, popoverOpen: Bool) -> TimeInterval {
        let configured = interval(forSettingsSeconds: seconds)
        return popoverOpen ? min(configured, popoverInterval) : configured
    }

    /// The leeway for an interval: 10% of it, never more than 250 ms.
    static func leeway(forInterval interval: TimeInterval) -> TimeInterval {
        min(interval * 0.1, maxLeeway)
    }
}

// MARK: - Activity state machine

/// A reason to stop sampling. Each one comes in as a pair of notifications.
enum PauseReason: Hashable, CaseIterable {
    /// `NSWorkspace.willSleepNotification` until `didWakeNotification`.
    case systemSleep
    /// `NSWorkspace.screensDidSleepNotification` until `screensDidWakeNotification`.
    case screensOff
    /// `NSWorkspace.sessionDidResignActiveNotification` until `sessionDidBecomeActiveNotification`
    /// (fast user switching, lock).
    case sessionInactive
}

/// What a change of the pause reasons asks the app to do.
enum ActivityTransition: Equatable {
    case none
    case pause
    case resume
}

/// Tracks the reasons that hold the app paused. The app samples only when no reason holds it.
struct ActivityTracker: Equatable {
    private(set) var reasons: Set<PauseReason> = []

    var isPaused: Bool { !reasons.isEmpty }

    /// Adds a reason. Returns `.pause` when this is what stops an active app.
    mutating func begin(_ reason: PauseReason) -> ActivityTransition {
        let wasPaused = isPaused
        reasons.insert(reason)
        return !wasPaused && isPaused ? .pause : .none
    }

    /// Removes a reason. Returns `.resume` when this is the last one that held the app paused.
    mutating func end(_ reason: PauseReason) -> ActivityTransition {
        let wasPaused = isPaused
        reasons.remove(reason)
        return wasPaused && !isPaused ? .resume : .none
    }
}

// MARK: - Tick timer

/// A repeating timer on the main queue with leeway. Starting it again replaces the previous source and
/// uses a fresh deadline, so there is never a catch-up burst.
final class TickTimer {
    private var source: DispatchSourceTimer?
    private let queue: DispatchQueue

    /// `queue` is the main queue in the app. Tests pass another queue.
    init(queue: DispatchQueue = .main) {
        self.queue = queue
    }

    deinit {
        source?.cancel()
    }

    var isRunning: Bool { source != nil }

    /// Starts firing `handler` every `interval` seconds, first after one interval.
    func start(interval: TimeInterval, handler: @escaping () -> Void) {
        stop()
        let timer = DispatchSource.makeTimerSource(flags: [], queue: queue)
        timer.schedule(deadline: .now() + interval, repeating: interval, leeway: .nanoseconds(Int(TickTimerRule.leeway(forInterval: interval) * 1_000_000_000)))
        timer.setEventHandler(handler: handler)
        timer.resume()
        source = timer
    }

    /// Cancels the timer. Safe to call when it is not running.
    func stop() {
        source?.cancel()
        source = nil
    }
}

// MARK: - Workspace notifications

/// Subscribes to the workspace sleep, wake, screen and session notifications and reports them as
/// pause reasons. It holds no state of its own beyond the observers.
final class ActivityObserver {
    private var tokens: [NSObjectProtocol] = []
    private let center: NotificationCenter

    /// - Parameter center: the workspace notification center in the app; tests pass their own.
    init(center: NotificationCenter = NSWorkspace.shared.notificationCenter,
         onBegin: @escaping (PauseReason) -> Void,
         onEnd: @escaping (PauseReason) -> Void) {
        self.center = center
        let pairs: [(Notification.Name, Notification.Name, PauseReason)] = [
            (NSWorkspace.willSleepNotification, NSWorkspace.didWakeNotification, .systemSleep),
            (NSWorkspace.screensDidSleepNotification, NSWorkspace.screensDidWakeNotification, .screensOff),
            (NSWorkspace.sessionDidResignActiveNotification, NSWorkspace.sessionDidBecomeActiveNotification, .sessionInactive),
        ]
        for (start, finish, reason) in pairs {
            tokens.append(center.addObserver(forName: start, object: nil, queue: .main) { _ in onBegin(reason) })
            tokens.append(center.addObserver(forName: finish, object: nil, queue: .main) { _ in onEnd(reason) })
        }
    }

    deinit {
        for token in tokens { center.removeObserver(token) }
    }
}

// MARK: - App Nap

/// Keeps the app responsive while a popover is open, and lets App Nap work the rest of the time.
///
/// App Nap is never disabled. While no popover is open there is no activity token, so the system may
/// nap the app and coalesce its timer. While a popover is open the token asks for user-initiated
/// responsiveness, and it is released when the popover closes.
final class AppNapGate {
    private var token: NSObjectProtocol?
    private let process: ProcessInfo

    init(process: ProcessInfo = .processInfo) {
        self.process = process
    }

    deinit {
        if let token { process.endActivity(token) }
    }

    /// True while a popover holds the activity token.
    var isHoldingActivity: Bool { token != nil }

    /// Call with true when the first popover opens and with false when the last one closes.
    func setPopoverOpen(_ open: Bool) {
        if open {
            guard token == nil else { return }
            token = process.beginActivity(options: [.userInitiatedAllowingIdleSystemSleep], reason: "Vitalis popover open")
        } else if let token {
            process.endActivity(token)
            self.token = nil
        }
    }
}
