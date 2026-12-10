import Foundation

// The words and numbers each panel shows, built from the core's details, the strings and the separators. A pure
// type, so the tests check the texts without a window. It owns no layout: the SwiftUI views place the results.

/// One row of a numbers card: a label and its value.
struct NumberRowText: Equatable {
    var label: String
    var value: String
    /// A secondary text shown after the label in smaller type, for example the raw sensor name of a zone.
    var detail: String? = nil
    /// The alert state of the value, which colors it; nil for a plain number. The word always goes with it.
    var state: ReadingState? = nil
    /// The id of the row for the floating chart (`cpu.frequency`, `tmp.fan_0`); set only together with `history`.
    var graphID: String? = nil
    /// The history series behind the row; nil when the row has no floating chart (FR-010a, FR-011).
    var history: RowHistory? = nil

    /// True when the row opens a floating chart.
    var hasGraph: Bool { graphID != nil && history != nil }

    /// The row with its floating chart: nothing changes when `history` is nil (a row without a chart).
    func withGraph(id: String, history: RowHistory?) -> NumberRowText {
        guard let history else { return self }
        var row = self
        row.graphID = id
        row.history = history
        return row
    }

    /// The value as VoiceOver reads it: the middle dot between the parts becomes a comma pause.
    var spokenValue: String { value.replacingOccurrences(of: PanelTexts.separator, with: ", ") }

    /// The label as VoiceOver reads it: the label and its detail.
    var spokenLabel: String {
        guard let detail, !detail.isEmpty else { return label }
        return "\(label) (\(detail))"
    }
}

/// The friendly name of a temperature sensor, from the raw name the platform gives (macOS HID names). A pure
/// function of the raw name: no strings table, no state.
enum ZoneName {
    /// The kinds of known sensors, each with the key suffix of its string (`panel.tmp.zone.<kind>`).
    enum Kind: String, Equatable {
        case performance, efficiency, gpu, die, device, battery
        /// The internal disk (`NAND CH0 temp`, the first channel), which is one disk and so has no number.
        case storage
        /// Another channel of the internal disk (`NAND CH<n> temp`, n above 0), with its number.
        case storageChannel = "storage_channel"
        /// The calibration sensor of the power manager (`PMU tcal`).
        case calibration
        /// The Wi-Fi module temperature, which the core sends as a zone under the raw name `TW0P` (SMC key).
        case wifi
    }

    /// The kind of `raw` and its number, nil when the name is not one of the known shapes. `number` is nil for
    /// a kind that has none (the battery, the calibration, the Wi-Fi module and the first storage channel).
    static func parse(_ raw: String) -> (kind: Kind, number: String?)? {
        let name = raw.trimmingCharacters(in: .whitespaces)
        switch name {
        case "gas gauge battery": return (.battery, nil)
        case "PMU tcal": return (.calibration, nil)
        case "TW0P": return (.wifi, nil)
        default: break
        }
        let rules: [(prefix: String, suffix: String, kind: Kind)] = [
            ("pACC MTR Temp Sensor", "", .performance),
            ("eACC MTR Temp Sensor", "", .efficiency),
            ("GPU MTR Temp Sensor", "", .gpu),
            ("PMU tdie", "", .die),
            ("PMU tdev", "", .device),
            ("NAND CH", " temp", .storageChannel),
        ]
        for rule in rules where name.hasPrefix(rule.prefix) && name.hasSuffix(rule.suffix) {
            let start = name.index(name.startIndex, offsetBy: rule.prefix.count)
            guard start <= name.index(name.endIndex, offsetBy: -rule.suffix.count) else { continue }
            let digits = name[start..<name.index(name.endIndex, offsetBy: -rule.suffix.count)]
            guard !digits.isEmpty, digits.allSatisfy({ $0.isASCII && $0.isNumber }) else { continue }
            if rule.kind == .storageChannel {
                // Channel 0 is the internal disk itself; any other channel keeps its number, without leading zeros.
                guard let channel = Int(digits) else { continue }
                if channel == 0 { return (.storage, nil) }
                return (.storageChannel, String(channel))
            }
            return (rule.kind, String(digits))
        }
        return nil
    }
}

