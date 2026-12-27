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
using vitalis::ProbeSettle;
using vitalis::ProbeStatus;
using vitalis::ProbeStatusName;
using vitalis::ProbeWaitMs;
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

// A reading with status ok and the given Start, app area and tray start rectangles.
ProbeResultModel OkReading(ProbeRect start, ProbeRect appArea, ProbeRect trayStart)
{
    ProbeResultModel model;
    model.status = ProbeStatus::Ok;
    model.startRect = start;
    model.appAreaRect = appArea;
    model.trayStartRect = trayStart;
    return model;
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

TEST(TaskbarProbeNoTaskButtonsAppAreaEndsAtStart)
{
    // The Widgets button is not part of the app area: with no task button the end is the right edge of Start (1508).
    const std::vector<ProbedElement> withWidgets = {WidgetsButton(8), StartButton(), TrayChevron()};
    const ProbeResultModel left = Interpret(withWidgets, kBuild26300);
    CHECK(left.status == ProbeStatus::Ok);
    CHECK_EQ(left.appAreaEnd, 1508);

    // Start only: the end is the right edge of Start.
    const std::vector<ProbedElement> startOnly = {StartButton(), TrayChevron()};
    CHECK_EQ(Interpret(startOnly, kBuild26300).appAreaEnd, 1508);

    // Synthetic: Widgets to the right of Start does not move the end.
    const std::vector<ProbedElement> widgetsRight = {StartButton(), WidgetsButton(1520), TrayChevron()};
    CHECK_EQ(Interpret(widgetsRight, kBuild26300).appAreaEnd, 1508);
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

TEST(TaskbarProbeNoTaskButtonsAppAreaRectIsTheStartButton)
{
    // With no task button the app area is the Start button alone, whatever the Widgets button does.
    const std::vector<ProbedElement> withWidgets = {WidgetsButton(8), StartButton(), TrayChevron()};
    const ProbeResultModel left = Interpret(withWidgets, kBuild26300);
    CHECK(left.status == ProbeStatus::Ok);
    CHECK_EQ(left.appAreaRect.x, 1452);
    CHECK_EQ(left.appAreaRect.y, 2100);
    CHECK_EQ(left.appAreaRect.width, 56);
    CHECK_EQ(left.appAreaRect.height, 60);

    // Start only: the same rectangle.
    const std::vector<ProbedElement> startOnly = {StartButton(), TrayChevron()};
    const ProbeRect startRect = Interpret(startOnly, kBuild26300).appAreaRect;
    CHECK_EQ(startRect.x, 1452);
    CHECK_EQ(startRect.y, 2100);
    CHECK_EQ(startRect.width, 56);
    CHECK_EQ(startRect.height, 60);

    // Synthetic: Widgets to the right of Start is not part of the app area either.
    const std::vector<ProbedElement> widgetsRight = {StartButton(), WidgetsButton(1520), TrayChevron()};
    const ProbeRect rightRect = Interpret(widgetsRight, kBuild26300).appAreaRect;
    CHECK_EQ(rightRect.x, 1452);
    CHECK_EQ(rightRect.y, 2100);
    CHECK_EQ(rightRect.width, 56);
    CHECK_EQ(rightRect.height, 60);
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

TEST(TaskbarProbeOnlyZeroSizeTaskButtonsGiveTheStartFallback)
{
    // The only task button has no width, so the app area is the Start button alone; Widgets is not part of it.
    const std::vector<ProbedElement> list = {
        WidgetsButton(8),
        StartButton(),
        Item(kTaskButtonClass, L"Appid: sample", L"Button", 1700, 0),
        TrayChevron(),
    };
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.appAreaRect.x, 1452);
    CHECK_EQ(result.appAreaRect.width, 56);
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

TEST(TaskbarProbeSettleAsksForAMoreReadingAfterTheFirstOkReading)
{
    // The first ok reading cannot settle the run: there is no earlier reading to compare it with.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
}

TEST(TaskbarProbeSettleStopsAfterTwoEqualReadings)
{
    // Two ok readings with the same three rectangles settle the run: the second one returns false.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    CHECK(!settle.After(OkReading(start, appArea, tray)));
}

TEST(TaskbarProbeSettleStopsAtTheReadLimitWhenTheReadingsKeepMoving)
{
    // The app area moves on every reading, so the run never settles; the last allowed reading ends it.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    for (std::uint32_t i = 0; i < vitalis::kProbeSettleMaxReads; ++i) {
        const ProbeRect appArea{1400 + static_cast<std::int32_t>(i), 2100, 990, 60};
        CHECK(settle.After(OkReading(start, appArea, tray)) == (i + 1 < vitalis::kProbeSettleMaxReads));
    }
}

TEST(TaskbarProbeSettleNotOkReadingEndsTheRunUntilBegin)
{
    // A reading that is not ok ends the run; the next Begin() starts a new one.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    ProbeResultModel missing;
    missing.status = ProbeStatus::ElementMissing;
    CHECK(!settle.After(missing));
    settle.Begin();
    CHECK(settle.After(OkReading(start, appArea, tray)));
}

TEST(TaskbarProbeSettleEndedRunDoesNotAskAgainWithoutBegin)
{
    // A run ended by two equal readings stays ended until the next Begin(). A fresh settle has no run at all.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    CHECK(!settle.After(OkReading(start, appArea, tray)));
    CHECK(!settle.After(OkReading(start, appArea, tray)));

    ProbeSettle fresh;
    CHECK(!fresh.After(OkReading(start, appArea, tray)));
}

TEST(TaskbarProbeSettleConstantsAreTheIntervalAndTheReadLimit)
{
    // The probe settle waits 150 ms between readings and takes at most 8 readings.
    CHECK_EQ(vitalis::kProbeSettleIntervalMs, 150u);
    CHECK_EQ(vitalis::kProbeSettleMaxReads, 8u);
}

TEST(TaskbarProbeSettleKeepsGoingWhenOnlyTheStartMoves)
{
    // A move of the Start button alone is a change: the run goes on until two equal readings.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    const ProbeRect movedStart{1369, 2100, 56, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    CHECK(settle.After(OkReading(movedStart, appArea, tray)));
    CHECK(!settle.After(OkReading(movedStart, appArea, tray)));
}

TEST(TaskbarProbeSettleKeepsGoingWhenOnlyTheTrayStartMoves)
{
    // A move of the tray start alone is a change: the run goes on until two equal readings.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    const ProbeRect movedTray{2963, 2100, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    CHECK(settle.After(OkReading(start, appArea, movedTray)));
    CHECK(!settle.After(OkReading(start, appArea, movedTray)));
}

TEST(TaskbarProbeSettleKeepsGoingWhenOnlyAWidthOrAYChanges)
{
    // A changed width of the app area, or a changed y of the tray start, each keeps the run going.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    const ProbeRect widerAppArea{1453, 2100, 1045, 60};
    const ProbeRect lowerTray{3003, 2101, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    CHECK(settle.After(OkReading(start, widerAppArea, tray)));
    CHECK(!settle.After(OkReading(start, widerAppArea, tray)));

    settle.Begin();
    CHECK(settle.After(OkReading(start, appArea, tray)));
    CHECK(settle.After(OkReading(start, appArea, lowerTray)));
    CHECK(!settle.After(OkReading(start, appArea, lowerTray)));
}

TEST(TaskbarProbeSettleBeginInARunResetsTheReadCount)
{
    // A Begin() in the middle of a run starts the count again, so the read limit applies to the new run only.
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    for (std::uint32_t i = 0; i < 5u; ++i) {
        const ProbeRect appArea{1400 + static_cast<std::int32_t>(i), 2100, 990, 60};
        CHECK(settle.After(OkReading(start, appArea, tray)));
    }

    settle.Begin();
    for (std::uint32_t i = 0; i < vitalis::kProbeSettleMaxReads; ++i) {
        const ProbeRect appArea{1500 + static_cast<std::int32_t>(i), 2100, 990, 60};
        CHECK(settle.After(OkReading(start, appArea, tray)) == (i + 1 < vitalis::kProbeSettleMaxReads));
    }
}

TEST(TaskbarProbeSettleBeginInARunForgetsThePreviousReading)
{
    // The first reading of a new run has nothing to compare with, even if it equals the reading before Begin().
    ProbeSettle settle;
    settle.Begin();
    const ProbeRect start{1397, 2100, 56, 60};
    const ProbeRect appArea{1453, 2100, 990, 60};
    const ProbeRect tray{3003, 2100, 40, 60};
    CHECK(settle.After(OkReading(start, appArea, tray)));
    settle.Begin();
    CHECK(settle.After(OkReading(start, appArea, tray)));
}

TEST(TaskbarProbeWaitIsInfiniteWhenNothingIsDue)
{
    // Nothing is due without a pending event or a settle reading; a debounce time alone is ignored.
    CHECK_EQ(ProbeWaitMs(1000, false, 0, 0), vitalis::kProbeWaitInfinite);
    CHECK_EQ(ProbeWaitMs(1000, false, 1100, 0), vitalis::kProbeWaitInfinite);
}

TEST(TaskbarProbeWaitWaitsForTheDebounce)
{
    // A pending event waits for its debounce time: 100 ms ahead at 1000 ms, and due at 1100 ms.
    CHECK_EQ(ProbeWaitMs(1000, true, 1100, 0), 100u);
    CHECK_EQ(ProbeWaitMs(1200, true, 1100, 0), 0u);
}

TEST(TaskbarProbeWaitWaitsForTheSettleReading)
{
    // A settle reading due at 1150 ms, with no debounce: 150 ms ahead at 1000 ms, and due at 1150 ms.
    CHECK_EQ(ProbeWaitMs(1000, false, 0, 1150), 150u);
    CHECK_EQ(ProbeWaitMs(1200, false, 0, 1150), 0u);
}

TEST(TaskbarProbeWaitTakesTheEarlierDueTime)
{
    // The wait ends at whichever due time comes first: the settle reading at 1050 ms, then the debounce at 1030 ms.
    CHECK_EQ(ProbeWaitMs(1000, true, 1100, 1050), 50u);
    CHECK_EQ(ProbeWaitMs(1000, true, 1030, 1150), 30u);
}

TEST(TaskbarProbeWidgetsRectIsTheDrawnWidgetsButton)
{
    const std::vector<ProbedElement> list = {WidgetsButton(8), StartButton(), TrayChevron()};
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK_EQ(result.widgetsRect.x, 8);
    CHECK_EQ(result.widgetsRect.y, 2100);
    CHECK_EQ(result.widgetsRect.width, 190);
    CHECK_EQ(result.widgetsRect.height, 60);
    // The layout of the spike of 2026-12-10 has the button at the same place.
    const std::vector<ProbedElement> spike = SpikeList();
    CHECK_EQ(Interpret(spike, kBuild26300).widgetsRect.x, 8);
}

TEST(TaskbarProbeWidgetsRectIsZeroWithoutADrawnButton)
{
    const std::vector<ProbedElement> absent = {StartButton(), TrayChevron()};
    CHECK(IsZero(Interpret(absent, kBuild26300).widgetsRect));

    const std::vector<ProbedElement> noWidth = {Item(kToggleClass, L"WidgetsButton", L"Button", 8, 0), StartButton(),
                                                TrayChevron()};
    CHECK(IsZero(Interpret(noWidth, kBuild26300).widgetsRect));

    const std::vector<ProbedElement> noHeight = {Item(kToggleClass, L"WidgetsButton", L"Button", 8, 190, 0),
                                                 StartButton(), TrayChevron()};
    CHECK(IsZero(Interpret(noHeight, kBuild26300).widgetsRect));
}

// Measured on 2026-12-27 on build 26300, Widgets off (specs/archived/taskbar-widget-left-position/validation).
TEST(TaskbarProbeMeasuredCenteredTaskbar)
{
    const std::vector<ProbedElement> list = {
        Item(kToggleClass, L"StartButton", L"Button", 1424, 56),
        Item(kTaskButtonClass, L"Appid: sample", L"Button", 1481, 935),
        Item(L"SystemTray.NormalButton", L"SystemTrayIcon", L"Button", 2923, 40),
    };
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.startRect.x, 1424);
    CHECK_EQ(result.appAreaEnd, 2416);
    CHECK_EQ(result.trayStart, 2923);
    CHECK(IsZero(result.widgetsRect));
    CHECK(result.centered);
}

TEST(TaskbarProbeMeasuredLeftAlignedTaskbar)
{
    const std::vector<ProbedElement> list = {
        Item(kToggleClass, L"StartButton", L"Button", 0, 69),
        Item(kTaskButtonClass, L"Appid: sample", L"Button", 68, 935),
        Item(L"SystemTray.NormalButton", L"SystemTrayIcon", L"Button", 2923, 40),
    };
    const ProbeResultModel result = Interpret(list, kBuild26300);
    CHECK(result.status == ProbeStatus::Ok);
    CHECK_EQ(result.startRect.x, 0);
    CHECK_EQ(result.startRect.width, 69);
    CHECK_EQ(result.appAreaEnd, 1003);
}

TEST(TaskbarProbeSettleKeepsGoingWhenOnlyTheWidgetsRectMoves)
{
    ProbeSettle settle;
    settle.Begin();
    ProbeResultModel first = OkReading(ProbeRect{1397, 2100, 56, 60}, ProbeRect{1453, 2100, 990, 60},
                                       ProbeRect{3003, 2100, 40, 60});
    first.widgetsRect = ProbeRect{8, 2100, 190, 60};
    ProbeResultModel moved = first;
    moved.widgetsRect = ProbeRect{9, 2100, 190, 60};
    CHECK(settle.After(first));
    CHECK(settle.After(moved));
    CHECK(!settle.After(moved));
}

TEST(TaskbarProbeSettleKeepsGoingWhenOnlyTheAlignmentChanges)
{
    ProbeSettle settle;
    settle.Begin();
    const ProbeResultModel first = OkReading(ProbeRect{1397, 2100, 56, 60}, ProbeRect{1453, 2100, 990, 60},
                                             ProbeRect{3003, 2100, 40, 60});
    ProbeResultModel leftAligned = first;
    leftAligned.centered = false;
    CHECK(settle.After(first));
    CHECK(settle.After(leftAligned));
    CHECK(!settle.After(leftAligned));
}

// A reading with the settle rectangles, a drawn Widgets button and the centered taskbar, for the layout comparison.
ProbeResultModel LayoutReading()
{
    ProbeResultModel model = OkReading(ProbeRect{1397, 2100, 56, 60}, ProbeRect{1453, 2100, 990, 60},
                                       ProbeRect{3003, 2100, 40, 60});
    model.widgetsRect = ProbeRect{8, 2100, 190, 60};
    model.centered = true;
    return model;
}

// SameProbeLayout compares the Start, app area and tray start rectangles, the Widgets rectangle and the centered flag.
TEST(TaskbarProbeSameLayoutOfIdenticalReadings)
{
    const ProbeResultModel first = LayoutReading();
    const ProbeResultModel second = LayoutReading();
    CHECK(vitalis::SameProbeLayout(first, second));
}

TEST(TaskbarProbeSameLayoutDiffersWhenOnlyCenteredChanges)
{
    const ProbeResultModel first = LayoutReading();
    ProbeResultModel second = LayoutReading();
    second.centered = false;
    CHECK(!vitalis::SameProbeLayout(first, second));
}

TEST(TaskbarProbeSameLayoutDiffersWhenOnlyWidgetsRectChanges)
{
    const ProbeResultModel first = LayoutReading();
    ProbeResultModel second = LayoutReading();
    second.widgetsRect = ProbeRect{9, 2100, 190, 60};
    CHECK(!vitalis::SameProbeLayout(first, second));
}

TEST(TaskbarProbeSameLayoutDiffersWhenOnlyTrayStartRectChanges)
{
    const ProbeResultModel first = LayoutReading();
    ProbeResultModel second = LayoutReading();
    second.trayStartRect = ProbeRect{2963, 2100, 40, 60};
    CHECK(!vitalis::SameProbeLayout(first, second));
}

}  // namespace
