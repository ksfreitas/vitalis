#include "NetworkPanelContent.h"

#include "PanelGeometry.h"
#include "PanelWording.h"
#include "Platform/PanelDetailViews.h"
#include "StringIds.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {
namespace {

// Layout in DIPs of the day totals card and the process card. The text inside the cards starts at 24 and ends at 316.
constexpr float kTextLeft = 2.0f * panel::kPad;
constexpr float kTextRight = panel::kWidth - 2.0f * panel::kPad;
constexpr float kCardPadBottom = 10.0f;  // the same bottom padding as the numbers card

// The columns of the process card: the name, then the rate received and the rate sent, each right aligned in a column of
// kRateWidth. The rates are caption-size mono, and the column fits the longest rate the core formats, "1.023,9 MiB/s".
constexpr float kRateWidth = 88.0f;
constexpr float kColumnGap = 8.0f;
constexpr float kSentLeft = kTextRight - kRateWidth;
constexpr float kReceivedRight = kSentLeft - kColumnGap;
constexpr float kReceivedLeft = kReceivedRight - kRateWidth;
constexpr float kNameRight = kReceivedLeft - kColumnGap;

// The colours of the two rate columns: received is the download series (series-a) and sent the upload series (series-b), as the
// chart mirrors them.
constexpr int kReceivedSlot = 0;
constexpr int kSentSlot = 1;
// The height of a process name: the body line height (as the process rows of the other panels).
constexpr float kNameLineHeight = 18.0f;

// The network chart shows KiB/s in binary mode: the history of the core carries bytes per second and is scaled to KiB/s
// (ChartHistory). In bit mode the chart keeps the bytes per second.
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

// The string id of a Wi-Fi standard key of WifiStandardKey, or 0 for an empty key.
unsigned WifiStandardWordId(const std::string& key)
{
    if (key == "panel.net.wifi.standard.legacy") {
        return strings::IDS_PANEL_NET_WIFI_STANDARD_LEGACY;
    }
    if (key == "panel.net.wifi.standard.wifi4") {
        return strings::IDS_PANEL_NET_WIFI_STANDARD_WIFI4;
    }
    if (key == "panel.net.wifi.standard.wifi5") {
        return strings::IDS_PANEL_NET_WIFI_STANDARD_WIFI5;
    }
    if (key == "panel.net.wifi.standard.wifi6") {
        return strings::IDS_PANEL_NET_WIFI_STANDARD_WIFI6;
    }
    if (key == "panel.net.wifi.standard.wifi6e") {
        return strings::IDS_PANEL_NET_WIFI_STANDARD_WIFI6E;
    }
    if (key == "panel.net.wifi.standard.wifi7") {
        return strings::IDS_PANEL_NET_WIFI_STANDARD_WIFI7;
    }
    return 0;
}

// The string id of a Wi-Fi band key of WifiBandKey, or 0 for an empty key.
unsigned WifiBandWordId(const std::string& key)
{
    if (key == "panel.net.wifi.band.ghz_2_4") {
        return strings::IDS_PANEL_NET_WIFI_BAND_GHZ_2_4;
    }
    if (key == "panel.net.wifi.band.ghz_5") {
        return strings::IDS_PANEL_NET_WIFI_BAND_GHZ_5;
    }
    if (key == "panel.net.wifi.band.ghz_6") {
        return strings::IDS_PANEL_NET_WIFI_BAND_GHZ_6;
    }
    return 0;
}

// The words of the link row, from the string table. A part that the link does not have, or a code the table does not know,
// gives an empty word, which the row text leaves out.
LinkWords LinkWordsOf(const PanelLink& link)
{
    LinkWords words;
    const unsigned standardId = WifiStandardWordId(WifiStandardKey(link.standard));
    const unsigned bandId = WifiBandWordId(WifiBandKey(link.band));
    words.standard = standardId == 0 ? std::wstring() : panel::Text(standardId);
    words.band = bandId == 0 ? std::wstring() : panel::Text(bandId);
    words.channelFormat = panel::Text(strings::IDS_PANEL_NET_WIFI_CHANNEL);
    return words;
}

// The string id of the label of a numbers key of the network card, or 0 for a key the card does not show.
unsigned NetworkNumberLabelId(const std::string& key)
{
    if (key == "down") {
        return strings::IDS_MODULE_NET_DOWN_NAME;
    }
    if (key == "up") {
        return strings::IDS_MODULE_NET_UP_NAME;
    }
    if (key == "latency") {
        return strings::IDS_PANEL_NET_NUMBER_LATENCY;
    }
    if (key == "link_speed") {
        return strings::IDS_PANEL_NUMBER_LINK_SPEED;
    }
    if (key == "link_wifi") {
        return strings::IDS_PANEL_NUMBER_LINK_WIFI;
    }
    return 0;
}

// The panel data with the connection and the connected flag turned into words. The core sends the connection as a
// code and the flag as a boolean; the latency number is dropped when the data has no latency line. The hero is the total
// when the core sends it (NetworkHeroText).
PanelData NetworkView(const PanelData& raw)
{
    PanelData view = raw;
    view.hero.text = NetworkHeroText(raw);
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
    // The link row: the speed of an ethernet link, or the Wi-Fi standard, band and channel. It is a number of the numbers card,
    // so it is added only when the core sent a link with a part to show (LinkRowKey gives the key of its spec entry).
    if (raw.link) {
        const std::string key = LinkRowKey(*raw.link);
        if (!key.empty()) {
            view.numbers.push_back(PanelText{key, LinkRowText(*raw.link, LinkWordsOf(*raw.link))});
        }
    }
    return view;
}

// The layout of the network panel: the chart mirrors the received and the sent rate, the numbers are the rates and
// the latency, the link, and the process card (its rows are NetworkPanelContent's own) is drawn when the core sends the list.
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
    // The card's rows are the keys of the Platform list; the total is the hero, so it is not a row.
    for (const std::string& key : NetworkNumberKeys()) {
        spec.numbers.push_back(NumberSpec{key, NetworkNumberLabelId(key)});
    }
    spec.hasProcesses = true;  // the card exists; HasProcessCard decides whether it is shown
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
    processCard_ = ShowNetProcessCard(data, processListPossible_);
    processLines_ = NetProcessLines(data, ProcessRowCount());
    // The unit of the chart follows the core's rate texts. On a change the chart takes the stored history again, in the new unit.
    const bool bits = NetworkRatesAreBits(data);
    if (bits != bitUnit_) {
        bitUnit_ = bits;
        HistoryChart().SetRateUnit(bits ? ChartRateUnit::Bits : ChartRateUnit::Binary);
        if (history_) {
            ModulePanelContent::SetHistory(ChartHistory(*history_));
        }
    }
    ModulePanelContent::Update(NetworkView(data));
}

