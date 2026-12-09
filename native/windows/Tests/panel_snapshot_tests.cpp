// Tests of the pure parts of the offscreen panel renderer (Vitalis/Host/PanelSnapshotOptions.h and PanelSnapshotFixtures.h,
// Vitalis --render-panel): the command line, the built-in fixtures and the size of a rendered panel. Each fixture is a
// vt_panel_details document, so it must parse with Platform's ParsePanelDetails and carry the values that the renders show.
// The drawing itself is checked by tools/windows/validate/render-panels.ps1: tests.exe links Platform only, and the panel
// contents live in Vitalis.

#include "TestHarness.h"

#include "Platform/CoreJson.h"
#include "Platform/PanelSizing.h"
#include "Vitalis/Host/PanelSnapshotFixtures.h"
#include "Vitalis/Host/PanelSnapshotOptions.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace {

using vitalis::PanelData;
using vitalis::snapshot::FindBuiltInFixture;
using vitalis::snapshot::ParsePanelSnapshotArguments;
using vitalis::snapshot::PanelSnapshotOptions;
using vitalis::snapshot::PanelSnapshotRequest;

std::vector<std::wstring> Arguments(std::initializer_list<std::wstring> words)
{
    return std::vector<std::wstring>(words);
}

// The request of a command line that is expected to be valid.
PanelSnapshotOptions ValidOptions(const std::vector<std::wstring>& arguments)
{
    const PanelSnapshotRequest request = ParsePanelSnapshotArguments(arguments);
    CHECK(request.present);
    CHECK(request.options.has_value());
    if (!request.options) {
        return PanelSnapshotOptions{};
    }
    return *request.options;
}

// True when the command line is refused: a request with no options and an error text.
bool Refused(const std::vector<std::wstring>& arguments)
{
    const PanelSnapshotRequest request = ParsePanelSnapshotArguments(arguments);
    return request.present && !request.options.has_value() && !request.error.empty();
}

// The parsed document of a built-in fixture, or nullopt when it does not parse.
std::optional<PanelData> Fixture(std::string_view name)
{
    const std::optional<vitalis::snapshot::BuiltInFixture> fixture = FindBuiltInFixture(name);
    if (!fixture) {
        return std::nullopt;
    }
    return vitalis::ParsePanelDetails(fixture->json);
}

// The formatted text of the entry with `key` in a subtitle or numbers list, or empty when there is no such entry.
std::string TextOf(const std::vector<vitalis::PanelText>& entries, std::string_view key)
{
    for (const vitalis::PanelText& entry : entries) {
        if (entry.key == key) {
            return entry.text;
        }
    }
    return std::string();
}

// The formatted text of the process called `name`, or empty when the list has no such process.
std::string ProcessText(const std::vector<vitalis::PanelProcess>& processes, std::string_view name)
{
    for (const vitalis::PanelProcess& process : processes) {
        if (process.name == name) {
            return process.text;
        }
    }
    return std::string();
}

// True for the core's up time text, days:hh:mm:ss: the days in digits, then two digits each for hours, minutes and seconds.
bool IsUptimeText(const std::string& text)
{
    static const std::regex uptime(R"(\d+:\d{2}:\d{2}:\d{2})");
    return std::regex_match(text, uptime);
}

}  // namespace

// Without --render-panel the command line is not a request, so the normal start goes on.
TEST(panel_snapshot_args_without_flag_are_not_a_request)
{
    const PanelSnapshotRequest request = ParsePanelSnapshotArguments(Arguments({L"--background", L"--exit-after", L"5"}));
    CHECK(!request.present);
    CHECK(!request.options.has_value());
}

// The defaults: 96 DPI, dark theme, the module's own fixture, no range and the system's locale and language.
TEST(panel_snapshot_args_defaults)
{
    const PanelSnapshotOptions options = ValidOptions(Arguments({L"--render-panel", L"cpu", L"--out", L"C:\\out\\cpu.png"}));
    CHECK_EQ(options.module, std::string("cpu"));
    CHECK_EQ(options.outPath, std::wstring(L"C:\\out\\cpu.png"));
    CHECK_EQ(options.dpi, 96u);
    CHECK(!options.light);
    CHECK(options.fixture.empty());
    CHECK(!options.range.has_value());
    CHECK(options.locale.empty());
    CHECK(options.language.empty());
}

