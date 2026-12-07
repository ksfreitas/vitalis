#pragma once
// The panel layout of each module code (PanelContentFactory.cpp). A code without a layout, including a removed
// module, gets the placeholder. Header only, with no window and no Direct2D, so tests.exe can compile it
// (Tests/panel_module_tests.cpp).

#include <string_view>

namespace vitalis::panels {

enum class ModuleLayout { Cpu, Memory, Temperature, Disk, Network, Gpu, Placeholder };

inline ModuleLayout LayoutFor(std::string_view module)
{
    if (module == "cpu") {
        return ModuleLayout::Cpu;
    }
    if (module == "mem") {
        return ModuleLayout::Memory;
    }
    if (module == "tmp") {
        return ModuleLayout::Temperature;
    }
    if (module == "disk") {
        return ModuleLayout::Disk;
    }
    if (module == "net") {
        return ModuleLayout::Network;
    }
    if (module == "gpu") {
        return ModuleLayout::Gpu;
    }
    return ModuleLayout::Placeholder;
}

}  // namespace vitalis::panels
