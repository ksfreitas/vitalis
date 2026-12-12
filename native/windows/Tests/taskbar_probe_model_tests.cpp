// TaskbarProbeModel tests (Decision 7 of specs/archived/taskbar-widget/architecture.md, ProbeSnapshot in contracts.md).
// The element lists are excerpts of the build 26300 spike (validation/spike/uia-bottom-noautohide-dark.json)
// with the names left out: matching never uses a name, and no name, account or window title is copied here.
#include "TestHarness.h"

#include "Platform/TaskbarProbeModel.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace {

using vitalis::Interpret;
using vitalis::ProbedElement;
using vitalis::ProbeRect;
using vitalis::ProbeResultModel;
using vitalis::ProbeStatus;
using vitalis::ProbeStatusName;
using vitalis::SnapshotGate;

constexpr std::uint32_t kBuild26300 = 26300;
constexpr std::wstring_view kTaskButtonClass = L"Taskbar.TaskListButtonAutomationPeer";
constexpr std::wstring_view kToggleClass = L"ToggleButton";

// An element of the bottom taskbar: top 2100 and height 60 as in the spike, unless a height is given.
ProbedElement Item(std::wstring_view className, std::wstring_view automationId, std::wstring_view controlType,
                   std::int32_t x, std::int32_t width, std::int32_t height = 60)
{
    return ProbedElement{className, automationId, controlType, ProbeRect{x, 2100, width, height}};
}

ProbedElement StartButton()
{
    return Item(kToggleClass, L"StartButton", L"Button", 1452, 56);
}

ProbedElement WidgetsButton(std::int32_t x)
{
    return Item(kToggleClass, L"WidgetsButton", L"Button", x, 190);
}

// The task buttons of the spike have automation ids "Appid: <app>"; the id is a placeholder here.
ProbedElement TaskButton(std::int32_t x)
{
    return Item(kTaskButtonClass, L"Appid: sample", L"Button", x, 55);
}

// The chevron: the first SystemTrayIcon of the spike, at x 3013.
ProbedElement TrayChevron()
{
    return Item(L"SystemTray.NormalButton", L"SystemTrayIcon", L"Button", 3013, 40);
}

// True when all four fields of a rectangle are zero.
bool IsZero(const ProbeRect& rect)
{
    return rect.x == 0 && rect.y == 0 && rect.width == 0 && rect.height == 0;
}

// The spike list in dump order: the taskbar frame, Widgets, Start, the 16 task buttons (x 1508 to 2333, 55 px
// wide, right edge 2388), the tray cluster and the clock, the tray panes and the task-list pane, whose right
// edge (2113) must not be taken for the app area.
std::vector<ProbedElement> SpikeList()
{
    std::vector<ProbedElement> list;
    list.push_back(Item(L"Taskbar.TaskbarFrameAutomationPeer", L"TaskbarFrame", L"Pane", 0, 3840));
    list.push_back(WidgetsButton(8));
    list.push_back(StartButton());
    for (std::int32_t i = 0; i < 16; ++i) {
        list.push_back(TaskButton(1508 + 55 * i));
    }
    list.push_back(TrayChevron());
    list.push_back(Item(L"SystemTray.NormalButton", L"NotifyItemIcon", L"Button", 3053, 40));
    list.push_back(Item(L"SystemTray.AccentButton", L"SystemTrayIcon", L"Button", 3658, 30));
    list.push_back(Item(L"SystemTray.OmniButton", L"SystemTrayIcon", L"Button", 3733, 87));
    list.push_back(Item(L"SystemTray.ShowDesktopButton", L"SystemTrayIcon", L"Button", 3825, 15));
    list.push_back(Item(L"TrayNotifyWnd", L"", L"Pane", 3014, 826));
    list.push_back(Item(L"ReBarWindow32", L"40965", L"Pane", 1451, 662));
    list.push_back(Item(L"MSTaskSwWClass", L"", L"Pane", 1453, 660, 50));
    return list;
}