/// The friendly name of an energy component, from the raw channel name the platform gives (macOS IOReport Energy
/// Model names). A pure function of the raw name: no strings table, no state. A name that is not one of the known
/// shapes has no kind, and the panel then shows a generic label with the raw name as secondary text.
enum PowerName {
    /// The kinds of known components, each with the key suffix of its string (`panel.tmp.power.<kind>`).
    enum Kind: String, Equatable {
        case cpu, gpu, gpuSram = "gpu_sram", ane, memory, display
        case memoryController = "memory_controller", imageProcessor = "image_processor", videoEncoder = "video_encoder", pcie
    }

    /// The kind of `raw` and its number (the PCIe ports and the numbered AMCC, ISP and AVE instances have one), nil when
    /// the name is not a known shape.
    static func parse(_ raw: String) -> (kind: Kind, number: String?)? {
        let name = raw.trimmingCharacters(in: .whitespaces)
        switch name {
        case "CPU Energy": return (.cpu, nil)
        case "GPU Energy": return (.gpu, nil)
        case "GPU SRAM": return (.gpuSram, nil)
        case "ANE": return (.ane, nil)
        case "DRAM": return (.memory, nil)
        case "DISP": return (.display, nil)
        default: break
        }
        // `AMCC0`, `ISP0` and `AVE0`: a known name and the number of the instance, which keeps two instances apart.
        let named: [(prefix: String, kind: Kind)] = [("AMCC", .memoryController), ("ISP", .imageProcessor), ("AVE", .videoEncoder)]
        for item in named where name.hasPrefix(item.prefix) {
            let digits = name.dropFirst(item.prefix.count)
            if !digits.isEmpty, digits.allSatisfy({ $0.isASCII && $0.isNumber }) { return (item.kind, String(digits)) }
        }
        // `PCIe Port 1 Energy`.
        let port = "PCIe Port ", tail = " Energy"
        if name.hasPrefix(port), name.hasSuffix(tail), name.count > port.count + tail.count {
            let digits = name.dropFirst(port.count).dropLast(tail.count)
            if digits.allSatisfy({ $0.isASCII && $0.isNumber }) { return (.pcie, String(digits)) }
        }
        return nil
    }
}

/// One row of a process list.
struct ProcessRowText: Equatable {
    var name: String
    var value: String
    /// Bar length, 0 to 1; nil when the row has no number, so its bar is the empty track.
    var fraction: Double?
    /// The received and sent texts of a network row.
    var received: String?
    var sent: String?
    /// The GPU label of a GPU row.
    var badge: String?
}

/// The header of a panel: the title, the subtitle, the hero and the state line. The state line is not drawn (the
/// header only speaks it); the hero takes its color from `state`.
struct PanelHeaderText: Equatable {
    var title: String
    /// The part of the subtitle that is cut first when the line is too long (for example the processor model).
    var subtitleHead: String
    /// The part that is never cut (the processor clock, or the reason of a disk).
    var subtitleTail: String
    var hero: String
    var state: ReadingState
    /// The state word and its limit, for example `Normal · alerta a partir de 70%`.
    var stateLine: String
    /// The reason text of an unavailable panel, empty otherwise.
    var reason: String

    /// The color role of the hero, from the state of its reading.
    var heroTone: PanelHeroTone { PanelHeroTone.of(state) }

    /// The reason of an unavailable panel, when the subtitle does not already say it: the disk puts it in the tail,
    /// or in the head when it has no free total.
    var reasonLine: String? {
        guard state == .unavailable, !reason.isEmpty, reason != subtitleHead, reason != subtitleTail else { return nil }
        return reason
    }
}

