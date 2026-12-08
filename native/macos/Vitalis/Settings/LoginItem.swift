import Foundation
import ServiceManagement

// Start at login with `SMAppService.mainApp` (macOS 13 and later).
//
// The service sits behind a protocol, so the tests and the automation never touch the real Login Items. The environment
// variable `VITALIS_NO_LOGIN_ITEM=1` selects an inert service that keeps its state in memory only.

/// What the system says about the login item of the app.
enum LoginItemStatus: Equatable {
    /// Registered and approved: the app opens at login.
    case enabled
    /// Registered, but the user must approve it in System Settings.
    case requiresApproval
    /// Not registered.
    case disabled
    /// The system cannot find the app to register (a build that is not in an app bundle).
    case unavailable

    /// True when the toggle shows on: the app is registered, approved or not.
    var isOn: Bool { self == .enabled || self == .requiresApproval }
}

protocol LoginItemService: AnyObject {
    var status: LoginItemStatus { get }
    func register() throws
    func unregister() throws
    /// Opens the Login Items pane of System Settings, where the user approves the item.
    func openSystemSettings()
}

/// The real service: `SMAppService.mainApp`.
final class SystemLoginItemService: LoginItemService {
    private var service: SMAppService { SMAppService.mainApp }

    var status: LoginItemStatus {
        switch service.status {
        case .enabled: return .enabled
        case .requiresApproval: return .requiresApproval
        case .notRegistered: return .disabled
        case .notFound: return .unavailable
        @unknown default: return .unavailable
        }
    }

    func register() throws { try service.register() }
    func unregister() throws { try service.unregister() }
    func openSystemSettings() { SMAppService.openSystemSettingsLoginItems() }
}

/// The service of tests and automation: nothing outside the process changes.
final class InertLoginItemService: LoginItemService {
    private(set) var status: LoginItemStatus

    init(status: LoginItemStatus = .disabled) {
        self.status = status
    }

    func register() throws { status = .enabled }
    func unregister() throws { status = .disabled }
    func openSystemSettings() {}
}

enum LoginItemServices {
    /// The environment variable that keeps the real Login Items out of reach.
    static let disableVariable = "VITALIS_NO_LOGIN_ITEM"

    /// True when the variable is set to `1`.
    static func isDisabled(environment: [String: String]) -> Bool {
        environment[disableVariable] == "1"
    }

    /// The service for this process: inert when `VITALIS_NO_LOGIN_ITEM=1`, else the system one.
    static func make(environment: [String: String] = ProcessInfo.processInfo.environment) -> LoginItemService {
        isDisabled(environment: environment) ? InertLoginItemService() : SystemLoginItemService()
    }
}
