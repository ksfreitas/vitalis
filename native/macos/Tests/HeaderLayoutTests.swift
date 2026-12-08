import XCTest

/// Checks that the header the Swift importer sees has the layout the shell relies on (AGENTS.md: the
/// ABI is a contract). `ReadingLayout` repeats the offsets of the header contract test of the core.
final class HeaderLayoutTests: XCTestCase {
    func testReadingSizeAndOffsetsMatchTheHeader() {
        XCTAssertEqual(MemoryLayout<VtReading>.size, ReadingLayout.size)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.slot), ReadingLayout.slot)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.state), ReadingLayout.state)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.unit), ReadingLayout.unit)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.changed), ReadingLayout.changed)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.unit_letter), ReadingLayout.unitLetter)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.reason), ReadingLayout.reason)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.reserved), ReadingLayout.reserved)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.value), ReadingLayout.value)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.level), ReadingLayout.level)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.columns), ReadingLayout.columns)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.tray_text), ReadingLayout.trayText)
        XCTAssertEqual(MemoryLayout<VtReading>.offset(of: \.long_text), ReadingLayout.longText)
        XCTAssertEqual(MemoryLayout.size(ofValue: VtReading().tray_text), ReadingLayout.trayTextLength)
        XCTAssertEqual(MemoryLayout.size(ofValue: VtReading().long_text), ReadingLayout.longTextLength)
    }

    func testFrameLayout() {
        XCTAssertEqual(MemoryLayout<VtFrame>.size, ReadingLayout.frameSize)
        XCTAssertEqual(MemoryLayout<VtFrame>.offset(of: \.readings), 16)
    }

    func testEnumsMatchTheSwiftMirrors() {
        XCTAssertEqual(UInt8(VT_STATE_NORMAL.rawValue), ReadingState.normal.rawValue)
        XCTAssertEqual(UInt8(VT_STATE_WARNING.rawValue), ReadingState.warning.rawValue)
        XCTAssertEqual(UInt8(VT_STATE_CRITICAL.rawValue), ReadingState.critical.rawValue)
        XCTAssertEqual(UInt8(VT_STATE_UNAVAILABLE.rawValue), ReadingState.unavailable.rawValue)
        XCTAssertEqual(UInt8(VT_STATE_NO_THRESHOLDS.rawValue), ReadingState.noThresholds.rawValue)
        XCTAssertEqual(UInt8(VT_UNIT_PERCENT.rawValue), ReadingUnit.percent.rawValue)
        XCTAssertEqual(UInt8(VT_UNIT_SECONDS.rawValue), ReadingUnit.seconds.rawValue)
        XCTAssertEqual(UInt8(VT_REASON_NO_HARDWARE.rawValue), UnavailableReason.noHardware.rawValue)
        XCTAssertEqual(UInt8(VT_REASON_NEEDS_ELEVATION.rawValue), UnavailableReason.needsElevation.rawValue)
        XCTAssertEqual(FrameFlags.capabilitiesChanged.rawValue, 2)
        XCTAssertEqual(FrameFlags.stateDirty.rawValue, 4)
        XCTAssertEqual(CoreStatus(raw: VT_ERR_UNSUPPORTED), .unsupported)
        XCTAssertEqual(CoreStatus(raw: VT_ERR_VALIDATION), .validation)
    }

    func testAbiVersionMatchesTheHeader() {
        XCTAssertEqual(CoreBridge.abiVersion, VT_CORE_ABI_VERSION)
    }

    func testReadingCopiesEveryField() {
        var raw = VtReading()
        raw.slot = 3
        raw.state = UInt8(VT_STATE_WARNING.rawValue)
        raw.unit = UInt8(VT_UNIT_BYTES_PER_S.rawValue)
        raw.changed = 1
        raw.unit_letter = UInt8(ascii: "M")
        raw.reason = 0
        raw.value = 12.5
        raw.level = 0.25
        raw.columns = (0.1, 0.2, 0.3, 0.4, 0.5)
        withUnsafeMutableBytes(of: &raw.tray_text) { buffer in
            for (index, byte) in "25".utf8.enumerated() { buffer[index] = byte }
        }
        withUnsafeMutableBytes(of: &raw.long_text) { buffer in
            for (index, byte) in "25 KiB/s".utf8.enumerated() { buffer[index] = byte }
        }
        let reading = Reading(raw)
        XCTAssertEqual(reading.slot, 3)
        XCTAssertEqual(reading.state, .warning)
        XCTAssertEqual(reading.unit, .bytesPerSecond)
        XCTAssertTrue(reading.changed)
        XCTAssertEqual(reading.unitLetter, "M")
        XCTAssertEqual(reading.value, 12.5)
        XCTAssertEqual(reading.level, 0.25)
        XCTAssertEqual(reading.columns, [0.1, 0.2, 0.3, 0.4, 0.5])
        XCTAssertEqual(reading.trayText, "25")
        XCTAssertEqual(reading.trayTextWithUnit, "25M")
        XCTAssertEqual(reading.longText, "25 KiB/s")
        XCTAssertNil(reading.reason)
    }
}
