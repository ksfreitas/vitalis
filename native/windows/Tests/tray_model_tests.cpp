// TrayModel tests (FR-010, FR-013, FR-014, FR-025, US-001, US-002). A fake ITrayApi records every
// Shell_NotifyIcon call by indicator key, so each test reads as the exact sequence of shell calls.
#include "TestHarness.h"

#include "Platform/TrayModel.h"

#include <shellapi.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

using vitalis::Layout;
using vitalis::LayoutSlot;
using vitalis::TrayMode;
using vitalis::TrayModel;

// Table key of a GUID: "app" for the application icon, or "?" when the GUID is not in the table.
std::string KeyOf(const GUID& guid)
{
    const GUID application = vitalis::ApplicationIconGuid();
    if (std::memcmp(&application, &guid, sizeof(GUID)) == 0) {
        return "app";
    }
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

    HICON ApplicationIcon(std::uint32_t sizePx) override
    {
        lastAppIconSize = sizePx;
        return reinterpret_cast<HICON>(static_cast<std::uintptr_t>(0xA55));
    }

    int renders = 0;
    int clears = 0;
    std::uintptr_t next = 0;
    std::uint32_t lastAppIconSize = 0;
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
        values["tooltip.app"] = L"Vitalis";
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

// A bit/s reading carries its lowercase letter from the core (k, m, g, t); the shell glues it as it comes.
TEST(tray_model_network_bit_unit_letters_are_glued_as_they_come)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "net.down", "DN", "net")}));
    VtReading kilobit = Reading(0, 0, 1, "850", "850 kbit/s");
    kilobit.unit_letter = 'k';
    std::vector<VtReading> first = {kilobit};
    rig.model.ApplyFrame(first);
    CHECK(rig.icons.lastSpec.label == L"DN");
    CHECK(rig.icons.lastSpec.text == L"850k");

    VtReading megabit = Reading(0, 0, 1, "12", "12 Mbit/s");
    megabit.unit_letter = 'm';
    std::vector<VtReading> second = {megabit};
    rig.model.ApplyFrame(second);
    CHECK(rig.icons.lastSpec.text == L"12m");

    VtReading terabit = Reading(0, 0, 1, "5", "5 Tbit/s");
    terabit.unit_letter = 't';
    std::vector<VtReading> third = {terabit};
    rig.model.ApplyFrame(third);
    CHECK(rig.icons.lastSpec.text == L"5t");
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
    // A bar at 0.5 fills 10 of the 20 track pixels of a 24 pixel icon (the track is inset 2 px on each side).
    CHECK_EQ(rig.icons.lastKey.dataHash, std::uint64_t{10});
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

// The icon key of a bar follows the pixels the renderer draws, not the level. At 16 px the track is 14 px wide:
// levels 0.534 and 0.5375 draw 7 and 8 px and must not share a key, while 0.50 and 0.52 both draw 7 px and must.
TEST(tray_model_bar_key_hash_follows_the_drawn_pixels)
{
    Rig rig;
    rig.metrics.px = 16;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu", "bar")}));
    const auto hashAt = [&rig](float level) {
        VtReading reading = Reading(0, 0, 1, "53", "53%");
        reading.level = level;
        const std::vector<VtReading> frame = {reading};
        rig.model.ApplyFrame(frame);
        return rig.icons.lastKey.dataHash;
    };
    CHECK(hashAt(0.534f) != hashAt(0.5375f));
    CHECK_EQ(hashAt(0.50f), hashAt(0.52f));
}

// The columns of an icon hash their drawn heights. At 16 px the columns area is 7 px high: 0.47 draws 3 px and
// 0.50 draws 4 px (a half pixel rounds up), and 0.52 also draws 4 px.
TEST(tray_model_columns_key_hash_follows_the_drawn_pixels)
{
    Rig rig;
    rig.metrics.px = 16;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu", "columns")}));
    const auto hashAt = [&rig](float value) {
        VtReading reading = Reading(0, 0, 1, "53", "53%");
        for (float& column : reading.columns) {
            column = value;
        }
        const std::vector<VtReading> frame = {reading};
        rig.model.ApplyFrame(frame);
        return rig.icons.lastKey.dataHash;
    };
    CHECK(hashAt(0.47f) != hashAt(0.50f));
    CHECK_EQ(hashAt(0.50f), hashAt(0.52f));
}

// The tooltip format is read from the string table only. With the key missing the tooltip is empty, and the icon is still shown.
TEST(tray_model_tooltip_is_empty_when_the_format_key_is_missing)
{
    Rig rig;
    rig.text.values.erase("tooltip.format");
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    CHECK(rig.api.tips["cpu"].empty());
    CHECK_EQ(rig.icons.renders, 1);
}

