// TrayModel tests (FR-010, FR-013, FR-014, FR-025, US-001, US-002). A fake ITrayApi records every
// Shell_NotifyIcon call by indicator key, so each test reads as the exact sequence of shell calls.
#include "TestHarness.h"

#include "Platform/TrayModel.h"

#include <shellapi.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

using vitalis::Layout;
using vitalis::LayoutSlot;
using vitalis::TrayModel;

// Table key of a GUID, or "?" when the GUID is not in the table.
std::string KeyOf(const GUID& guid)
{
    for (const vitalis::TrayGuidEntry& entry : vitalis::TrayGuidTable()) {
        if (std::memcmp(&entry.guid, &guid, sizeof(GUID)) == 0) {
            return std::string(entry.key);
        }
    }
    return "?";
}

class FakeTrayApi final : public vitalis::ITrayApi {
public:
    // Calls are "add:<key>" (with ":noicon" when no icon is passed), "modify:<key>", "delete:<key>",
    // "version:<key>". A refused Add returns false and is recorded as usual.
    bool Add(const GUID& id, HWND, UINT, HICON icon, const std::wstring& tip) override
    {
        const std::string key = KeyOf(id);
        calls.push_back("add:" + key + (icon != nullptr ? "" : ":noicon"));
        if (refuseNextAdd) {
            refuseNextAdd = false;
            return false;
        }
        tips[key] = tip;
        return true;
    }

    bool Modify(const GUID& id, std::optional<HICON>, std::optional<std::wstring> tip) override
    {
        const std::string key = KeyOf(id);
        calls.push_back("modify:" + key);
        if (tip) {
            tips[key] = *tip;
        }
        return true;
    }

    void Delete(const GUID& id) override
    {
        calls.push_back("delete:" + KeyOf(id));
    }

    bool SetVersion(const GUID& id) override
    {
        calls.push_back("version:" + KeyOf(id));
        return true;
    }

    bool GetRect(const GUID& id, RECT& rect) override
    {
        const auto found = rects.find(KeyOf(id));
        if (found == rects.end()) {
            return false;
        }
        rect = found->second;
        return true;
    }

    std::vector<std::string> calls;
    std::map<std::string, std::wstring> tips;  // last tooltip per key
    std::map<std::string, RECT> rects;         // icon rectangles for FindSlot
    bool refuseNextAdd = false;
};

class FakeTrayIcons final : public vitalis::ITrayIcons {
public:
    HICON Icon(const vitalis::IconKey& key, const vitalis::TrayIconSpec& spec) override
    {
        ++renders;
        lastKey = key;
        lastSpec = spec;
        return reinterpret_cast<HICON>(static_cast<std::uintptr_t>(++next));
    }

    void Clear() override
    {
        ++clears;
    }

    int renders = 0;
    int clears = 0;
    std::uintptr_t next = 0;
    vitalis::IconKey lastKey;
    vitalis::TrayIconSpec lastSpec;
};

// Strings as the en-US resource file has them, keyed as in the string table.
class FakeText final : public vitalis::ITrayText {
public:
    FakeText()
    {
        values["tooltip.format"] = L"{0}: {1} \u2014 {2}";
        values["module.cpu.name"] = L"Processor";
        values["module.gpu.name"] = L"Graphics card";
        values["module.mem.name"] = L"Memory";
        values["module.disk.name"] = L"Disk";
        values["module.net.down.name"] = L"Download";
        values["module.net.up.name"] = L"Upload";
        values["state.normal"] = L"Normal";
        values["state.warning"] = L"Warning";
        values["state.critical"] = L"Critical";
        values["state.unavailable"] = L"Unavailable";
        values["state.no_thresholds"] = L"No alert";
    }

    std::wstring Text(std::string_view key) const override
    {
        const auto found = values.find(std::string(key));
        return found == values.end() ? std::wstring{} : found->second;
    }

    std::map<std::string, std::wstring> values;
};

class FakeTheme final : public vitalis::IThemeSource {
public:
    bool LightTaskbar() const override
    {
        return light;
    }

    bool light = false;
};

