import Foundation

// Typed reads of the module-specific members of `PanelDetails.extra` (crates/vitalis-core/src/panel.rs,
// contracts.md). The core sends codes, numbers and numeric texts; nothing here builds a word.

extension JSONValue {
    var boolValue: Bool? {
        if case .bool(let value) = self { return value }
        return nil
    }

    /// The number as an `Int`, dropping a fraction. Nil for a value outside the `Int` range, which would trap.
    var intValue: Int? {
        // 2^63 is the first Double above `Int.max`; `Int.min` is exactly representable.
        if case .number(let value) = self, value.isFinite, value >= -9_223_372_036_854_775_808.0, value < 9_223_372_036_854_775_808.0 {
            return Int(value)
        }
        return nil
    }
}

/// The class of a logical processor. The core sends `efficiency`, `performance` or `super`; any other class is read
/// as performance, as it was before the super class existed.
enum CoreKind: Equatable {
    case efficiency, performance, `super`

    /// The classes in the order of the cores card: efficiency first, then performance, then super.
    static let displayOrder: [CoreKind] = [.efficiency, .performance, .super]

    init(coreClass: String?) {
        switch coreClass {
        case "efficiency": self = .efficiency
        case "super": self = .super
        default: self = .performance
        }
    }
}

/// One logical processor of the cores card.
struct CoreRing: Equatable {
    /// Usage in percent, 0 to 100.
    var usage: Double
    var kind: CoreKind
}

/// The cores card data of the CPU panel.
struct CoresInfo: Equatable {
    var rings: [CoreRing]
    /// The mean usage of each class that has cores (`core_groups`); nil when the machine has no core of that class.
    var superMean: Double?
    var performanceMean: Double?
    var efficiencyMean: Double?

    /// The mean usage of `kind`, nil when the machine has no core of that class.
    func mean(of kind: CoreKind) -> Double? {
        switch kind {
        case .efficiency: return efficiencyMean
        case .performance: return performanceMean
        case .super: return superMean
        }
    }

    /// The classes that have cores, in display order: efficiency, performance, then super.
    var presentKinds: [CoreKind] {
        CoreKind.displayOrder.filter { mean(of: $0) != nil }
    }
}

/// One GPU of the GPU panel.
struct GpuEntry: Equatable {
    var slot: Int
    var name: String
    var isDiscrete: Bool
    var usage: Double?
    var usageText: String?
    var vramUsedText: String?
    var vramTotalText: String?
    var temperatureText: String?
    var clockText: String?
    var powerText: String?
    /// The history behind each field of the card, by field name (`clock`, `power`, `temp`, ...); empty when none.
    var history: [String: RowHistory] = [:]
}

/// One monitored disk of the Disk panel.
struct DiskEntry: Equatable {
    var id: String
    var label: String
    /// The id of the history series of this disk (`disk.<volumeID>.<field>`).
    var volumeID: String?
    var usedPercent: Double?
    var state: ReadingState
    var reasonCode: UInt8?
    var freeText: String?
    var readText: String?
    var writeText: String?
    /// The health code of the disk behind the volume: 1 verified, 2 failing. Nil when the disk reports none, and for
    /// any other code (0 is unknown), so the panel shows no row.
    var health: UInt8?
    /// The percentage of the rated endurance used, 0 to 100. Nil when the disk reports none.
    var healthPercentUsed: Int?
    /// The temperature of the disk, for the internal volume only; nil for any other and when the core has none.
    var tempText: String?
    /// The history behind each field of the card, by field name (`read`, `write`, `used`, `temp`); empty when none.
    var history: [String: RowHistory] = [:]
}

/// The health codes of a disk (`health` of an entry of `disks`). The core never sends 0 (unknown).
enum DiskHealth {
    static let verified: UInt8 = 1
    static let failing: UInt8 = 2
    static let codes: Set<UInt8> = [verified, failing]
}

/// The installed memory of the Memory panel.
struct MemoryHardware: Equatable {
    var installedBytes: UInt64?
    var type: String?
    var speedMTs: Int?
}

/// The memory pressure of the Memory panel (macOS): the state of the level and the percent text, nil when the core
/// sent none. Only normal, warning and critical are levels; the words belong to `PanelTexts`.
struct MemoryPressureReading: Equatable {
    var state: ReadingState
    var percentText: String?
}

