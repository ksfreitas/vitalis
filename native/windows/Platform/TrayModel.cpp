#include "TrayModel.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vitalis {
namespace {

// The fixed identity of every indicator slot. The GUIDs were generated once with [guid]::NewGuid()
// and are hardcoded here. Never change an entry: Windows keeps the placement and the pins of a tray
// icon by its GUID, so a changed GUID orphans the icon of every user. A new indicator gets a new GUID.
constexpr TrayGuidEntry kTrayGuids[] = {
    {"cpu", {0xd975f777, 0xa59e, 0x4658, {0x9f, 0xa4, 0xe6, 0x22, 0xc3, 0xdb, 0x25, 0x9b}}},
    {"gpu", {0x6076545c, 0x7f21, 0x4a8a, {0xb6, 0xd8, 0x8d, 0x66, 0xf9, 0x58, 0xe1, 0x5b}}},
    {"gtp", {0xf8396129, 0x8f69, 0x4370, {0xba, 0x0c, 0xe8, 0x79, 0xe8, 0x2a, 0x55, 0x92}}},
    {"vram", {0x966c42e5, 0x7d66, 0x4762, {0x83, 0x92, 0xe7, 0x49, 0x63, 0xf6, 0x18, 0xda}}},
    {"mem", {0x397b0366, 0x44af, 0x4b82, {0xa1, 0xe7, 0x3b, 0x76, 0x2e, 0x7b, 0x5e, 0xa6}}},
    {"disk:0", {0x1eff1a43, 0x44b1, 0x4703, {0x96, 0x99, 0xee, 0x65, 0xbd, 0x19, 0xc1, 0xa4}}},
    {"disk:1", {0xb41ab66d, 0x6a98, 0x4f49, {0x93, 0xf6, 0x1c, 0x96, 0xdf, 0xbb, 0x55, 0x20}}},
    {"disk:2", {0x0cccb234, 0xcbcd, 0x418e, {0xb9, 0x97, 0x5c, 0xed, 0xd1, 0xe3, 0x8e, 0xec}}},
    {"disk:3", {0x91b3e929, 0x7e6d, 0x4847, {0xb6, 0xe0, 0x6f, 0x5a, 0x82, 0xfc, 0x07, 0x5b}}},
    {"disk:4", {0x7b66f11c, 0x402f, 0x45fc, {0xac, 0x75, 0x2b, 0xd8, 0x4a, 0xd5, 0x21, 0x9a}}},
    {"disk:5", {0x644cb31c, 0x26dc, 0x4049, {0xad, 0x4f, 0xe5, 0x31, 0x1c, 0xd7, 0x76, 0x15}}},
    {"disk:6", {0x167081ad, 0x6995, 0x47a6, {0x9a, 0xf2, 0xb3, 0x5d, 0xd1, 0x2b, 0x4b, 0x5c}}},
    {"disk:7", {0xf6517807, 0x430f, 0x4ed9, {0xa1, 0x9a, 0x37, 0x5e, 0x6d, 0x6c, 0xd6, 0x03}}},
    {"net.down", {0xfe9de27f, 0x7a8d, 0x4422, {0xb1, 0xea, 0x2b, 0x36, 0x7d, 0x46, 0x8d, 0x43}}},
    {"net.up", {0xe66f866d, 0xfe30, 0x4c87, {0x8f, 0x48, 0x3c, 0xd9, 0x04, 0xa3, 0x9b, 0x96}}},
    {"tmp", {0x1ee4066e, 0x51b6, 0x4dd6, {0xb4, 0xa1, 0xb9, 0xf5, 0xa7, 0x5b, 0xa4, 0x1a}}},
    {"bat", {0x4d80e56d, 0xf008, 0x4921, {0xa1, 0xff, 0xd7, 0xe3, 0xc7, 0x54, 0x1a, 0x05}}},
    {"GPU0", {0x9e57c6ac, 0xfd8c, 0x4bd7, {0xb9, 0x7a, 0xa8, 0x75, 0xc8, 0x12, 0xac, 0x96}}},
    {"GPU1", {0x39796e84, 0x8d4e, 0x44a6, {0xb0, 0x62, 0xec, 0x0e, 0xe6, 0x49, 0x31, 0x28}}},
    {"GPU2", {0xd39f7ed1, 0x6021, 0x4a14, {0xa8, 0xc8, 0x1c, 0x6a, 0x58, 0x27, 0x6f, 0xb0}}},
    {"GPU3", {0x6f7a836a, 0x8727, 0x4430, {0x80, 0x5f, 0x30, 0x76, 0x70, 0x8d, 0x2d, 0x31}}},
};

// Tooltip format used when the string table has none (the en-US default).
constexpr wchar_t kFallbackTooltipFormat[] = L"{0}: {1} - {2}";

bool SameGuid(const GUID& a, const GUID& b)
{
    return std::memcmp(&a, &b, sizeof(GUID)) == 0;
}

// UTF-8 to UTF-16. Empty for empty input or invalid UTF-8.
std::wstring Widen(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), length, out.data(), size);
    return out;
}