// Every indicator's GUID is pinned as it is written in TrayModel.cpp. Windows keeps the placement and the pins of an icon
// by its GUID, so a changed entry fails this test. The literals are copied from the source; keep them in step only on purpose.
TEST(tray_guid_table_pins_every_key_to_its_guid)
{
    const vitalis::TrayGuidEntry pinned[] = {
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
        {"GPU0", {0x9e57c6ac, 0xfd8c, 0x4bd7, {0xb9, 0x7a, 0xa8, 0x75, 0xc8, 0x12, 0xac, 0x96}}},
        {"GPU1", {0x39796e84, 0x8d4e, 0x44a6, {0xb0, 0x62, 0xec, 0x0e, 0xe6, 0x49, 0x31, 0x28}}},
        {"GPU2", {0xd39f7ed1, 0x6021, 0x4a14, {0xa8, 0xc8, 0x1c, 0x6a, 0x58, 0x27, 0x6f, 0xb0}}},
        {"GPU3", {0x6f7a836a, 0x8727, 0x4430, {0x80, 0x5f, 0x30, 0x76, 0x70, 0x8d, 0x2d, 0x31}}},
    };
    const auto table = vitalis::TrayGuidTable();
    CHECK_EQ(table.size(), std::size(pinned));
    for (const vitalis::TrayGuidEntry& entry : table) {
        const vitalis::TrayGuidEntry* expected = nullptr;
        for (const vitalis::TrayGuidEntry& candidate : pinned) {
            if (candidate.key == entry.key) {
                expected = &candidate;
            }
        }
        CHECK(expected != nullptr);
        if (expected != nullptr) {
            CHECK_EQ(vitalis::FormatGuid(entry.guid), vitalis::FormatGuid(expected->guid));
        }
    }
}

// The right and bottom edges of a rectangle are outside it (PtInRect), so the next icon's left and top edges own the point.
TEST(tray_model_hit_test_edges_are_right_and_bottom_exclusive)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem"), Slot(2, "disk:0", "SSD", "disk")}));
    rig.api.rects["cpu"] = RECT{0, 0, 20, 20};
    rig.api.rects["mem"] = RECT{20, 0, 40, 20};
    rig.api.rects["disk:0"] = RECT{0, 20, 20, 40};

    CHECK(rig.model.PointInIndicator(POINT{19, 19}));
    CHECK(rig.model.PointInIndicator(POINT{20, 10}));   // left edge of mem
    CHECK(rig.model.PointInIndicator(POINT{10, 20}));   // top edge of disk:0
    CHECK(!rig.model.PointInIndicator(POINT{40, 10}));  // right edge of mem
    CHECK(!rig.model.PointInIndicator(POINT{10, 40}));  // bottom edge of disk:0

    const std::optional<vitalis::TrayHit> inside = rig.model.FindSlot(POINT{19, 19});
    CHECK(inside.has_value());
    if (inside) {
        CHECK_EQ(inside->slot, std::uint16_t{0});
    }
    const std::optional<vitalis::TrayHit> onRightEdge = rig.model.FindSlot(POINT{20, 10});
    CHECK(onRightEdge.has_value());
    if (onRightEdge) {
        CHECK_EQ(onRightEdge->slot, std::uint16_t{1});
    }
    const std::optional<vitalis::TrayHit> onBottomEdge = rig.model.FindSlot(POINT{10, 20});
    CHECK(onBottomEdge.has_value());
    if (onBottomEdge) {
        CHECK_EQ(onBottomEdge->slot, std::uint16_t{2});
    }
}

// Two indicators with one identity: the first is kept and the second is skipped, so one icon is added and only its reading shows.
TEST(tray_model_repeated_identity_is_added_once)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "cpu", "CPU", "cpu")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"add:cpu:noicon", "version:cpu"}));

    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu"}));
    CHECK(rig.api.tips["cpu"].rfind(L"Processor: 53%", 0) == 0);
}

// A kept identity whose label changes keeps its shell icon: it is redrawn once, with no delete and no add.
TEST(tray_model_attribute_change_on_a_kept_identity_redraws_it)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "cpu", "CPU2", "cpu")}));
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu"}));
    CHECK(rig.icons.lastSpec.label == L"CPU2");
}

// The icon size comes from the metrics and is clamped to the 16 to 256 px range the renderer draws.
TEST(tray_model_icon_size_is_clamped_to_the_renderer_range)
{
    Rig tiny;
    tiny.metrics.px = 8;
    tiny.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    const std::vector<VtReading> tinyFrame = {Reading(0, 0, 1, "53", "53%")};
    tiny.model.ApplyFrame(tinyFrame);
    CHECK_EQ(tiny.icons.lastSpec.sizePx, std::uint32_t{16});

    Rig huge;
    huge.metrics.px = 512;
    huge.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    const std::vector<VtReading> hugeFrame = {Reading(0, 0, 1, "53", "53%")};
    huge.model.ApplyFrame(hugeFrame);
    CHECK_EQ(huge.icons.lastSpec.sizePx, std::uint32_t{256});
}

