import SwiftUI

/// The root of a click popover: the view of the module of `model`. Every view is 340 pt wide.
struct ModulePanelRootView: View {
    @ObservedObject var model: PanelModel
    let texts: PanelTexts

    var body: some View {
        switch model.module {
        case "cpu": CpuPanelView(model: model, texts: texts)
        case "gpu": GpuPanelView(model: model, texts: texts)
        case "mem": MemoryPanelView(model: model, texts: texts)
        case "disk": DiskPanelView(model: model, texts: texts)
        case "net": NetworkPanelView(model: model, texts: texts)
        case "tmp": TemperaturePanelView(model: model, texts: texts)
        default: Color.clear.frame(width: PanelLayout.width, height: 1)
        }
    }
}
