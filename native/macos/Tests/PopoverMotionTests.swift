import XCTest

final class PopoverMotionTests: XCTestCase {
    // A close started by the system is animated, except with Reduce Motion on. The item under the pointer decides:
    // none or the open item animates, while a click on another item switches without motion.

    func testSystemCloseWithNoItemUnderThePointerIsAnimated() {
        XCTAssertTrue(PopoverMotion.animatesDismissal(clicked: nil, open: "cpu", reduceMotion: false))
    }

    func testSystemCloseOnTheOpenItemIsAnimated() {
        XCTAssertTrue(PopoverMotion.animatesDismissal(clicked: "cpu", open: "cpu", reduceMotion: false))
    }

    func testSystemCloseOnAnotherItemIsNotAnimated() {
        XCTAssertFalse(PopoverMotion.animatesDismissal(clicked: "mem", open: "cpu", reduceMotion: false))
    }

    func testReduceMotionNeverAnimatesTheDismissal() {
        XCTAssertFalse(PopoverMotion.animatesDismissal(clicked: nil, open: "cpu", reduceMotion: true))
        XCTAssertFalse(PopoverMotion.animatesDismissal(clicked: "cpu", open: "cpu", reduceMotion: true))
        XCTAssertFalse(PopoverMotion.animatesDismissal(clicked: "mem", open: "cpu", reduceMotion: true))
    }
}
