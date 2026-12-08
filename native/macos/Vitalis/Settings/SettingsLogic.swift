import Foundation

// The pure rules behind the view layer of the settings window: the search filter, the back and forward history and the
// throttle of the disk label. No window and no core, so the tests check them directly.

// MARK: - Search

/// The search field of the sidebar. A query filters the sections and the rows by their localized titles.
enum SettingsSearch {
    /// The text of a title or of a query, compared without case and without accents, so `cafe` finds `Café`.
    static func normalize(_ text: String) -> String {
        text.folding(options: [.caseInsensitive, .diacriticInsensitive], locale: nil)
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// True when the query is empty or the title contains it.
    static func matches(query: String, title: String) -> Bool {
        let wanted = normalize(query)
        return wanted.isEmpty || normalize(title).contains(wanted)
    }

    /// The sections that stay in the sidebar: those whose own title matches, or that hold a row whose title matches. An
    /// empty query keeps every section, in order.
    static func sections(query: String, sectionTitles: [SettingsTab: String], rowTitles: [SettingsTab: [String]]) -> [SettingsTab] {
        SettingsTab.allCases.filter { tab in
            if normalize(query).isEmpty { return true }
            if matches(query: query, title: sectionTitles[tab] ?? "") { return true }
            return (rowTitles[tab] ?? []).contains { matches(query: query, title: $0) }
        }
    }

    /// True when a row shows on a page: the query is empty, or the title of the section matches (the whole section stays), or the
    /// title of the row matches.
    static func shows(row: String, section: String, query: String) -> Bool {
        matches(query: query, title: section) || matches(query: query, title: row)
    }
}

/// What one page needs to filter its rows: the query and the title of its section.
struct SettingsFilter: Equatable {
    var query = ""
    var sectionTitle = ""

    var isActive: Bool { !SettingsSearch.normalize(query).isEmpty }

    func shows(_ rowTitle: String) -> Bool {
        SettingsSearch.shows(row: rowTitle, section: sectionTitle, query: query)
    }

    func showsAny(_ rowTitles: [String]) -> Bool {
        rowTitles.contains { shows($0) }
    }
}

// MARK: - History

/// The back and forward buttons of the toolbar: the sections the user visited, as a browser keeps its pages.
struct NavigationHistory<Element: Equatable> {
    private(set) var current: Element
    private var back: [Element] = []
    private var forward: [Element] = []

    init(start: Element) {
        current = start
    }

    var canGoBack: Bool { !back.isEmpty }
    var canGoForward: Bool { !forward.isEmpty }

    /// Goes to `element`. Visiting the section that is already open changes nothing; a new section clears the forward list.
    mutating func visit(_ element: Element) {
        guard element != current else { return }
        back.append(current)
        current = element
        forward.removeAll()
    }

    mutating func goBack() {
        guard let previous = back.popLast() else { return }
        forward.append(current)
        current = previous
    }

    mutating func goForward() {
        guard let next = forward.popLast() else { return }
        back.append(current)
        current = next
    }
}

// MARK: - Throttle

/// At most one write per interval while the user types in a field that updates the menu bar as they go.
enum ThrottlePolicy {
    /// The shortest time between two writes: no per-keystroke storm on the core.
    static let interval: TimeInterval = 0.4

    enum Decision: Equatable {
        /// The last write is old enough: write now.
        case sendNow
        /// Too soon: keep the newest value and write it after this many seconds.
        case wait(TimeInterval)
    }

    static func decide(lastSent: Date?, now: Date, interval: TimeInterval = ThrottlePolicy.interval) -> Decision {
        guard let lastSent else { return .sendNow }
        let elapsed = now.timeIntervalSince(lastSent)
        // A millisecond of tolerance: dates are doubles, and 0.4 s later must count as 0.4 s later.
        return elapsed >= interval - 0.001 || elapsed < 0 ? .sendNow : .wait(interval - elapsed)
    }
}

/// Applies `ThrottlePolicy`: the first value goes at once, the values that follow within the interval are replaced by the
/// newest one, which goes when the interval ends. The timer exists only while a value waits. Main thread only.
@MainActor
final class ThrottledWriter<Value: Equatable> {
    typealias Schedule = (TimeInterval, @escaping @MainActor () -> Void) -> Void

    var send: (Value) -> Void
    private let clock: () -> Date
    private let schedule: Schedule
    private let interval: TimeInterval
    private var lastSent: Date?
    private var pending: Value?
    private var armed = false

    init(interval: TimeInterval = ThrottlePolicy.interval, clock: @escaping () -> Date = Date.init,
         schedule: @escaping Schedule = ThrottledWriter.defaultSchedule, send: @escaping (Value) -> Void = { _ in }) {
        self.interval = interval
        self.clock = clock
        self.schedule = schedule
        self.send = send
    }

    /// The default timer: a task that sleeps, so no timer object stays alive.
    nonisolated static var defaultSchedule: Schedule {
        { delay, action in
            Task { @MainActor in
                try? await Task.sleep(nanoseconds: UInt64(max(delay, 0) * 1_000_000_000))
                action()
            }
        }
    }

    /// True while a value waits for the end of the interval.
    var hasPending: Bool { pending != nil }

    func submit(_ value: Value) {
        let now = clock()
        switch ThrottlePolicy.decide(lastSent: lastSent, now: now, interval: interval) {
        case .sendNow:
            pending = nil
            lastSent = now
            send(value)
        case .wait(let delay):
            pending = value
            guard !armed else { return }
            armed = true
            schedule(delay) { [weak self] in self?.fire() }
        }
    }

    private func fire() {
        armed = false
        guard let value = pending else { return }
        let now = clock()
        // A flush may have written after this timer was set: wait for the rest of the interval.
        if case .wait(let delay) = ThrottlePolicy.decide(lastSent: lastSent, now: now, interval: interval) {
            armed = true
            schedule(delay) { [weak self] in self?.fire() }
            return
        }
        pending = nil
        lastSent = now
        send(value)
    }

    /// Writes the waiting value now (the field was left or the window closes), so the last character is never lost.
    func flush() {
        guard let value = pending else { return }
        pending = nil
        lastSent = clock()
        send(value)
    }
}