// Every flag, in any order, with the values the renderer accepts.
TEST(panel_snapshot_args_full_form)
{
    const PanelSnapshotOptions options = ValidOptions(Arguments({
        L"--dpi", L"120", L"--theme", L"light", L"--out", L"out.png", L"--render-panel", L"net", L"--fixture", L"net-elevated",
        L"--range", L"0", L"--locale", L"pt-BR", L"--lang", L"en-US"}));
    CHECK_EQ(options.module, std::string("net"));
    CHECK_EQ(options.dpi, 120u);
    CHECK(options.light);
    CHECK_EQ(options.fixture, std::wstring(L"net-elevated"));
    CHECK(!options.fixtureIsFile);
    CHECK_EQ(options.range.value_or(-1), 0);
    CHECK_EQ(options.locale, std::string("pt-BR"));
    CHECK_EQ(options.language, std::string("en-US"));
}

// Every module of the layouts is accepted, and the four DPI values of the renderer.
TEST(panel_snapshot_args_accept_each_module_and_dpi)
{
    const struct {
        const wchar_t* wide;
        const char* narrow;
    } modules[] = {{L"cpu", "cpu"}, {L"mem", "mem"}, {L"gpu", "gpu"}, {L"disk", "disk"}, {L"net", "net"}, {L"tmp", "tmp"}};
    for (const auto& module : modules) {
        const PanelSnapshotOptions options = ValidOptions(Arguments({L"--render-panel", module.wide, L"--out", L"a.png"}));
        CHECK_EQ(options.module, std::string(module.narrow));
    }
    const unsigned dpis[] = {96, 120, 144, 192};
    const wchar_t* words[] = {L"96", L"120", L"144", L"192"};
    for (std::size_t i = 0; i < 4; ++i) {
        const PanelSnapshotOptions options =
            ValidOptions(Arguments({L"--render-panel", L"cpu", L"--out", L"a.png", L"--dpi", words[i]}));
        CHECK_EQ(options.dpi, dpis[i]);
    }
}

// A module that has no layout, a misspelt one, an empty one and one in capitals are refused.
TEST(panel_snapshot_args_reject_unknown_module)
{
    CHECK(Refused(Arguments({L"--render-panel", L"placeholder", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-panel", L"cpuu", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-panel", L"", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-panel", L"CPU", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-panel", L"--out", L"a.png"})));
    CHECK(Refused(Arguments({L"--render-panel"})));
}

// A DPI that the renderer does not draw at, a value that is not a number, and a theme, a range, a locale or a language
// outside their lists are refused.
TEST(panel_snapshot_args_reject_bad_values)
{
    const std::wstring base[] = {L"--render-panel", L"cpu", L"--out", L"a.png"};
    auto with = [&](std::initializer_list<std::wstring> extra) {
        std::vector<std::wstring> arguments(std::begin(base), std::end(base));
        arguments.insert(arguments.end(), extra.begin(), extra.end());
        return arguments;
    };
    CHECK(Refused(with({L"--dpi", L"100"})));
    CHECK(Refused(with({L"--dpi", L"0"})));
    CHECK(Refused(with({L"--dpi", L"96.0"})));
    CHECK(Refused(with({L"--dpi", L"abc"})));
    CHECK(Refused(with({L"--dpi", L"-96"})));
    CHECK(Refused(with({L"--theme", L"blue"})));
    CHECK(Refused(with({L"--theme", L"Dark"})));
    CHECK(Refused(with({L"--range", L"5"})));
    CHECK(Refused(with({L"--range", L"-1"})));
    CHECK(Refused(with({L"--range", L"2h"})));
    CHECK(Refused(with({L"--locale", L"fr-FR"})));
    CHECK(Refused(with({L"--lang", L"xx"})));
    CHECK(Refused(with({L"--fixture", L"cpu-unknown"})));
}

// A flag without its value, a value that is another flag, a flag given twice, a flag this mode does not take, and no --out
// are refused, so a typo never renders the wrong panel.
TEST(panel_snapshot_args_reject_missing_repeated_and_unknown_flags)
{
    CHECK(Refused(Arguments({L"--render-panel", L"cpu", L"--out"})));
    CHECK(Refused(Arguments({L"--render-panel", L"cpu", L"--out", L"--dpi", L"96"})));
    CHECK(Refused(Arguments({L"--render-panel", L"cpu", L"--out", L"a.png", L"--dpi", L"96", L"--dpi", L"120"})));
    CHECK(Refused(Arguments({L"--render-panel", L"cpu", L"--out", L"a.png", L"--exit-after", L"5"})));
    CHECK(Refused(Arguments({L"--render-panel", L"cpu", L"--dpi", L"96"})));
}

