#pragma once
// The line of an empty process card (design ModuleDetails): when a process list has no row with data, its card keeps its
// reserved rows and shows one muted line in the first row, so the card is not blank. Pure: the module code picks the line and
// the shell maps it to its words in the string table.

#include <cstddef>
#include <string>

namespace vitalis {

// Which line of the string table an empty card shows. None: the list has rows, or the module has no process card.
enum class ProcessEmptyText : unsigned char { None, Cpu, Memory, Gpu, Disk, Network };

// The line for a module code ("cpu", "mem", "gpu", "disk" or "net") whose list has rowsWithData rows with data. Only an empty
// list (rowsWithData of 0) gets a line. The codes are case-sensitive, as the core sends them.
ProcessEmptyText ProcessEmptyTextFor(const std::string& module, std::size_t rowsWithData);

}  // namespace vitalis
