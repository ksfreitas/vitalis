import AppKit
import Combine
import Foundation

/// One item of the preview: the real image of the menu bar renderer.
struct PreviewItem: Identifiable {
    var id: String
    var image: NSImage
    /// The name and the value, read by VoiceOver.
    var accessibilityLabel: String
}

/// The state of the settings window and every change it makes (T136 to T138).
///
/// There is one model per open window, on the main thread, over the one core handle of the app. Each change is a merge
/// patch built from what the core stored, so the window never keeps a second copy of the truth: after every patch, accepted
/// or refused, the model reads the settings again. After an accepted patch it calls `onApplied`, which tells the app to
/// read the layout and the interval again, so the menu bar changes within one interval.
@MainActor
final class SettingsModel: ObservableObject {
    @Published private(set) var settings: CoreSettings?
    @Published private(set) var capabilities: SettingsCapabilities?
    /// The rows of the Indicators tab: one per indicator, except the network, whose two indicators are one row (id `net`).
    @Published private(set) var rows: [IndicatorRow] = []
    /// One row per stored indicator, as the bar draws them (the network pair not merged). The preview strip is built from these,
    /// so it fuses the network exactly when the real bar does.
    private(set) var entryRows: [IndicatorRow] = []
    /// The last refused change, shown until the next accepted one.
    @Published private(set) var failure: SettingsFailure?
    @Published private(set) var loginStatus: LoginItemStatus = .disabled
    /// True when the settings could not be read at all.
    @Published private(set) var isUnreadable = false

    let localization: Localization
    let strings: SettingsStrings
    let updates: UpdateCheckModel
    /// The two shell preferences (Dock and automatic update check).
    let shell: ShellSettings
    private let core: SettingsCore
    private let loginItem: LoginItemService
    private let usage: VolumeUsageReading
    private let onApplied: () -> Void
    private var rawIndicators: [[String: Any]] = []
    /// `history_interval_s` as the core stored it. Read from the raw document, so a file from before the member reads as nil.
    private var storedHistoryInterval: Int?
    private var rawDisks: [[String: Any]] = []
    /// Draws the preview with the same code as the menu bar. The previews build their specs here, so the network
    /// label (`DWN`, `UPL`) is given to the spec directly, from the same table the menu bar uses.
    private lazy var renderer = MenuBarRenderer()

    /// - Parameters:
    ///   - shell: the shell preferences. The default changes nothing outside the process.
    ///   - updates: the update check the app shares with its tick. The default is a check of this window only.
    ///   - usage: reads how full a volume is. Used by the Disks page.
    init(core: SettingsCore, localization: Localization, strings: SettingsStrings, loginItem: LoginItemService,
         transport: UpdateTransport = URLSessionUpdateTransport(), shell: ShellSettings? = nil, updates: UpdateCheckModel? = nil,
         usage: VolumeUsageReading = SystemVolumeUsage(), onApplied: @escaping () -> Void = {}) {
        self.core = core
        self.localization = localization
        self.strings = strings
        self.loginItem = loginItem
        self.usage = usage
        self.onApplied = onApplied
        self.shell = shell ?? ShellSettings.inert()
        self.updates = updates ?? UpdateCheckModel(core: core, transport: transport)
        reload()
        refreshCapabilities()
        loginStatus = loginItem.status
    }

    // MARK: Reading

    /// Reads the settings again.
    func reload() {
        do {
            let data = try core.settingsJSON()
            let decoded = try CoreBridge.makeDecoder().decode(CoreSettings.self, from: data)
            let object = try JSONSerialization.jsonObject(with: data) as? [String: Any]
            storedHistoryInterval = (object?["history_interval_s"] as? NSNumber)?.intValue
            settings = decoded
            rawIndicators = (object?["indicators"] as? [[String: Any]]) ?? []
            rawDisks = (object?["disks"] as? [[String: Any]]) ?? []
            isUnreadable = false
            rebuildRows()
        } catch {
            isUnreadable = true
            failure = SettingsFailure(message: strings.string("settings.error.read"), field: "")
        }
    }