// A --fixture that ends in .json is a file, whatever its folder; any other value must be a built-in name.
TEST(panel_snapshot_args_accept_fixture_file_path)
{
    const PanelSnapshotOptions options = ValidOptions(Arguments({L"--render-panel", L"cpu", L"--out", L"a.png", L"--fixture",
                                                                 L"C:\\fixtures\\Cpu-Load.JSON"}));
    CHECK(options.fixtureIsFile);
    CHECK_EQ(options.fixture, std::wstring(L"C:\\fixtures\\Cpu-Load.JSON"));
}

// The built-in fixtures: one for each module, the variants of the CPU and the Network panels, and nothing else.
TEST(panel_snapshot_fixture_names)
{
    CHECK(FindBuiltInFixture("cpu").has_value());
    CHECK(FindBuiltInFixture("cpu-hybrid").has_value());
    CHECK(FindBuiltInFixture("mem").has_value());
    CHECK(FindBuiltInFixture("gpu").has_value());
    CHECK(FindBuiltInFixture("disk").has_value());
    CHECK(FindBuiltInFixture("net").has_value());
    CHECK(FindBuiltInFixture("net-elevated").has_value());
    CHECK(FindBuiltInFixture("tmp").has_value());
    CHECK(!FindBuiltInFixture("").has_value());
    CHECK(!FindBuiltInFixture("placeholder").has_value());
    // The empty-card variants: one per module that has a process card, so each empty line is drawn.
    CHECK(FindBuiltInFixture("cpu-idle").has_value());
    CHECK(FindBuiltInFixture("mem-idle").has_value());
    CHECK(FindBuiltInFixture("gpu-idle").has_value());
    CHECK(FindBuiltInFixture("disk-idle").has_value());
    CHECK(FindBuiltInFixture("net-idle").has_value());
    CHECK_EQ(std::size(vitalis::snapshot::kBuiltInFixtures), std::size_t{13});
}

// Each fixture's state line follows its thresholds: the states of the renders are Normal, Warning, Critical and no alert,
// and a hero with a limit carries it (the core sends warn and crit with a value and thresholds only).
TEST(panel_snapshot_hero_states_cover_the_state_line)
{
    const std::optional<PanelData> cpu = Fixture("cpu");
    const std::optional<PanelData> hybrid = Fixture("cpu-hybrid");
    const std::optional<PanelData> gpu = Fixture("gpu");
    const std::optional<PanelData> disk = Fixture("disk");
    const std::optional<PanelData> net = Fixture("net");
    const std::optional<PanelData> tmp = Fixture("tmp");
    if (!cpu || !hybrid || !gpu || !disk || !net || !tmp) {
        CHECK(false);
        return;
    }
    CHECK_EQ(cpu->hero.state, std::uint8_t{0});
    CHECK_EQ(hybrid->hero.state, std::uint8_t{1});
    CHECK_EQ(gpu->hero.state, std::uint8_t{2});
    CHECK_EQ(disk->hero.state, std::uint8_t{1});
    CHECK_EQ(net->hero.state, std::uint8_t{4});
    CHECK_EQ(tmp->hero.state, std::uint8_t{0});
    CHECK(cpu->hero.warn.has_value());
    CHECK(cpu->hero.crit.has_value());
    CHECK(!net->hero.warn.has_value());
    CHECK(tmp->hero.crit.has_value());
}

// The disk fixture carries the free space of both disks, and the memory fixture the physical total.
TEST(panel_snapshot_disk_and_memory_fixtures_carry_the_totals)
{
    const std::optional<PanelData> disk = Fixture("disk");
    const std::optional<PanelData> mem = Fixture("mem");
    if (!disk || !mem) {
        CHECK(false);
        return;
    }
    CHECK(disk->freeTotalBytes.has_value());
    CHECK(!disk->freeTotalPartial);
    CHECK(mem->totalBytes.has_value());
}

// The idle fixtures have an empty process list, and the process card is shown for the network one.
TEST(panel_snapshot_idle_fixtures_have_no_process_rows)
{
    for (const char* name : {"cpu-idle", "mem-idle", "gpu-idle", "disk-idle", "net-idle"}) {
        const std::optional<PanelData> data = Fixture(name);
        CHECK(data.has_value());
        if (!data) {
            continue;
        }
        CHECK(data->processes.empty());
    }
    const std::optional<PanelData> netIdle = Fixture("net-idle");
    if (netIdle) {
        CHECK(netIdle->processListSent);
        CHECK(!netIdle->netProcessesReason.has_value());
    }
}

