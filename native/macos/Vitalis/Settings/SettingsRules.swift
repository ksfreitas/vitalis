import Foundation

// The pure rules of the settings window: the patches it sends, the checks of what the user types and the mapping of the
// core's typed errors to words. No window and no core, so the tests check them directly.

// MARK: - Patches

/// The JSON merge patches the window sends (contracts.md, settings.json). Arrays are replaced whole by a merge patch, so
/// the indicators and the disks always travel as complete lists, copied from what the core stored.
enum SettingsPatch {
    static func interval(_ seconds: Int) -> [String: Any] { ["update_interval_s": seconds] }
    static func historyInterval(_ seconds: Int) -> [String: Any] { ["history_interval_s": seconds] }
    static func processRows(_ rows: Int) -> [String: Any] { ["process_rows": rows] }
    static func startAtLogin(_ enabled: Bool) -> [String: Any] { ["start_at_login": enabled] }
    static func gpuMode(perGpu: Bool) -> [String: Any] { ["gpu_tray_mode": perGpu ? "per_gpu" : "busiest"] }
    static func indicators(_ list: [[String: Any]]) -> [String: Any] { ["indicators": list] }
    static func disks(_ list: [[String: Any]]) -> [String: Any] { ["disks": list] }
    static func disksAndIndicators(disks: [[String: Any]], indicators: [[String: Any]]) -> [String: Any] {
        ["disks": disks, "indicators": indicators]
    }
    static func latencyEnabled(_ enabled: Bool) -> [String: Any] { ["latency": ["enabled": enabled]] }
    static func latencyTarget(_ target: String) -> [String: Any] { ["latency": ["target": target]] }
    static func fpsEnabled(_ enabled: Bool) -> [String: Any] { ["fps": ["enabled": enabled]] }

    /// Restores the General section: the general members at their defaults, the listed processes included (contracts.md,
    /// "Reset a section"). `crisp_icon` is a Windows member; the patch still names it so the section is the one of the contract.
    static var resetGeneral: [String: Any] {
        [
            "update_interval_s": NSNull(), "history_interval_s": NSNull(), "process_rows": NSNull(), "start_at_login": NSNull(),
            "crisp_icon": NSNull(), "gpu_tray_mode": NSNull(),
        ]
    }

    /// Restores the Indicators section: the catalog list.
    static var resetIndicators: [String: Any] { ["indicators": NSNull()] }

    /// Restores the Disks section: the system volume in slot 0.
    static var resetDisks: [String: Any] { ["disks": NSNull()] }

    /// Restores both optional readings (not offered by the window; the contract names it).
    static var resetOptional: [String: Any] { ["latency": NSNull(), "fps": NSNull()] }

    // MARK: Lists

    /// The list with the `member` of the entry `id` set to `value`. A nil value removes the member. An id the list does not
    /// hold leaves it unchanged.
    static func setting(_ member: String, to value: Any?, ofIndicator id: String, in list: [[String: Any]]) -> [[String: Any]] {
        list.map { entry in
            guard entry["id"] as? String == id else { return entry }
            var copy = entry
            if let value { copy[member] = value } else { copy.removeValue(forKey: member) }
            return copy
        }
    }

    /// The list with the entry `id` moved by `offset` places (negative is up). The ends stay where they are.
    static func moving(indicator id: String, by offset: Int, in list: [[String: Any]]) -> [[String: Any]] {
        guard let index = list.firstIndex(where: { $0["id"] as? String == id }) else { return list }
        let target = min(max(index + offset, 0), list.count - 1)
        guard target != index else { return list }
        var copy = list
        let entry = copy.remove(at: index)
        copy.insert(entry, at: target)
        return copy
    }

    /// The list after rows of the displayed order moved, as the `.onMove` modifier says (`source` offsets go before the element at
    /// `destination`). The displayed rows can be fewer than the stored entries (an id the catalog does not know is not shown);
    /// those entries keep their places. Returns nil when an offset is out of range.
    static func reordering(displayed ids: [String], from source: IndexSet, to destination: Int, in list: [[String: Any]]) -> [[String: Any]]? {
        guard !source.isEmpty, source.allSatisfy({ ids.indices.contains($0) }), (0...ids.count).contains(destination) else { return nil }
        let moving = source.sorted().map { ids[$0] }
        var order = ids
        for index in source.sorted(by: >) { order.remove(at: index) }
        order.insert(contentsOf: moving, at: destination - source.filter { $0 < destination }.count)
        var next = order.makeIterator()
        return list.map { entry in
            guard let id = entry["id"] as? String, ids.contains(id), let replacement = next.next() else { return entry }
            return list.first { $0["id"] as? String == replacement } ?? entry
        }
    }