    /// Reads the capabilities again. A handle without them leaves them unknown, never unavailable.
    func refreshCapabilities() {
        capabilities = (try? core.capabilities()).map(SettingsCapabilities.init(json:))
        rebuildRows()
    }

    func refreshLoginStatus() {
        loginStatus = loginItem.status
    }

    private func rebuildRows() {
        guard let settings else {
            rows = []
            entryRows = []
            return
        }
        entryRows = settings.indicators.compactMap { entry in
            guard let policy = SettingsCatalog.policy(for: entry.id) else { return nil }
            var label = policy.label
            if let slot = SettingsCatalog.diskSlot(of: entry.id), let disk = settings.disks.first(where: { $0.slot == slot }), !disk.label.isEmpty {
                label = disk.label
            }
            let allowed = SettingsCatalog.allowedStyles(module: policy.module)
            // A stored `bars`, `columns` or `read_write` shows as the chart, which is what the Mac draws for it.
            let shown = MenuBarStyle.drawn(entry.styleMacos ?? "")
            return IndicatorRow(
                id: entry.id,
                visible: entry.visible,
                style: allowed.contains(shown) ? shown : MenuBarStyle.drawn(SettingsCatalog.defaultStyle(module: policy.module) ?? "text"),
                warn: entry.warn,
                crit: entry.crit,
                alertColor: entry.alertColor,
                keepHistoryHidden: entry.keepHistoryHidden,
                unit: NetUnitChoice(member: entry.unit),
                scaleMinC: entry.scaleMinC,
                scaleMaxC: entry.scaleMaxC,
                policy: policy,
                label: label,
                unavailableReason: capabilities?.unavailableReason(module: policy.module)
            )
        }
        rows = SettingsModel.merged(entryRows)
    }

    /// The rows of the window for the stored indicators: the network pair is one row, at the place of the first of the two. It is
    /// on when either indicator is visible, and takes its format and unit from the visible one (the first when neither is).
    static func merged(_ entries: [IndicatorRow]) -> [IndicatorRow] {
        guard let down = entries.first(where: { $0.id == StatusItemFusion.downloadIndicator }),
              let up = entries.first(where: { $0.id == StatusItemFusion.uploadIndicator })
        else { return entries }
        var rows: [IndicatorRow] = []
        for entry in entries {
            guard entry.id == down.id || entry.id == up.id else {
                rows.append(entry)
                continue
            }
            if rows.contains(where: { $0.id == StatusItemFusion.networkID }) { continue }
            let first = entry
            let second = entry.id == down.id ? up : down
            let base = first.visible || !second.visible ? first : second
            rows.append(IndicatorRow(
                id: StatusItemFusion.networkID, visible: first.visible || second.visible, style: base.style, warn: nil, crit: nil,
                alertColor: base.alertColor, keepHistoryHidden: base.keepHistoryHidden, unit: base.unit,
                policy: SettingsCatalog.networkPolicy, label: SettingsCatalog.networkPolicy.label, unavailableReason: base.unavailableReason
            ))
        }
        return rows
    }

    func row(_ id: String) -> IndicatorRow? { rows.first { $0.id == id } }

    // MARK: Applying

    /// True while the stored lists are known: the settings were read and the last read succeeded.
    private var listsReadable: Bool { settings != nil && !isUnreadable }

    /// Sends a patch. Returns true when the core accepted it. A refused patch leaves the settings as they were and sets
    /// `failure`. A patch that carries a list (indicators or disks) is never sent while the settings cannot be read: the
    /// list would be built from nothing, or from a copy that no longer matches the core.
    @discardableResult
    func apply(_ patch: [String: Any]) -> Bool {
        if patch["indicators"] != nil || patch["disks"] != nil, !listsReadable { return false }
        do {
            switch try core.updateSettings(patch: patch) {
            case .applied:
                failure = nil
                reload()
                onApplied()
                return true
            case .rejected(let error):
                var refused = SettingsErrorText.failure(
                    for: error,
                    indicatorIDs: patchedIndicatorIDs(patch),
                    diskSlots: patchedDiskSlots(patch),
                    localization: localization,
                    strings: strings
                )
                // A refusal about one of the two network indicators belongs to the one network row.
                if let id = refused.indicatorID, SettingsCatalog.networkMembers.contains(id) { refused.indicatorID = StatusItemFusion.networkID }
                failure = refused
                reload()
                return false
            }
        } catch {
            DiagnosticLog.error("settings patch failed: \(error)")
            failure = SettingsFailure(message: strings.string("settings.error.generic"), field: "")
            reload()
            return false
        }
    }

