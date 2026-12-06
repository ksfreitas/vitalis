// Test entry point: runs every test, or only those whose name contains argv[1].
// Pass --list to print test names without running them.
// Pass --update-golden to write the golden PNGs of the tray renderer tests instead of comparing
// (see tools\windows\update-golden.ps1).
#include "TestHarness.h"

#include <cstring>

namespace vitalis_test {
// True while tests.exe runs with --update-golden; golden tests then write their PNGs.
bool g_updateGoldenMode = false;
}  // namespace vitalis_test

int main(int argc, char** argv)
{
    const bool listOnly = argc > 1 && std::strcmp(argv[1], "--list") == 0;
    const bool updateGolden = argc > 1 && std::strcmp(argv[1], "--update-golden") == 0;
    vitalis_test::g_updateGoldenMode = updateGolden;
    std::string filter = (argc > 1 && !listOnly && !updateGolden) ? argv[1] : "";
    if (updateGolden) {
        filter = "tray_renderer_golden";
    }
    return vitalis_test::runTests(filter, listOnly);
}
