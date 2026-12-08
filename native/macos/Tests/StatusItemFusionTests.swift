import XCTest

/// The fusing of the network upload and download into one menu bar item (pure functions, no status bar).
final class StatusItemFusionTests: XCTestCase {
    private func slot(_ indicator: String, number: Int, module: String = "net") -> LayoutSlot {
        LayoutSlot(slot: number, indicator: indicator, label: indicator.uppercased(), style: "chart", module: module, gpuSlot: nil, alertColor: true)
    }

    private func ids(_ items: [StatusItemFusion.Item]) -> [String] { items.map(\.id) }

    func testBothNetworkSlotsBecomeOneItemAtTheFirstOfTheTwo() {
        let cpu = slot("cpu", number: 0, module: "cpu"), down = slot("net.down", number: 1), up = slot("net.up", number: 2), mem = slot("mem", number: 3, module: "mem")
        let items = StatusItemFusion.fuse(slots: [cpu, down, up, mem])
        XCTAssertEqual(ids(items), ["cpu", "net", "mem"])
        XCTAssertEqual(items[1], .network(upload: up, download: down))
        XCTAssertEqual(items[1].slots, [up, down], "the upload, then the download")
    }

    func testTheItemTakesTheOrderOfTheFirstWhicheverItIs() {
        let down = slot("net.down", number: 1), up = slot("net.up", number: 0), cpu = slot("cpu", number: 2, module: "cpu")
        XCTAssertEqual(ids(StatusItemFusion.fuse(slots: [up, down, cpu])), ["net", "cpu"])
        XCTAssertEqual(ids(StatusItemFusion.fuse(slots: [down, up, cpu])), ["net", "cpu"])
    }

    func testAMovedPairIsStillOneItemAtThePlaceOfItsFirst() {
        // The two are not neighbors in the layout: the item sits where the first is, and the other leaves its place.
        let cpu = slot("cpu", number: 1, module: "cpu"), up = slot("net.up", number: 0), mem = slot("mem", number: 2, module: "mem"), down = slot("net.down", number: 3)
        let items = StatusItemFusion.fuse(slots: [up, cpu, mem, down])
        XCTAssertEqual(ids(items), ["net", "cpu", "mem"])
        XCTAssertEqual(ids(StatusItemFusion.fuse(slots: [cpu, down, mem, up])), ["cpu", "net", "mem"])
    }

    func testOneNetworkSlotAloneStaysASingleItem() {
        let cpu = slot("cpu", number: 0, module: "cpu"), down = slot("net.down", number: 1), up = slot("net.up", number: 1)
        XCTAssertEqual(StatusItemFusion.fuse(slots: [cpu, down]), [.single(cpu), .single(down)])
        XCTAssertEqual(StatusItemFusion.fuse(slots: [up, cpu]), [.single(up), .single(cpu)])
        XCTAssertEqual(ids(StatusItemFusion.fuse(slots: [down])), ["net.down"])
        XCTAssertEqual(ids(StatusItemFusion.fuse(slots: [up])), ["net.up"])
    }

    func testNoSlotsAndNoNetworkSlotsChangeNothing() {
        XCTAssertEqual(StatusItemFusion.fuse(slots: []), [])
        let slots = [slot("cpu", number: 0, module: "cpu"), slot("disk:0", number: 1, module: "disk"), slot("tmp", number: 2, module: "tmp")]
        XCTAssertEqual(StatusItemFusion.fuse(slots: slots), slots.map(StatusItemFusion.Item.single))
    }

    /// Only the first `net.up` and the first `net.down` are one item. Any other network-like slot, and a repeated one, stays single.
    func testThreeNetworkLikeItemsFuseOnlyTheUploadAndDownloadPair() {
        let down = slot("net.down", number: 0), other = slot("net.latency", number: 1), up = slot("net.up", number: 2), again = slot("net.down", number: 3)
        let items = StatusItemFusion.fuse(slots: [down, other, up, again])
        XCTAssertEqual(items, [.network(upload: up, download: down), .single(other), .single(again)])
        XCTAssertEqual(ids(items), ["net", "net.latency", "net.down"])
    }