TEST(TaskbarProbeFindsStartAppAreaAndTray)
{
    const std::vector<ProbedElement> list = SpikeList();
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    // Rectangles come back in whole screen pixels, as the spike measured them.
    CHECK_EQ(result.startRect.x, 1452);
    CHECK_EQ(result.startRect.y, 2100);
    CHECK_EQ(result.startRect.width, 56);
    CHECK_EQ(result.startRect.height, 60);
    // The right edge of the last task button (1508 + 15 * 55 + 55), not the 2113 edge of the task-list pane.
    CHECK_EQ(result.appAreaEnd, 2388);
    // The left edge of the first SystemTrayIcon, the chevron.
    CHECK_EQ(result.trayStart, 3013);
}

TEST(TaskbarProbeAppAreaIsTheRightmostTaskButton)
{
    // The task buttons are listed right to left: the end is the largest right edge, not the last one listed.
    const std::vector<ProbedElement> list = {StartButton(), TaskButton(2333), TaskButton(1508), TrayChevron()};
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.appAreaEnd, 2388);
}

TEST(TaskbarProbeNoTaskButtonsAppAreaEndsAtStartOrWidgets)
{
    // Widgets to the left of Start: the end is the right edge of Start (1508).
    const std::vector<ProbedElement> withWidgets = {WidgetsButton(8), StartButton(), TrayChevron()};
    const ProbeResultModel left = Interpret(withWidgets, kBuild26300);
    CHECK(left.status == ProbeStatus::Ok);
    CHECK_EQ(left.appAreaEnd, 1508);

    // Start only: the end is the right edge of Start.
    const std::vector<ProbedElement> startOnly = {StartButton(), TrayChevron()};
    CHECK_EQ(Interpret(startOnly, kBuild26300).appAreaEnd, 1508);

    // Synthetic: Widgets to the right of Start, so its right edge (1520 + 190) is the end.
    const std::vector<ProbedElement> widgetsRight = {StartButton(), WidgetsButton(1520), TrayChevron()};
    CHECK_EQ(Interpret(widgetsRight, kBuild26300).appAreaEnd, 1710);
}

// The clock of the spike: a SystemTrayIcon at x 3733, to the right of the chevron (x 3013).
ProbedElement ClockElement()
{
    return Item(L"SystemTray.OmniButton", L"SystemTrayIcon", L"Button", 3733, 87);
}

TEST(TaskbarProbeTrayStartIsTheSmallestXWhenTheClockIsListedFirst)
{
    // The clock is listed before the chevron; the tray start is still the smallest x, the chevron at 3013.
    const std::vector<ProbedElement> list = {StartButton(), TaskButton(1508), ClockElement(), TrayChevron()};
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.trayStart, 3013);
    CHECK_EQ(result.trayStartRect.width, 40);
}

TEST(TaskbarProbeTrayStartIsTheSmallestXWhenTheChevronIsListedFirst)
{
    // The same two elements with the chevron first: the result does not depend on the list order.
    const std::vector<ProbedElement> list = {StartButton(), TaskButton(1508), TrayChevron(), ClockElement()};
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.trayStart, 3013);
    CHECK_EQ(result.trayStartRect.width, 40);
}

TEST(TaskbarProbeTrayStartTieAtTheSameXGoesToTheSmallestY)
{
    // Two SystemTrayIcon elements at x 3500: the upper one (y 2000) is the tray start, in either list order.
    const ProbedElement lower =
        ProbedElement{L"SystemTray.NormalButton", L"SystemTrayIcon", L"Button", ProbeRect{3500, 2100, 40, 60}};
    const ProbedElement upper =
        ProbedElement{L"SystemTray.NormalButton", L"SystemTrayIcon", L"Button", ProbeRect{3500, 2000, 40, 60}};

    const std::vector<ProbedElement> lowerFirst = {StartButton(), TaskButton(1508), lower, upper};
    const ProbeResultModel a = Interpret(lowerFirst, kBuild26300);
    CHECK(a.status == ProbeStatus::Ok);
    CHECK_EQ(a.trayStart, 3500);
    CHECK_EQ(a.trayStartRect.y, 2000);

    const std::vector<ProbedElement> upperFirst = {StartButton(), TaskButton(1508), upper, lower};
    const ProbeResultModel b = Interpret(upperFirst, kBuild26300);
    CHECK(b.status == ProbeStatus::Ok);
    CHECK_EQ(b.trayStart, 3500);
    CHECK_EQ(b.trayStartRect.y, 2000);
}