    /// True when the entry `id` can move by `offset`.
    static func canMove(indicator id: String, by offset: Int, in list: [[String: Any]]) -> Bool {
        guard let index = list.firstIndex(where: { $0["id"] as? String == id }) else { return false }
        return (0..<list.count).contains(index + offset)
    }
}

// MARK: - Numbers typed by the user

enum ThresholdParser {
    /// A number typed in a threshold box: digits with a comma or a point as the decimal mark, no sign, no group mark.
    /// Returns nil for anything else.
    static func parse(_ text: String) -> Double? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        let allowed = CharacterSet(charactersIn: "0123456789.,")
        guard trimmed.unicodeScalars.allSatisfy({ allowed.contains($0) }) else { return nil }
        let marks = trimmed.filter { $0 == "." || $0 == "," }
        guard marks.count <= 1, trimmed.first?.isNumber == true, trimmed.last?.isNumber == true else { return nil }
        return Double(trimmed.replacingOccurrences(of: ",", with: "."))
    }
}

/// A whole number of degrees typed in a scale box: digits with an optional minus sign before them. A threshold takes
/// no sign and may have a decimal part; a scale bound takes neither. Returns nil for anything else.
enum ScaleParser {
    static func parse(_ text: String) -> Int? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        let digits = trimmed.hasPrefix("-") ? trimmed.dropFirst() : Substring(trimmed)
        guard !digits.isEmpty, digits.allSatisfy({ $0.isASCII && $0.isNumber }) else { return nil }
        return Int(trimmed)
    }
}

// MARK: - Interval

enum IntervalRule {
    /// The default of `update_interval_s` on macOS (`DEFAULT_UPDATE_INTERVAL_S` in the core): 3 s. The General page shows
    /// it when the core sends no value. Windows keeps 1 s.
    static let defaultValue = 3

    /// The choices of the interval picker. The core keeps 1 to 10 s, and the fixed choices keep the app light. A stored value
    /// outside the fixed list is added at its place, so the picker always shows what is stored.
    static func choices(stored: Int) -> [Int] {
        let clamped = min(max(stored, TickTimerRule.intervalRange.lowerBound), TickTimerRule.intervalRange.upperBound)
        var values = [1, 2, 5, 10]
        if !values.contains(clamped) { values.append(clamped) }
        return values.sorted()
    }

    static func clamped(_ stored: Int) -> Int {
        min(max(stored, TickTimerRule.intervalRange.lowerBound), TickTimerRule.intervalRange.upperBound)
    }
}

// MARK: - Background history interval

/// The interval of the background history readings (`history_interval_s`): how often hidden indicators and closed panels are
/// sampled for the history charts. The core keeps whole seconds from 1 to 60 and defaults to 10 on both platforms.
enum HistoryIntervalRule {
    static let range: ClosedRange<Int> = 1...60
    static let defaultValue = 10

    /// The fixed choices of the picker. A stored value outside the list (a hand-edited file) is added at its place, so the
    /// picker always shows what is stored.
    static let fixedChoices = [1, 2, 5, 10, 30, 60]

    static func choices(stored: Int) -> [Int] {
        let value = clamped(stored)
        var values = fixedChoices
        if !values.contains(value) { values.append(value) }
        return values.sorted()
    }

    static func clamped(_ stored: Int) -> Int {
        min(max(stored, range.lowerBound), range.upperBound)
    }
}

// MARK: - Listed processes

/// The number of processes that each detail panel lists on macOS (`process_rows`). The core keeps 1 to 50 and
/// defaults to 10; the stepper of the Panels group uses the same range.
enum ProcessRowsRule {
    static let range: ClosedRange<Int> = 1...50
    static let defaultValue = 10

    static func clamped(_ stored: Int) -> Int {
        min(max(stored, range.lowerBound), range.upperBound)
    }
}

// MARK: - Latency target

/// The destination of the latency reading.
enum LatencyDestination: Equatable {
    case gateway
    case host
}

enum LatencyTargetRule {
    /// The target that means the default gateway in settings.json.
    static let gateway = "gateway"
    /// Longest target, in characters (the core's `MAX_TARGET_CHARS`).
    static let maxChars = 253

    enum Check: Equatable {
        case ok
        case empty
        /// The text has a character the core does not accept, or is too long.
        case invalid
        /// The word `gateway`, which is the other destination.
        case reserved
    }