/// The color role of a hero value. The colors themselves come from `PanelTheme.hero`; this type only names the role, so
/// that a test can check the mapping without a color. Normal is the ink, not the blue of the old state dot.
enum PanelHeroTone: Equatable {
    case ink, warning, critical, muted

    static func of(_ state: ReadingState) -> PanelHeroTone {
        switch state {
        case .normal, .noThresholds: return .ink
        case .warning: return .warning
        case .critical: return .critical
        case .unavailable: return .muted
        }
    }
}

struct PanelTexts {
    static let separator = " \u{00B7} "
    /// The rows a process card shows at its height. A list with more rows scrolls inside that same height
    /// (`ProcessListLayout`), so the panel keeps its size whatever `process_rows` says.
    static let processRows = 4

    let strings: PanelStrings
    let localization: Localization
    let separators: NumberSeparators

    init(strings: PanelStrings, localization: Localization, separators: NumberSeparators = NumberSeparators()) {
        self.strings = strings
        self.localization = localization
        self.separators = separators
    }

    // MARK: Header

    func header(module: String, details: PanelDetails?, disk: DiskEntry?, indicator: String? = nil) -> PanelHeaderText {
        let title = localization.panelTitle(module: module, indicator: indicator)
        guard let details, let hero = details.hero else {
            return PanelHeaderText(title: title, subtitleHead: "", subtitleTail: "", hero: PanelFormat.dash, state: .unavailable, stateLine: "", reason: "")
        }
        // The Disk panel follows the selected disk: its used percentage, state and note.
        let selected = module == "disk" ? disk : nil
        let state = selected?.state ?? details.heroState
        let heroText: String
        let hasValue: Bool
        if let selected {
            heroText = selected.usedPercent.map { PanelFormat.chartValue(Float($0), decimals: 0, suffix: "%", separators: separators) } ?? PanelFormat.dash
            hasValue = selected.usedPercent != nil
        } else if module == "net" {
            // The network is one item: its hero is the download and the upload together (`total`), never the download
            // alone. Without a total there is no value, so the hero shows the dash.
            let total = details.number("total")
            heroText = total ?? PanelFormat.dash
            hasValue = total != nil
        } else {
            heroText = hero.text ?? PanelFormat.dash
            hasValue = hero.value != nil
        }
        // The core sends the limits of the first disk's hero only, so another disk has the word alone.
        let carriesLimits = selected == nil || details.disks.first?.id == selected?.id
        let (subtitleHead, subtitleTail) = subtitle(module: module, details: details, disk: disk)
        return PanelHeaderText(
            title: title,
            subtitleHead: subtitleHead,
            subtitleTail: subtitleTail,
            hero: heroText,
            state: state,
            stateLine: stateLine(state: state, warn: hasValue && carriesLimits ? hero.warn : nil, crit: hasValue && carriesLimits ? hero.crit : nil, unit: hero.unit),
            reason: state == .unavailable ? reasonText(selected != nil ? selected?.reasonCode : details.heroReasonCode) : ""
        )
    }

    /// The reason of an unavailable panel; the generic word for no code or a code this shell does not know.
    func reasonText(_ code: UInt8?) -> String {
        guard let code, (1...9).contains(code) else { return localization.stateWord(.unavailable) }
        return localization.reasonText(code: code)
    }

    /// The state word and the limit that goes with it: Normal shows the warning limit, Warning the critical
    /// limit and Critical the critical limit as "since". Any other state, or a state whose limit is absent,
    /// gives the word alone.
    func stateLine(state: ReadingState, warn: Double?, crit: Double?, unit: Int?) -> String {
        let word = localization.stateWord(state)
        let unitText = PanelFormat.limitUnit(unit)
        let limit: String?
        switch state {
        case .normal:
            limit = warn.map { strings.string("panel.state.alert_from", PanelFormat.limit($0, unitText: unitText, separators: separators)) }
        case .warning:
            limit = crit.map { strings.string("panel.state.critical_from", PanelFormat.limit($0, unitText: unitText, separators: separators)) }
        case .critical:
            limit = crit.map { strings.string("panel.state.since", PanelFormat.limit($0, unitText: unitText, separators: separators)) }
        case .unavailable, .noThresholds:
            limit = nil
        }
        guard let limit else { return word }
        return word + PanelTexts.separator + limit
    }