    /// The ids of the indicators of the patch, in order: an index of the core's error names one of them.
    private func patchedIndicatorIDs(_ patch: [String: Any]) -> [String] {
        let list = (patch["indicators"] as? [[String: Any]]) ?? rawIndicators
        return list.compactMap { $0["id"] as? String }
    }

    private func patchedDiskSlots(_ patch: [String: Any]) -> [Int] {
        let list = (patch["disks"] as? [[String: Any]]) ?? rawDisks
        return list.compactMap { ($0["slot"] as? NSNumber)?.intValue }
    }

    func clearFailure() {
        failure = nil
    }

    // MARK: General

    func setInterval(_ seconds: Int) {
        guard seconds != settings?.updateIntervalS else { return }
        apply(SettingsPatch.interval(IntervalRule.clamped(seconds)))
    }

    /// The stored background history interval in seconds, clamped to 1 to 60; the default when the core sends none.
    var historyInterval: Int {
        HistoryIntervalRule.clamped(storedHistoryInterval ?? HistoryIntervalRule.defaultValue)
    }

    func setHistoryInterval(_ seconds: Int) {
        let clamped = HistoryIntervalRule.clamped(seconds)
        guard clamped != historyInterval else { return }
        apply(SettingsPatch.historyInterval(clamped))
    }

    /// The stored number of listed processes, clamped to 1 to 50; the default when the core sends none.
    var processRows: Int {
        ProcessRowsRule.clamped(settings?.processRows ?? ProcessRowsRule.defaultValue)
    }

    func setProcessRows(_ rows: Int) {
        let clamped = ProcessRowsRule.clamped(rows)
        guard clamped != processRows else { return }
        apply(SettingsPatch.processRows(clamped))
    }

    func setGpuPerGpu(_ perGpu: Bool) {
        guard (settings?.gpuTrayMode == "per_gpu") != perGpu else { return }
        apply(SettingsPatch.gpuMode(perGpu: perGpu))
    }

    /// Stores the choice, then registers or removes the login item. The login item changes only after the core accepted the
    /// patch. A refusal of the system puts the stored choice back to the one it had, so both stay as they were.
    func setStartAtLogin(_ enabled: Bool) {
        let previous = settings?.startAtLogin
        guard apply(SettingsPatch.startAtLogin(enabled)) else {
            loginStatus = loginItem.status
            return
        }
        do {
            if enabled { try loginItem.register() } else { try loginItem.unregister() }
        } catch {
            DiagnosticLog.error("login item change failed: \(error)")
            loginStatus = loginItem.status
            if let previous { apply(SettingsPatch.startAtLogin(previous)) }
            failure = SettingsFailure(message: strings.string("settings.general.login.error"), field: "start_at_login")
            return
        }
        loginStatus = loginItem.status
    }

    /// Restores the General section. The login item follows the default of the setting.
    func restoreGeneral() {
        guard apply(SettingsPatch.resetGeneral) else { return }
        let wanted = settings?.startAtLogin ?? true
        if loginStatus.isOn != wanted {
            do {
                if wanted { try loginItem.register() } else { try loginItem.unregister() }
            } catch {
                DiagnosticLog.error("login item change failed: \(error)")
                failure = SettingsFailure(message: strings.string("settings.general.login.error"), field: "start_at_login")
            }
        }
        loginStatus = loginItem.status
    }

    /// The page of the project, only when the build defines one: the `VitalisWebsite` key of Info.plist, or the repository the core
    /// checks for updates. Nil otherwise, and the About page then has no Open site button. No address is made up.
    func websiteURL(bundle: Bundle = .main) -> URL? {
        let requestURL = (try? core.updateRequestURL()) ?? nil
        return WebsiteLink.url(infoValue: bundle.object(forInfoDictionaryKey: WebsiteLink.infoKey) as? String, updateRequestURL: requestURL)
    }