// The text of a NUL-terminated field of at most max bytes.
std::string_view Field(const char* text, std::size_t max)
{
    std::size_t length = 0;
    while (length < max && text[length] != '\0') {
        ++length;
    }
    return std::string_view(text, length);
}

// Keeps a tooltip within the shell limit.
std::wstring Truncate(std::wstring text)
{
    if (text.size() > kMaxTooltipChars) {
        text.resize(kMaxTooltipChars);
    }
    return text;
}

// Copies a tooltip into szTip, truncated and NUL-terminated.
void CopyTip(NOTIFYICONDATAW& data, const std::wstring& tip)
{
    const std::size_t count = std::min(tip.size(), std::size(data.szTip) - 1);
    std::copy_n(tip.data(), count, data.szTip);
    data.szTip[count] = L'\0';
}

// The module of a slot: its module code, or else the prefix of the indicator id ("disk" for "disk:0").
std::string ModuleOf(const LayoutSlot& slot)
{
    if (!slot.module.empty()) {
        return slot.module;
    }
    return slot.indicator.substr(0, slot.indicator.find_first_of(".:"));
}

// Name key of the tooltip. The network indicators have their own names (Download and Upload).
std::string NameKey(const LayoutSlot& slot)
{
    if (slot.indicator == "net.down") {
        return "module.net.down.name";
    }
    if (slot.indicator == "net.up") {
        return "module.net.up.name";
    }
    return "module." + ModuleOf(slot) + ".name";
}

// Key of the state word. Unknown codes read as unavailable.
std::string StateKey(std::uint8_t state)
{
    switch (state) {
    case 0:
        return "state.normal";
    case 1:
        return "state.warning";
    case 2:
        return "state.critical";
    case 4:
        return "state.no_thresholds";
    default:
        return "state.unavailable";
    }
}

// Replaces the placeholders {0}, {1} and {2} of format with the name, the value and the state word.
std::wstring FillTooltip(const std::wstring& format, const std::wstring& name, const std::wstring& value,
                         const std::wstring& state)
{
    const std::wstring* values[3] = {&name, &value, &state};
    std::wstring out;
    out.reserve(format.size() + name.size() + value.size() + state.size());
    for (std::size_t i = 0; i < format.size();) {
        const bool holder = format[i] == L'{' && i + 2 < format.size() && format[i + 2] == L'}' &&
                            format[i + 1] >= L'0' && format[i + 1] <= L'2';
        if (holder) {
            out += *values[format[i + 1] - L'0'];
            i += 3;
        } else {
            out += format[i];
            ++i;
        }
    }
    return out;
}

TrayIconSpec::Style StyleOf(std::string_view style)
{
    if (style == "bar") {
        return TrayIconSpec::Style::Bar;
    }
    if (style == "columns") {
        return TrayIconSpec::Style::Columns;
    }
    return TrayIconSpec::Style::Number;
}

// A value from the core in 0..1; NaN and infinities read as 0.
float UnitInterval(float value)
{
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return std::clamp(value, 0.0f, 1.0f);
}