    // MARK: Subtitle

    func subtitle(module: String, details: PanelDetails, disk: DiskEntry?) -> (head: String, tail: String) {
        switch module {
        case "cpu":
            // The header keeps the processor model alone. The clock is the `frequency` row of the numbers card (FR-030).
            return (details.cpuModel ?? "", "")
        case "mem":
            return (memorySubtitle(details), "")
        case "disk":
            return diskSubtitle(details, disk: disk)
        case "net":
            return (networkSubtitle(details), "")
        case "gpu":
            return (gpuSubtitle(details), "")
        default:
            return ("", "")
        }
    }

    /// The installed size, the type and the configured speed: `16 GiB LPDDR5 6.400 MT/s`. Without the hardware
    /// the physical total of the tick stands in for the size.
    func memorySubtitle(_ details: PanelDetails) -> String {
        let hardware = details.memoryHardware
        let installed = hardware?.installedBytes ?? details.totalBytes
        var parts: [String] = []
        if let installed {
            parts.append(PanelFormat.installedGiB(installed, separators: separators) + " " + strings.string("panel.memory.unit.gib"))
        }
        if let type = hardware?.type, !type.isEmpty { parts.append(type) }
        if let speed = hardware?.speedMTs, speed > 0 {
            parts.append(PanelFormat.number(Double(speed), decimals: 0, separators: separators) + " " + strings.string("panel.memory.unit.mts"))
        }
        return parts.joined(separator: " ")
    }

    /// The free space of the listed disks (the head, never cut) and the reason of the selected disk when it is
    /// unavailable (the tail, which the header puts after the head or below it). Without the free total, the
    /// note of the selected disk (its free space or its reason) is the head.
    func diskSubtitle(_ details: PanelDetails, disk: DiskEntry?) -> (head: String, tail: String) {
        guard let total = details.freeTotalBytes else { return (diskNote(disk), "") }
        let free = PanelFormat.binaryBytes(total, separators: separators)
        let head = strings.string(details.freeTotalPartial ? "panel.disk.free_partial" : "panel.disk.free_available", free)
        if let disk, disk.reasonCode != nil { return (head, diskNote(disk)) }
        return (head, "")
    }

    /// The note of a disk: its reason when it is unavailable, otherwise its free space.
    func diskNote(_ disk: DiskEntry?) -> String {
        guard let disk else { return "" }
        if let code = disk.reasonCode { return reasonText(code) }
        if let free = disk.freeText, !free.isEmpty { return strings.string("panel.disk.free_available", free) }
        return ""
    }

    func networkSubtitle(_ details: PanelDetails) -> String {
        var parts: [String] = []
        if let code = details.connectionCode {
            let known = ["wifi", "ethernet", "cellular", "other"].contains(code) ? code : "unknown"
            parts.append(strings.string("panel.net.connection.\(known)"))
        }
        if let connected = details.isConnected {
            parts.append(strings.string(connected ? "panel.net.connected" : "panel.net.disconnected"))
        }
        return parts.joined(separator: PanelTexts.separator)
    }

    /// The Wi-Fi module temperature, the row of the Network numbers card: the text the core formats, shown only on a
    /// Wi-Fi connection. Nil on Ethernet or when the core sends no `wifi_temp`, so no row is added.
    func networkTemperature(_ details: PanelDetails) -> String? {
        guard details.connectionCode == "wifi" else { return nil }
        return details.number("wifi_temp")
    }

