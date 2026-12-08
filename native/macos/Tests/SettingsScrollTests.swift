import AppKit
import SwiftUI
import XCTest

/// The scrolling of the settings pages inside the real window: the page scroll view fills the detail column, the content never
/// shows through the toolbar as a ghost, and a page switch starts at the top. The renders go to NSTemporaryDirectory (or
/// VITALIS_RENDER_DIR) as `settings-scroll-<tab>-<top|middle|bottom>.png`.
@MainActor
final class SettingsScrollTests: XCTestCase {
    private let bundle = Bundle(for: SettingsScrollTests.self)

    private func outputDirectory() -> URL {
        let path = ProcessInfo.processInfo.environment["VITALIS_RENDER_DIR"] ?? NSTemporaryDirectory()
        let url = URL(fileURLWithPath: path, isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    private func makeController() -> SettingsWindowController {
        SettingsWindowController(core: { FakeSettingsCore() }, localization: Localization(language: .enUS, bundle: bundle), bundle: bundle,
                                 loginItem: { FakeLoginItem() }, transport: { FakeTransport() })
    }

    /// Opens the window at 900 x 640 on `tab` and lets SwiftUI lay it out.
    private func open(_ controller: SettingsWindowController, tab: SettingsTab) throws -> NSWindow {
        controller.show(tab: tab)
        let window = try XCTUnwrap(controller.currentWindow)
        window.setContentSize(NSSize(width: 900, height: 640))
        settle(window)
        return window
    }

    private func settle(_ window: NSWindow) {
        for _ in 0..<3 {
            RunLoop.current.run(until: Date().addingTimeInterval(0.25))
            window.contentView?.layoutSubtreeIfNeeded()
            window.displayIfNeeded()
        }
    }

    private func allScrollViews(in view: NSView?) -> [NSScrollView] {
        guard let view else { return [] }
        var found: [NSScrollView] = []
        if let scroll = view as? NSScrollView { found.append(scroll) }
        for sub in view.subviews { found += allScrollViews(in: sub) }
        return found
    }

    /// The scroll view of the page: the widest vertical one that is not the sidebar list (the strips of the menu bar preview scroll
    /// sideways only).
    private func pageScrollView(in window: NSWindow) -> NSScrollView? {
        let sidebarWidth = SettingsWindowController.splitView(in: window.contentView)?.arrangedSubviews.first?.frame.width ?? 0
        return allScrollViews(in: window.contentView)
            .filter { $0.hasVerticalScroller && !$0.isHidden }
            .filter { !($0.convert($0.bounds, to: nil).minX < 1 && abs($0.frame.width - sidebarWidth) < 1) }
            .max { $0.frame.width < $1.frame.width }
    }

    /// How far the page is scrolled from its top (0 at the top).
    private func scrollOffset(_ scroll: NSScrollView) -> CGFloat {
        scroll.contentView.bounds.origin.y + scroll.contentInsets.top
    }

    /// Scrolls to `fraction` of the travel: 0 is the top and 1 is the bottom.
    private func scroll(_ scroll: NSScrollView, toFraction fraction: CGFloat) {
        let document = scroll.documentView?.frame.height ?? 0
        let top = -scroll.contentInsets.top
        let bottom = max(top, document - scroll.contentView.bounds.height + scroll.contentInsets.bottom)
        scroll.contentView.scroll(to: NSPoint(x: scroll.contentView.bounds.origin.x, y: top + (bottom - top) * fraction))
        scroll.reflectScrolledClipView(scroll.contentView)
    }

    private func snapshot(_ window: NSWindow, name: String) throws {
        let frame = try XCTUnwrap(window.contentView?.superview)
        let rep = try XCTUnwrap(frame.bitmapImageRepForCachingDisplay(in: frame.bounds))
        frame.cacheDisplay(in: frame.bounds, to: rep)
        let png = try XCTUnwrap(rep.representation(using: .png, properties: [:]))
        try png.write(to: outputDirectory().appendingPathComponent("settings-scroll-\(name).png"))
    }

    func testRendersEveryPageAtTheTopMiddleAndBottom() throws {
        let controller = makeController()
        defer { controller.close() }
        let window = try open(controller, tab: .general)
        for tab in SettingsTab.allCases {
            controller.show(tab: tab)
            settle(window)
            let page = try XCTUnwrap(pageScrollView(in: window), "\(tab) has a page scroll view")
            for (label, fraction) in [("top", 0.0), ("middle", 0.5), ("bottom", 1.0)] {
                scroll(page, toFraction: fraction)
                settle(window)
                try snapshot(window, name: "\(tab.rawValue)-\(label)")
            }
        }
    }

    // MARK: Structure

    /// The detail column in window coordinates: what is right of the sidebar. The split view lets the page extend under the floating
    /// sidebar, so its own pane frame is the whole window and is not what the reader sees.
    private func detailFrame(in window: NSWindow) throws -> NSRect {
        let split = try XCTUnwrap(SettingsWindowController.splitView(in: window.contentView))
        let sidebar = try XCTUnwrap(split.arrangedSubviews.first).frame.width
        let bounds = try XCTUnwrap(window.contentView).bounds
        return NSRect(x: sidebar, y: 0, width: bounds.width - sidebar, height: bounds.height)
    }

    func testThePageScrollViewFillsTheDetailEdgeToEdge() throws {
        let controller = makeController()
        defer { controller.close() }
        let window = try open(controller, tab: .general)
        let content = try XCTUnwrap(window.contentView).bounds
        for tab in SettingsTab.allCases {
            controller.show(tab: tab)
            settle(window)
            let page = try XCTUnwrap(pageScrollView(in: window), "\(tab) has a page scroll view")
            let frame = page.convert(page.bounds, to: nil)
            let detail = try detailFrame(in: window)
            XCTAssertEqual(frame.maxX, content.maxX, accuracy: 1, "\(tab): the scroll view reaches the right edge of the window")
            XCTAssertEqual(frame.minY, 0, accuracy: 1, "\(tab): the scroll view reaches the bottom of the window")
            XCTAssertEqual(frame.height, content.height, accuracy: 1, "\(tab): the scroll view reaches the top of the window")
            XCTAssertLessThanOrEqual(frame.minX, detail.minX + 1, "\(tab): the scroll view covers the whole detail column")
            // The scroller has a frame only while the page is taller than the window.
            if let scroller = page.verticalScroller, !scroller.isHidden, scroller.frame.width > 0 {
                XCTAssertEqual(scroller.convert(scroller.bounds, to: nil).maxX, content.maxX, accuracy: 1, "\(tab): the scroller is at the edge of the window")
            }
        }
    }

    func testTheContentColumnIsCenteredAndNeverWiderThanItsMaximum() throws {
        let controller = makeController()
        defer { controller.close() }
        let window = try open(controller, tab: .general)
        for tab in SettingsTab.allCases {
            controller.show(tab: tab)
            settle(window)
            let page = try XCTUnwrap(pageScrollView(in: window))
            let detail = try detailFrame(in: window)
            let frame = page.convert(page.bounds, to: nil)
            let left = frame.minX + page.contentInsets.left - detail.minX
            let right = page.contentInsets.right
            XCTAssertEqual(left, right, accuracy: 1, "\(tab): equal margins on both sides of the column")
            XCTAssertLessThanOrEqual(detail.width - left - right, SettingsLayout.formWidth(for: tab) + 1, "\(tab): the column keeps its maximum width")
        }
    }

    func testTheSideMarginsAreZeroBelowTheMaximumWidthAndSplitTheRestAbove() {
        XCTAssertEqual(SettingsLayout.sideMargin(width: 500, for: .general), 0)
        XCTAssertEqual(SettingsLayout.sideMargin(width: SettingsLayout.formMaxWidth, for: .general), 0)
        XCTAssertEqual(SettingsLayout.sideMargin(width: 640, for: .general), 40)
        XCTAssertEqual(SettingsLayout.sideMargin(width: 640, for: .indicators), 0)
        XCTAssertEqual(SettingsLayout.sideMargin(width: 1000, for: .indicators), 180)
    }

    func testTheBackgroundIsOneColorOnBothSidesOfTheColumn() throws {
        let controller = makeController()
        defer { controller.close() }
        let window = try open(controller, tab: .general)
        let frameView = try XCTUnwrap(window.contentView?.superview)
        for tab in SettingsTab.allCases where tab != .indicators {
            controller.show(tab: tab)
            settle(window)
            let rep = try XCTUnwrap(frameView.bitmapImageRepForCachingDisplay(in: frameView.bounds))
            frameView.cacheDisplay(in: frameView.bounds, to: rep)
            let scale = CGFloat(rep.pixelsWide) / frameView.bounds.width
            let detail = try detailFrame(in: window)
            // A row near the bottom of the window, outside the column, on each side of it.
            let y = Int(40 * scale)
            let left = rep.colorAt(x: Int((detail.minX + 12) * scale), y: y)
            let right = rep.colorAt(x: Int((detail.maxX - 12) * scale), y: y)
            let l = try XCTUnwrap(left?.usingColorSpace(.sRGB))
            let r = try XCTUnwrap(right?.usingColorSpace(.sRGB))
            XCTAssertEqual(l.redComponent, r.redComponent, accuracy: 0.01, "\(tab): same background left and right of the column")
            XCTAssertEqual(l.greenComponent, r.greenComponent, accuracy: 0.01)
            XCTAssertEqual(l.blueComponent, r.blueComponent, accuracy: 0.01)
        }
    }

    // MARK: Toolbar and page switch

    /// The texts of the title bar and toolbar, which sit outside the content view.
    private func toolbarTexts(in window: NSWindow) -> [String] {
        func texts(_ view: NSView) -> [String] {
            var found: [String] = []
            if let field = view as? NSTextField, !field.isHidden, !field.stringValue.isEmpty { found.append(field.stringValue) }
            for sub in view.subviews { found += texts(sub) }
            return found
        }
        guard let frameView = window.contentView?.superview else { return [] }
        return frameView.subviews.filter { $0 !== window.contentView }.flatMap(texts)
    }

    func testThePageTitleIsShownOnceInTheToolbar() throws {
        let controller = makeController()
        defer { controller.close() }
        let window = try open(controller, tab: .indicators)
        let strings = SettingsStrings(language: .enUS, bundle: bundle)
        for tab in SettingsTab.allCases {
            controller.show(tab: tab)
            settle(window)
            let title = strings.string(tab.titleKey)
            XCTAssertEqual(window.title, title, "\(tab): the toolbar title is the title of the section")
            XCTAssertLessThanOrEqual(toolbarTexts(in: window).filter { $0 == title }.count, 1, "\(tab): the title is not repeated in the toolbar")
        }
    }

    func testThePageStartsAtTheTopAfterASwitch() throws {
        let controller = makeController()
        defer { controller.close() }
        let window = try open(controller, tab: .indicators)
        var page = try XCTUnwrap(pageScrollView(in: window))
        XCTAssertEqual(scrollOffset(page), 0, accuracy: 0.5)
        scroll(page, toFraction: 1)
        settle(window)
        XCTAssertGreaterThan(scrollOffset(page), 50, "the page scrolled")
        for tab in [SettingsTab.disks, .indicators, .general, .indicators] {
            controller.show(tab: tab)
            settle(window)
            page = try XCTUnwrap(pageScrollView(in: window))
            XCTAssertEqual(scrollOffset(page), 0, accuracy: 0.5, "\(tab) opens at the top")
            scroll(page, toFraction: 1)
            settle(window)
        }
    }
}