    func testTheFusedAndSingleNetworkItemsOpenThePanelTitledWithTheModuleAlone() {
        XCTAssertEqual(StatusItemFusion.networkID, "net")
        let item = StatusItemFusion.Item.network(upload: slot("net.up", number: 1), download: slot("net.down", number: 0))
        XCTAssertEqual(item.id, "net")
        for language in AppLanguage.allCases {
            let localization = Localization(language: language, bundle: Bundle(for: StatusItemFusionTests.self))
            XCTAssertEqual(localization.panelTitle(module: "net", indicator: item.id), localization.moduleName("net"), "the fused item opens the panel titled with the module alone")
            XCTAssertEqual(localization.panelTitle(module: "net", indicator: "net.down"), localization.moduleName("net"), "a single item opens the panel titled with the module alone, its direction is in the header")
        }
    }

    func testThePlanTreatsTheFusedItemAsOneItem() {
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "net"], new: ["cpu", "net"]), .keep)
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "net"], new: ["cpu"]), .removeOnly)
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "net.down", "net.up"], new: ["cpu", "net"]), .rebuild, "the pair becomes one item")
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "net"], new: ["cpu", "net.down"]), .rebuild, "one of the two left: a single item is new")
        XCTAssertEqual(StatusItemPlan.make(old: ["cpu", "net", "mem"], new: ["net", "cpu", "mem"]), .rebuild, "reordering rebuilds")
    }

    // MARK: Rates of the chart

    func testTheRateHistoryIsBoundedAndNewestLast() {
        var history = NetworkRateHistory()
        XCTAssertEqual(history.capacity, MenuBarItemSpec.chartSamples)
        for value in 0..<(history.capacity * 2) { history.push(Float(value), upload: true) }
        XCTAssertEqual(history.upload.count, history.capacity)
        XCTAssertEqual(history.upload.last, Float(history.capacity * 2 - 1))
        XCTAssertEqual(history.upload.first, Float(history.capacity))
        XCTAssertTrue(history.download.isEmpty, "each direction has its own window")
    }

    func testARateThatIsNotANumberCountsAsZero() {
        var history = NetworkRateHistory()
        history.push(.nan, upload: false)
        history.push(-5, upload: false)
        history.push(.infinity, upload: false)
        XCTAssertEqual(history.download, [0, 0, 0])
    }

    func testBothDirectionsShareOneScaleWithAFloor() {
        var history = NetworkRateHistory()
        history.push(NetworkRateHistory.floorBytesPerSecond / 2, upload: true)
        history.push(100, upload: false)
        XCTAssertEqual(history.normalized().upload, [0.5], "below the floor the floor is the scale: an idle line does not fill the chart")
        history.push(4 * NetworkRateHistory.floorBytesPerSecond, upload: false)
        let scaled = history.normalized()
        XCTAssertEqual(scaled.download.last, 1, "the largest rate of both windows is the top")
        XCTAssertEqual(scaled.upload, [0.125], "the upload is on the same scale, not on its own")
    }

    func testTheHistoryHasOnePointPerPointOfTheChartAndNeverMore() {
        var history = NetworkRateHistory()
        for _ in 0..<100 { history.push(1000, upload: true) }
        let item = FusedNetworkItem(upload: slot("net.up", number: 0), uploadReading: nil, download: slot("net.down", number: 1), downloadReading: nil,
                                    uploadSamples: history.normalized().upload, downloadSamples: [])
        XCTAssertEqual(history.normalized().upload.count, MenuBarItemSpec.chartSamples)
        XCTAssertEqual(MenuBarItemSpec(fused: item).above.count, MenuBarItemSpec.chartSamples)
        XCTAssertEqual(MenuBarItemSpec(fused: item).below.count, MenuBarItemSpec.chartSamples, "an empty series is flat, with as many points")
    }
}