class FakeMetrics final : public vitalis::IIconMetrics {
public:
    std::uint32_t IconSizePx() const override
    {
        return px;
    }

    std::uint32_t px = 20;
};

// Everything a model needs, owned by the test.
struct Rig {
    FakeTrayApi api;
    FakeTrayIcons icons;
    FakeText text;
    FakeTheme theme;
    FakeMetrics metrics;
    TrayModel model{TrayModel::Seams{api, icons, text, theme, metrics}, nullptr, 0x401};
};

LayoutSlot Slot(std::uint16_t slot, const char* indicator, const char* label, const char* module,
                const char* style = "number", std::optional<std::uint8_t> gpu = std::nullopt)
{
    LayoutSlot entry;
    entry.slot = slot;
    entry.indicator = indicator;
    entry.label = label;
    entry.style = style;
    entry.module = module;
    entry.gpuSlot = gpu;
    entry.alertColor = true;
    return entry;
}

Layout MakeLayout(std::uint32_t revision, std::vector<LayoutSlot> slots)
{
    Layout layout;
    layout.revision = revision;
    layout.slots = std::move(slots);
    return layout;
}

// Copies text into a fixed NUL-terminated field, truncated to fit.
template <std::size_t N>
void CopyField(char (&dest)[N], const char* text)
{
    std::size_t i = 0;
    for (; i + 1 < N && text[i] != '\0'; ++i) {
        dest[i] = text[i];
    }
    dest[i] = '\0';
}

VtReading Reading(std::uint16_t slot, std::uint8_t state, std::uint8_t changed, const char* text, const char* longText)
{
    VtReading reading{};
    reading.slot = slot;
    reading.state = state;
    reading.changed = changed;
    reading.value = 0.0f;
    reading.level = 0.5f;
    CopyField(reading.tray_text, text);
    CopyField(reading.long_text, longText);
    return reading;
}

// Every shell call of the last step, then cleared, so each check reads one step.
std::vector<std::string> Take(FakeTrayApi& api)
{
    std::vector<std::string> calls = api.calls;
    api.calls.clear();
    return calls;
}

}  // namespace

TEST(tray_model_adds_icons_in_layout_order)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem"), Slot(2, "disk:0", "SSD", "disk")}));
    const std::vector<std::string> expected = {"add:cpu:noicon", "version:cpu", "add:mem:noicon", "version:mem",
                                               "add:disk:0:noicon", "version:disk:0"};
    CHECK(Take(rig.api) == expected);
    CHECK_EQ(rig.icons.renders, 0);
    CHECK(rig.model.LayoutRevision() == std::optional<std::uint32_t>{1});
}

TEST(tray_model_layout_revision_is_unknown_before_the_first_layout)
{
    Rig rig;
    CHECK(!rig.model.LayoutRevision().has_value());
}

TEST(tray_model_modifies_only_changed_readings)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem"), Slot(2, "disk:0", "SSD", "disk")}));
    Take(rig.api);

    // The first frame after an add draws every icon once.
    std::vector<VtReading> first = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%"), Reading(2, 0, 1, "25", "25%")};
    rig.model.ApplyFrame(first);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu", "modify:mem", "modify:disk:0"}));

    // Only the reading flagged as changed is modified.
    std::vector<VtReading> second = {Reading(0, 0, 1, "54", "54%"), Reading(1, 0, 0, "70", "70%"), Reading(2, 0, 0, "25", "25%")};
    rig.model.ApplyFrame(second);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu"}));
    CHECK_EQ(rig.icons.renders, 4);
}

TEST(tray_model_unchanged_readings_make_no_calls)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    std::vector<VtReading> first = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(first);
    Take(rig.api);
    const int rendersBefore = rig.icons.renders;

    std::vector<VtReading> same = {Reading(0, 0, 0, "53", "53%"), Reading(1, 0, 0, "70", "70%")};
    rig.model.ApplyFrame(same);
    rig.model.ApplyFrame(same);
    CHECK(Take(rig.api).empty());
    CHECK_EQ(rig.icons.renders, rendersBefore);
}