    func openLoginItemsSettings() {
        loginItem.openSystemSettings()
    }

    // MARK: Indicators

    func setVisible(_ id: String, _ visible: Bool) { change("visible", visible, of: id) }
    func setAlertColor(_ id: String, _ on: Bool) { change("alert_color", on, of: id) }
    func setKeepHistory(_ id: String, _ on: Bool) { change("keep_history_hidden", on, of: id) }

    func setStyle(_ id: String, _ style: String) {
        guard let row = row(id), style != row.style, let stored = SettingsCatalog.storedStyle(for: style, module: row.policy.module) else { return }
        change("style_macos", stored, of: id)
    }

    /// Sets the unit of a network rate. The row shows the unit of its first member, so the members can store different units:
    /// each member that has another unit gets this one, and nothing is sent when every member has it already.
    func setUnit(_ id: String, _ unit: NetUnitChoice) {
        guard let row = row(id), row.policy.isRate else { return }
        var list = rawIndicators
        var differs = false
        for stored in SettingsCatalog.members(of: id) {
            let current = rawIndicators.first { $0["id"] as? String == stored }?["unit"] as? String
            guard NetUnitChoice(member: current) != unit else { continue }
            list = SettingsPatch.setting("unit", to: unit.memberValue, ofIndicator: stored, in: list)
            differs = true
        }
        guard differs else { return }
        apply(SettingsPatch.indicators(list))
    }

    enum ThresholdField: String {
        case warn
        case crit
    }

    /// Writes a threshold typed by the user. Text that is not a number is refused here; every range and order rule is the
    /// core's, and its typed error comes back as `failure`.
    @discardableResult
    func setThreshold(_ id: String, _ field: ThresholdField, text: String) -> Bool {
        guard let row = row(id), row.policy.hasThresholds else { return false }
        guard let value = ThresholdParser.parse(text) else {
            let name = localization.indicatorName(id)
            failure = SettingsFailure(
                message: strings.string("settings.error.invalid", strings.string(field == .warn ? "settings.field.warn" : "settings.field.crit"), name),
                field: "indicators.\(field.rawValue)", indicatorID: id, diskSlot: nil
            )
            return false
        }
        let current = field == .warn ? row.warn : row.crit
        if current == value { return true }
        return apply(SettingsPatch.indicators(SettingsPatch.setting(field.rawValue, to: value, ofIndicator: id, in: rawIndicators)))
    }

    /// One bound of the temperature scale, with the member the core stores it in.
    enum ScaleBound: String {
        case minimum = "scale_min_c"
        case maximum = "scale_max_c"
    }

    /// Writes a bound of the temperature scale typed by the user. Only the temperature and the GPU temperature have a scale, and only while it is drawn as
    /// the chart or the ring. The text must be whole degrees; the bound is clamped to its range; a pair with less than 20 degrees
    /// between its ends is not sent, and `failure` says so. Every other rule is the core's.
    @discardableResult
    func setScale(_ id: String, _ bound: ScaleBound, text: String) -> Bool {
        guard let row = row(id), SettingsCatalog.hasScale(id), row.style == "chart" || row.style == "ring" else { return false }
        let fieldName = strings.string(bound == .minimum ? "settings.field.scale.min" : "settings.field.scale.max")
        guard let typed = ScaleParser.parse(text) else {
            failure = SettingsFailure(
                message: strings.string("settings.error.invalid", fieldName, localization.indicatorName(id)),
                field: "indicators.\(bound.rawValue)", indicatorID: id, diskSlot: nil
            )
            return false
        }
        let range = bound == .minimum ? SettingsCatalog.scaleMinRange : SettingsCatalog.scaleMaxRange
        let value = Swift.min(Swift.max(typed, range.lowerBound), range.upperBound)
        let lower = row.scaleMinC ?? SettingsCatalog.defaultScaleMin
        let upper = row.scaleMaxC ?? SettingsCatalog.defaultScaleMax
        let current = bound == .minimum ? lower : upper
        if current == value { return true }
        let newLower = bound == .minimum ? value : lower
        let newUpper = bound == .maximum ? value : upper
        guard newUpper - newLower >= SettingsCatalog.scaleMinimumSpan else {
            failure = SettingsFailure(
                message: strings.string("settings.error.scale.span", localization.indicatorName(id)),
                field: "indicators.\(bound.rawValue)", indicatorID: id, diskSlot: nil
            )
            return false
        }
        return apply(SettingsPatch.indicators(SettingsPatch.setting(bound.rawValue, to: value, ofIndicator: id, in: rawIndicators)))
    }