/// The link of the connection in the Network panel (`link` of the panel details): the speed text of an Ethernet
/// link, or the standard, band and channel codes of a Wi-Fi link. Every part is nil when the core left it out or
/// sent it in a shape that is not valid; the codes stay raw, because the texts own the words.
struct NetworkLink: Equatable {
    /// `ethernet`, `wifi` or another code the shell does not show.
    var kind: String
    var speedText: String?
    /// `legacy`, `wifi4`, `wifi5`, `wifi6`, `wifi6e` or `wifi7`; any other code is kept and shows nothing.
    var standard: String?
    /// `2.4`, `5` or `6`; any other code is kept and shows nothing.
    var band: String?
    /// The channel number, 1 to 233 (the highest 6 GHz channel).
    var channel: Int?
}

extension PanelDetails {
    private var heroObject: JSONValue? { extra["hero"] }

    /// The reason code of an unavailable hero, nil when the hero has a value.
    var heroReasonCode: UInt8? {
        heroObject?["reason"]?.intValue.flatMap { UInt8(exactly: $0) }
    }

    /// True when the hero cannot be shown (state unavailable or no value).
    var isUnavailable: Bool {
        guard let hero else { return true }
        return hero.state == Int(ReadingState.unavailable.rawValue) || hero.value == nil
    }

    var heroState: ReadingState {
        guard let state = hero?.state, let value = UInt8(exactly: state) else { return .unavailable }
        return ReadingState(rawValue: value) ?? .unavailable
    }

    /// The text of a numbers entry.
    func number(_ key: String) -> String? {
        numbers.first { $0.key == key }?.text
    }

    /// The label of a numbers entry: the raw sensor name of a temperature zone, nil when the core sent none.
    func numberLabel(_ key: String) -> String? {
        guard let label = numbers.first(where: { $0.key == key })?.label, !label.isEmpty else { return nil }
        return label
    }

    /// The text of a subtitle entry.
    func subtitleText(_ key: String) -> String? {
        subtitle.first { $0.key == key }?.text
    }

    private func subtitleMember(_ key: String, _ member: String) -> JSONValue? {
        extra["subtitle"]?.arrayValue?.first { $0["key"]?.stringValue == key }?[member]
    }

    // MARK: Processor

    /// The cores card data, nil before the first reading, while the reading is a gap and when the reading
    /// is unavailable (`cores_reason`).
    var cores: CoresInfo? {
        guard extra["cores_reason"] == nil, let list = extra["cores"]?.arrayValue else { return nil }
        let rings = list.compactMap { item -> CoreRing? in
            guard let usage = item["usage"]?.doubleValue else { return nil }
            return CoreRing(usage: Swift.min(Swift.max(usage, 0), 100), kind: CoreKind(coreClass: item["class"]?.stringValue))
        }
        let groups = extra["core_groups"]
        return CoresInfo(
            rings: rings,
            superMean: groups?["super"]?.doubleValue,
            performanceMean: groups?["performance"]?.doubleValue,
            efficiencyMean: groups?["efficiency"]?.doubleValue
        )
    }

    /// The processor model, nil when the core left it out.
    var cpuModel: String? {
        guard let model = extra["model"]?.stringValue?.trimmingCharacters(in: .whitespaces), !model.isEmpty else { return nil }
        return model
    }

    // MARK: Memory

    var totalBytes: UInt64? {
        extra["total_bytes"]?.doubleValue.flatMap { $0 > 0 ? UInt64($0) : nil }
    }

    var memoryHardware: MemoryHardware? {
        guard let hardware = extra["hardware"] else { return nil }
        return MemoryHardware(
            installedBytes: hardware["installed_bytes"]?.doubleValue.flatMap { $0 > 0 ? UInt64($0) : nil },
            type: hardware["type"]?.stringValue,
            speedMTs: hardware["speed_mts"]?.intValue
        )
    }