// Every built-in fixture is a vt_panel_details document of the module it names.
TEST(panel_snapshot_fixtures_parse_for_their_module)
{
    for (const vitalis::snapshot::BuiltInFixture& fixture : vitalis::snapshot::kBuiltInFixtures) {
        const std::optional<PanelData> data = vitalis::ParsePanelDetails(fixture.json);
        CHECK(data.has_value());
        if (!data) {
            continue;
        }
        CHECK_EQ(data->module, std::string(fixture.module));
        CHECK(!data->hero.text.empty());
    }
}

// The texts of the fixtures are the core's: the strings that format.rs gives for the same values, as the core tests in
// crates/vitalis-core/tests/panel_details.rs pin them. A fixture text that drifts from them shows text the product never
// produces. The degree sign is UTF-8 (C2 B0), the bytes that the parser returns.
TEST(panel_snapshot_fixture_texts_are_the_core_format)
{
    const std::optional<PanelData> gpu = Fixture("gpu");
    const std::optional<PanelData> gpuIdle = Fixture("gpu-idle");
    const std::optional<PanelData> mem = Fixture("mem");
    const std::optional<PanelData> disk = Fixture("disk");
    if (!gpu || !gpuIdle || !mem || !disk || gpu->gpus.size() < 2 || gpuIdle->gpus.empty()) {
        CHECK(false);
        return;
    }
    // format_fps: a whole number and " fps". Both GPU fixtures show the frame rate.
    CHECK_EQ(TextOf(gpu->numbers, "fps"), std::string("118 fps"));
    CHECK_EQ(TextOf(gpuIdle->numbers, "fps"), std::string("118 fps"));
    // The busiest GPU of the idle fixture is its only GPU at 3 %, so the hero is 3 with the text "3%" (format_percent).
    CHECK_EQ(gpuIdle->hero.text, std::string("3%"));
    CHECK_EQ(gpuIdle->hero.value.value_or(-1.0), 3.0);
    CHECK_EQ(gpuIdle->gpus[0].usageText, std::string("3%"));
    // format_celsius: a whole number and the degree sign, with no unit letter.
    CHECK_EQ(gpu->gpus[0].temperatureText, std::string("52\xC2\xB0"));
    CHECK_EQ(gpu->gpus[1].temperatureText, std::string("48\xC2\xB0"));
    CHECK_EQ(gpuIdle->gpus[0].temperatureText, std::string("52\xC2\xB0"));
    // format_frequency_hz: GHz with two decimals, so 2.5 GHz is "2,50 GHz" and 2.2 GHz is "2,20 GHz".
    CHECK_EQ(gpu->gpus[0].clockText, std::string("2,50 GHz"));
    CHECK_EQ(gpu->gpus[1].clockText, std::string("2,20 GHz"));
    CHECK_EQ(gpuIdle->gpus[0].clockText, std::string("2,50 GHz"));
    // format_rpm: the unit is the lower-case "rpm", and 1240 has the pt-BR group dot.
    CHECK_EQ(gpu->gpus[0].fanText, std::string("1.240 rpm"));
    CHECK_EQ(gpuIdle->gpus[0].fanText, std::string("1.240 rpm"));
    // format_bytes drops a zero fraction, so a whole size has no decimal part: "12 GiB" and "2 GiB".
    CHECK_EQ(gpu->gpus[0].vramTotalText, std::string("12 GiB"));
    CHECK_EQ(gpu->gpus[1].vramTotalText, std::string("2 GiB"));
    CHECK_EQ(gpuIdle->gpus[0].vramTotalText, std::string("12 GiB"));
    // The memory numbers and processes use the same byte formatter: a whole 4 GiB swap total is "4 GiB".
    CHECK_EQ(TextOf(mem->numbers, "swap"), std::string("1,1 GiB / 4 GiB"));
    CHECK_EQ(ProcessText(mem->processes, "Navegador"), std::string("3 GiB"));
    CHECK_EQ(ProcessText(mem->processes, "Teams"), std::string("1 GiB"));
    // format_rate: a whole rate has no decimal part, so 1 MiB/s is "1 MiB/s". The subtitle is the free space of disk C.
    CHECK_EQ(ProcessText(disk->processes, "SearchIndexer.exe"), std::string("1 MiB/s"));
    CHECK_EQ(ProcessText(disk->processes, "Code"), std::string("512 KiB/s"));
    CHECK_EQ(TextOf(disk->subtitle, "free"), std::string("94,3 GiB"));
}