TEST(tray_model_removed_indicator_is_deleted_alone)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem"), Slot(2, "disk:0", "SSD", "disk")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%"), Reading(2, 0, 1, "25", "25%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "disk:0", "SSD", "disk")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:mem"}));
    CHECK(rig.model.LayoutRevision() == std::optional<std::uint32_t>{2});
}

TEST(tray_model_reorder_readds_in_the_new_order)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "mem", "MEM", "mem"), Slot(1, "cpu", "CPU", "cpu")}));
    const std::vector<std::string> expected = {"delete:cpu", "delete:mem", "add:mem", "version:mem", "add:cpu", "version:cpu"};
    CHECK(Take(rig.api) == expected);

    // Every re-added icon is modified on the next frame, in the new order.
    std::vector<VtReading> next = {Reading(0, 0, 0, "70", "70%"), Reading(1, 0, 0, "53", "53%")};
    rig.model.ApplyFrame(next);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:mem", "modify:cpu"}));
}

TEST(tray_model_added_indicator_readds_every_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:cpu", "add:cpu", "version:cpu", "add:mem:noicon", "version:mem"}));
}

TEST(tray_model_identical_layout_makes_no_calls)
{
    Rig rig;
    const Layout layout = MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")});
    rig.model.ApplyLayout(layout);
    Take(rig.api);

    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    CHECK(Take(rig.api).empty());
    CHECK(rig.model.LayoutRevision() == std::optional<std::uint32_t>{2});
}

TEST(tray_model_theme_change_redraws_every_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.theme.light = true;
    rig.model.ClearCacheAndRedraw();
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu", "modify:mem"}));
    CHECK_EQ(rig.icons.clears, 1);
    CHECK(rig.icons.lastKey.lightTheme);
}

TEST(tray_model_dpi_change_uses_the_new_icon_size)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.metrics.px = 32;
    rig.model.ClearCacheAndRedraw();
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu"}));
    CHECK_EQ(rig.icons.lastKey.sizePx, std::uint32_t{32});
    CHECK_EQ(rig.icons.lastSpec.sizePx, std::uint32_t{32});
}

TEST(tray_model_taskbar_created_readds_every_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.ReAddAll();
    CHECK(Take(rig.api) == std::vector<std::string>({"add:cpu", "version:cpu", "add:mem", "version:mem"}));

    // Explorer lost the icons, so the next frame modifies all of them even though nothing changed.
    std::vector<VtReading> unchanged = {Reading(0, 0, 0, "53", "53%"), Reading(1, 0, 0, "70", "70%")};
    rig.model.ApplyFrame(unchanged);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu", "modify:mem"}));
}

TEST(tray_model_refused_add_is_retried_on_the_next_frame)
{
    Rig rig;
    rig.api.refuseNextAdd = true;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"add:cpu:noicon"}));

    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    CHECK(Take(rig.api) == std::vector<std::string>({"add:cpu", "version:cpu"}));
}

TEST(tray_model_skips_indicators_without_identity)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "bogus", "BOG", "cpu")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"add:cpu:noicon", "version:cpu"}));
}

TEST(tray_model_bat_slot_is_not_created)
{
    // The 'bat' indicator is gone from the Windows shell: a layout that still names it creates no icon.
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "bat", "BAT", "bat")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"add:cpu:noicon", "version:cpu"}));
}

TEST(tray_model_per_gpu_slots_have_their_own_icons)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "gpu", "GPU0", "gpu", "number", std::uint8_t{0}), Slot(1, "gpu", "GPU1", "gpu", "number", std::uint8_t{1})}));
    CHECK(Take(rig.api) == std::vector<std::string>({"add:GPU0:noicon", "version:GPU0", "add:GPU1:noicon", "version:GPU1"}));
}

TEST(tray_model_tooltip_names_the_value_and_the_state_word)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    std::vector<VtReading> normal = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(normal);
    CHECK(rig.api.tips["cpu"] == L"Processor: 53% \u2014 Normal");

    std::vector<VtReading> warning = {Reading(0, 1, 1, "78", "78%")};
    rig.model.ApplyFrame(warning);
    CHECK(rig.api.tips["cpu"] == L"Processor: 78% \u2014 Warning");
}