    func gpuSubtitle(_ details: PanelDetails) -> String {
        var parts: [String] = []
        let count = details.gpus.count
        if count > 0 {
            parts.append(PanelFormat.number(Double(count), decimals: 0, separators: separators) + " " + strings.string(count == 1 ? "panel.gpu.count.one" : "panel.gpu.count.many"))
        }
        // The busiest GPU only means something when there is more than one to compare.
        if count > 1, let slot = details.busiestSlot {
            parts.append(strings.string("panel.gpu.busiest") + ": " + gpuLabel(slot))
        }
        return parts.joined(separator: PanelTexts.separator)
    }

    func gpuLabel(_ slot: Int) -> String {
        strings.string("panel.gpu.slot\(Swift.min(Swift.max(slot, 0), 3))")
    }

    // MARK: Numbers

    /// The friendly name of a temperature sensor from its raw name; an unknown name is returned unchanged.
    func zoneName(_ raw: String) -> String {
        guard let parsed = ZoneName.parse(raw) else { return raw }
        let text = strings.string("panel.tmp.zone.\(parsed.kind.rawValue)")
        guard let number = parsed.number else { return text }
        return text.replacingOccurrences(of: "{0}", with: number)
    }

    /// The title of the fans card of the Temperature panel.
    var fansTitle: String { strings.string("panel.tmp.fans") }

    /// The rows of the fans card, one per `fan_<n>` entry the core sends, in order. A fan with a name from the
    /// platform shows that name; without one it is `Fan <n + 1>`. Empty when the core sends no fan (a Mac without
    /// fans, a platform without the reading), and the panel then shows no card.
    func fanRows(details: PanelDetails) -> [NumberRowText] {
        details.numbers.compactMap { entry in entry.key.hasPrefix("fan_") ? Int(entry.key.dropFirst(4)) : nil }.sorted().compactMap { fan in
            guard let value = details.number("fan_\(fan)"), !value.isEmpty else { return nil }
            let label = details.numberLabel("fan_\(fan)")
                ?? strings.string("panel.tmp.fan").replacingOccurrences(of: "{0}", with: String(fan + 1))
            return NumberRowText(label: label, value: value).withGraph(id: "tmp.fan_\(fan)", history: details.rowHistory("fan_\(fan)"))
        }
    }

    /// The title of the power card of the Temperature panel.
    var powerTitle: String { strings.string("panel.tmp.power") }

    /// The label of an energy component and the secondary text that goes with it: a known component has its
    /// word and no secondary text, an unknown one has the generic word and its raw name.
    func powerLabel(_ raw: String) -> (label: String, detail: String?) {
        guard let parsed = PowerName.parse(raw) else { return (strings.string("panel.tmp.power.other"), raw.isEmpty ? nil : raw) }
        let text = strings.string("panel.tmp.power.\(parsed.kind.rawValue)")
        return (parsed.number.map { text.replacingOccurrences(of: "{0}", with: $0) } ?? text, nil)
    }

    /// The rows of the power card, in the order the core sends the numbers: the core orders every power entry by
    /// value, largest first, the system power and the total included, so the shell does not sort them. A
    /// `power_total` or `power_system` entry has its own word, and a `power_<n>` component is labelled from its raw
    /// name. An entry with an empty value is left out. Empty when the core sends none (a Mac whose energy cannot be
    /// read, Windows), and the panel then shows no card.
    func powerRows(details: PanelDetails) -> [NumberRowText] {
        var rows: [NumberRowText] = []
        for entry in details.numbers where entry.key.hasPrefix("power_") {
            guard let value = details.number(entry.key), !value.isEmpty else { continue }
            switch entry.key {
            case "power_total":
                rows.append(NumberRowText(label: strings.string("panel.tmp.power.total"), value: value)
                    .withGraph(id: "tmp.\(entry.key)", history: details.rowHistory(entry.key)))
            case "power_system":
                rows.append(NumberRowText(label: strings.string("panel.tmp.power.system"), value: value)
                    .withGraph(id: "tmp.\(entry.key)", history: details.rowHistory(entry.key)))
            default:
                // A component is `power_<n>`; any other key with this prefix is not one the core sends.
                guard Int(entry.key.dropFirst(6)) != nil else { continue }
                let (label, detail) = powerLabel(details.numberLabel(entry.key) ?? "")
                rows.append(NumberRowText(label: label, value: value, detail: detail)
                    .withGraph(id: "tmp.\(entry.key)", history: details.rowHistory(entry.key)))
            }
        }
        return rows
    }

