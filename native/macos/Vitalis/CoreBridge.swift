import Foundation

// Swift face of the Rust core (include/vitalis_core.h, contracts.md "C ABI").
//
// Rules this file keeps:
// - One thread per handle (AGENTS.md, ADR 0003). `CoreBridge` is created, used and released from the
//   same thread, which in the app is the main thread. Debug builds check it.
// - The core returns codes, numbers and the formatted numeric texts of a reading. It never returns
//   words for states or reasons: the shell maps those codes to its own strings (`Localization.swift`).
// - Every buffer the core writes is released exactly once, through `OwnedBuffer`.
// - The hot path (`tick`) reads binary data only. Everything else is a cold call.

// MARK: - Status and errors

/// Result code of a core call (`VtStatus`).
enum CoreStatus: Int32, Equatable {
    case ok = 0
    case invalidArgument = 1
    case invalidHandle = 2
    case validation = 3
    case io = 4
    case panic = 5
    case unsupported = 6

    /// Maps a raw `VtStatus`. A value this shell does not know is reported as a panic, the least
    /// specific failure.
    init(raw: VtStatus) {
        self = CoreStatus(rawValue: Int32(raw.rawValue)) ?? .panic
    }
}

/// A failed core call.
enum CoreError: Error, Equatable {
    /// The core answered with a status other than `ok`.
    case status(CoreStatus)
    /// The core answered `ok` but the data could not be read.
    case decoding(String)
    /// The handle was already closed.
    case closed
}

// MARK: - Options

/// Which job a handle does (`role` of the `vt_create` options).
enum CoreRole: String {
    /// Samples and owns history and state. The menu bar app uses this role.
    case resident
    /// Reads settings and capabilities only; `tick` fails with `unsupported`.
    case settings
}

/// Decimal and group separators of the formatted numbers (for example `,` and `.` in pt-BR).
struct NumberSeparators: Equatable {
    var decimal: String
    var group: String

    /// The separators of `locale`. A locale that has none (an empty group separator) gets a thin
    /// fallback so the core never receives an empty string, which it refuses.
    init(locale: Locale = .current) {
        let decimal = locale.decimalSeparator ?? "."
        self.decimal = decimal.isEmpty ? "." : decimal
        let group = locale.groupingSeparator ?? ","
        self.group = group.isEmpty ? (self.decimal == "," ? "." : ",") : group
    }

    init(decimal: String, group: String) {
        self.decimal = decimal
        self.group = group
    }
}

/// The options of `vt_create`.
struct CoreOptions: Equatable {
    var dataDirectory: URL
    var role: CoreRole = .resident
    var separators = NumberSeparators()

    /// The JSON text of `vt_create` (contracts.md). The `os` key is always `macos`.
    func jsonString() throws -> String {
        let object: [String: String] = [
            "data_dir": dataDirectory.path,
            "role": role.rawValue,
            "decimal_sep": separators.decimal,
            "group_sep": separators.group,
            "os": "macos",
        ]
        let data = try JSONSerialization.data(withJSONObject: object, options: [.sortedKeys])
        return String(decoding: data, as: UTF8.self)
    }
}

// MARK: - Owned buffer

/// RAII owner of a `VtBuffer` written by the core. The buffer is released with `vt_buffer_free`
/// when this object goes away, which is exactly once.
final class OwnedBuffer {
    fileprivate(set) var raw = VtBuffer(data: nil, len: 0)

    deinit {
        vt_buffer_free(&raw)
    }

    /// Number of bytes the core wrote.
    var count: Int { raw.len }

    /// A copy of the bytes, so the buffer can be released before the data is used.
    func copyData() -> Data {
        guard let base = raw.data, raw.len > 0 else { return Data() }
        return Data(bytes: base, count: raw.len)
    }
}

// MARK: - Frame

/// State of a reading (`VtState`).
enum ReadingState: UInt8, Equatable {
    case normal = 0
    case warning = 1
    case critical = 2
    case unavailable = 3
    /// Rates have no thresholds, so they have no alert state.
    case noThresholds = 4
}

