// Tests of the string id of an empty process card (Vitalis/Panels/PanelWording.h, ProcessEmptyWordId): each module names its own
// line (panel.<module>.processes.empty), and a kind without a line gives no id. The ids are the generated ones of the string table.
#include "TestHarness.h"

#include "Platform/ProcessEmptyText.h"
#include "StringIds.h"
#include "Vitalis/Panels/PanelWording.h"

using vitalis::ProcessEmptyText;
using vitalis::panels::ProcessEmptyWordId;

TEST(process_empty_word_ids_name_each_module)
{
    CHECK_EQ(ProcessEmptyWordId(ProcessEmptyText::Cpu), static_cast<unsigned>(vitalis::strings::IDS_PANEL_CPU_PROCESSES_EMPTY));
    CHECK_EQ(ProcessEmptyWordId(ProcessEmptyText::Memory), static_cast<unsigned>(vitalis::strings::IDS_PANEL_MEM_PROCESSES_EMPTY));
    CHECK_EQ(ProcessEmptyWordId(ProcessEmptyText::Gpu), static_cast<unsigned>(vitalis::strings::IDS_PANEL_GPU_PROCESSES_EMPTY));
    CHECK_EQ(ProcessEmptyWordId(ProcessEmptyText::Disk), static_cast<unsigned>(vitalis::strings::IDS_PANEL_DISK_PROCESSES_EMPTY));
    CHECK_EQ(ProcessEmptyWordId(ProcessEmptyText::Network), static_cast<unsigned>(vitalis::strings::IDS_PANEL_NET_PROCESSES_EMPTY));
}

TEST(process_empty_word_id_is_zero_without_a_line)
{
    CHECK_EQ(ProcessEmptyWordId(ProcessEmptyText::None), 0u);
}

// The GPU, disk and network lines are different texts, so their ids differ pairwise. The CPU and memory ids are checked by
// the first test only, not compared here.
TEST(process_empty_word_ids_differ_between_gpu_disk_and_network)
{
    CHECK(ProcessEmptyWordId(ProcessEmptyText::Gpu) != ProcessEmptyWordId(ProcessEmptyText::Disk));
    CHECK(ProcessEmptyWordId(ProcessEmptyText::Disk) != ProcessEmptyWordId(ProcessEmptyText::Network));
    CHECK(ProcessEmptyWordId(ProcessEmptyText::Gpu) != ProcessEmptyWordId(ProcessEmptyText::Network));
}