    /// The processor temperature, the row of the processor numbers card: the core's number when it sends one, else the
    /// temperature it sends in the subtitle, the value the header showed before. Nil when neither is sent.
    func processorTemperature(_ details: PanelDetails) -> String? {
        if let number = details.number("temperature"), !number.isEmpty { return number }
        return details.subtitleText("temperature")
    }

    /// The numbers card of a module, in display order; a number the core did not send is left out.
    func numberRows(module: String, details: PanelDetails, disk: DiskEntry?) -> [NumberRowText] {
        var rows: [NumberRowText] = []
        // `key` is the numbers entry of the core; its `history` member makes the row open a floating chart.
        func add(_ labelKey: String, _ value: String?, key: String? = nil) {
            guard let value, !value.isEmpty else { return }
            var row = NumberRowText(label: strings.string(labelKey), value: value)
            if let key { row = row.withGraph(id: "\(module).\(key)", history: details.rowHistory(key)) }
            rows.append(row)
        }
        // The same for a field of the selected disk (`disk.<id>.<field>`).
        func addDisk(_ labelKey: String, _ value: String?, _ disk: DiskEntry, field: String) {
            guard let value, !value.isEmpty else { return }
            rows.append(NumberRowText(label: strings.string(labelKey), value: value)
                .withGraph(id: "disk.\(disk.id).\(field)", history: disk.history[field]))
        }
        switch module {
        case "cpu":
            add("panel.number.user", details.number("user"), key: "user")
            add("panel.number.system", details.number("system"), key: "system")
            // The core sends the clock right after the usage rows, so the card keeps that place.
            add("panel.number.frequency", details.number("frequency"), key: "frequency")
            add("panel.number.power", details.number("power"), key: "power")
            add("panel.number.temperature", processorTemperature(details), key: "temperature")
            add("panel.number.uptime", details.number("uptime"))
        case "mem":
            add("panel.number.app", details.number("app"), key: "app")
            add("panel.number.cached", details.number("cached"), key: "cached")
            add("panel.number.free", details.number("free"), key: "free")
            add("panel.number.swap", details.number("swap"), key: "swap")
            add("panel.number.temperature", details.number("temperature"), key: "temperature")
            if let pressure = details.memoryPressure { rows.append(pressureRow(pressure, history: details.rowHistory("pressure"))) }
        case "tmp":
            // Every zone the core sends, in order. A zone with a sensor name shows the friendly name and the raw
            // name; without one (Windows, an older core) it keeps the numbered label.
            for zone in details.numbers.compactMap({ entry in entry.key.hasPrefix("zone_") ? Int(entry.key.dropFirst(5)) : nil }).sorted() {
                guard let value = details.number("zone_\(zone)"), !value.isEmpty else { continue }
                if let raw = details.numberLabel("zone_\(zone)") {
                    let friendly = zoneName(raw)
                    rows.append(NumberRowText(label: friendly, value: value, detail: friendly == raw ? nil : raw)
                        .withGraph(id: "tmp.zone_\(zone)", history: details.rowHistory("zone_\(zone)")))
                } else if zone < 8 {
                    // Unnamed zones keep the numbered labels and the cap of eight, as before.
                    add("panel.tmp.zone_\(zone + 1)", value, key: "zone_\(zone)")
                }
            }
        case "disk":
            if let disk {
                addDisk("panel.disk.number.read", disk.readText, disk, field: "read")
                addDisk("panel.disk.number.write", disk.writeText, disk, field: "write")
                addDisk("panel.number.temperature", disk.tempText, disk, field: "temp")
                rows.append(contentsOf: diskHealthRows(disk))
            } else {
                add("panel.disk.number.read", details.number("read"), key: "read")
                add("panel.disk.number.write", details.number("write"), key: "write")
                add("panel.number.temperature", details.number("temperature"), key: "temperature")
            }
        case "net":
            add("panel.net.number.down", details.number("down"), key: "down")
            add("panel.net.number.up", details.number("up"), key: "up")
            add("panel.net.number.latency", details.number("latency"), key: "latency")
            add("panel.number.temperature", networkTemperature(details), key: "wifi_temp")
            if let link = details.link, let row = linkRow(link) { rows.append(row) }
        case "gpu":
            add("panel.gpu.fps", details.number("fps"), key: "fps")
        default:
            break
        }
        return rows
    }

