// Tests for the module to panel layout mapping (Vitalis/Panels/PanelModules.h): every module with a layout gets
// its own panel, and a removed or unknown module gets the placeholder, as PanelContentFactory uses it.
#include "TestHarness.h"

#include "Vitalis/Panels/PanelModules.h"

namespace {

namespace panels = vitalis::panels;

}  // namespace

TEST(panel_module_known_modules_have_their_layouts)
{
    CHECK(panels::LayoutFor("cpu") == panels::ModuleLayout::Cpu);
    CHECK(panels::LayoutFor("mem") == panels::ModuleLayout::Memory);
    CHECK(panels::LayoutFor("tmp") == panels::ModuleLayout::Temperature);
    CHECK(panels::LayoutFor("disk") == panels::ModuleLayout::Disk);
    CHECK(panels::LayoutFor("net") == panels::ModuleLayout::Network);
    CHECK(panels::LayoutFor("gpu") == panels::ModuleLayout::Gpu);
}

TEST(panel_module_bat_is_not_a_panel_module)
{
    // The 'bat' module is gone from the Windows shell: it gets the placeholder, the same as any unknown code.
    CHECK(panels::LayoutFor("bat") == panels::ModuleLayout::Placeholder);
    CHECK(panels::LayoutFor("bat") == panels::LayoutFor("unknown"));
    CHECK(panels::LayoutFor("") == panels::ModuleLayout::Placeholder);
}