// A level that is not a number, or is infinite, reads as 0; a level above 1 reads as 1.
TEST(tray_model_non_finite_levels_read_as_zero)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu", "bar")}));
    VtReading reading = Reading(0, 0, 1, "53", "53%");

    reading.level = std::numeric_limits<float>::quiet_NaN();
    rig.model.ApplyFrame(std::vector<VtReading>{reading});
    CHECK_EQ(rig.icons.lastSpec.level, 0.0f);

    reading.level = std::numeric_limits<float>::infinity();
    rig.model.ApplyFrame(std::vector<VtReading>{reading});
    CHECK_EQ(rig.icons.lastSpec.level, 0.0f);

    reading.level = 1.5f;
    rig.model.ApplyFrame(std::vector<VtReading>{reading});
    CHECK_EQ(rig.icons.lastSpec.level, 1.0f);
}

// ---- Taskbar modes (FR-003, D-006): Indicators shows the layout icons, AppIconOnly the application icon alone, None nothing.

TEST(tray_model_application_icon_mode_shows_one_icon_and_removes_the_indicators)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.SetMode(TrayMode::AppIconOnly);
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:cpu", "delete:mem", "add:app", "version:app"}));
    CHECK(rig.api.tips["app"] == L"Vitalis");
    CHECK(rig.model.Mode() == TrayMode::AppIconOnly);

    // The application icon is the only icon: a frame makes no shell call.
    rig.model.ApplyFrame(frame);
    CHECK(Take(rig.api).empty());
}

TEST(tray_model_application_icon_mode_re_adds_only_the_application_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    rig.model.SetMode(TrayMode::AppIconOnly);
    Take(rig.api);

    rig.model.ReAddAll();
    CHECK(Take(rig.api) == std::vector<std::string>({"add:app", "version:app"}));
}

TEST(tray_model_back_to_indicators_returns_the_layout_icons_and_removes_the_application_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    rig.model.SetMode(TrayMode::AppIconOnly);
    Take(rig.api);

    // A layout that changes while the application icon is shown is stored; no icon changes.
    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem"), Slot(2, "disk:0", "SSD", "disk")}));
    CHECK(Take(rig.api).empty());

    // The application icon goes, and the layout icons return in layout order with their last readings.
    rig.model.SetMode(TrayMode::Indicators);
    const std::vector<std::string> expected = {"delete:app", "add:cpu", "version:cpu", "add:mem", "version:mem",
                                               "add:disk:0:noicon", "version:disk:0"};
    CHECK(Take(rig.api) == expected);
    CHECK(rig.model.Mode() == TrayMode::Indicators);

    // Each returned icon is drawn on the next frame.
    const std::vector<VtReading> next = {Reading(0, 0, 0, "53", "53%"), Reading(1, 0, 0, "70", "70%"), Reading(2, 0, 0, "25", "25%")};
    rig.model.ApplyFrame(next);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu", "modify:mem", "modify:disk:0"}));
}

TEST(tray_model_none_mode_shows_no_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.SetMode(TrayMode::None);
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:cpu", "delete:mem"}));

    // Nothing is shown: frames, re-adds and layouts make no shell call, and no application icon is added.
    rig.model.ApplyFrame(frame);
    rig.model.ReAddAll();
    rig.model.ApplyLayout(MakeLayout(2, {Slot(0, "cpu", "CPU", "cpu")}));
    CHECK(Take(rig.api).empty());
    CHECK(rig.model.Mode() == TrayMode::None);
}

// Leaving None mode adds the layout icons back in layout order, each with its last reading, and the next frame draws them.
TEST(tray_model_none_to_indicators_returns_layout_icons)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    const std::vector<VtReading> frame = {Reading(0, 0, 1, "53", "53%"), Reading(1, 0, 1, "70", "70%")};
    rig.model.ApplyFrame(frame);
    Take(rig.api);

    rig.model.SetMode(TrayMode::None);
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:cpu", "delete:mem"}));

    // Both icons are added again with their last readings: each add carries the icon, and the tooltip shows the value.
    rig.model.SetMode(TrayMode::Indicators);
    const std::vector<std::string> expected = {"add:cpu", "version:cpu", "add:mem", "version:mem"};
    CHECK(Take(rig.api) == expected);
    CHECK(rig.api.tips["cpu"] == std::wstring(L"Processor: 53% ") + wchar_t{0x2014} + L" Normal");
    CHECK(rig.api.tips["mem"] == std::wstring(L"Memory: 70% ") + wchar_t{0x2014} + L" Normal");
    CHECK(rig.model.Mode() == TrayMode::Indicators);

    // The next frame modifies both icons, even though their readings did not change.
    const std::vector<VtReading> next = {Reading(0, 0, 0, "53", "53%"), Reading(1, 0, 0, "70", "70%")};
    rig.model.ApplyFrame(next);
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:cpu", "modify:mem"}));
}