    static func destination(of target: String) -> LatencyDestination {
        let trimmed = target.trimmingCharacters(in: .whitespaces)
        return trimmed.isEmpty || trimmed.lowercased() == gateway ? .gateway : .host
    }

    /// Checks a typed host with the rule of the core (`is_valid_target`): ASCII letters, digits, dots, hyphens, colons and
    /// underscores, 1 to 253 characters.
    static func check(_ typed: String) -> Check {
        let text = typed.trimmingCharacters(in: .whitespacesAndNewlines)
        if text.isEmpty { return .empty }
        if text.lowercased() == gateway { return .reserved }
        if text.count > maxChars { return .invalid }
        let valid = text.unicodeScalars.allSatisfy { scalar in
            scalar.isASCII && (CharacterSet.alphanumerics.contains(scalar) || "-.:_".unicodeScalars.contains(scalar))
        }
        return valid ? .ok : .invalid
    }

    /// The key of the message under the address box, or nil when the text is fine.
    static func messageKey(for check: Check) -> String? {
        switch check {
        case .ok: return nil
        case .reserved: return "settings.optional.latency.host_reserved"
        case .empty, .invalid: return "settings.optional.latency.host_invalid"
        }
    }
}

// MARK: - Disks

enum DiskRules {
    enum LabelCheck: Equatable {
        case valid
        case empty
        case tooLong
    }

    /// The label as the core counts it: 1 to 4 unicode scalars after trimming (the core's `chars().count()`, not the
    /// grapheme clusters a user sees, so a letter with a combining accent counts twice).
    static func checkLabel(_ typed: String) -> LabelCheck {
        let count = typed.trimmingCharacters(in: .whitespacesAndNewlines).unicodeScalars.count
        if count == 0 { return .empty }
        return count > SettingsCatalog.maxDiskLabelChars ? .tooLong : .valid
    }

    /// The typed text cut to the label length, counted in unicode scalars like `checkLabel`.
    static func clippedLabel(_ typed: String) -> String {
        String(String.UnicodeScalarView(typed.unicodeScalars.prefix(SettingsCatalog.maxDiskLabelChars)))
    }

    static func trimmedLabel(_ typed: String) -> String { typed.trimmingCharacters(in: .whitespacesAndNewlines) }

    enum AddState: Equatable {
        case enabled
        case limitReached
        case noVolumes
        case noFreeVolume
        /// The settings could not be read, so the lists they hold are unknown and no list is sent.
        case unreadable
    }

    /// The state of the Add button. An unreadable document comes first: a list built from it would replace the stored one.
    /// The limit is checked next, then the volume list.
    static func addState(readable: Bool, diskCount: Int, volumeCount: Int, hasFreeVolume: Bool) -> AddState {
        if !readable { return .unreadable }
        if diskCount >= SettingsCatalog.maxDisks { return .limitReached }
        if volumeCount == 0 { return .noVolumes }
        return hasFreeVolume ? .enabled : .noFreeVolume
    }

    /// The lowest slot from 0 to 7 that no disk uses.
    static func freeSlot(used: [Int]) -> Int? {
        (0..<SettingsCatalog.maxDisks).first { !used.contains($0) }
    }

    static func canRemove(slot: Int) -> Bool { slot != SettingsCatalog.systemDiskSlot }

    /// The id of the volume a disk setting stands for: the system volume when the id is empty.
    static func resolvedID(of diskID: String, systemVolume: SettingsCapabilities.Volume?) -> String {
        diskID.isEmpty ? (systemVolume?.id ?? "") : diskID
    }

    /// The label a new disk starts with: `SSD` for the system volume, else the first letters and digits of the volume name,
    /// in upper case, up to four. `SSD` when the name has none.
    static func defaultLabel(for volume: SettingsCapabilities.Volume) -> String {
        if volume.system { return "SSD" }
        let letters = volume.name.unicodeScalars.filter { CharacterSet.alphanumerics.contains($0) && $0.isASCII }
        let label = String(String.UnicodeScalarView(letters.prefix(SettingsCatalog.maxDiskLabelChars))).uppercased()
        return label.isEmpty ? "SSD" : label
    }

    /// The volume a new disk monitors: the first connected volume that no disk monitors.
    static func firstFreeVolume(volumes: [SettingsCapabilities.Volume], monitoredIDs: Set<String>) -> SettingsCapabilities.Volume? {
        volumes.first { $0.connected && !monitoredIDs.contains($0.id) }
    }