    /// The memory pressure row: the state word and, when the core sends it, the percent (`Normal · 37%`). The state
    /// colors the value.
    func pressureRow(_ pressure: MemoryPressureReading, history: RowHistory? = nil) -> NumberRowText {
        var value = localization.stateWord(pressure.state)
        if let percent = pressure.percentText { value += PanelTexts.separator + percent }
        return NumberRowText(label: strings.string("panel.number.pressure"), value: value, state: pressure.state)
            .withGraph(id: "mem.pressure", history: history)
    }

    /// The health row of a disk: the health that remains, in percent (`97%`, 100 minus the endurance used), and nothing
    /// else. The row is in the critical color when the disk is failing; a failing disk that reports no percentage shows
    /// the word alone, so it is never hidden. Empty when the disk reports no health or no percentage, so nothing is
    /// guessed.
    func diskHealthRows(_ disk: DiskEntry) -> [NumberRowText] {
        guard let code = disk.health, DiskHealth.codes.contains(code) else { return [] }
        let failing = code == DiskHealth.failing
        let value: String
        if let used = disk.healthPercentUsed {
            value = PanelFormat.chartValue(Float(100 - used), decimals: 0, suffix: "%", separators: separators)
        } else if failing {
            value = strings.string("panel.disk.health.failing")
        } else {
            return []
        }
        return [NumberRowText(label: strings.string("panel.disk.number.health"), value: value, state: failing ? .critical : nil)]
    }

    /// The link row of the Network panel's numbers card, nil when the link has nothing to show (as on Windows,
    /// `LinkRowKey` and `LinkRowText`). Ethernet shows the speed text the core formats. Wi-Fi joins the known
    /// standard, band and channel with a middle dot; a code the string table does not know leaves its part out.
    func linkRow(_ link: NetworkLink) -> NumberRowText? {
        switch link.kind {
        case "ethernet":
            guard let speed = link.speedText, !speed.isEmpty else { return nil }
            return NumberRowText(label: strings.string("panel.number.link_speed"), value: speed)
        case "wifi":
            var parts: [String] = []
            if let standard = link.standard, Self.wifiStandards.contains(standard) {
                parts.append(strings.string("panel.net.wifi.standard.\(standard)"))
            }
            if let band = link.band, let key = Self.wifiBandKeys[band] {
                parts.append(strings.string(key))
            }
            if let channel = link.channel {
                parts.append(strings.string("panel.net.wifi.channel").replacingOccurrences(of: "{0}", with: String(channel)))
            }
            guard !parts.isEmpty else { return nil }
            return NumberRowText(label: strings.string("panel.number.link_wifi"), value: parts.joined(separator: " \u{00B7} "))
        default:
            return nil
        }
    }

    private static let wifiStandards: Set<String> = ["legacy", "wifi4", "wifi5", "wifi6", "wifi6e", "wifi7"]
    private static let wifiBandKeys = ["2.4": "panel.net.wifi.band.ghz_2_4", "5": "panel.net.wifi.band.ghz_5", "6": "panel.net.wifi.band.ghz_6"]

    /// The day totals of the Network panel: received and sent today.
    func dayTotals(_ details: PanelDetails) -> [NumberRowText] {
        guard let down = details.number("today_down"), let up = details.number("today_up") else { return [] }
        return [
            NumberRowText(label: strings.string("panel.net.series.received"), value: down),
            NumberRowText(label: strings.string("panel.net.series.sent"), value: up),
        ]
    }