void NetworkPanelContent::SetProcessListPossible(bool possible)
{
    if (possible == processListPossible_) {
        return;
    }
    processListPossible_ = possible;
    // A card already shown goes away at once; its height is measured at the next Update or Relayout.
    processCard_ = processCard_ && possible;
}

bool NetworkPanelContent::HasProcessCard() const
{
    return processCard_;
}

float NetworkPanelContent::ProcessColumnsHeight() const
{
    // The line of the column titles (Recebido, Enviado) above the rows.
    return panel::kNumberRowPitch;
}

void NetworkPanelContent::DrawProcessRows(ID2D1RenderTarget* rt, IDWriteFactory* dwrite,
                                          const panel::TextStyles& styles, const tokens::ThemeColors& theme,
                                          float blockTop) const
{
    // The column titles over the two rate columns, in the muted caption style.
    const D2D1_RECT_F receivedTitle =
        D2D1::RectF(kReceivedLeft, blockTop, kReceivedRight, blockTop + panel::kCaptionHeight);
    const D2D1_RECT_F sentTitle = D2D1::RectF(kSentLeft, blockTop, kTextRight, blockTop + panel::kCaptionHeight);
    panel::DrawLine(rt, dwrite, styles.caption.Get(), panel::Text(strings::IDS_PANEL_NET_SERIES_RECEIVED), receivedTitle,
                    theme.kInkMuted, panel::Align::Right);
    panel::DrawLine(rt, dwrite, styles.caption.Get(), panel::Text(strings::IDS_PANEL_NET_SERIES_SENT), sentTitle,
                    theme.kInkMuted, panel::Align::Right);

    const float rowsTop = blockTop + ProcessColumnsHeight();
    if (processLines_.empty()) {
        panel::DrawProcessEmptyLine(rt, dwrite, styles, theme,
                                    panel::Text(panels::ProcessEmptyWordId(ProcessEmptyText::Network)), kTextLeft,
                                    kTextRight, rowsTop);
        return;
    }

    // The name and the rates share a baseline: each top is moved by its own baseline distance from the common one.
    const float nameBaseline = panel::LineBaseline(dwrite, styles.body.Get());
    const float rateBaseline = panel::LineBaseline(dwrite, styles.captionMono.Get());
    const float commonBaseline = std::max(nameBaseline, rateBaseline);
    for (std::size_t i = 0; i < processLines_.size(); ++i) {
        const NetProcessLine& line = processLines_[i];
        const float rowTop = rowsTop + static_cast<float>(i) * panel::kProcessRowPitch;
        const float nameTop = rowTop + commonBaseline - nameBaseline;
        const float rateTop = rowTop + commonBaseline - rateBaseline;
        panel::DrawLine(rt, dwrite, styles.body.Get(), line.name,
                        D2D1::RectF(kTextLeft, nameTop, kNameRight, nameTop + kNameLineHeight), theme.kInk,
                        panel::Align::Left);
        panel::DrawLine(rt, dwrite, styles.captionMono.Get(), line.received,
                        D2D1::RectF(kReceivedLeft, rateTop, kReceivedRight, rateTop + panel::kCaptionHeight),
                        panel::SeriesColor(theme, kReceivedSlot), panel::Align::Right);
        panel::DrawLine(rt, dwrite, styles.captionMono.Get(), line.sent,
                        D2D1::RectF(kSentLeft, rateTop, kTextRight, rateTop + panel::kCaptionHeight),
                        panel::SeriesColor(theme, kSentSlot), panel::Align::Right);
    }
}