// What changes the pixels of a bar or a column, in pixels, so an icon with the same data is reused.
// The number style needs none: its text decides the pixels.
std::uint64_t DataHash(const TrayIconSpec& spec, std::uint32_t sizePx)
{
    const float edge = static_cast<float>(sizePx);
    if (spec.style == TrayIconSpec::Style::Bar) {
        return static_cast<std::uint64_t>(std::lround(spec.level * edge));
    }
    if (spec.style == TrayIconSpec::Style::Columns) {
        std::uint64_t hash = 14695981039346656037ULL;  // FNV-1a offset basis
        for (const float column : spec.columns) {
            hash ^= static_cast<std::uint64_t>(std::lround(column * edge));
            hash *= 1099511628211ULL;  // FNV-1a prime
        }
        return hash;
    }
    return 0;
}

// The icon key and the render spec of one reading in one slot.
struct Rendering {
    IconKey key;
    TrayIconSpec spec;
};

// The direction of a network indicator, from its indicator id. The label text never decides it.
NetArrow ArrowOf(std::string_view indicator)
{
    if (indicator == "net.down") {
        return NetArrow::Down;
    }
    if (indicator == "net.up") {
        return NetArrow::Up;
    }
    return NetArrow::None;
}

// U+2014 in UTF-8: the unavailable dash of a network value, which takes no unit letter.
constexpr std::string_view kDashUtf8 = "\xE2\x80\x94";

Rendering BuildRendering(const LayoutSlot& slot, const VtReading& reading, std::uint32_t sizePx, bool lightTaskbar,
                         bool crisp)
{
    // The label is the slot's label ("DN" or "UP" for the network). A network value gets its binary unit letter
    // glued to it ("25K"); the unavailable dash keeps no letter. The text is part of the key, so the key follows
    // the final text.
    // The digits inside the icon are never grouped with a thousands separator (owner decision, 2026-12-06): an icon
    // has room for four characters at most. The core's tray_text is used as it comes; only the tooltip is grouped.
    const NetArrow arrow = ArrowOf(slot.indicator);
    std::string text(Field(reading.tray_text, sizeof(reading.tray_text)));
    if (arrow != NetArrow::None) {
        if (reading.state == 3) {
            text = std::string(kDashUtf8);
        } else if (reading.unit_letter != 0) {
            text.push_back(static_cast<char>(reading.unit_letter));
        }
    }

    Rendering rendering;
    TrayIconSpec& spec = rendering.spec;
    spec.label = Widen(slot.label);
    spec.text = Widen(text);
    spec.state = reading.state;
    spec.style = StyleOf(slot.style);
    spec.arrow = arrow;
    spec.level = UnitInterval(reading.level);
    for (std::size_t i = 0; i < 5; ++i) {
        spec.columns[i] = UnitInterval(reading.columns[i]);
    }
    spec.lightTaskbar = lightTaskbar;
    spec.alertColor = slot.alertColor;
    spec.crisp = crisp;
    spec.sizePx = sizePx;

    IconKey& key = rendering.key;
    key.indicator = TrayGuidKey(slot.indicator, slot.gpuSlot) + "|" + slot.label;
    key.text = text;
    key.state = reading.state;
    key.style = static_cast<std::uint8_t>(spec.style);
    key.sizePx = sizePx;
    key.lightTheme = lightTaskbar;
    key.alertColor = slot.alertColor;
    key.crisp = crisp;
    key.dataHash = DataHash(spec, sizePx);
    return rendering;
}

// True when the attributes that shape the icon are equal. The slot number is an index: when an
// earlier indicator is removed, the others keep their icon and get a new number.
bool SameAttributes(const LayoutSlot& a, const LayoutSlot& b)
{
    return a.indicator == b.indicator && a.label == b.label && a.style == b.style && a.module == b.module &&
           a.gpuSlot == b.gpuSlot && a.alertColor == b.alertColor;
}

}  // namespace

// ---- Identity table

std::span<const TrayGuidEntry> TrayGuidTable()
{
    return kTrayGuids;
}

std::string TrayGuidKey(std::string_view indicator, std::optional<uint8_t> gpuSlot)
{
    if (indicator == "gpu" && gpuSlot.has_value()) {
        return "GPU" + std::to_string(static_cast<int>(*gpuSlot));
    }
    return std::string(indicator);
}

