import AppKit
import SwiftUI

/// Builds the SwiftUI content of the click popovers. This file is the only adapter between the popover host and the
/// panels: it conforms to `PanelContentFactory` and turns a module code and the core handle into a hosting
/// controller plus the closure the host calls on every tick while the popover is open.
///
/// Thread rule: main thread only, like `CoreBridge`.
struct ModulePanelFactory: PanelContentFactory {
    private let localization: Localization
    private let bundle: Bundle
    private let separators: NumberSeparators

    init(localization: Localization = Localization(), bundle: Bundle = .main, separators: NumberSeparators = NumberSeparators()) {
        self.localization = localization
        self.bundle = bundle
        self.separators = separators
    }

    func makeContent(module: String, indicator: String, core: CoreBridge) -> PanelContent {
        makeContent(module: module, indicator: indicator, source: core)
    }

    /// The same with any data source, for tests.
    func makeContent(module: String, indicator: String? = nil, source: PanelDataSource) -> PanelContent {
        let model = PanelModel(module: module, source: source, indicator: indicator)
        let texts = PanelTexts(
            strings: PanelStrings(language: localization.language, bundle: bundle),
            localization: localization,
            separators: separators
        )
        // The first read tells the core which panel is open and fills the panel before it is shown.
        model.activate()
        // The unit of the Network panel's rates, read once for a network panel (a cold settings read); the other
        // modules do not use it. A change in Settings applies the next time the panel opens.
        let networkRate = module == "net" ? source.networkRateUnit() : RowRateUnit.automatic
        // The floating chart of the rows: nothing runs and no window exists until a row with a history is hovered.
        let rowGraph = RowGraphHoverHost(
            resolver: { [weak model] id in
                guard let model, let details = model.details else { return nil }
                return RowGraphRows.info(
                    for: id, module: model.module, details: details, disk: model.selectedDisk,
                    texts: texts, panelColorSlot: model.seriesSpecs.first?.colorSlot ?? 0, networkRate: networkRate
                )
            },
            panelRange: { [weak model] in model?.range ?? .default },
            source: source,
            texts: texts
        )
        let controller = NSHostingController(rootView: ModulePanelRootView(model: model, texts: texts, rowGraph: rowGraph))
        // The popover follows the height of the content, which changes with the module and its lists.
        controller.sizingOptions = [.preferredContentSize]
        return PanelContent(
            viewController: controller,
            refresh: { [weak model, weak rowGraph] in
                model?.refresh()
                rowGraph?.panelRefreshed()
            },
            rowGraph: rowGraph
        )
    }
}
