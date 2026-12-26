import AppKit
import XCTest

final class PopoverControllerTests: XCTestCase {
    private let cpu = PopoverTarget(indicator: "cpu", module: "cpu")
    private let mem = PopoverTarget(indicator: "mem", module: "mem")
    private let down = PopoverTarget(indicator: "net.down", module: "net")
    private let up = PopoverTarget(indicator: "net.up", module: "net")

    private func opened(_ target: PopoverTarget) -> PopoverStateMachine {
        var machine = PopoverStateMachine()
        _ = machine.handle(.click(target), now: 0)
        return machine
    }

    // MARK: State machine

    func testClickOpensWithPanelBeforeShow() {
        var machine = PopoverStateMachine()
        let effects = machine.handle(.click(cpu), now: 1)
        XCTAssertEqual(effects, [.visibility(true), .setPanel("cpu"), .show(cpu)])
        XCTAssertEqual(machine.state, .open(cpu))
    }

    func testClickOnSameItemCloses() {
        var machine = opened(cpu)
        let effects = machine.handle(.click(cpu), now: 1)
        XCTAssertEqual(effects, [.hide(returnFocus: true, animated: true), .setPanel(nil), .visibility(false)])
        XCTAssertEqual(machine.state, .closed)
    }

    func testClickSameEventCloses() {
        var machine = opened(cpu)
        XCTAssertEqual(machine.handle(.clickSame, now: 1), [.hide(returnFocus: true, animated: true), .setPanel(nil), .visibility(false)])
        XCTAssertEqual(machine.state, .closed)
    }

    func testClickSameWhileClosedDoesNothing() {
        var machine = PopoverStateMachine()
        XCTAssertEqual(machine.handle(.clickSame, now: 1), [])
        XCTAssertEqual(machine.state, .closed)
    }

    func testClickOnAnotherItemSwitchesWithoutClosingTheVisibility() {
        var machine = opened(cpu)
        let effects = machine.handle(.click(mem), now: 1)
        XCTAssertEqual(effects, [.hide(returnFocus: false, animated: false), .setPanel("mem"), .show(mem)])
        XCTAssertEqual(machine.state, .open(mem))
    }

    func testSwitchBetweenItemsOfTheSameModuleStillSwitches() {
        var machine = opened(down)
        let effects = machine.handle(.click(up), now: 1)
        XCTAssertEqual(effects, [.hide(returnFocus: false, animated: false), .setPanel("net"), .show(up)])
        XCTAssertEqual(machine.state, .open(up))
    }

    func testClickOutsideClosesWithoutHiding() {
        var machine = opened(cpu)
        let effects = machine.handle(.clickOutside, now: 1)
        XCTAssertEqual(effects, [.setPanel(nil), .visibility(false)], "AppKit already closed the popover")
        XCTAssertEqual(machine.state, .closed)
    }

    func testClickOutsideWhileClosedDoesNothing() {
        var machine = PopoverStateMachine()
        XCTAssertEqual(machine.handle(.clickOutside, now: 1), [])
    }

    func testEscCloses() {
        var machine = opened(cpu)
        XCTAssertEqual(machine.handle(.esc, now: 1), [.hide(returnFocus: true, animated: true), .setPanel(nil), .visibility(false)])
        XCTAssertEqual(machine.state, .closed)
    }

    func testEscWhileClosedDoesNothing() {
        var machine = PopoverStateMachine()
        XCTAssertEqual(machine.handle(.esc, now: 1), [])
    }

    func testPauseAndTerminateCloseWithoutFocus() {
        for event in [PopoverEvent.pause, .terminate] {
            var machine = opened(cpu)
            XCTAssertEqual(machine.handle(event, now: 1), [.hide(returnFocus: false, animated: false), .setPanel(nil), .visibility(false)])
            XCTAssertEqual(machine.state, .closed)
            XCTAssertEqual(machine.handle(event, now: 2), [], "a second pause has nothing to close")
        }
    }