    /// The note under the numbers of the GPU panel when the frame rate is on but not readable.
    func fpsNote(_ details: PanelDetails) -> String? {
        details.fpsReasonCode == nil ? nil : strings.string("panel.gpu.fps.unavailable")
    }

    // MARK: Processes

    /// The rows of a process list, in the order the core sends them: largest first, with the rows that have no rate
    /// yet after them. The shell does not sort them and shows every row the core sent. `percentScale`: the bar is
    /// value / 100; otherwise it is value over the largest value shown. A row without a number has no bar (nil); a
    /// row whose number is not positive has an empty bar (0).
    func processRows(module: String, details: PanelDetails, percentScale: Bool) -> [ProcessRowText] {
        let largest = details.processes.compactMap { $0.value }.filter { $0.isFinite && $0 > 0 }.max() ?? 0
        return details.processes.enumerated().map { entry in
            let process = entry.element
            var fraction: Double? = process.value == nil ? nil : 0
            if let value = process.value, value.isFinite, value > 0 {
                fraction = Swift.min(Swift.max(percentScale ? value / 100 : (largest > 0 ? value / largest : 0), 0), 1)
            }
            let badge = module == "gpu" ? details.processGpuSlot(at: entry.offset).map { gpuLabel($0) } : nil
            return ProcessRowText(
                name: process.name,
                value: process.text ?? PanelFormat.dash,
                fraction: fraction,
                received: process.downText,
                sent: process.upText,
                badge: badge
            )
        }
    }

    /// The line of an empty process card, by module.
    func processEmptyText(module: String) -> String {
        switch module {
        case "cpu": return strings.string("panel.cpu.processes.empty")
        case "mem": return strings.string("panel.mem.processes.empty")
        case "gpu": return strings.string("panel.gpu.processes.empty")
        case "disk": return strings.string("panel.disk.processes.empty")
        case "net": return strings.string("panel.net.processes.empty")
        default: return ""
        }
    }

    // MARK: Chart

    func seriesName(_ spec: ChartSeriesSpec) -> String {
        strings.string(spec.nameKey)
    }

    func peakText(_ peak: Float?, spec: PanelModuleSpec) -> String {
        guard let peak else { return PanelFormat.dash }
        return PanelFormat.chartValue(peak, decimals: spec.decimals, suffix: spec.unitSuffix, separators: separators)
    }

    /// The accessibility sentence of a chart: the time window, the latest values and the period peak.
    /// `liveTexts` holds the current text of each series (empty when it has none): the latest value comes from the
    /// header and the numbers, never from the history, so it agrees with them.
    func chartSummary(range: PanelRange, series: [ChartSeriesSpec], liveTexts: [String], peak: String, hasData: Bool) -> String {
        guard hasData else { return strings.string("panel.history.empty") }
        var sentence = strings.string("panel.summary.window") + ": " + strings.string(range.labelKey) + ". "
        let latest = zip(series, liveTexts).filter { !$0.1.isEmpty }.map { seriesName($0.0) + " " + $0.1 }.joined(separator: ", ")
        if !latest.isEmpty {
            sentence += strings.string("panel.summary.latest") + ": " + latest + ". "
        }
        return sentence + strings.string("panel.peak") + ": " + peak + "."
    }

    /// The current text of series `index`: the hero when the series is the module's own, else its number.
    func liveText(for spec: ChartSeriesSpec, details: PanelDetails?, disk: DiskEntry?) -> String {
        guard let details else { return "" }
        if spec.liveIsHero {
            return details.hero?.value != nil ? (details.hero?.text ?? "") : ""
        }
        guard let key = spec.liveKey else { return "" }
        if let disk, key == "read" { return disk.readText ?? "" }
        if let disk, key == "write" { return disk.writeText ?? "" }
        return details.number(key) ?? ""
    }
}