TEST(TaskbarProbeBottomRectsFromTheSpike)
{
    // The spike list: the task buttons run from x 1508 to 2388 on the bottom taskbar (top 2100, height 60).
    const std::vector<ProbedElement> list = SpikeList();
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.appAreaRect.x, 1508);
    CHECK_EQ(result.appAreaRect.y, 2100);
    CHECK_EQ(result.appAreaRect.width, 880);
    CHECK_EQ(result.appAreaRect.height, 60);
    // The tray start is the chevron: its own bounding rectangle, 40 px wide at x 3013.
    CHECK_EQ(result.trayStartRect.x, 3013);
    CHECK_EQ(result.trayStartRect.y, 2100);
    CHECK_EQ(result.trayStartRect.width, 40);
    CHECK_EQ(result.trayStartRect.height, 60);
}

TEST(TaskbarProbeNoTaskButtonsAppAreaRectIsTheUnionOfStartAndWidgets)
{
    // Widgets at x 8 (190 wide) and Start at x 1452 (56 wide): the union runs from x 8 to 1508.
    const std::vector<ProbedElement> withWidgets = {WidgetsButton(8), StartButton(), TrayChevron()};
    const ProbeResultModel left = Interpret(withWidgets, kBuild26300);
    CHECK(left.status == ProbeStatus::Ok);
    CHECK_EQ(left.appAreaRect.x, 8);
    CHECK_EQ(left.appAreaRect.y, 2100);
    CHECK_EQ(left.appAreaRect.width, 1500);
    CHECK_EQ(left.appAreaRect.height, 60);

    // Start only: the union is the Start rectangle.
    const std::vector<ProbedElement> startOnly = {StartButton(), TrayChevron()};
    const ProbeRect startRect = Interpret(startOnly, kBuild26300).appAreaRect;
    CHECK_EQ(startRect.x, 1452);
    CHECK_EQ(startRect.width, 56);

    // Synthetic: Widgets to the right of Start, so the union runs from x 1452 to 1710.
    const std::vector<ProbedElement> widgetsRight = {StartButton(), WidgetsButton(1520), TrayChevron()};
    const ProbeRect rightRect = Interpret(widgetsRight, kBuild26300).appAreaRect;
    CHECK_EQ(rightRect.x, 1452);
    CHECK_EQ(rightRect.width, 258);
}

TEST(TaskbarProbeVerticalTaskButtonsUnionGrowsInHeight)
{
    // Made-up numbers for a taskbar on the left edge (not from the spike). The task buttons are stacked from top to
    // bottom, so the union of the app area grows in height, not in width.
    const std::vector<ProbedElement> list = {
        ProbedElement{L"ToggleButton", L"StartButton", L"Button", ProbeRect{0, 0, 60, 48}},
        ProbedElement{kTaskButtonClass, L"Appid: sample", L"Button", ProbeRect{0, 60, 60, 50}},
        ProbedElement{kTaskButtonClass, L"Appid: sample", L"Button", ProbeRect{0, 110, 60, 50}},
        ProbedElement{kTaskButtonClass, L"Appid: sample", L"Button", ProbeRect{0, 160, 60, 50}},
        ProbedElement{L"SystemTray.NormalButton", L"SystemTrayIcon", L"Button", ProbeRect{0, 1000, 60, 40}},
    };
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    // The union of the three task buttons: top 60, bottom 210, so height 150.
    CHECK_EQ(result.appAreaRect.x, 0);
    CHECK_EQ(result.appAreaRect.y, 60);
    CHECK_EQ(result.appAreaRect.width, 60);
    CHECK_EQ(result.appAreaRect.height, 150);
    // appAreaEnd and trayStart stay horizontal: the right edge (x) and the left edge (x).
    CHECK_EQ(result.appAreaEnd, 60);
    CHECK_EQ(result.trayStart, 0);
    // The tray start sits at the bottom of this taskbar; its rectangle is its own.
    CHECK_EQ(result.trayStartRect.y, 1000);
    CHECK_EQ(result.trayStartRect.height, 40);
}

TEST(TaskbarProbeRectsAreZeroUnlessOk)
{
    std::vector<ProbedElement> list = SpikeList();
    std::erase_if(list, [](const ProbedElement& element) { return element.automationId == L"SystemTrayIcon"; });
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::ElementMissing);
    CHECK(IsZero(result.startRect));
    CHECK(IsZero(result.appAreaRect));
    CHECK(IsZero(result.trayStartRect));
    CHECK_EQ(result.appAreaEnd, 0);
    CHECK_EQ(result.trayStart, 0);
}