// The network label is DN or UP; the unit letter is glued to the value, and the direction is explicit.
TEST(tray_model_network_icons_use_the_direction_label_and_unit_letter)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "net.down", "DN", "net")}));
    VtReading reading = Reading(0, 0, 1, "25", "25 KiB/s");
    reading.unit_letter = 'K';
    std::vector<VtReading> frame = {reading};
    rig.model.ApplyFrame(frame);
    CHECK(rig.icons.lastSpec.label == L"DN");
    CHECK(rig.icons.lastSpec.text == L"25K");
    CHECK(rig.icons.lastSpec.arrow == vitalis::NetArrow::Down);
    CHECK(rig.api.tips["net.down"] == L"Download: 25 KiB/s \u2014 Normal");
}

TEST(tray_model_network_up_icon_has_the_up_arrow_and_three_digits)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "net.up", "UP", "net")}));
    VtReading reading = Reading(0, 0, 1, "181", "181 KiB/s");
    reading.unit_letter = 'K';
    std::vector<VtReading> frame = {reading};
    rig.model.ApplyFrame(frame);
    CHECK(rig.icons.lastSpec.label == L"UP");
    CHECK(rig.icons.lastSpec.text == L"181K");
    CHECK(rig.icons.lastSpec.arrow == vitalis::NetArrow::Up);
}

// The unavailable state keeps the dash and never gets a unit letter.
TEST(tray_model_network_unavailable_shows_the_dash_without_unit_letter)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "net.down", "DN", "net")}));
    VtReading reading = Reading(0, 3, 1, "", "Unavailable");
    reading.unit_letter = 'K';
    std::vector<VtReading> frame = {reading};
    rig.model.ApplyFrame(frame);
    CHECK(rig.icons.lastSpec.text == L"\u2014");
    CHECK(rig.icons.lastSpec.arrow == vitalis::NetArrow::Down);
    CHECK_EQ(rig.icons.lastSpec.state, std::uint8_t{3});
}

// Only the network indicators have an arrow; the others keep their label and their value.
TEST(tray_model_non_network_icons_have_no_arrow_and_no_unit_letter)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    CHECK(rig.icons.lastSpec.arrow == vitalis::NetArrow::None);
    CHECK(rig.icons.lastSpec.label == L"CPU");
    CHECK(rig.icons.lastSpec.text == L"53");
}

// The crisp setting reaches every spec and key, and changing it redraws the icons that have a reading.
TEST(tray_model_crisp_setting_reaches_the_spec_and_the_key_and_redraws)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);
    CHECK(!rig.icons.lastSpec.crisp);
    CHECK(!rig.icons.lastKey.crisp);
    const vitalis::IconKey normalKey = rig.icons.lastKey;

    rig.model.SetCrispIcon(true);
    CHECK(rig.icons.lastSpec.crisp);
    CHECK(rig.icons.lastKey.crisp);
    CHECK(!(rig.icons.lastKey == normalKey));
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu"}));

    // The same setting again makes no calls.
    rig.model.SetCrispIcon(true);
    CHECK(Take(rig.api).empty());
}

// A setting made before the first layout applies to the icons added afterwards.
TEST(tray_model_crisp_setting_applies_to_icons_added_later)
{
    Rig rig;
    rig.model.SetCrispIcon(true);
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "net.up", "UP", "net")}));
    VtReading reading = Reading(0, 0, 1, "181", "181 KiB/s");
    reading.unit_letter = 'K';
    std::vector<VtReading> frame = {reading};
    rig.model.ApplyFrame(frame);
    CHECK(rig.icons.lastSpec.crisp);
    CHECK(rig.icons.lastKey.crisp);
    CHECK(rig.icons.lastSpec.arrow == vitalis::NetArrow::Up);
}