void NetworkPanelContent::AppendAccessibleProcessRows(PanelA11yBuilder& builder, float blockTop) const
{
    // One text per process, e.g. "Navegador, Recebido 2 MiB/s, Enviado 1 MiB/s"; the empty card has its line alone.
    const float rowsTop = blockTop + ProcessColumnsHeight();
    if (processLines_.empty()) {
        builder.AddText(panel::Text(panels::ProcessEmptyWordId(ProcessEmptyText::Network)), std::wstring(), std::wstring(),
                        A11yRect{kTextLeft, rowsTop, kTextRight, rowsTop + panel::kProcessRowPitch});
        return;
    }
    const std::wstring received = panel::Text(strings::IDS_PANEL_NET_SERIES_RECEIVED);
    const std::wstring sent = panel::Text(strings::IDS_PANEL_NET_SERIES_SENT);
    for (std::size_t i = 0; i < processLines_.size(); ++i) {
        const NetProcessLine& line = processLines_[i];
        const float top = rowsTop + static_cast<float>(i) * panel::kProcessRowPitch;
        builder.AddText(line.name + L", " + received + L" " + line.received + L", " + sent + L" " + line.sent, L"", L"",
                        A11yRect{kTextLeft, top, kTextRight, top + panel::kProcessRowPitch});
    }
}

ChartRateUnit NetworkPanelContent::RowChartRateUnit() const
{
    // The row charts read like the rates of the panel: bits when the core's rate texts are in bit/s.
    return bitUnit_ ? ChartRateUnit::Bits : ChartRateUnit::Binary;
}

void NetworkPanelContent::SetHistory(const HistoryResult& result)
{
    history_ = result;
    ModulePanelContent::SetHistory(ChartHistory(result));
}

HistoryResult NetworkPanelContent::ChartHistory(const HistoryResult& raw) const
{
    HistoryResult scaled = raw;
    if (!bitUnit_) {
        ScaleHistory(scaled, 1.0f / kBytesPerKiB);
    }
    return scaled;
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