/// Unit of `Reading.value` (`VtUnit`).
enum ReadingUnit: UInt8, Equatable {
    case none = 0
    case percent = 1
    case bytes = 2
    case bytesPerSecond = 3
    case celsius = 4
    case hertz = 5
    case watts = 6
    case rpm = 7
    case fps = 8
    case milliseconds = 9
    case seconds = 10
}

/// Why a reading is unavailable (`VtReason`). The words come from `Localization`.
enum UnavailableReason: UInt8, Equatable, CaseIterable {
    case noHardware = 1
    case noSensor = 2
    case needsPerfLogUsers = 3
    case unsupportedOS = 4
    case diskDisconnected = 5
    case offline = 6
    case notConfigured = 7
    case driverMissingField = 8
    case needsElevation = 9
}

/// Bits of `VtFrame.flags`.
struct FrameFlags: OptionSet, Equatable {
    let rawValue: UInt32
    /// The capabilities changed; read them again.
    static let capabilitiesChanged = FrameFlags(rawValue: UInt32(VT_FRAME_CAPABILITIES_CHANGED))
    /// The state file has unsaved changes.
    static let stateDirty = FrameFlags(rawValue: UInt32(VT_FRAME_STATE_DIRTY))
}

/// A copy of one `VtReading`. Safe to keep after the next tick.
struct Reading: Equatable {
    /// Index into the layout slots.
    var slot: Int
    var state: ReadingState
    var unit: ReadingUnit
    /// True when the tray text, long text, state, unit letter or columns changed since the previous frame.
    var changed: Bool
    /// `K`, `M` or `G` for byte rates, `k`, `m`, `g` or `t` for bit/s rates, shown glued to `trayText`; nil otherwise.
    var unitLetter: Character?
    /// The raw reason code, 0 when the reading is available.
    var reasonCode: UInt8
    /// NaN when unavailable.
    var value: Float
    /// 0 to 1, for the bar style.
    var level: Float
    /// The last five samples, 0 to 1, oldest first.
    var columns: [Float]
    /// The number without its unit letter, for example `53`.
    var trayText: String
    /// The long text, for example `14,4 GiB`.
    var longText: String

    var reason: UnavailableReason? { UnavailableReason(rawValue: reasonCode) }

    /// The tray text with the unit letter glued to it (`25K`).
    var trayTextWithUnit: String {
        if let unitLetter { return trayText + String(unitLetter) }
        return trayText
    }
}

/// A copy of one `VtFrame` and its readings.
struct Frame: Equatable {
    var revision: UInt32
    /// Changes when `CoreBridge.layout()` must be read again.
    var layoutRevision: UInt32
    var flags: FrameFlags
    var readings: [Reading]
}

/// Byte offsets of the `VtReading` fields, as the header and the contract test fix them. The tests
/// compare them with what the Swift importer computes from the real header.
enum ReadingLayout {
    static let size = 64
    static let slot = 0
    static let state = 2
    static let unit = 3
    static let changed = 4
    static let unitLetter = 5
    static let reason = 6
    static let reserved = 7
    static let value = 8
    static let level = 12
    static let columns = 16
    static let trayText = 36
    static let trayTextLength = 8
    static let longText = 44
    static let longTextLength = 20
    /// Size of `VtFrame` on a 64-bit platform.
    static let frameSize = 24
}

extension Reading {
    /// Copies a core-owned reading.
    init(_ raw: VtReading) {
        let columns = withUnsafeBytes(of: raw.columns) { buffer in
            Array(buffer.bindMemory(to: Float.self))
        }
        self.init(
            slot: Int(raw.slot),
            state: ReadingState(rawValue: raw.state) ?? .unavailable,
            unit: ReadingUnit(rawValue: raw.unit) ?? .none,
            changed: raw.changed != 0,
            unitLetter: raw.unit_letter == 0 ? nil : Character(UnicodeScalar(raw.unit_letter)),
            reasonCode: raw.reason,
            value: raw.value,
            level: raw.level,
            columns: columns,
            trayText: Reading.text(of: raw.tray_text),
            longText: Reading.text(of: raw.long_text)
        )
    }

