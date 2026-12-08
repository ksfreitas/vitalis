import Foundation
import os

/// Writes the diagnostics of the shell and of the core to the unified log (subsystem
/// `com.vitalis.monitor`). Nothing is written to a file. The messages hold codes and counts, never
/// personal data.
enum DiagnosticLog {
    private static let subsystem = "com.vitalis.monitor"
    private static let appLogger = Logger(subsystem: subsystem, category: "app")
    private static let coreLogger = Logger(subsystem: subsystem, category: "core")

    /// A message of the shell.
    static func app(_ message: String) {
        appLogger.info("\(message, privacy: .public)")
    }

    /// A failure of the shell.
    static func error(_ message: String) {
        appLogger.error("\(message, privacy: .public)")
    }

    /// One JSON line drained from the core (`vt_diagnostics_drain`).
    static func core(_ line: String) {
        coreLogger.info("\(line, privacy: .public)")
    }
}