    func testLayoutRemovedClosesOnlyWhenTheItemIsGone() {
        var machine = opened(cpu)
        XCTAssertEqual(machine.handle(.layoutRemoved(remaining: ["cpu", "mem"]), now: 1), [])
        XCTAssertEqual(machine.state, .open(cpu))
        XCTAssertEqual(machine.handle(.layoutRemoved(remaining: ["mem"]), now: 2), [.hide(returnFocus: false, animated: false), .setPanel(nil), .visibility(false)])
        XCTAssertEqual(machine.state, .closed)
    }

    func testLayoutRebuildWithEmptyRemainingCloses() {
        var machine = opened(cpu)
        XCTAssertEqual(machine.handle(.layoutRemoved(remaining: []), now: 1), [.hide(returnFocus: false, animated: false), .setPanel(nil), .visibility(false)])
    }

    func testLayoutRemovedWhileClosedDoesNothing() {
        var machine = PopoverStateMachine()
        XCTAssertEqual(machine.handle(.layoutRemoved(remaining: []), now: 1), [])
    }

    // MARK: The click that closed the popover

    func testClickRightAfterOutsideDismissalDoesNotReopen() {
        var machine = opened(cpu)
        _ = machine.handle(.clickOutside, now: 10)
        XCTAssertEqual(machine.handle(.click(cpu), now: 10.2), [], "it is the click that closed the popover")
        XCTAssertEqual(machine.state, .closed)
        // The guard is spent: the next click opens.
        XCTAssertEqual(machine.handle(.click(cpu), now: 10.3), [.visibility(true), .setPanel("cpu"), .show(cpu)])
    }

    func testClickLongAfterDismissalReopens() {
        var machine = opened(cpu)
        _ = machine.handle(.clickOutside, now: 10)
        XCTAssertEqual(machine.handle(.click(cpu), now: 10.5), [.visibility(true), .setPanel("cpu"), .show(cpu)])
    }

    func testClickOnAnotherItemAfterDismissalOpensIt() {
        var machine = opened(cpu)
        _ = machine.handle(.clickOutside, now: 10)
        XCTAssertEqual(machine.handle(.click(mem), now: 10.1), [.visibility(true), .setPanel("mem"), .show(mem)])
    }

    func testEscDoesNotArmTheReopenGuard() {
        var machine = opened(cpu)
        _ = machine.handle(.esc, now: 10)
        XCTAssertEqual(machine.handle(.click(cpu), now: 10.1), [.visibility(true), .setPanel("cpu"), .show(cpu)])
    }

    func testResetClosesWithoutEffects() {
        var machine = opened(cpu)
        machine.reset()
        XCTAssertEqual(machine.state, .closed)
    }

    // MARK: Session: order of the core calls

    private final class Log {
        var lines: [String] = []
    }

    private final class FakePanel: PanelCoreAPI {
        let log: Log
        var failOn: String?
        init(log: Log) { self.log = log }
        func setPanel(_ module: String?) throws {
            log.lines.append("setPanel(\(module ?? "none"))")
            if let module, module == failOn { throw CoreError.closed }
        }
    }

    private final class FakePresenter: PopoverPresenting {
        let log: Log
        init(log: Log) { self.log = log }
        func show(_ target: PopoverTarget) { log.lines.append("show(\(target.indicator))") }
        func hide(returnFocus: Bool, animated: Bool) { log.lines.append("hide(focus:\(returnFocus), animated:\(animated))") }
        func visibilityChanged(_ open: Bool) { log.lines.append("visible(\(open))") }
    }

    private struct Rig {
        let log = Log()
        let panel: FakePanel
        let presenter: FakePresenter
        let session: PopoverSession
        var now: TimeInterval = 0

        init() {
            let log = self.log
            panel = FakePanel(log: log)
            presenter = FakePresenter(log: log)
            session = PopoverSession(panel: panel, presenter: presenter, clock: { 0 })
        }
    }

    func testSessionOpenSetsPanelBeforeShow() {
        let rig = Rig()
        rig.session.handle(.click(cpu))
        XCTAssertEqual(rig.log.lines, ["visible(true)", "setPanel(cpu)", "show(cpu)"])
        XCTAssertEqual(rig.session.openTarget, cpu)
    }