    /// Reads a NUL-terminated UTF-8 text out of a fixed C array that Swift imports as a tuple.
    private static func text<Tuple>(of tuple: Tuple) -> String {
        withUnsafeBytes(of: tuple) { buffer in
            String(decoding: buffer.prefix { $0 != 0 }, as: UTF8.self)
        }
    }
}

// MARK: - Layout

/// One tray slot of `vt_layout`.
struct LayoutSlot: Decodable, Equatable {
    var slot: Int
    /// Catalog id such as `cpu`, `net.down` or `disk:0`.
    var indicator: String
    /// Tray label such as `CPU` (a literal that mirrors the core catalog).
    var label: String
    /// macOS style, as the core stores it: `chart`, `read_write`, `columns`, `bars`, `ring`, `glyph` or `text`. The shell
    /// draws `read_write`, `columns` and `bars` as `chart` (`MenuBarStyle`).
    var style: String
    /// Module code: `cpu`, `gpu`, `mem`, `disk`, `net` or `tmp`.
    var module: String
    /// GPU slot for per-GPU indicators.
    var gpuSlot: Int?
    var alertColor: Bool
}

/// The tray layout, in display order.
struct Layout: Decodable, Equatable {
    var layoutRevision: UInt32
    var slots: [LayoutSlot]
}

// MARK: - JSON value

/// A decoded JSON value, for the parts of the documents whose keys depend on the module.
enum JSONValue: Codable, Equatable {
    case null
    case bool(Bool)
    case number(Double)
    case string(String)
    case array([JSONValue])
    case object([String: JSONValue])

    init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if container.decodeNil() {
            self = .null
        } else if let value = try? container.decode(Bool.self) {
            self = .bool(value)
        } else if let value = try? container.decode(Double.self) {
            self = .number(value)
        } else if let value = try? container.decode(String.self) {
            self = .string(value)
        } else if let value = try? container.decode([JSONValue].self) {
            self = .array(value)
        } else {
            self = .object(try container.decode([String: JSONValue].self))
        }
    }

    func encode(to encoder: Encoder) throws {
        var container = encoder.singleValueContainer()
        switch self {
        case .null: try container.encodeNil()
        case .bool(let value): try container.encode(value)
        case .number(let value): try container.encode(value)
        case .string(let value): try container.encode(value)
        case .array(let value): try container.encode(value)
        case .object(let value): try container.encode(value)
        }
    }

    /// The member `key` when this is an object.
    subscript(key: String) -> JSONValue? {
        if case .object(let members) = self { return members[key] }
        return nil
    }

    var stringValue: String? {
        if case .string(let value) = self { return value }
        return nil
    }

    var doubleValue: Double? {
        if case .number(let value) = self { return value }
        return nil
    }

    var arrayValue: [JSONValue]? {
        if case .array(let value) = self { return value }
        return nil
    }
}

// MARK: - Panel details

/// One series of the `history` member of a panel row (contracts.md, section 1).
struct RowHistorySeries: Equatable {
    /// The history series key, for example `cpu.freq.p`.
    var key: String
    /// The legend role: 1 performance cores, 2 efficiency cores, 3 download, 4 upload (`RowHistoryRole`). Nil: the
    /// legend uses the row label.
    var role: Int?
}

/// The codes of `RowHistorySeries.role`.
enum RowHistoryRole {
    static let performanceCores = 1
    static let efficiencyCores = 2
    static let download = 3
    static let upload = 4
}

/// The `history` member of a numeric row or of a card instance field: what its series store and which they are.
/// It is read only through `init?(json:)`, which validates the shape, so a malformed member is nil and never
/// throws away the document around it.
struct RowHistory: Equatable {
    /// The `VtUnit` code of the stored values (`ReadingUnit` raw value).
    var unit: Int
    /// One to four series.
    var series: [RowHistorySeries]

    init(unit: Int, series: [RowHistorySeries]) {
        self.unit = unit
        self.series = series
    }