    func canMove(_ id: String, by offset: Int) -> Bool {
        SettingsPatch.canMove(indicator: id, by: offset, in: collapsedIndicators)
    }

    func move(_ id: String, by offset: Int) {
        guard canMove(id, by: offset) else { return }
        apply(SettingsPatch.indicators(expanded(SettingsPatch.moving(indicator: id, by: offset, in: collapsedIndicators))))
    }

    /// Moves rows of the list by drag: `source` and `destination` are the offsets of the `.onMove` modifier, in the rows that the
    /// window shows. The whole list goes in one patch, so the core never sees a half-moved list. The network row moves both of its
    /// indicators.
    func moveIndicators(from source: IndexSet, to destination: Int) {
        guard let collapsed = SettingsPatch.reordering(displayed: rows.map(\.id), from: source, to: destination, in: collapsedIndicators) else { return }
        let patch = expanded(collapsed)
        guard !NSArray(array: patch).isEqual(to: rawIndicators) else { return }
        apply(SettingsPatch.indicators(patch))
    }

    /// The stored list with the network pair as one entry (id `net`) at the place of the first of the two, as the rows show it.
    private var collapsedIndicators: [[String: Any]] {
        let members = SettingsCatalog.networkMembers
        guard rows.contains(where: { $0.id == StatusItemFusion.networkID }) else { return rawIndicators }
        var list: [[String: Any]] = []
        for entry in rawIndicators {
            guard let id = entry["id"] as? String, members.contains(id) else {
                list.append(entry)
                continue
            }
            if !list.contains(where: { $0["id"] as? String == StatusItemFusion.networkID }) {
                list.append(["id": StatusItemFusion.networkID])
            }
        }
        return list
    }

    /// The stored list for a collapsed one: the `net` entry becomes the two network entries, next to each other, in their stored order.
    private func expanded(_ collapsed: [[String: Any]]) -> [[String: Any]] {
        let members = SettingsCatalog.networkMembers
        let pair = rawIndicators.filter { members.contains($0["id"] as? String ?? "") }
        return collapsed.flatMap { entry -> [[String: Any]] in
            entry["id"] as? String == StatusItemFusion.networkID ? pair : [entry]
        }
    }

    func restoreIndicators() {
        apply(SettingsPatch.resetIndicators)
    }

    /// Brings one indicator back to the thresholds, alert color and history of the catalog (the rate unit goes back to bit/s,
    /// and the temperature scale to 0 to 95 degrees).
    func restoreIndicator(_ id: String) {
        guard let row = row(id) else { return }
        var list = rawIndicators
        for stored in SettingsCatalog.members(of: id) {
            if let defaults = SettingsCatalog.defaultThresholds(for: row.policy, id: stored) {
                list = SettingsPatch.setting("warn", to: defaults.warn, ofIndicator: stored, in: list)
                list = SettingsPatch.setting("crit", to: defaults.crit, ofIndicator: stored, in: list)
            }
            list = SettingsPatch.setting("alert_color", to: true, ofIndicator: stored, in: list)
            list = SettingsPatch.setting("keep_history_hidden", to: true, ofIndicator: stored, in: list)
            if row.policy.isRate {
                list = SettingsPatch.setting("unit", to: SettingsCatalog.defaultRateUnit.memberValue, ofIndicator: stored, in: list)
            }
            if SettingsCatalog.hasScale(stored) {
                list = SettingsPatch.setting(ScaleBound.minimum.rawValue, to: nil, ofIndicator: stored, in: list)
                list = SettingsPatch.setting(ScaleBound.maximum.rawValue, to: nil, ofIndicator: stored, in: list)
            }
        }
        apply(SettingsPatch.indicators(list))
    }