std::optional<GUID> TrayGuidFor(std::string_view indicator, std::optional<uint8_t> gpuSlot)
{
    const std::string key = TrayGuidKey(indicator, gpuSlot);
    for (const TrayGuidEntry& entry : kTrayGuids) {
        if (entry.key == key) {
            return entry.guid;
        }
    }
    return std::nullopt;
}

std::wstring FormatGuid(const GUID& guid)
{
    wchar_t text[64] = {};
    StringFromGUID2(guid, text, static_cast<int>(std::size(text)));
    return text;
}

// ---- Layout diff

TrayIdentityDiff DiffTrayIdentities(const std::vector<GUID>& previous, const std::vector<GUID>& next)
{
    const auto contains = [](const std::vector<GUID>& list, const GUID& id) {
        return std::any_of(list.begin(), list.end(), [&id](const GUID& other) { return SameGuid(other, id); });
    };

    TrayIdentityDiff diff;
    for (std::size_t i = 0; i < previous.size(); ++i) {
        if (!contains(next, previous[i])) {
            diff.removed.push_back(i);
        }
    }

    const bool added = std::any_of(next.begin(), next.end(), [&](const GUID& id) { return !contains(previous, id); });

    // The identities that stay, in the order of each sequence.
    std::vector<GUID> stayingPrevious;
    std::vector<GUID> stayingNext;
    for (const GUID& id : previous) {
        if (contains(next, id)) {
            stayingPrevious.push_back(id);
        }
    }
    for (const GUID& id : next) {
        if (contains(previous, id)) {
            stayingNext.push_back(id);
        }
    }
    bool reordered = stayingPrevious.size() != stayingNext.size();
    for (std::size_t i = 0; !reordered && i < stayingPrevious.size(); ++i) {
        reordered = !SameGuid(stayingPrevious[i], stayingNext[i]);
    }

    diff.readdAll = added || reordered;
    return diff;
}

// ---- Shell calls

UINT TrayAddFlags(bool hasIcon)
{
    UINT flags = NIF_MESSAGE | NIF_GUID | NIF_TIP | NIF_SHOWTIP;
    if (hasIcon) {
        flags |= NIF_ICON;
    }
    return flags;
}

UINT TrayModifyFlags(bool hasIcon, bool hasTip)
{
    UINT flags = NIF_GUID | NIF_SHOWTIP;
    if (hasIcon) {
        flags |= NIF_ICON;
    }
    if (hasTip) {
        flags |= NIF_TIP;
    }
    return flags;
}

bool ShellTrayApi::Add(const GUID& id, HWND window, UINT callbackMessage, HICON icon, const std::wstring& tip)
{
    window_ = window;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window;
    data.uFlags = TrayAddFlags(icon != nullptr);
    data.uCallbackMessage = callbackMessage;
    data.guidItem = id;
    if (icon != nullptr) {
        data.hIcon = icon;
    }
    CopyTip(data, tip);
    if (Shell_NotifyIconW(NIM_ADD, &data) != FALSE) {
        return true;
    }
    // A refused add can mean that the identity already exists (a previous run, or a retry): take it over.
    return Shell_NotifyIconW(NIM_MODIFY, &data) != FALSE;
}

bool ShellTrayApi::Modify(const GUID& id, std::optional<HICON> icon, std::optional<std::wstring> tip)
{
    const bool hasIcon = icon.has_value() && *icon != nullptr;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    data.uFlags = TrayModifyFlags(hasIcon, tip.has_value());
    data.guidItem = id;
    if (hasIcon) {
        data.hIcon = *icon;
    }
    if (tip.has_value()) {
        CopyTip(data, *tip);
    }
    return Shell_NotifyIconW(NIM_MODIFY, &data) != FALSE;
}

void ShellTrayApi::Delete(const GUID& id)
{
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    data.uFlags = NIF_GUID;
    data.guidItem = id;
    Shell_NotifyIconW(NIM_DELETE, &data);
}

bool ShellTrayApi::SetVersion(const GUID& id)
{
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = window_;
    data.uFlags = NIF_GUID;
    data.guidItem = id;
    data.uVersion = NOTIFYICON_VERSION_4;
    return Shell_NotifyIconW(NIM_SETVERSION, &data) != FALSE;
}

