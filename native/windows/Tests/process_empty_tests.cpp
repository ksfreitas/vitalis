// Tests for the empty process card (Platform/ProcessEmptyText): which module shows which line when its process list has no
// row with data. A module without a process card, and a list that has rows, give no line.
#include "TestHarness.h"

#include "Platform/ProcessEmptyText.h"

#include <cstddef>
#include <string>

using vitalis::ProcessEmptyText;
using vitalis::ProcessEmptyTextFor;

TEST(process_empty_gpu_says_no_process_uses_the_gpu)
{
    CHECK(ProcessEmptyTextFor("gpu", 0) == ProcessEmptyText::Gpu);
}

TEST(process_empty_cpu_and_memory_say_no_active_process)
{
    CHECK(ProcessEmptyTextFor("cpu", 0) == ProcessEmptyText::Cpu);
    CHECK(ProcessEmptyTextFor("mem", 0) == ProcessEmptyText::Memory);
}

TEST(process_empty_disk_says_no_process_reads_or_writes)
{
    CHECK(ProcessEmptyTextFor("disk", 0) == ProcessEmptyText::Disk);
}

TEST(process_empty_network_says_no_process_uses_the_network)
{
    CHECK(ProcessEmptyTextFor("net", 0) == ProcessEmptyText::Network);
}

// A list with at least one row with data has no line, whatever the module.
TEST(process_empty_has_no_line_when_a_row_has_data)
{
    CHECK(ProcessEmptyTextFor("gpu", 1) == ProcessEmptyText::None);
    CHECK(ProcessEmptyTextFor("cpu", 4) == ProcessEmptyText::None);
    CHECK(ProcessEmptyTextFor("net", 2) == ProcessEmptyText::None);
}

// The temperature panel has no process card, and an unknown or differently cased code has no line either.
TEST(process_empty_has_no_line_for_other_modules)
{
    CHECK(ProcessEmptyTextFor("tmp", 0) == ProcessEmptyText::None);
    CHECK(ProcessEmptyTextFor("", 0) == ProcessEmptyText::None);
    CHECK(ProcessEmptyTextFor("GPU", 0) == ProcessEmptyText::None);
}