    /// Sets a member of the indicator a row stands for (both network indicators for the network row), in one patch.
    private func change(_ member: String, _ value: Any?, of id: String) {
        var list = rawIndicators
        for stored in SettingsCatalog.members(of: id) { list = SettingsPatch.setting(member, to: value, ofIndicator: stored, in: list) }
        apply(SettingsPatch.indicators(list))
    }

    // MARK: Preview

    /// The items of the preview bar: the visible indicators in list order, drawn by the menu bar renderer for a light or a
    /// dark menu bar. It is built from the stored indicators and goes through the fusing function of the real bar, so the two
    /// network indicators are one item exactly when both are visible.
    func previewItems(dark: Bool) -> [PreviewItem] {
        var items: [PreviewItem] = []
        let visible = entryRows.filter(\.visible)
        let slots = visible.enumerated().map { PreviewReading.slot(for: $0.element, index: $0.offset) }
        let readings = Dictionary(uniqueKeysWithValues: visible.enumerated().map { ($0.offset, PreviewReading.make(for: $0.element, slot: $0.offset, strings: strings, usedPercent: diskUsedPercent(forIndicator: $0.element.id))) })
        for item in StatusItemFusion.fuse(slots: slots) {
            switch item {
            case .network(let upload, let download):
                let fused = previewFused(upload: upload, uploadReading: readings[upload.slot], download: download, downloadReading: readings[download.slot])
                let content = StatusItemTextBuilder.fusedContent(fused, localization: localization)
                items.append(PreviewItem(id: item.id, image: renderer.image(for: MenuBarItemSpec(fused: fused), dark: dark), accessibilityLabel: content.accessibilityLabel))
            case .single(let slot):
                let reading = readings[slot.slot]
                let spec = MenuBarItemSpec(slot: slot, reading: reading, io: MenuBarStyle.isDiskChart(slot) ? SettingsCatalog.sampleDiskIO : nil, networkName: localization.menuBarNetworkLabel(slot.indicator), levels: SettingsCatalog.sampleLevels(for: slot.indicator))
                let content = StatusItemTextBuilder.content(slot: slot, reading: reading, localization: localization)
                items.append(PreviewItem(id: item.id, image: renderer.image(for: spec, dark: dark), accessibilityLabel: content.accessibilityLabel))
            }
        }
        return items
    }

    /// The fused network item of the preview, with the sample history of the catalog in its chart.
    private func previewFused(upload: LayoutSlot, uploadReading: Reading?, download: LayoutSlot, downloadReading: Reading?) -> FusedNetworkItem {
        FusedNetworkItem(upload: upload, uploadReading: uploadReading, download: download, downloadReading: downloadReading,
                         uploadSamples: SettingsCatalog.sampleNetworkHistory.upload, downloadSamples: SettingsCatalog.sampleNetworkHistory.download)
    }

    /// One item image of a row (for the row's own icon), on a light or dark menu bar. The network row shows the fused item.
    func previewImage(for id: String, dark: Bool) -> NSImage? {
        if id == StatusItemFusion.networkID {
            guard let down = entryRows.first(where: { $0.id == StatusItemFusion.downloadIndicator }),
                  let up = entryRows.first(where: { $0.id == StatusItemFusion.uploadIndicator }) else { return nil }
            // The row preview is always the fused item, whichever of the two indicators is on.
            let fused = previewFused(upload: PreviewReading.slot(for: up, index: 0), uploadReading: PreviewReading.make(for: up, slot: 0, strings: strings),
                                     download: PreviewReading.slot(for: down, index: 1), downloadReading: PreviewReading.make(for: down, slot: 1, strings: strings))
            return renderer.image(for: MenuBarItemSpec(fused: fused), dark: dark)
        }
        guard let index = entryRows.firstIndex(where: { $0.id == id }) else { return nil }
        let row = entryRows[index]
        let slot = PreviewReading.slot(for: row, index: index)
        let spec = MenuBarItemSpec(slot: slot, reading: PreviewReading.make(for: row, slot: index, strings: strings, usedPercent: diskUsedPercent(forIndicator: row.id)), io: MenuBarStyle.isDiskChart(slot) ? SettingsCatalog.sampleDiskIO : nil, networkName: localization.menuBarNetworkLabel(row.id), levels: SettingsCatalog.sampleLevels(for: row.id))
        return renderer.image(for: spec, dark: dark)
    }