    /// Reads the member from the untyped document; nil when it is not an object of the expected shape.
    init?(json: JSONValue) {
        guard case .object = json, let unit = json["unit"]?.intValue,
              let list = json["series"]?.arrayValue, (1...4).contains(list.count) else { return nil }
        var series: [RowHistorySeries] = []
        for item in list {
            guard let key = item["key"]?.stringValue else { return nil }
            series.append(RowHistorySeries(key: key, role: item["role"]?.intValue))
        }
        self.init(unit: unit, series: series)
    }

    /// The `history_<field>` members of a card instance, by field name (`clock` for `history_clock`).
    static func fields(of card: JSONValue) -> [String: RowHistory] {
        guard case .object(let members) = card else { return [:] }
        let prefix = "history_"
        var result: [String: RowHistory] = [:]
        for (key, value) in members where key.hasPrefix(prefix) && key.count > prefix.count {
            if let history = RowHistory(json: value) { result[String(key.dropFirst(prefix.count))] = history }
        }
        return result
    }
}

extension PanelDetails.Entry {
    private enum CodingKeys: String, CodingKey {
        case key, text, label, state, history
    }

    /// Reads an entry. The `history` member is read leniently with the validation of `RowHistory.init?(json:)`
    /// (one to four series, a unit and a key on each): a malformed member gives a row without a chart, and the
    /// rest of the entry and of the document stay readable.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        key = try container.decode(String.self, forKey: .key)
        text = try container.decodeIfPresent(String.self, forKey: .text)
        label = try container.decodeIfPresent(String.self, forKey: .label)
        state = try container.decodeIfPresent(Int.self, forKey: .state)
        let member = try? container.decodeIfPresent(JSONValue.self, forKey: .history)
        history = member.flatMap(RowHistory.init(json:))
    }
}

/// The envelope of `vt_panel_details`. Each module fills its own `numbers` keys, and some add
/// top-level members (`cores`, `disks`, `hardware`, ...), which stay readable through `extra`.
struct PanelDetails: Equatable {
    struct Hero: Decodable, Equatable {
        var value: Double?
        var unit: Int?
        var text: String?
        var state: Int?
        /// Thresholds of the hero, in the unit of `value`; absent for rates and unavailable heroes.
        var warn: Double?
        var crit: Double?
    }

    struct Entry: Decodable, Equatable {
        var key: String
        /// Absent in the entries that carry a code or a value instead (`connection`, `connected`); those stay
        /// readable through `extra`.
        var text: String?
        /// The sensor's own name of a temperature zone (`zone_<n>` entries); absent where the platform gives none.
        var label: String?
        /// The state code of an entry that has one (`pressure` of the Memory panel on macOS), as `ReadingState`.
        var state: Int?
        /// The history series behind the row; nil when the row has no chart.
        var history: RowHistory?
    }

    struct Process: Decodable, Equatable {
        var name: String
        var value: Double?
        var text: String?
        var downText: String?
        var upText: String?
    }

    var module: String
    var hero: Hero?
    var subtitle: [Entry]
    var numbers: [Entry]
    var processes: [Process]
    /// Every member of the document, for the keys that only some modules send.
    var extra: [String: JSONValue]

    private struct Envelope: Decodable {
        var module: String?
        var hero: Hero?
        var subtitle: [Entry]?
        var numbers: [Entry]?
        var processes: [Process]?
    }

    /// Decodes the JSON document of `vt_panel_details`.
    static func decode(_ data: Data) throws -> PanelDetails {
        let decoder = CoreBridge.makeDecoder()
        let envelope = try decoder.decode(Envelope.self, from: data)
        // `extra` keeps the original key names, so it is decoded without the snake-case strategy.
        let extra = try JSONDecoder().decode([String: JSONValue].self, from: data)
        return PanelDetails(
            module: envelope.module ?? "",
            hero: envelope.hero,
            subtitle: envelope.subtitle ?? [],
            numbers: envelope.numbers ?? [],
            processes: envelope.processes ?? [],
            extra: extra
        )
    }
}

// MARK: - History