    func testSessionCloseHidesThenClearsThePanel() {
        let rig = Rig()
        rig.session.handle(.click(cpu))
        rig.log.lines.removeAll()
        rig.session.handle(.esc)
        XCTAssertEqual(rig.log.lines, ["hide(focus:true, animated:true)", "setPanel(none)", "visible(false)"])
        XCTAssertFalse(rig.session.isOpen)
    }

    func testSessionSwitchHidesThenSetsTheNewPanelThenShows() {
        let rig = Rig()
        rig.session.handle(.click(cpu))
        rig.log.lines.removeAll()
        rig.session.handle(.click(mem))
        XCTAssertEqual(rig.log.lines, ["hide(focus:false, animated:false)", "setPanel(mem)", "show(mem)"])
        XCTAssertEqual(rig.session.openTarget, mem)
    }

    func testSessionClickOutsideClearsThePanelWithoutHide() {
        let rig = Rig()
        rig.session.handle(.click(cpu))
        rig.log.lines.removeAll()
        rig.session.handle(.clickOutside)
        XCTAssertEqual(rig.log.lines, ["setPanel(none)", "visible(false)"])
    }

    func testSessionPauseAndLayoutRemovalClearThePanel() {
        let rig = Rig()
        rig.session.handle(.click(cpu))
        rig.log.lines.removeAll()
        rig.session.handle(.pause)
        XCTAssertEqual(rig.log.lines, ["hide(focus:false, animated:false)", "setPanel(none)", "visible(false)"])
        rig.session.handle(.click(mem))
        rig.log.lines.removeAll()
        rig.session.handle(.layoutRemoved(remaining: ["cpu"]))
        XCTAssertEqual(rig.log.lines, ["hide(focus:false, animated:false)", "setPanel(none)", "visible(false)"])
    }

    func testSessionDoesNotShowWhenTheCoreRefusesThePanel() {
        let rig = Rig()
        rig.panel.failOn = "cpu"
        var errors: [String] = []
        rig.session.onError = { errors.append($0) }
        rig.session.handle(.click(cpu))
        XCTAssertEqual(rig.log.lines, ["visible(true)", "setPanel(cpu)", "setPanel(none)", "visible(false)"])
        XCTAssertFalse(rig.session.isOpen)
        XCTAssertEqual(errors.count, 1)
    }

    func testSessionEventsWhileClosedCallNothing() {
        let rig = Rig()
        for event in [PopoverEvent.esc, .clickOutside, .pause, .terminate, .clickSame, .layoutRemoved(remaining: [])] {
            rig.session.handle(event)
        }
        XCTAssertEqual(rig.log.lines, [])
    }

    // MARK: Layout

    func testPopoverHeightFollowsTheContentWithinLimits() {
        XCTAssertEqual(PopoverLayout.width, 340)
        XCTAssertEqual(PopoverLayout.height(preferred: 200, fitting: 300), 200, "the preferred height wins")
        XCTAssertEqual(PopoverLayout.height(preferred: 0, fitting: 300), 300)
        XCTAssertEqual(PopoverLayout.height(preferred: 0, fitting: 0), PopoverLayout.defaultHeight)
        XCTAssertEqual(PopoverLayout.height(preferred: 10, fitting: 0), PopoverLayout.heightRange.lowerBound)
        XCTAssertEqual(PopoverLayout.height(preferred: 5000, fitting: 0), PopoverLayout.heightRange.upperBound)
    }

    func testHostViewTakesEscape() {
        var escapes = 0
        let host = PanelHostViewController(content: FixedHeightPanelViewController(height: 96), label: "Test", roleDescription: "panel", onEscape: { escapes += 1 })
        let view = host.view as? PanelHostView
        XCTAssertNotNil(view)
        XCTAssertEqual(view?.accessibilityLabel(), "Test")
        view?.cancelOperation(nil)
        host.cancelOperation(nil)
        XCTAssertEqual(escapes, 2)
        XCTAssertTrue(view?.acceptsFirstResponder ?? false)
    }
}

/// A panel of a fixed preferred height, to test the host.
private final class FixedHeightPanelViewController: NSViewController {
    init(height: CGFloat) {
        super.init(nibName: nil, bundle: nil)
        preferredContentSize = NSSize(width: PopoverLayout.width, height: height)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) { fatalError("init(coder:) is not used") }

    override func loadView() { view = NSView() }
}
