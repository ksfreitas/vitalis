#include "PanelContentFactory.h"

#include "BatteryPanelContent.h"
#include "CpuPanelContent.h"
#include "DiskPanelContent.h"
#include "GpuPanelContent.h"
#include "MemoryPanelContent.h"
#include "NetworkPanelContent.h"
#include "PlaceholderPanelContent.h"
#include "TemperaturePanelContent.h"

#include <utility>

namespace vitalis {

std::unique_ptr<IPanelContent> CreatePanelContent(const std::string& module)
{
    std::unique_ptr<IPanelContent> content;
    // One line per module. Disk, Network and GPU are added here as their layouts land.
    if (module == "cpu") {
        content = std::make_unique<CpuPanelContent>();
    } else if (module == "mem") {
        content = std::make_unique<MemoryPanelContent>();
    } else if (module == "tmp") {
        content = std::make_unique<TemperaturePanelContent>();
    } else if (module == "bat") {
        content = std::make_unique<BatteryPanelContent>();
    } else if (module == "disk") {
        content = std::make_unique<DiskPanelContent>();
    } else if (module == "net") {
        content = std::make_unique<NetworkPanelContent>();
    } else if (module == "gpu") {
        content = std::make_unique<GpuPanelContent>();
    } else {
        content = std::make_unique<PlaceholderPanelContent>();
    }
    content->SetModule(module);
    return content;
}

}  // namespace vitalis