TEST(tray_model_leaving_the_application_icon_mode_for_none_deletes_the_application_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    rig.model.SetMode(TrayMode::AppIconOnly);
    Take(rig.api);

    rig.model.SetMode(TrayMode::None);
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:app"}));
}

TEST(tray_model_remove_all_in_application_icon_mode_deletes_the_application_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    rig.model.SetMode(TrayMode::AppIconOnly);
    Take(rig.api);

    rig.model.RemoveAll();
    CHECK(Take(rig.api) == std::vector<std::string>({"delete:app"}));
}

// A refused add of the application icon is tried again on the next frame, so the user is never left without an icon.
TEST(tray_model_application_icon_refused_add_is_retried_on_the_next_frame)
{
    Rig rig;
    rig.api.refuseNextAdd = true;
    rig.model.SetMode(TrayMode::AppIconOnly);
    CHECK(Take(rig.api) == std::vector<std::string>({"add:app"}));

    const std::vector<VtReading> none = {};
    rig.model.ApplyFrame(none);
    CHECK(Take(rig.api) == std::vector<std::string>({"add:app", "version:app"}));
}

// A DPI change redraws the application icon at the new size.
TEST(tray_model_application_icon_takes_the_new_size_on_a_dpi_change)
{
    Rig rig;
    rig.model.SetMode(TrayMode::AppIconOnly);
    Take(rig.api);

    rig.metrics.px = 32;
    rig.model.ClearCacheAndRedraw();
    CHECK(Take(rig.api) == std::vector<std::string>({"modify:app"}));
    CHECK_EQ(rig.icons.lastAppIconSize, std::uint32_t{32});
}

namespace {

// Two rectangles are the same when every edge is.
bool SameRect(const RECT& a, const RECT& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

}  // namespace

// IconRectAt gives the rectangle a keyboard request is measured from. In AppIconOnly mode that is the application icon, whatever the anchor.
TEST(tray_model_icon_rect_in_application_icon_mode_is_the_application_icon)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    rig.model.SetMode(TrayMode::AppIconOnly);
    rig.api.rects["app"] = RECT{100, 1000, 124, 1024};

    const std::optional<RECT> inside = rig.model.IconRectAt(POINT{110, 1010});
    CHECK(inside.has_value());
    if (inside) {
        CHECK(SameRect(*inside, RECT{100, 1000, 124, 1024}));
    }
    const std::optional<RECT> outside = rig.model.IconRectAt(POINT{5, 5});
    CHECK(outside.has_value());
    if (outside) {
        CHECK(SameRect(*outside, RECT{100, 1000, 124, 1024}));
    }
}

// Without a rectangle from the shell there is no icon to measure from, so the answer is nullopt.
TEST(tray_model_icon_rect_in_application_icon_mode_without_a_rectangle_is_empty)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu")}));
    rig.model.SetMode(TrayMode::AppIconOnly);

    CHECK(!rig.model.IconRectAt(POINT{10, 10}).has_value());
}

// In Indicators mode (the default) IconRectAt is the icon that FindSlot picks for the anchor.
TEST(tray_model_icon_rect_in_indicators_mode_is_the_icon_at_the_anchor)
{
    Rig rig;
    rig.model.ApplyLayout(MakeLayout(1, {Slot(0, "cpu", "CPU", "cpu"), Slot(1, "mem", "MEM", "mem")}));
    rig.api.rects["cpu"] = RECT{0, 0, 20, 20};
    rig.api.rects["mem"] = RECT{20, 0, 40, 20};

    const std::optional<RECT> icon = rig.model.IconRectAt(POINT{30, 10});
    CHECK(icon.has_value());
    if (icon) {
        CHECK(SameRect(*icon, RECT{20, 0, 40, 20}));
    }
}

// The application icon has its own fixed GUID, pinned as it is written in TrayModel.cpp. No indicator uses it.
TEST(tray_application_icon_guid_is_pinned_and_not_an_indicator_guid)
{
    const GUID pinned = {0x5b2e8c41, 0x7f3a, 0x4d96, {0x9c, 0x0e, 0x2a, 0x81, 0xd4, 0xf6, 0xb7, 0x35}};
    const GUID application = vitalis::ApplicationIconGuid();
    CHECK(vitalis::FormatGuid(application) == vitalis::FormatGuid(pinned));
    for (const vitalis::TrayGuidEntry& entry : vitalis::TrayGuidTable()) {
        CHECK(vitalis::FormatGuid(entry.guid) != vitalis::FormatGuid(application));
    }
}
