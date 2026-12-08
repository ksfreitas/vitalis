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
        let controller = NSHostingController(rootView: ModulePanelRootView(model: model, texts: texts))
        // The popover follows the height of the content, which changes with the module and its lists.
        controller.sizingOptions = [.preferredContentSize]
        return PanelContent(viewController: controller, refresh: { [weak model] in model?.refresh() })
    }
}
