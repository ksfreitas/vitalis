#include "ProcessEmptyText.h"

#include <cstddef>
#include <string>

namespace vitalis {

ProcessEmptyText ProcessEmptyTextFor(const std::string& module, std::size_t rowsWithData)
{
    if (rowsWithData != 0) {
        return ProcessEmptyText::None;
    }
    if (module == "cpu") {
        return ProcessEmptyText::Cpu;
    }
    if (module == "mem") {
        return ProcessEmptyText::Memory;
    }
    if (module == "gpu") {
        return ProcessEmptyText::Gpu;
    }
    if (module == "disk") {
        return ProcessEmptyText::Disk;
    }
    if (module == "net") {
        return ProcessEmptyText::Network;
    }
    return ProcessEmptyText::None;
}

}  // namespace vitalis