/// One series of a history response. A NaN is a gap.
struct HistorySeries: Equatable {
    var average: [Float]
    var maximum: [Float]
    /// The highest value of the period.
    var periodPeak: Float
    /// The lowest finite source-bucket average of the period; NaN when the period has none.
    var periodMin: Float = .nan
    /// The mean of the finite source-bucket averages of the period; NaN when the period has none.
    var periodAvg: Float = .nan
}

/// The answer of `vt_history_query`, in the order of the requested series.
struct HistoryResult: Equatable {
    var bars: Int
    var startWallMs: Int64
    var stepMs: UInt32
    var series: [HistorySeries]

    /// Size of the fixed header: `u32 bars, u32 series, i64 start_wall_ms, u32 step_ms, u32 flags`.
    static let headerSize = 24
    /// Bit 0 of the header flags: the period minimum and average blocks are present. The core always sets it.
    static let statsFlag: UInt32 = 1

    /// Decodes the little-endian binary response (contracts.md, section 3). The size is exact:
    /// `24 + series x (bars x 8 + 12)`. A reply without the stats flag is rejected.
    static func decode(_ data: Data) throws -> HistoryResult {
        guard data.count >= headerSize else { throw CoreError.decoding("history header is truncated") }
        return try data.withUnsafeBytes { raw -> HistoryResult in
            func u32(_ offset: Int) -> UInt32 {
                UInt32(littleEndian: raw.loadUnaligned(fromByteOffset: offset, as: UInt32.self))
            }
            func f32(_ offset: Int) -> Float {
                Float(bitPattern: u32(offset))
            }
            let bars = Int(u32(0))
            let seriesCount = Int(u32(4))
            let start = Int64(littleEndian: raw.loadUnaligned(fromByteOffset: 8, as: Int64.self))
            let step = u32(16)
            let flags = u32(20)
            guard flags & statsFlag != 0 else { throw CoreError.decoding("history response has no period statistics") }
            let (blockBytes, overflow1) = bars.multipliedReportingOverflow(by: 8)
            let (perSeries, overflow2) = blockBytes.addingReportingOverflow(12)
            let (allSeries, overflow3) = perSeries.multipliedReportingOverflow(by: seriesCount)
            let (expected, overflow4) = allSeries.addingReportingOverflow(headerSize)
            guard !overflow1, !overflow2, !overflow3, !overflow4, data.count == expected else {
                throw CoreError.decoding("history response has the wrong size")
            }
            let blocksEnd = headerSize + blockBytes * seriesCount
            var series: [HistorySeries] = []
            series.reserveCapacity(seriesCount)
            for index in 0..<seriesCount {
                let base = headerSize + index * blockBytes
                var average: [Float] = []
                var maximum: [Float] = []
                average.reserveCapacity(bars)
                maximum.reserveCapacity(bars)
                for bar in 0..<bars {
                    average.append(f32(base + bar * 8))
                    maximum.append(f32(base + bar * 8 + 4))
                }
                series.append(HistorySeries(
                    average: average,
                    maximum: maximum,
                    periodPeak: f32(blocksEnd + index * 4),
                    periodMin: f32(blocksEnd + (seriesCount + index) * 4),
                    periodAvg: f32(blocksEnd + (2 * seriesCount + index) * 4)
                ))
            }
            return HistoryResult(bars: bars, startWallMs: start, stepMs: step, series: series)
        }
    }
}

// MARK: - Settings

/// One indicator entry of the settings.
struct IndicatorSetting: Decodable, Equatable {
    var id: String
    var visible: Bool
    var styleMacos: String?
    var warn: Double?
    var crit: Double?
    var alertColor: Bool
    var keepHistoryHidden: Bool
    /// `auto`, `kib`, `mib` or `bit`; network indicators only. Nil means automatic.
    var unit: String?
    /// Lower end of the temperature scale in degrees Celsius; the temperature only. Nil means the default, 0.
    var scaleMinC: Int?
    /// Upper end of the temperature scale in degrees Celsius; the temperature only. Nil means the default, 95.
    var scaleMaxC: Int?
}

/// One disk entry of the settings.
struct DiskSetting: Decodable, Equatable {
    var slot: Int
    var id: String
    var label: String
}