    // MARK: Disks

    var disks: [DiskSetting] { settings?.disks ?? [] }
    var volumes: [SettingsCapabilities.Volume]? { capabilities?.volumes }

    /// The volume ids the disks monitor, with the system volume resolved.
    private var monitoredVolumeIDs: Set<String> {
        let system = capabilities?.systemVolume
        return Set(disks.map { DiskRules.resolvedID(of: $0.id, systemVolume: system) })
    }

    /// How full a volume is, 0 to 1, or nil when the system does not say. Read when the page asks, never on a tick.
    func usedFraction(of volume: SettingsCapabilities.Volume) -> Double? {
        volume.mount.isEmpty ? nil : usage.usedFraction(mount: volume.mount)
    }

    /// The real used percentage, 0 to 100, of the volume that the indicator `id` monitors, or nil when `id` is not a disk or the system does not say.
    func diskUsedPercent(forIndicator id: String) -> Double? {
        guard let slot = SettingsCatalog.diskSlot(of: id),
              let disk = disks.first(where: { $0.slot == slot }) else { return nil }
        let resolved = DiskRules.resolvedID(of: disk.id, systemVolume: capabilities?.systemVolume)
        guard let volume = (volumes ?? []).first(where: { $0.id == resolved }),
              let fraction = usedFraction(of: volume) else { return nil }
        return fraction * 100
    }

    var addDiskState: DiskRules.AddState {
        let free = DiskRules.firstFreeVolume(volumes: volumes ?? [], monitoredIDs: monitoredVolumeIDs) != nil
        return DiskRules.addState(readable: listsReadable, diskCount: disks.count, volumeCount: volumes?.count ?? 0, hasFreeVolume: free)
    }

    func addDisk() {
        guard addDiskState == .enabled,
              let volume = DiskRules.firstFreeVolume(volumes: volumes ?? [], monitoredIDs: monitoredVolumeIDs),
              let slot = DiskRules.freeSlot(used: disks.map(\.slot)) else { return }
        let entry: [String: Any] = ["slot": slot, "id": volume.system ? "" : volume.id, "label": DiskRules.defaultLabel(for: volume)]
        var indicators = rawIndicators
        let indicatorID = SettingsCatalog.diskIndicatorID(slot: slot)
        if !indicators.contains(where: { $0["id"] as? String == indicatorID }) {
            indicators.append(newDiskIndicator(slot: slot))
        }
        apply(SettingsPatch.disksAndIndicators(disks: rawDisks + [entry], indicators: indicators))
    }

    /// The indicator of a new disk: visible, the chart, the default thresholds. Members this window does not
    /// know are copied from the `disk:0` entry, so a newer core keeps its fields.
    private func newDiskIndicator(slot: Int) -> [String: Any] {
        var entry: [String: Any] = [
            "id": SettingsCatalog.diskIndicatorID(slot: slot), "visible": true, "style_windows": "bar", "style_macos": SettingsCatalog.storedStyle(for: "chart", module: "disk") ?? "read_write",
            "warn": 70, "crit": 90, "alert_color": true, "keep_history_hidden": true,
        ]
        let known: Set<String> = ["id", "visible", "style_windows", "style_macos", "warn", "crit", "alert_color", "keep_history_hidden"]
        if let first = rawIndicators.first(where: { $0["id"] as? String == SettingsCatalog.diskIndicatorID(slot: 0) }) {
            for (key, value) in first where !known.contains(key) { entry[key] = value }
        }
        return entry
    }