TEST(tray_model_icon_spec_follows_style_theme_metrics_and_alert_color)
{
    Rig rig;
    rig.metrics.px = 24;
    rig.theme.light = true;
    LayoutSlot bar = Slot(0, "cpu", "CPU", "cpu", "bar");
    bar.alertColor = false;
    rig.model.ApplyLayout(MakeLayout(1, {bar}));
    std::vector<VtReading> frame = {Reading(0, 1, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);

    CHECK(rig.icons.lastSpec.style == vitalis::TrayIconSpec::Style::Bar);
    CHECK(rig.icons.lastSpec.lightTaskbar);
    CHECK(!rig.icons.lastSpec.alertColor);
    CHECK_EQ(rig.icons.lastSpec.sizePx, std::uint32_t{24});
    CHECK_EQ(rig.icons.lastSpec.state, std::uint8_t{1});
    CHECK_EQ(rig.icons.lastKey.sizePx, std::uint32_t{24});
    CHECK(rig.icons.lastKey.lightTheme);
    CHECK(!rig.icons.lastKey.alertColor);
    // A bar at 0.5 is 12 pixels of a 24 pixel icon.
    CHECK_EQ(rig.icons.lastKey.dataHash, std::uint64_t{12});
}

TEST(tray_model_slot_at_point_finds_the_icon_under_the_anchor)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    rig.api.rects["cpu"] = RECT{0, 0, 20, 20};
    rig.api.rects["mem"] = RECT{24, 0, 44, 20};

    const std::optional<vitalis::TrayHit> inside = rig.model.FindSlot(POINT{30, 10});
    CHECK(inside.has_value());
    if (inside) {
        CHECK_EQ(inside->slot, std::uint16_t{1});
    }
    const std::optional<vitalis::TrayHit> first = rig.model.FindSlot(POINT{5, 5});
    CHECK(first.has_value());
    if (first) {
        CHECK_EQ(first->slot, std::uint16_t{0});
    }
    // Outside every icon, the nearest one is returned.
    const std::optional<vitalis::TrayHit> nearest = rig.model.FindSlot(POINT{100, 10});
    CHECK(nearest.has_value());
    if (nearest) {
        CHECK_EQ(nearest->slot, std::uint16_t{1});
    }
}

TEST(tray_model_point_in_indicator_is_exact_with_no_nearest_fallback)
{
    // PointInIndicator answers whether the pointer is on an indicator. Unlike FindSlot, the answer is no outside every
    // icon, even when an icon is the nearest one.
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    rig.api.rects["cpu"] = RECT{0, 0, 20, 20};
    rig.api.rects["mem"] = RECT{24, 0, 44, 20};

    CHECK(rig.model.PointInIndicator(POINT{30, 10}));
    CHECK(rig.model.PointInIndicator(POINT{5, 5}));
    CHECK(!rig.model.PointInIndicator(POINT{22, 10}));   // the gap between the two icons
    CHECK(!rig.model.PointInIndicator(POINT{100, 10}));  // FindSlot returns mem here; the pointer is on no icon
}

TEST(tray_model_remove_all_deletes_every_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    Take(rig.api);
    rig.model.RemoveAll();
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:cpu", "delete:mem"}));
}

TEST(tray_guid_table_has_unique_keys_and_guids)
{
    const auto table = vitalis::TrayGuidTable();
    CHECK_EQ(table.size(), std::size_t{20});
    // The weather indicator was removed with the weather feature; its entry is gone and nothing else moved.
    CHECK(!vitalis::TrayGuidFor("weather", std::nullopt).has_value());
    // The 'bat' indicator was removed from the Windows shell; it has no GUID, so no layout creates it.
    CHECK(!vitalis::TrayGuidFor("bat", std::nullopt).has_value());
    std::set<std::string> keys;
    std::set<std::wstring> guids;
    for (const vitalis::TrayGuidEntry& entry : table) {
        keys.insert(std::string(entry.key));
        guids.insert(vitalis::FormatGuid(entry.guid));
    }
    CHECK_EQ(keys.size(), table.size());
    CHECK_EQ(guids.size(), table.size());
}