    /// True when a monitored volume is not in the list or the list says it is not connected. Said only when the list was read,
    /// and never for the system disk (its empty id is resolved at runtime).
    static func isDisconnected(diskID: String, volumes: [SettingsCapabilities.Volume]?) -> Bool {
        guard let volumes, !diskID.isEmpty else { return false }
        guard let volume = volumes.first(where: { $0.id == diskID }) else { return true }
        return !volume.connected
    }
}

// MARK: - Typed errors

/// What the window shows for a refused patch.
struct SettingsFailure: Equatable {
    var message: String
    /// The field path of the core's error, for example `indicators[2].warn`.
    var field: String
    /// The indicator the error is about, when the field is one of its members.
    var indicatorID: String?
    /// The disk slot the error is about, when the field is one of its members.
    var diskSlot: Int?
}

enum SettingsErrorText {
    private static let indexed = try? NSRegularExpression(pattern: #"^(indicators|disks)\[(\d+)\]\.?(\w*)$"#)

    /// Maps the typed error of the core to words. `indicatorIDs` and `diskSlots` are the lists the patch held, in order, so
    /// an index in the field path names an indicator or a disk. A nil error is the generic failure.
    static func failure(for error: SettingsError?, indicatorIDs: [String], diskSlots: [Int],
                        localization: Localization, strings: SettingsStrings) -> SettingsFailure {
        guard let error else {
            return SettingsFailure(message: strings.string("settings.error.generic"), field: "")
        }
        var group = ""
        var index = -1
        var member = error.field
        let range = NSRange(error.field.startIndex..., in: error.field)
        if let match = indexed?.firstMatch(in: error.field, range: range),
           let groupRange = Range(match.range(at: 1), in: error.field),
           let indexRange = Range(match.range(at: 2), in: error.field),
           let memberRange = Range(match.range(at: 3), in: error.field) {
            group = String(error.field[groupRange])
            index = Int(error.field[indexRange]) ?? -1
            member = String(error.field[memberRange])
        }
        var indicatorID: String?
        var diskSlot: Int?
        if group == "indicators", indicatorIDs.indices.contains(index) { indicatorID = indicatorIDs[index] }
        if group == "disks", diskSlots.indices.contains(index) { diskSlot = diskSlots[index] }
        let name = indicatorID.map { localization.indicatorName($0) } ?? ""

        let message: String
        switch (group, member, error.code) {
        case ("indicators", "warn", "out_of_range"), ("indicators", "crit", "out_of_range"):
            let field = strings.string(member == "warn" ? "settings.field.warn" : "settings.field.crit")
            message = strings.string("settings.error.range", field, name, strings.number(error.min ?? 0), strings.number(error.max ?? 100))
        case ("indicators", "crit", "invalid_value"):
            message = strings.string("settings.error.critical", name)
        case ("indicators", "scale_min_c", "out_of_range"), ("indicators", "scale_max_c", "out_of_range"):
            let field = strings.string(member == "scale_min_c" ? "settings.field.scale.min" : "settings.field.scale.max")
            let range = member == "scale_min_c" ? SettingsCatalog.scaleMinRange : SettingsCatalog.scaleMaxRange
            message = strings.string("settings.error.range", field, name, strings.number(error.min ?? Double(range.lowerBound)), strings.number(error.max ?? Double(range.upperBound)))
        case ("indicators", _, _):
            let key: String
            switch member {
            case "warn": key = "settings.field.warn"
            case "crit": key = "settings.field.crit"
            case "style_macos": key = "settings.field.style"
            case "unit": key = "settings.field.unit"
            case "scale_min_c": key = "settings.field.scale.min"
            case "scale_max_c": key = "settings.field.scale.max"
            default: key = "settings.field.other"
            }
            message = strings.string("settings.error.invalid", strings.string(key), name)
        case ("disks", "label", _):
            message = strings.string("settings.error.label")
        case ("disks", _, "duplicate"):
            message = strings.string("settings.error.duplicate")
        default:
            switch (error.field, error.code) {
            case ("update_interval_s", _):
                message = strings.string("settings.error.interval", strings.number(error.min ?? 1), strings.number(error.max ?? 10))
            case ("history_interval_s", _):
                message = strings.string("settings.error.history_interval", strings.number(error.min ?? 1), strings.number(error.max ?? 60))
            case ("process_rows", _):
                message = strings.string("settings.error.process_rows", strings.number(error.min ?? 1), strings.number(error.max ?? 50))
            case ("latency.target", _):
                message = strings.string("settings.error.latency")
            default:
                message = strings.string("settings.error.generic")
            }
        }
        return SettingsFailure(message: message, field: error.field, indicatorID: indicatorID, diskSlot: diskSlot)
    }
}
