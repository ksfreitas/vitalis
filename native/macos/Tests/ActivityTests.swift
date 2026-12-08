import XCTest

final class ActivityTests: XCTestCase {
    // MARK: Timer rule

    func testIntervalIsClampedToTheSettingsRange() {
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 0), 1)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 1), 1)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 4), 4)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 10), 10)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 60), 10)
    }

    func testPopoverOpenRunsAtOneSecondWhateverTheSetting() {
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 1, popoverOpen: true), 1)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 3, popoverOpen: true), 1)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 10, popoverOpen: true), 1)
    }

    func testPopoverClosedUsesTheSettingsInterval() {
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 1, popoverOpen: false), 1)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 3, popoverOpen: false), 3)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 10, popoverOpen: false), 10)
        XCTAssertEqual(TickTimerRule.interval(forSettingsSeconds: 60, popoverOpen: false), 10)
    }

    func testLeewayIsTenPercentCappedAt250Milliseconds() {
        XCTAssertEqual(TickTimerRule.leeway(forInterval: 1), 0.1, accuracy: 1e-9)
        XCTAssertEqual(TickTimerRule.leeway(forInterval: 2), 0.2, accuracy: 1e-9)
        XCTAssertEqual(TickTimerRule.leeway(forInterval: 2.5), 0.25, accuracy: 1e-9)
        XCTAssertEqual(TickTimerRule.leeway(forInterval: 3), 0.25, accuracy: 1e-9)
        XCTAssertEqual(TickTimerRule.leeway(forInterval: 10), 0.25, accuracy: 1e-9)
    }

    // MARK: Pause reasons

    func testPausesOnTheFirstReasonAndResumesOnTheLast() {
        var tracker = ActivityTracker()
        XCTAssertFalse(tracker.isPaused)
        XCTAssertEqual(tracker.begin(.screensOff), .pause)
        XCTAssertEqual(tracker.begin(.systemSleep), .none, "already paused")
        XCTAssertEqual(tracker.end(.screensOff), .none, "sleep still holds the app paused")
        XCTAssertTrue(tracker.isPaused)
        XCTAssertEqual(tracker.end(.systemSleep), .resume)
        XCTAssertFalse(tracker.isPaused)
    }

    func testEndingAReasonThatDidNotBeginDoesNothing() {
        var tracker = ActivityTracker()
        XCTAssertEqual(tracker.end(.sessionInactive), .none)
        XCTAssertFalse(tracker.isPaused)
    }

    func testRepeatedBeginIsOneReason() {
        var tracker = ActivityTracker()
        XCTAssertEqual(tracker.begin(.sessionInactive), .pause)
        XCTAssertEqual(tracker.begin(.sessionInactive), .none)
        XCTAssertEqual(tracker.end(.sessionInactive), .resume)
    }

    // MARK: Notifications

    func testWorkspaceNotificationsMapToReasons() {
        let center = NotificationCenter()
        var began: [PauseReason] = []
        var ended: [PauseReason] = []
        let observer = ActivityObserver(center: center, onBegin: { began.append($0) }, onEnd: { ended.append($0) })
        center.post(name: NSWorkspace.willSleepNotification, object: nil)
        center.post(name: NSWorkspace.didWakeNotification, object: nil)
        center.post(name: NSWorkspace.screensDidSleepNotification, object: nil)
        center.post(name: NSWorkspace.screensDidWakeNotification, object: nil)
        center.post(name: NSWorkspace.sessionDidResignActiveNotification, object: nil)
        center.post(name: NSWorkspace.sessionDidBecomeActiveNotification, object: nil)
        XCTAssertEqual(began, [.systemSleep, .screensOff, .sessionInactive])
        XCTAssertEqual(ended, [.systemSleep, .screensOff, .sessionInactive])
        withExtendedLifetime(observer) {}
    }

    // MARK: Timer

    func testTimerFiresRepeatedlyAndStops() {
        let queue = DispatchQueue(label: "vitalis.test.timer")
        let timer = TickTimer(queue: queue)
        let fired = expectation(description: "fires at least three times")
        fired.expectedFulfillmentCount = 3
        fired.assertForOverFulfill = false
        // The handler runs on `queue`, so the count is read on that queue too.
        var fires = 0
        timer.start(interval: 0.05) {
            fires += 1
            fired.fulfill()
        }
        XCTAssertTrue(timer.isRunning)
        wait(for: [fired], timeout: 2)
        timer.stop()
        XCTAssertFalse(timer.isRunning)

        // Three more intervals after the stop: the count does not grow.
        let stoppedAt = queue.sync { fires }
        let threeIntervals = expectation(description: "three intervals pass")
        DispatchQueue.main.asyncAfter(deadline: .now() + 3 * 0.05) { threeIntervals.fulfill() }
        wait(for: [threeIntervals], timeout: 2)
        XCTAssertEqual(queue.sync { fires }, stoppedAt, "a stopped timer fires no more")

        // Starting again replaces the stopped source: the old handler does not run, and the new one waits its full interval.
        var restartedFires = 0
        timer.start(interval: 5) { restartedFires += 1 }
        let shortWait = expectation(description: "a short wait after the restart")
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { shortWait.fulfill() }
        wait(for: [shortWait], timeout: 2)
        timer.stop()
        XCTAssertEqual(queue.sync { fires }, stoppedAt, "the old source is not replayed")
        XCTAssertEqual(queue.sync { restartedFires }, 0, "the new interval is not shortened")
    }

    // MARK: App Nap

    func testAppNapGateHoldsAnActivityOnlyWhileAPopoverIsOpen() {
        let gate = AppNapGate()
        XCTAssertFalse(gate.isHoldingActivity)
        gate.setPopoverOpen(true)
        XCTAssertTrue(gate.isHoldingActivity)
        gate.setPopoverOpen(true)
        XCTAssertTrue(gate.isHoldingActivity)
        gate.setPopoverOpen(false)
        XCTAssertFalse(gate.isHoldingActivity)
        gate.setPopoverOpen(false)
        XCTAssertFalse(gate.isHoldingActivity)
    }

    // MARK: Launch

    func testLaunchOptions() {
        let none = LaunchOptions.parse(arguments: ["Vitalis"], environment: [:])
        XCTAssertNil(none.exitAfter)
        XCTAssertNil(none.dataDirectoryOverride)

        let set = LaunchOptions.parse(arguments: ["Vitalis", "--exit-after", "5"], environment: ["VITALIS_DATA_DIR": "/tmp/vitalis-x"])
        XCTAssertEqual(set.exitAfter, 5)
        XCTAssertEqual(set.dataDirectoryOverride?.path, "/tmp/vitalis-x")

        XCTAssertNil(LaunchOptions.parse(arguments: ["Vitalis", "--exit-after"], environment: [:]).exitAfter)
        XCTAssertNil(LaunchOptions.parse(arguments: ["Vitalis", "--exit-after", "abc"], environment: [:]).exitAfter)
        XCTAssertNil(LaunchOptions.parse(arguments: ["Vitalis", "--exit-after", "-1"], environment: [:]).exitAfter)
        XCTAssertNil(LaunchOptions.parse(arguments: ["Vitalis"], environment: ["VITALIS_DATA_DIR": ""]).dataDirectoryOverride)
    }

    func testDataLocationUsesTheOverrideAndCreatesIt() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("vitalis-data-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let resolved = try DataLocation.resolve(override: directory)
        XCTAssertEqual(resolved, directory)
        var isDirectory: ObjCBool = false
        XCTAssertTrue(FileManager.default.fileExists(atPath: directory.path, isDirectory: &isDirectory))
        XCTAssertTrue(isDirectory.boolValue)
    }
}