/// The settings document (contracts.md, settings.json). Members the shell does not use stay in
/// `CoreBridge.settingsJSON()`.
struct CoreSettings: Decodable, Equatable {
    struct Latency: Decodable, Equatable {
        var enabled: Bool
        var target: String
    }

    struct Fps: Decodable, Equatable {
        var enabled: Bool
    }

    var schema: Int
    /// Update interval in seconds, 1 to 10.
    var updateIntervalS: Int
    var startAtLogin: Bool
    var gpuTrayMode: String
    var indicators: [IndicatorSetting]
    var disks: [DiskSetting]
    var latency: Latency?
    var fps: Fps?
    /// Processes that each detail panel lists on macOS, 1 to 50. Optional, so a settings file from before the member
    /// still decodes; the model reads the default then.
    var processRows: Int?
}

/// The error object of a rejected settings patch (`VT_ERR_VALIDATION`).
struct SettingsError: Decodable, Equatable {
    var field: String
    var code: String
    var min: Double?
    var max: Double?
}

/// Result of `CoreBridge.updateSettings`.
enum SettingsUpdateResult: Equatable {
    case applied
    /// The patch was refused and nothing changed.
    case rejected(SettingsError?)
}

// MARK: - Update check

/// Result of the update check, as the core evaluates it.
struct UpdateOutcome: Decodable, Equatable {
    enum Status: String, Decodable {
        case updateAvailable = "update_available"
        case upToDate = "up_to_date"
        case rateLimited = "rate_limited"
        case notFound = "not_found"
        case error
        case notConfigured = "not_configured"
    }

    var status: Status
    var latest: String?
    var releaseUrl: String?

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        let text = try container.decode(String.self, forKey: .status)
        status = Status(rawValue: text) ?? .error
        latest = try container.decodeIfPresent(String.self, forKey: .latest)
        releaseUrl = try container.decodeIfPresent(String.self, forKey: .releaseUrl)
    }

    private enum CodingKeys: String, CodingKey {
        case status, latest, releaseUrl
    }
}

// MARK: - Activity

/// Activity of the resident handle (`VtActivity`).
enum CoreActivity {
    case active
    case paused
}

// MARK: - Bridge

/// Owns one core handle.
///
/// Thread rule: the handle is single-threaded. Create the bridge, call it and release it on the
/// same thread, which is the main thread in the app. Debug builds assert it. The only call that
/// may run elsewhere is `deinit`, which destroys the handle.
final class CoreBridge {
    private var handle: OpaquePointer?
    private let ownerThread = pthread_self()
    /// The role of this handle.
    let role: CoreRole
    /// The data folder passed at creation.
    let dataDirectory: URL

    /// ABI version implemented by the linked core.
    static var abiVersion: UInt32 { vt_abi_version() }

    /// Version string of the linked core (a static string of the core, copied here).
    static var coreVersion: String { String(cString: vt_core_version()) }

    /// Refuses a linked core that implements another ABI version than the header this shell was built with, because its
    /// structs would have other offsets. Throws `.unsupported`, the error of a core that cannot do the call.
    static func checkAbiVersion(_ linked: UInt32) throws {
        guard linked == VT_CORE_ABI_VERSION else { throw CoreError.status(.unsupported) }
    }

    /// Creates a handle. Throws `CoreError.status` when the core refuses the options, for example
    /// with `.unsupported` for the resident role on a platform without a sampler, or when the ABI versions differ.
    init(options: CoreOptions) throws {
        try CoreBridge.checkAbiVersion(vt_abi_version())
        let json = try options.jsonString()
        var created: OpaquePointer?
        let status = CoreStatus(raw: vt_create(json, &created))
        guard status == .ok, let created else { throw CoreError.status(status == .ok ? .invalidHandle : status) }
        handle = created
        role = options.role
        dataDirectory = options.dataDirectory
    }

    deinit {
        close()
    }

    /// Releases the handle and flushes history and state. Safe to call twice.
    func close() {
        guard let handle else { return }
        self.handle = nil
        vt_destroy(handle)
    }

    var isOpen: Bool { handle != nil }

