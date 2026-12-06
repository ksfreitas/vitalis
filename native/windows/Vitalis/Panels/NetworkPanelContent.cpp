#include "NetworkPanelContent.h"

#include "Platform/PanelDetailViews.h"
#include "StringIds.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// Layout in DIPs of the day totals card. The text inside the card starts at 24 and ends at 316.
constexpr float kTextLeft = 2.0f * panel::kPad;
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;
constexpr float kCardPadBottom = 10.0f;  // the same bottom padding as the numbers card

// The network chart shows KiB/s and the history carries bytes per second.
constexpr float kBytesPerKiB = 1024.0f;

// The string id of a connection key of ConnectionKey: the word of the connection type.
unsigned ConnectionWordId(const std::string& key)
{
    if (key == "net.connection.wifi") {
        return strings::IDS_NET_CONNECTION_WIFI;
    }
    if (key == "net.connection.ethernet") {
        return strings::IDS_NET_CONNECTION_ETHERNET;
    }
    if (key == "net.connection.cellular") {
        return strings::IDS_NET_CONNECTION_CELLULAR;
    }
    if (key == "net.connection.other") {
        return strings::IDS_NET_CONNECTION_OTHER;
    }
    return strings::IDS_PANEL_NET_CONNECTION_UNKNOWN;
}

// The panel data with the connection and the connected flag turned into words. The core sends the connection as a
// code and the flag as a boolean; the latency number is dropped when the data has no latency line.
PanelData NetworkView(const PanelData& raw)
{
    PanelData view = raw;
    bool hasConnection = false;
    std::string connection;
    std::optional<bool> connected;
    for (const PanelText& entry : raw.subtitle) {
        if (entry.key == "connection") {
            hasConnection = true;
            connection = entry.code;
        } else if (entry.key == "connected") {
            connected = entry.flag;
        }
    }

    view.subtitle.clear();
    if (hasConnection) {
        view.subtitle.push_back(
            PanelText{"connection", ToUtf8(panel::Text(ConnectionWordId(ConnectionKey(connection))))});
    }
    if (connected) {
        view.subtitle.push_back(PanelText{
            "connected", ToUtf8(panel::Text(*connected ? strings::IDS_NET_CONNECTION_CONNECTED
                                                       : strings::IDS_PANEL_NET_DISCONNECTED))});
    }

    if (!HasLatencyLine(raw)) {
        view.numbers.erase(std::remove_if(view.numbers.begin(), view.numbers.end(),
                                          [](const PanelText& entry) { return entry.key == "latency"; }),
                           view.numbers.end());
    }
    return view;
}

// The layout of the network panel: the chart mirrors the received and the sent rate, the numbers are the rates and
// the latency, and the panel has no process list.
ModulePanelSpec MakeNetworkSpec()
{
    ModulePanelSpec spec;
    spec.module = "net";
    spec.titleId = strings::IDS_MODULE_NET_NAME;
    spec.chart.kind = ChartKind::MirroredBars;
    spec.chart.unit = AxisUnit::Other;
    spec.chart.unitSuffix = L" KiB/s";
    spec.chart.decimals = 0;
    // Received is the download ("down") and sent is the upload ("up") of the numbers card.
    const unsigned names[] = {strings::IDS_PANEL_NET_SERIES_RECEIVED, strings::IDS_PANEL_NET_SERIES_SENT};
    const char* const liveKeys[] = {"down", "up"};
    const std::vector<MirroredSeries> series = NetworkChartSeries();
    for (std::size_t i = 0; i < series.size() && i < 2; ++i) {
        spec.chart.series.push_back(panel::ChartSeriesSpec{series[i].key, names[i], series[i].colorSlot, liveKeys[i]});
    }
    spec.numbers = {
        {"down", strings::IDS_MODULE_NET_DOWN_NAME},
        {"up", strings::IDS_MODULE_NET_UP_NAME},
        {"latency", strings::IDS_PANEL_NET_NUMBER_LATENCY},
    };
    spec.hasProcesses = false;
    return spec;
}

}  // namespace

NetworkPanelContent::NetworkPanelContent()
    : ModulePanelContent(MakeNetworkSpec())
{
}

void NetworkPanelContent::Update(const PanelData& data)
{
    totals_ = DayTotalsOf(data);
    ModulePanelContent::Update(NetworkView(data));
}

void NetworkPanelContent::SetHistory(const HistoryResult& result)
{
    HistoryResult scaled = result;
    ScaleHistory(scaled, 1.0f / kBytesPerKiB);
    ModulePanelContent::SetHistory(scaled);
}

float NetworkPanelContent::ExtraCardHeight() const
{
    if (!totals_) {
        return 0.0f;
    }
    // Top padding, the section title, a gap, the two totals and the bottom padding.
    return panel::kPad + panel::kTitleHeight + panel::kGap + 2.0f * panel::kNumberRowPitch + kCardPadBottom;
}

void NetworkPanelContent::DrawExtraCard(ID2D1RenderTarget* rt, IDWriteFactory* dwrite,
                                        const panel::TextStyles& styles, const tokens::ThemeColors& theme,
                                        const D2D1_RECT_F& card)
{
    if (!totals_) {
        return;
    }
    panel::DrawSectionTitle(rt, dwrite, styles, theme, panel::Text(strings::IDS_PANEL_NET_TODAY), kTextLeft,
                            card.top + panel::kPad);
    const std::vector<panel::NumberRow> rows = {
        panel::NumberRow{panel::Text(strings::IDS_PANEL_NET_SERIES_RECEIVED), panel::Utf16(totals_->received)},
        panel::NumberRow{panel::Text(strings::IDS_PANEL_NET_SERIES_SENT), panel::Utf16(totals_->sent)},
    };
    panel::DrawNumbersGrid(rt, dwrite, styles, theme, rows, kTextLeft, kTextRight,
                           card.top + panel::kPad + panel::kTitleHeight + panel::kGap);
}

void NetworkPanelContent::AppendAccessibleCards(PanelA11yBuilder& builder, const A11yRect& extraCard, float) const
{
    if (!totals_) {
        return;
    }
    // The day totals, with the day in front of each label, e.g. "Today, Received: 1.2 GB".
    const std::wstring today = panel::Text(strings::IDS_PANEL_NET_TODAY);
    const float rowsTop = extraCard.top + panel::kPad + panel::kTitleHeight + panel::kGap;
    builder.AddText(today + L", " + panel::Text(strings::IDS_PANEL_NET_SERIES_RECEIVED), panel::Utf16(totals_->received),
                    L"", A11yRect{kTextLeft, rowsTop, kTextRight, rowsTop + panel::kReadoutHeight});
    builder.AddText(today + L", " + panel::Text(strings::IDS_PANEL_NET_SERIES_SENT), panel::Utf16(totals_->sent), L"",
                    A11yRect{kTextLeft, rowsTop + panel::kNumberRowPitch, kTextRight,
                             rowsTop + panel::kNumberRowPitch + panel::kReadoutHeight});
}

}  // namespace vitalis
