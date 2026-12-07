#include "PanelContentFactory.h"

#include "CpuPanelContent.h"
#include "DiskPanelContent.h"
#include "GpuPanelContent.h"
#include "MemoryPanelContent.h"
#include "NetworkPanelContent.h"
#include "PanelModules.h"
#include "PlaceholderPanelContent.h"
#include "TemperaturePanelContent.h"

#include <utility>

namespace vitalis {

std::unique_ptr<IPanelContent> CreatePanelContent(const std::string& module)
{
    std::unique_ptr<IPanelContent> content;
    // One case per layout (PanelModules.h). Disk, Network and GPU are added here as their layouts land.
    switch (panels::LayoutFor(module)) {
    case panels::ModuleLayout::Cpu:
        content = std::make_unique<CpuPanelContent>();
        break;
    case panels::ModuleLayout::Memory:
        content = std::make_unique<MemoryPanelContent>();
        break;
    case panels::ModuleLayout::Temperature:
        content = std::make_unique<TemperaturePanelContent>();
        break;
    case panels::ModuleLayout::Disk:
        content = std::make_unique<DiskPanelContent>();
        break;
    case panels::ModuleLayout::Network:
        content = std::make_unique<NetworkPanelContent>();
        break;
    case panels::ModuleLayout::Gpu:
        content = std::make_unique<GpuPanelContent>();
        break;
    case panels::ModuleLayout::Placeholder:
        content = std::make_unique<PlaceholderPanelContent>();
        break;
    }
    content->SetModule(module);
    return content;
}

}  // namespace vitalis