// The CPU fixture is the owner's processor: the name, a 5.15 GHz clock in the subtitle, 16 processors of the performance class
// with varied usages, the group mean, and four processes.
TEST(panel_snapshot_cpu_fixture_has_the_owner_processor)
{
    const std::optional<PanelData> data = Fixture("cpu");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->cpuModel.has_value());
    CHECK_EQ(data->cpuModel.value_or(std::string()), std::string("AMD Ryzen 7 9800X3D"));
    CHECK_EQ(data->cores.size(), std::size_t{16});
    bool allPerformance = true;
    double first = -1.0;
    bool varied = false;
    for (const vitalis::PanelCore& core : data->cores) {
        allPerformance = allPerformance && core.cls == vitalis::CoreClass::Performance;
        if (first < 0.0) {
            first = core.usage;
        } else if (core.usage != first) {
            varied = true;
        }
    }
    CHECK(allPerformance);
    CHECK(varied);
    CHECK(data->coreGroups.performance.has_value());
    CHECK(!data->coreGroups.efficiency.has_value());
    CHECK_EQ(data->processes.size(), std::size_t{4});
    bool clock = false;
    for (const vitalis::PanelText& entry : data->subtitle) {
        clock = clock || (entry.key == "frequency" && entry.text == "5,15 GHz");
    }
    CHECK(clock);
}

// The hybrid fixture has two classes: 6 performance and 8 efficiency processors, and a mean of each class.
TEST(panel_snapshot_cpu_hybrid_fixture_has_two_classes)
{
    const std::optional<PanelData> data = Fixture("cpu-hybrid");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->cores.size(), std::size_t{14});
    std::size_t performance = 0;
    std::size_t efficiency = 0;
    for (const vitalis::PanelCore& core : data->cores) {
        (core.cls == vitalis::CoreClass::Performance ? performance : efficiency) += 1;
    }
    CHECK_EQ(performance, std::size_t{6});
    CHECK_EQ(efficiency, std::size_t{8});
    CHECK(data->coreGroups.performance.has_value());
    CHECK(data->coreGroups.efficiency.has_value());
}

// The three CPU fixtures carry the up time as a numbers entry after the system use, in the core's form days:hh:mm:ss.
TEST(panel_snapshot_cpu_fixtures_carry_the_uptime_after_system)
{
    for (const char* name : {"cpu", "cpu-hybrid", "cpu-idle"}) {
        const std::optional<PanelData> data = Fixture(name);
        CHECK(data.has_value());
        if (!data) {
            continue;
        }
        std::size_t systemAt = data->numbers.size();
        std::size_t uptimeAt = data->numbers.size();
        for (std::size_t i = 0; i < data->numbers.size(); ++i) {
            if (data->numbers[i].key == "system") {
                systemAt = i;
            } else if (data->numbers[i].key == "uptime") {
                uptimeAt = i;
            }
        }
        CHECK(systemAt < data->numbers.size());
        CHECK(uptimeAt < data->numbers.size());
        CHECK(systemAt < uptimeAt);
        CHECK(IsUptimeText(TextOf(data->numbers, "uptime")));
    }
}

// The memory fixture: 64 GiB of DDR5 at 6000 MT/s in two modules, and the app, cached and free numbers.
TEST(panel_snapshot_mem_fixture_has_the_installed_memory)
{
    const std::optional<PanelData> data = Fixture("mem");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->memoryHardware.has_value());
    if (data->memoryHardware) {
        CHECK_EQ(data->memoryHardware->modules, 2);
        CHECK_EQ(data->memoryHardware->installedBytes.value_or(0), std::uint64_t{64} * 1024 * 1024 * 1024);
        CHECK_EQ(data->memoryHardware->type, std::string("DDR5"));
        CHECK_EQ(data->memoryHardware->speedMts.value_or(0), std::int64_t{6000});
    }
    std::size_t keys = 0;
    for (const char* key : {"app", "cached", "free"}) {
        for (const vitalis::PanelText& entry : data->numbers) {
            if (entry.key == key) {
                ++keys;
            }
        }
    }
    CHECK_EQ(keys, std::size_t{3});
}

