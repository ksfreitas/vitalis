import Foundation

// The part of the core handle the settings window uses, behind a protocol so the tests can use a fake core.
//
// There is no IPC on macOS: the app delegate owns the only `CoreBridge`, and the window calls it on the main thread,
// the thread that owns the handle.

protocol SettingsCore: AnyObject {
    /// The settings document, with every member the core keeps.
    func settingsJSON() throws -> Data
    /// The capabilities document. Throws when the handle has none yet; callers treat that as unknown.
    func capabilities() throws -> JSONValue
    /// Applies a merge patch. A rejected patch returns `.rejected` with the typed error.
    func updateSettings(patch: [String: Any]) throws -> SettingsUpdateResult
    /// The URL of the update check, or nil while the build has no repository.
    func updateRequestURL() throws -> URL?
    /// Hands the answer of the update check to the core.
    func evaluateUpdate(httpStatus: UInt16, body: Data, nowMs: Int64) throws -> UpdateOutcome
}

extension CoreBridge: SettingsCore {}

// MARK: - Capabilities

/// The part of the capabilities document the window reads (contracts.md, capabilities.json).
struct SettingsCapabilities: Equatable {
    struct Availability: Equatable {
        var available: Bool
        /// The reason code of `UnavailableReason` (1 to 9), nil when available or when the name is not known.
        var reasonCode: UInt8?
    }

    struct Volume: Equatable, Identifiable {
        var id: String
        var mount: String
        var name: String
        var system: Bool
        var totalBytes: UInt64
        /// False when the system does not show the volume now. A document without the member counts it as connected.
        var connected = true
    }

    var modules: [String: Availability] = [:]
    var gpuCount = 0
    var volumes: [Volume] = []
    var fps = Availability(available: false, reasonCode: nil)

    /// The reason names of the document, with their codes.
    static let reasonCodes: [String: UInt8] = [
        "no_hardware": 1, "no_sensor": 2, "needs_perf_log_users": 3, "unsupported_os": 4, "disk_disconnected": 5,
        "offline": 6, "not_configured": 7, "driver_missing_field": 8, "needs_elevation": 9,
    ]

    init() {}

    init(json: JSONValue) {
        if case .object(let modules)? = json["modules"] {
            for (name, value) in modules {
                self.modules[name] = SettingsCapabilities.availability(value)
            }
        }
        gpuCount = json["gpus"]?.arrayValue?.count ?? 0
        volumes = (json["volumes"]?.arrayValue ?? []).compactMap { entry in
            guard let id = entry["id"]?.stringValue else { return nil }
            var total: UInt64 = 0
            if let number = entry["total_bytes"]?.doubleValue, number.isFinite, number >= 0 { total = UInt64(number) }
            var system = false
            if case .bool(let flag)? = entry["system"] { system = flag }
            var connected = true
            if case .bool(let flag)? = entry["connected"] { connected = flag }
            return Volume(id: id, mount: entry["mount"]?.stringValue ?? "", name: entry["name"]?.stringValue ?? "", system: system,
                          totalBytes: total, connected: connected)
        }
        if let value = json["fps"] { fps = SettingsCapabilities.availability(value) }
    }

    private static func availability(_ value: JSONValue) -> Availability {
        var available = false
        if case .bool(let flag)? = value["available"] { available = flag }
        let reason = value["reason"]?.stringValue.flatMap { reasonCodes[$0] }
        return Availability(available: available, reasonCode: reason)
    }

    /// The reason a module is unavailable, or nil when it is available or when the document does not list it
    /// (an unknown module is never reported as unavailable).
    func unavailableReason(module: String) -> UInt8? {
        guard let entry = modules[module], !entry.available else { return nil }
        return entry.reasonCode ?? UnavailableReason.noHardware.rawValue
    }

    /// The system volume, when the document lists one.
    var systemVolume: Volume? { volumes.first { $0.system } }
}