    /// The memory pressure entry. Nil when the core sent no entry (Windows, an unreadable pressure) or a state that
    /// is not a pressure level.
    var memoryPressure: MemoryPressureReading? {
        guard let entry = numbers.first(where: { $0.key == "pressure" }),
              let code = entry.state.flatMap({ UInt8(exactly: $0) }),
              let state = ReadingState(rawValue: code),
              [.normal, .warning, .critical].contains(state)
        else { return nil }
        let percent = entry.text.flatMap { $0.isEmpty ? nil : $0 }
        return MemoryPressureReading(state: state, percentText: percent)
    }

    // MARK: Graphics card

    var gpus: [GpuEntry] {
        (extra["gpus"]?.arrayValue ?? []).compactMap { item in
            guard let slot = item["slot"]?.intValue else { return nil }
            return GpuEntry(
                slot: slot,
                name: item["name"]?.stringValue ?? "",
                isDiscrete: item["kind"]?.stringValue == "discrete",
                usage: item["usage"]?.doubleValue,
                usageText: item["usage_text"]?.stringValue,
                vramUsedText: item["vram_used_text"]?.stringValue,
                vramTotalText: item["vram_total_text"]?.stringValue,
                temperatureText: item["temperature_text"]?.stringValue,
                clockText: item["clock_text"]?.stringValue,
                powerText: item["power_text"]?.stringValue,
                history: RowHistory.fields(of: item)
            )
        }
    }

    var busiestSlot: Int? { extra["busiest_slot"]?.intValue }

    /// The reason code of an unavailable frame rate, nil when there is none.
    var fpsReasonCode: UInt8? {
        extra["fps_reason"]?.intValue.flatMap { UInt8(exactly: $0) }
    }

    /// The GPU slot of process `index`, nil when the core sent none.
    func processGpuSlot(at index: Int) -> Int? {
        guard let list = extra["processes"]?.arrayValue, index < list.count else { return nil }
        return list[index]["gpu_slot"]?.intValue
    }

    // MARK: Disk

    var disks: [DiskEntry] {
        (extra["disks"]?.arrayValue ?? []).map { item in
            let state = item["state"]?.intValue.flatMap { UInt8(exactly: $0) }.flatMap { ReadingState(rawValue: $0) } ?? .unavailable
            return DiskEntry(
                id: item["id"]?.stringValue ?? "",
                label: item["label"]?.stringValue ?? "",
                volumeID: item["volume_id"]?.stringValue,
                usedPercent: item["used_pct"]?.doubleValue,
                state: state,
                reasonCode: item["reason"]?.intValue.flatMap { UInt8(exactly: $0) },
                freeText: item["free_text"]?.stringValue,
                readText: item["read_text"]?.stringValue,
                writeText: item["write_text"]?.stringValue,
                health: item["health"]?.intValue.flatMap { UInt8(exactly: $0) }.flatMap { DiskHealth.codes.contains($0) ? $0 : nil },
                healthPercentUsed: item["health_pct_used"]?.intValue.flatMap { (0...100).contains($0) ? $0 : nil },
                tempText: item["temp_text"]?.stringValue,
                history: RowHistory.fields(of: item)
            )
        }
    }

    var freeTotalBytes: UInt64? {
        extra["free_total_bytes"]?.doubleValue.flatMap { $0 >= 0 ? UInt64($0) : nil }
    }

    var freeTotalPartial: Bool { extra["free_total_partial"]?.boolValue ?? false }

    // MARK: Network

    /// The connection kind code: `wifi`, `ethernet`, `cellular`, `other` or `unknown`.
    var connectionCode: String? { subtitleMember("connection", "code")?.stringValue }

    var isConnected: Bool? { subtitleMember("connected", "value")?.boolValue }

    /// The link of the connection, nil when the key is absent or is not an object with a string `kind`.
    var link: NetworkLink? {
        guard let object = extra["link"], case .object = object, let kind = object["kind"]?.stringValue else { return nil }
        var channel: Int?
        if let number = object["channel"]?.doubleValue, number.rounded() == number, (1...233).contains(number) {
            channel = Int(number)
        }
        return NetworkLink(
            kind: kind,
            speedText: object["speed_text"]?.stringValue,
            standard: object["standard"]?.stringValue,
            band: object["band"]?.stringValue,
            channel: channel
        )
    }

    /// True when the core sent the per-process network list. Without elevation the key is absent.
    var hasProcessList: Bool { extra["processes"] != nil }
}