// The GPU fixture: two GPUs, the discrete and the integrated one, and the busiest one.
TEST(panel_snapshot_gpu_fixture_has_two_gpus)
{
    const std::optional<PanelData> data = Fixture("gpu");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->gpus.size(), std::size_t{2});
    CHECK(data->busiestSlot.has_value());
    if (data->gpus.size() == 2) {
        CHECK_EQ(data->gpus[0].kind, std::string("discrete"));
        CHECK_EQ(data->gpus[1].kind, std::string("integrated"));
    }
}

// The disk fixture: three monitored disks, the system disk with the empty setting id. The first two carry a temperature, the third has none.
TEST(panel_snapshot_disk_fixture_has_three_disks)
{
    const std::optional<PanelData> data = Fixture("disk");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK_EQ(data->disks.size(), std::size_t{3});
    if (data->disks.size() == 3) {
        CHECK(data->disks[0].id.empty());
        CHECK(data->disks[0].usedPct.has_value());
        CHECK(data->disks[1].usedPct.has_value());
        CHECK(data->disks[2].usedPct.has_value());
        CHECK(!data->disks[0].tempText.empty());
        CHECK(!data->disks[1].tempText.empty());
        CHECK(data->disks[2].tempText.empty());
    }
}

// The network fixtures differ in the process list and the link: the plain one hides the list with the reason code 9 (needs elevation), the
// elevated one carries its processes.
TEST(panel_snapshot_net_fixtures_differ_in_the_process_list)
{
    const std::optional<PanelData> plain = Fixture("net");
    CHECK(plain.has_value());
    if (plain) {
        CHECK(plain->netProcesses.empty());
        CHECK_EQ(plain->netProcessesReason.value_or(0), 9);
    }
    const std::optional<PanelData> elevated = Fixture("net-elevated");
    CHECK(elevated.has_value());
    if (elevated) {
        CHECK_EQ(elevated->netProcesses.size(), std::size_t{3});
        CHECK(!elevated->netProcessesReason.has_value());
    }
}

// The temperature fixture: the processor temperature is the hero (Normal under its limit of 80), with the ten zones, the three
// fans and the power. The total is a sum and carries its flag, and there is no system power (a desktop).
TEST(panel_snapshot_tmp_fixture_has_zones_fans_and_power)
{
    const std::optional<PanelData> data = Fixture("tmp");
    CHECK(data.has_value());
    if (!data) {
        return;
    }
    CHECK(data->hero.value.has_value());
    CHECK_EQ(static_cast<int>(data->hero.state), 0);
    std::size_t zones = 0;
    std::size_t fans = 0;
    for (const vitalis::PanelText& entry : data->numbers) {
        if (entry.key.rfind("zone_", 0) == 0) {
            ++zones;
        } else if (entry.key.rfind("fan_", 0) == 0) {
            ++fans;
        } else if (entry.key == "power_total") {
            CHECK(entry.sum);
        }
    }
    CHECK_EQ(zones, std::size_t{10});
    CHECK_EQ(fans, std::size_t{3});
    CHECK_EQ(TextOf(data->numbers, "power_total"), std::string("272,6 W"));
    CHECK(TextOf(data->numbers, "power_system").empty());
}

// The size of a rendered panel is the window's size: the width in pixels of 340 DIP at the DPI, and the content height rounded up.
// The renderer uses PanelSizeForDpi, as the window does, so these are the sizes of PanelSizing at each DPI.
TEST(panel_snapshot_size_is_the_panel_sizing_size_at_each_dpi)
{
    const float heights[] = {500.0f, 512.25f, 133.0f};
    for (const unsigned dpi : {96u, 120u, 144u}) {
        for (const float height : heights) {
            const vitalis::PanelSize size = vitalis::PanelSizeForDpi(height, dpi);
            CHECK_EQ(size.width, vitalis::PanelDipsToPixels(vitalis::kPanelWidthDip, dpi));
            CHECK_EQ(size.height, vitalis::PanelHeightToPixels(height, dpi));
        }
    }
    CHECK_EQ(vitalis::PanelSizeForDpi(500.0f, 96).width, 340);
    CHECK_EQ(vitalis::PanelSizeForDpi(500.0f, 120).width, 425);
    CHECK_EQ(vitalis::PanelSizeForDpi(500.0f, 144).width, 510);
    CHECK_EQ(vitalis::PanelSizeForDpi(500.0f, 120).height, 625);
    CHECK_EQ(vitalis::PanelSizeForDpi(512.25f, 120).height, 641);
}