bool ShellTrayApi::GetRect(const GUID& id, RECT& rect)
{
    NOTIFYICONIDENTIFIER identifier{};
    identifier.cbSize = sizeof(identifier);
    identifier.hWnd = window_;
    identifier.guidItem = id;
    return SUCCEEDED(Shell_NotifyIconGetRect(&identifier, &rect));
}

// ---- Model

TrayModel::TrayModel(Seams seams, HWND window, UINT callbackMessage)
    : seams_(seams), window_(window), callbackMessage_(callbackMessage)
{
}

void TrayModel::ReadSources()
{
    lightTaskbar_ = seams_.theme.LightTaskbar();
    iconSizePx_ = std::clamp(seams_.metrics.IconSizePx(), TrayRenderer::kMinSizePx, TrayRenderer::kMaxSizePx);
    sourcesRead_ = true;
}

void TrayModel::ApplyLayout(const Layout& layout)
{
    if (!sourcesRead_) {
        ReadSources();
    }

    // The entries of the new layout. Indicators without an identity and repeated identities are skipped.
    std::vector<Entry> next;
    for (const LayoutSlot& slot : layout.slots) {
        const std::optional<GUID> guid = TrayGuidFor(slot.indicator, slot.gpuSlot);
        if (!guid) {
            continue;
        }
        const bool repeated = std::any_of(next.begin(), next.end(), [&guid](const Entry& entry) {
            return SameGuid(entry.guid, *guid);
        });
        if (repeated) {
            continue;
        }
        Entry entry;
        entry.slot = slot;
        entry.guid = *guid;
        next.push_back(std::move(entry));
    }

    // An identity that stays keeps its shell state and its last reading. A changed attribute needs a redraw.
    for (Entry& entry : next) {
        const auto old = std::find_if(entries_.begin(), entries_.end(),
                                      [&entry](const Entry& candidate) { return SameGuid(candidate.guid, entry.guid); });
        if (old == entries_.end()) {
            continue;
        }
        entry.shown = old->shown;
        entry.pendingDraw = old->pendingDraw || !SameAttributes(old->slot, entry.slot);
        entry.last = old->last;
    }

    std::vector<GUID> previousIds;
    previousIds.reserve(entries_.size());
    for (const Entry& entry : entries_) {
        previousIds.push_back(entry.guid);
    }
    std::vector<GUID> nextIds;
    nextIds.reserve(next.size());
    for (const Entry& entry : next) {
        nextIds.push_back(entry.guid);
    }
    const TrayIdentityDiff diff = DiffTrayIdentities(previousIds, nextIds);

    if (diff.readdAll) {
        // Windows orders the icons by insertion, so the whole set goes and comes back in layout order.
        for (const Entry& entry : entries_) {
            seams_.api.Delete(entry.guid);
        }
        entries_ = std::move(next);
        for (Entry& entry : entries_) {
            AddEntry(entry);
        }
    } else {
        for (const std::size_t index : diff.removed) {
            seams_.api.Delete(entries_[index].guid);
        }
        entries_ = std::move(next);
        for (Entry& entry : entries_) {
            if (entry.pendingDraw && entry.shown && entry.last) {
                Redraw(entry);
                entry.pendingDraw = false;
            }
        }
    }
    revision_ = layout.revision;
}

void TrayModel::ApplyFrame(std::span<const VtReading> readings)
{
    // Stores the latest reading of each slot. Readings for slots outside the layout are ignored.
    std::vector<bool> changed(entries_.size(), false);
    for (const VtReading& reading : readings) {
        for (std::size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].slot.slot == reading.slot) {
                entries_[i].last = reading;
                changed[i] = reading.changed != 0;
                break;
            }
        }
    }

    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry& entry = entries_[i];
        if (!entry.shown) {
            // The shell refused the add earlier, so it is tried again. The icon is drawn on the next frame.
            AddEntry(entry);
            continue;
        }
        if ((changed[i] || entry.pendingDraw) && entry.last) {
            Redraw(entry);
            entry.pendingDraw = false;
        }
    }
}