TEST(tray_guid_table_first_entry_is_stable)
{
    // These GUIDs are pinned by Windows. A change here orphans every user's pinned icons.
    const auto table = vitalis::TrayGuidTable();
    CHECK(!table.empty());
    if (table.empty()) {
        return;
    }
    CHECK(table[0].key == "cpu");
    CHECK(vitalis::FormatGuid(table[0].guid) == L"{D975F777-A59E-4658-9FA4-E622C3DB259B}");
}

TEST(tray_guid_table_covers_every_indicator_slot)
{
    const char* const indicators[] = {"cpu", "gpu", "gtp", "vram", "mem", "disk:0", "disk:1", "disk:2", "disk:3",
                                      "disk:4", "disk:5", "disk:6", "disk:7", "net.down", "net.up", "tmp"};
    for (const char* indicator : indicators) {
        CHECK(vitalis::TrayGuidFor(indicator, std::nullopt).has_value());
    }
    for (std::uint8_t slot = 0; slot < 4; ++slot) {
        const std::optional<GUID> guid = vitalis::TrayGuidFor("gpu", slot);
        CHECK(guid.has_value());
        if (guid) {
            const std::string key = "GPU" + std::to_string(slot);
            bool found = false;
            for (const vitalis::TrayGuidEntry& entry : vitalis::TrayGuidTable()) {
                if (entry.key == key) {
                    found = vitalis::FormatGuid(entry.guid) == vitalis::FormatGuid(*guid);
                }
            }
            CHECK(found);
        }
    }
}

TEST(tray_guid_keys_follow_the_indicator_and_gpu_slot)
{
    CHECK(vitalis::TrayGuidKey("gpu", std::uint8_t{1}) == "GPU1");
    CHECK(vitalis::TrayGuidKey("gpu", std::nullopt) == "gpu");
    CHECK(vitalis::TrayGuidKey("disk:0", std::nullopt) == "disk:0");
    CHECK(!vitalis::TrayGuidFor("bogus", std::nullopt).has_value());
    CHECK(vitalis::FormatGuid(*vitalis::TrayGuidFor("gpu", std::uint8_t{2})) != vitalis::FormatGuid(*vitalis::TrayGuidFor("gpu", std::nullopt)));
}

TEST(tray_tooltip_is_truncated_to_the_shell_limit)
{
    Rig rig;
    const std::wstring longName(200, L'N');
    rig.text.values["module.cpu.name"] = longName;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    CHECK_EQ(rig.api.tips["cpu"].size(), vitalis::kMaxTooltipChars);
}

TEST(tray_add_flags_show_the_tooltip_and_the_callback)
{
    const UINT withIcon = vitalis::TrayAddFlags(true);
    const UINT withoutIcon = vitalis::TrayAddFlags(false);
    CHECK((withIcon & NIF_SHOWTIP) != 0);
    CHECK((withoutIcon & NIF_SHOWTIP) != 0);
    CHECK((withoutIcon & NIF_TIP) != 0);
    CHECK((withoutIcon & NIF_MESSAGE) != 0);
    CHECK((withoutIcon & NIF_GUID) != 0);
    CHECK((withIcon & NIF_ICON) != 0);
    CHECK((withoutIcon & NIF_ICON) == 0);
}

TEST(tray_modify_flags_show_the_tooltip_and_change_only_what_is_passed)
{
    CHECK((vitalis::TrayModifyFlags(false, false) & NIF_SHOWTIP) != 0);
    CHECK((vitalis::TrayModifyFlags(false, false) & NIF_GUID) != 0);
    CHECK((vitalis::TrayModifyFlags(false, false) & NIF_TIP) == 0);
    CHECK((vitalis::TrayModifyFlags(false, false) & NIF_ICON) == 0);
    CHECK((vitalis::TrayModifyFlags(true, false) & NIF_ICON) != 0);
    CHECK((vitalis::TrayModifyFlags(true, false) & NIF_TIP) == 0);
    CHECK((vitalis::TrayModifyFlags(false, true) & NIF_TIP) != 0);
    CHECK((vitalis::TrayModifyFlags(true, true) & NIF_SHOWTIP) != 0);
}