TEST(TaskbarProbeMissingTrayGivesElementMissing)
{
    std::vector<ProbedElement> list = SpikeList();
    std::erase_if(list, [](const ProbedElement& element) { return element.automationId == L"SystemTrayIcon"; });
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::ElementMissing);
}

TEST(TaskbarProbeMissingStartGivesElementMissing)
{
    std::vector<ProbedElement> list = SpikeList();
    std::erase_if(list, [](const ProbedElement& element) { return element.automationId == L"StartButton"; });
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::ElementMissing);
}

TEST(TaskbarProbeStartNeedsTheClassAndTheId)
{
    // The same automation id on an element of another class is not the Start button.
    const std::vector<ProbedElement> list = {Item(L"Button", L"StartButton", L"Button", 1452, 56), TrayChevron()};
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::ElementMissing);
}

TEST(TaskbarProbeEmptyListGivesElementMissing)
{
    const std::vector<ProbedElement> list;
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::ElementMissing);
}

TEST(TaskbarProbeOtherBuildsUseTheSameTable)
{
    // No other build was checked: the default is the build 26300 table, so the same list gives the same result.
    const std::vector<ProbedElement> list = SpikeList();
    const ProbeResultModel spike = Interpret(list, kBuild26300);
    const ProbeResultModel other = Interpret(list, 26100);
    CHECK(other.status == spike.status);
    CHECK_EQ(other.startRect.x, spike.startRect.x);
    CHECK_EQ(other.startRect.width, spike.startRect.width);
    CHECK_EQ(other.appAreaEnd, spike.appAreaEnd);
    CHECK_EQ(other.trayStart, spike.trayStart);
}

TEST(TaskbarProbeZeroSizeTaskButtonsAreIgnoredInTheAppArea)
{
    // The task buttons with no width (x 2200) or no height (x 2300) do not extend the app area: it ends at 1563,
    // the right edge of the real button at 1508 (55 wide).
    const std::vector<ProbedElement> list = {
        StartButton(),
        TaskButton(1508),
        Item(kTaskButtonClass, L"Appid: sample", L"Button", 2200, 0),
        Item(kTaskButtonClass, L"Appid: sample", L"Button", 2300, 55, 0),
        TrayChevron(),
    };
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.appAreaEnd, 1563);
    CHECK_EQ(result.appAreaRect.x, 1508);
    CHECK_EQ(result.appAreaRect.width, 55);
}

TEST(TaskbarProbeOnlyZeroSizeTaskButtonsGiveTheStartAndWidgetsFallback)
{
    // The only task button has no width, so the app area is the union of Widgets (x 8, 190 wide) and Start (x 1452).
    const std::vector<ProbedElement> list = {
        WidgetsButton(8),
        StartButton(),
        Item(kTaskButtonClass, L"Appid: sample", L"Button", 1700, 0),
        TrayChevron(),
    };
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.appAreaRect.x, 8);
    CHECK_EQ(result.appAreaRect.width, 1500);
    CHECK_EQ(result.appAreaEnd, 1508);
}

TEST(TaskbarProbeStatusNamesMatchTheContract)
{
    CHECK(ProbeStatusName(ProbeStatus::Ok) == "ok");
    CHECK(ProbeStatusName(ProbeStatus::NoTaskbar) == "no_taskbar");
    CHECK(ProbeStatusName(ProbeStatus::ElementMissing) == "element_missing");
    CHECK(ProbeStatusName(ProbeStatus::Timeout) == "timeout");
    CHECK(ProbeStatusName(ProbeStatus::ComError) == "com_error");
}

TEST(TaskbarProbeSnapshotGateAcceptsTheFirstSnapshot)
{
    SnapshotGate gate;
    CHECK(gate.Accept(7));
}

TEST(TaskbarProbeSnapshotGateDropsAStaleSequence)
{
    SnapshotGate gate;
    CHECK(gate.Accept(5));
    CHECK(!gate.Accept(4));
    // A dropped snapshot does not move the mark: 4 is still stale.
    CHECK(!gate.Accept(4));
    // A sequence equal to the last accepted one is not older, so it is accepted.
    CHECK(gate.Accept(5));
    CHECK(gate.Accept(6));
}

}  // namespace