void TrayModel::AddEntry(Entry& entry)
{
    HICON icon = nullptr;
    std::wstring tip;
    if (entry.last) {
        const Rendering rendering = BuildRendering(entry.slot, *entry.last, iconSizePx_, lightTaskbar_, crispIcon_);
        icon = seams_.icons.Icon(rendering.key, rendering.spec);
        tip = TooltipFor(entry, *entry.last);
    }
    entry.shown = seams_.api.Add(entry.guid, window_, callbackMessage_, icon, tip);
    if (entry.shown) {
        seams_.api.SetVersion(entry.guid);
    }
    // Every icon added again is modified on the next frame, as Explorer may have lost its copy.
    entry.pendingDraw = true;
}

void TrayModel::Redraw(Entry& entry)
{
    if (!entry.last) {
        return;
    }
    const Rendering rendering = BuildRendering(entry.slot, *entry.last, iconSizePx_, lightTaskbar_, crispIcon_);
    const HICON icon = seams_.icons.Icon(rendering.key, rendering.spec);
    std::optional<HICON> iconPart;
    if (icon != nullptr) {
        iconPart = icon;
    }
    seams_.api.Modify(entry.guid, iconPart, TooltipFor(entry, *entry.last));
}

std::wstring TrayModel::TooltipFor(const Entry& entry, const VtReading& reading) const
{
    std::wstring format = seams_.text.Text("tooltip.format");
    if (format.empty()) {
        format = kFallbackTooltipFormat;
    }
    const std::wstring name = seams_.text.Text(NameKey(entry.slot));
    const std::wstring value = Widen(Field(reading.long_text, sizeof(reading.long_text)));
    const std::wstring state = seams_.text.Text(StateKey(reading.state));
    return Truncate(FillTooltip(format, name, value, state));
}

void TrayModel::ReAddAll()
{
    for (Entry& entry : entries_) {
        AddEntry(entry);
    }
}

void TrayModel::ClearCacheAndRedraw()
{
    seams_.icons.Clear();
    ReadSources();
    for (Entry& entry : entries_) {
        if (entry.shown && entry.last) {
            Redraw(entry);
            entry.pendingDraw = false;
        } else {
            entry.pendingDraw = true;
        }
    }
}

void TrayModel::SetCrispIcon(bool crisp)
{
    if (crisp == crispIcon_) {
        return;
    }
    crispIcon_ = crisp;
    // The cache key holds the crisp flag, so the redraw renders the icons again in the new mode.
    for (Entry& entry : entries_) {
        if (entry.shown && entry.last) {
            Redraw(entry);
            entry.pendingDraw = false;
        }
    }
}

void TrayModel::RemoveAll()
{
    for (const Entry& entry : entries_) {
        if (entry.shown) {
            seams_.api.Delete(entry.guid);
        }
    }
    entries_.clear();
}

std::optional<std::uint32_t> TrayModel::LayoutRevision() const
{
    return revision_;
}

bool TrayModel::PointInIndicator(POINT point)
{
    for (const Entry& entry : entries_) {
        if (!entry.shown) {
            continue;
        }
        RECT rect{};
        if (seams_.api.GetRect(entry.guid, rect) && !IsRectEmpty(&rect) && PtInRect(&rect, point)) {
            return true;
        }
    }
    return false;
}

std::optional<TrayHit> TrayModel::FindSlot(POINT anchor)
{
    std::optional<TrayHit> nearest;
    long long nearestDistance = std::numeric_limits<long long>::max();
    for (const Entry& entry : entries_) {
        if (!entry.shown) {
            continue;
        }
        RECT rect{};
        if (!seams_.api.GetRect(entry.guid, rect) || IsRectEmpty(&rect)) {
            continue;
        }
        if (PtInRect(&rect, anchor)) {
            return TrayHit{entry.slot.slot, rect};
        }
        const long long dx = static_cast<long long>(rect.left + rect.right) / 2 - anchor.x;
        const long long dy = static_cast<long long>(rect.top + rect.bottom) / 2 - anchor.y;
        const long long distance = dx * dx + dy * dy;
        if (distance < nearestDistance) {
            nearestDistance = distance;
            nearest = TrayHit{entry.slot.slot, rect};
        }
    }
    return nearest;
}

}  // namespace vitalis