    private func live() throws -> OpaquePointer {
        assert(pthread_equal(ownerThread, pthread_self()) != 0, "CoreBridge is single-threaded: use it from the thread that created it")
        guard let handle else { throw CoreError.closed }
        return handle
    }

    private func check(_ raw: VtStatus) throws {
        let status = CoreStatus(raw: raw)
        if status != .ok { throw CoreError.status(status) }
    }

    /// The JSON decoder of the cold calls: snake_case keys map to camelCase properties.
    static func makeDecoder() -> JSONDecoder {
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        return decoder
    }

    /// Runs a call that writes one buffer and returns its bytes.
    private func readBuffer(_ call: (OpaquePointer, UnsafeMutablePointer<VtBuffer>) -> VtStatus) throws -> Data {
        let core = try live()
        let buffer = OwnedBuffer()
        try check(call(core, &buffer.raw))
        return buffer.copyData()
    }

    private func decode<T: Decodable>(_ type: T.Type, from data: Data) throws -> T {
        do {
            return try CoreBridge.makeDecoder().decode(type, from: data)
        } catch {
            throw CoreError.decoding("\(type): \(error.localizedDescription)")
        }
    }

    // MARK: Tick

    /// Samples once and returns a copy of the frame. While the handle is paused the core returns the
    /// previous frame and takes no sample.
    ///
    /// `utcOffsetMinutes` is minutes east of UTC, as the header names it (`utc_offset_min`).
    func tick(monotonicMs: UInt64, wallMs: Int64, utcOffsetMinutes: Int32) throws -> Frame {
        let core = try live()
        var frame: UnsafePointer<VtFrame>?
        try check(vt_tick(core, monotonicMs, wallMs, utcOffsetMinutes, &frame))
        guard let frame else { throw CoreError.status(.invalidHandle) }
        let value = frame.pointee
        var readings: [Reading] = []
        if let base = value.readings, value.count > 0 {
            readings.reserveCapacity(Int(value.count))
            for index in 0..<Int(value.count) {
                readings.append(Reading(base[index]))
            }
        }
        return Frame(
            revision: value.revision,
            layoutRevision: value.layout_revision,
            flags: FrameFlags(rawValue: value.flags),
            readings: readings
        )
    }

    /// Samples once with the system clocks. The monotonic clock does not count sleep.
    func tick(now: Date = Date(), timeZone: TimeZone = .current) throws -> Frame {
        let monotonic = UInt64(ProcessInfo.processInfo.systemUptime * 1000)
        let wall = Int64((now.timeIntervalSince1970 * 1000).rounded())
        let offset = Int32(timeZone.secondsFromGMT(for: now) / 60)
        return try tick(monotonicMs: monotonic, wallMs: wall, utcOffsetMinutes: offset)
    }

    // MARK: State

    /// Sets the activity. Paused flushes history and records a gap.
    func setActivity(_ activity: CoreActivity) throws {
        let core = try live()
        try check(vt_set_activity(core, activity == .active ? VT_ACTIVE : VT_PAUSED))
    }

    /// Sets the open panel to a module code, or nil for none.
    func setPanel(_ module: String?) throws {
        let core = try live()
        if let module {
            try check(vt_set_panel(core, module))
        } else {
            try check(vt_set_panel(core, nil))
        }
    }

    /// Sets the separators used by the formatted texts.
    func setLocale(_ separators: NumberSeparators) throws {
        let core = try live()
        try check(vt_set_locale(core, separators.decimal, separators.group))
    }

    // MARK: Layout, panel, history

    /// The tray layout.
    func layout() throws -> Layout {
        let data = try readBuffer { vt_layout($0, $1) }
        return try decode(Layout.self, from: data)
    }

    /// The details of the open panel. Call after `setPanel`.
    func panelDetails() throws -> PanelDetails {
        let data = try readBuffer { vt_panel_details($0, $1) }
        do {
            return try PanelDetails.decode(data)
        } catch {
            throw CoreError.decoding("PanelDetails: \(error.localizedDescription)")
        }
    }