    func removeDisk(slot: Int) {
        guard DiskRules.canRemove(slot: slot) else { return }
        let id = SettingsCatalog.diskIndicatorID(slot: slot)
        let remainingDisks = rawDisks.filter { ($0["slot"] as? NSNumber)?.intValue != slot }
        let remainingIndicators = rawIndicators.filter { $0["id"] as? String != id }
        apply(SettingsPatch.disksAndIndicators(disks: remainingDisks, indicators: remainingIndicators))
    }

    /// Writes the label of a disk. A label of 1 to 4 characters is sent; anything else is refused with the label rule.
    @discardableResult
    func setDiskLabel(slot: Int, text: String) -> Bool {
        guard DiskRules.checkLabel(text) == .valid else {
            failure = SettingsFailure(message: strings.string("settings.error.label"), field: "disks.label", indicatorID: nil, diskSlot: slot)
            return false
        }
        let label = DiskRules.trimmedLabel(text)
        guard disks.first(where: { $0.slot == slot })?.label != label else { return true }
        return apply(SettingsPatch.disks(rawDisks.map { entry in
            guard (entry["slot"] as? NSNumber)?.intValue == slot else { return entry }
            var copy = entry
            copy["label"] = label
            return copy
        }))
    }

    /// Points a disk at another volume. `volumeID` is the value of the picker: the empty string for the system volume.
    /// A volume another disk already monitors is refused.
    @discardableResult
    func setDiskVolume(slot: Int, volumeID: String) -> Bool {
        let system = capabilities?.systemVolume
        let resolved = DiskRules.resolvedID(of: volumeID, systemVolume: system)
        let others = disks.filter { $0.slot != slot }.map { DiskRules.resolvedID(of: $0.id, systemVolume: system) }
        guard !others.contains(resolved) else {
            failure = SettingsFailure(message: strings.string("settings.error.duplicate"), field: "disks.id", indicatorID: nil, diskSlot: slot)
            return false
        }
        guard disks.first(where: { $0.slot == slot })?.id != volumeID else { return true }
        return apply(SettingsPatch.disks(rawDisks.map { entry in
            guard (entry["slot"] as? NSNumber)?.intValue == slot else { return entry }
            var copy = entry
            copy["id"] = volumeID
            return copy
        }))
    }

    // MARK: Optional

    var latencyEnabled: Bool { settings?.latency?.enabled ?? false }
    var latencyTarget: String { settings?.latency?.target ?? LatencyTargetRule.gateway }

    func setLatencyEnabled(_ enabled: Bool) {
        guard enabled != latencyEnabled else { return }
        apply(SettingsPatch.latencyEnabled(enabled))
    }

    func setLatencyGateway() {
        guard LatencyTargetRule.destination(of: latencyTarget) != .gateway else { return }
        apply(SettingsPatch.latencyTarget(LatencyTargetRule.gateway))
    }

    /// Writes a host typed by the user. A text the check refuses is not sent, and the box shows the message; the core's
    /// own rule is the last word.
    @discardableResult
    func setLatencyHost(_ typed: String) -> LatencyTargetRule.Check {
        let check = LatencyTargetRule.check(typed)
        guard check == .ok else { return check }
        let host = typed.trimmingCharacters(in: .whitespacesAndNewlines)
        if host == latencyTarget { return .ok }
        return apply(SettingsPatch.latencyTarget(host)) ? .ok : .invalid
    }

    /// The reason the frame rate is unavailable, as a code. macOS has no frame-rate source, so a document that says nothing
    /// is read as `unsupported_os`.
    var fpsReasonCode: UInt8 {
        if let fps = capabilities?.fps, !fps.available, let code = fps.reasonCode { return code }
        return UnavailableReason.unsupportedOS.rawValue
    }

    var fpsAvailable: Bool { capabilities?.fps.available ?? false }

    /// Writes the frame-rate switch. The switch is disabled unless the system has a frame-rate source, which macOS does not
    /// have, so nothing is sent on this platform today.
    func setFPSEnabled(_ enabled: Bool) {
        guard fpsAvailable, enabled != (settings?.fps?.enabled ?? false) else { return }
        apply(SettingsPatch.fpsEnabled(enabled))
    }
}