    /// History of `series` keys (for example `cpu.user`) over `rangeSeconds`, in `bars` bars.
    func historyQuery(series: [String], rangeSeconds: UInt32, bars: UInt32) throws -> HistoryResult {
        let csv = series.joined(separator: ",")
        let data = try readBuffer { core, out in
            vt_history_query(core, csv, rangeSeconds, bars, out)
        }
        return try HistoryResult.decode(data)
    }

    // MARK: Capabilities and settings

    /// The capabilities document. Throws `.status(.io)` on a handle that has none yet; callers treat
    /// that as unknown, never as unavailable.
    func capabilities() throws -> JSONValue {
        let data = try readBuffer { vt_capabilities($0, $1) }
        return try CoreBridge.decodeCapabilities(data)
    }

    /// Decodes the capabilities document with its keys as the core writes them. `JSONValue` is a dictionary of any depth, and
    /// the snake-case strategy of `makeDecoder()` would rewrite the nested keys (`total_bytes` would no longer match), so this
    /// uses a plain decoder.
    static func decodeCapabilities(_ data: Data) throws -> JSONValue {
        do {
            return try JSONDecoder().decode(JSONValue.self, from: data)
        } catch {
            throw CoreError.decoding("capabilities: \(error.localizedDescription)")
        }
    }

    /// The raw settings JSON, with every member the core keeps.
    func settingsJSON() throws -> Data {
        try readBuffer { vt_settings_get($0, $1) }
    }

    /// The settings the shell reads.
    func settings() throws -> CoreSettings {
        try decode(CoreSettings.self, from: try settingsJSON())
    }

    /// Applies a merge patch (JSON text). A rejected patch returns `.rejected` with the error object
    /// and changes nothing. Other failures throw.
    func updateSettings(patchJSON: String) throws -> SettingsUpdateResult {
        let core = try live()
        let errorBuffer = OwnedBuffer()
        let status = CoreStatus(raw: vt_settings_update(core, patchJSON, &errorBuffer.raw))
        switch status {
        case .ok:
            return .applied
        case .validation:
            let data = errorBuffer.copyData()
            return .rejected(try? JSONDecoder().decode(SettingsError.self, from: data))
        default:
            throw CoreError.status(status)
        }
    }

    /// Applies a merge patch given as a dictionary. Use `NSNull()` to reset a member to its default.
    func updateSettings(patch: [String: Any]) throws -> SettingsUpdateResult {
        guard JSONSerialization.isValidJSONObject(patch) else { throw CoreError.status(.invalidArgument) }
        let data = try JSONSerialization.data(withJSONObject: patch)
        return try updateSettings(patchJSON: String(decoding: data, as: UTF8.self))
    }

    // MARK: Update check

    /// The URL of the update check, or nil while the build has no repository ("not configured": no
    /// request is made).
    func updateRequestURL() throws -> URL? {
        let data = try readBuffer { vt_update_request($0, $1) }
        let text = String(decoding: data, as: UTF8.self)
        return text.isEmpty ? nil : URL(string: text)
    }

    /// Passes the HTTP answer of the update check to the core and returns what to show.
    func evaluateUpdate(httpStatus: UInt16, body: Data, nowMs: Int64) throws -> UpdateOutcome {
        let core = try live()
        let buffer = OwnedBuffer()
        let status: VtStatus = body.withUnsafeBytes { raw in
            let base = raw.bindMemory(to: UInt8.self).baseAddress
            return vt_update_evaluate(core, httpStatus, base, body.count, nowMs, &buffer.raw)
        }
        try check(status)
        return try decode(UpdateOutcome.self, from: buffer.copyData())
    }

    // MARK: Misc

    /// True once per install, then false. The flag is stored in the state file.
    func takeFirstRunHint() throws -> Bool {
        let core = try live()
        var show: UInt8 = 0
        try check(vt_take_first_run_hint(core, &show))
        return show != 0
    }

    /// The pending diagnostic lines of the core (JSON lines), one string each.
    func drainDiagnostics() throws -> [String] {
        let data = try readBuffer { vt_diagnostics_drain($0, $1) }
        return String(decoding: data, as: UTF8.self)
            .split(separator: "\n", omittingEmptySubsequences: true)
            .map(String.init)
    }
}
