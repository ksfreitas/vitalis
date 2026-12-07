#pragma once
// The process card of the Network panel (ADR 0009, ADR 0010): whether it is shown, and the text of its rows. Pure: the core
// ranks the processes and formats their rates; the shell keeps the order it was sent in and draws the words of its string table.

#include "CoreJson.h"

#include <cstddef>
#include <string>
#include <vector>

namespace vitalis {

// True when the card is shown: the core sent the list (the "processes" key, even as an empty list) and no processes_reason
// hides it. Without elevation the core sends the reason and no list (contracts.md), so the card is not shown.
bool ShowNetProcessCard(const PanelData& data);

// One row of the card: the process name, its download text and its upload text, as the core formats them. A direction the
// core left out shows the em dash, so the column is never empty.
struct NetProcessLine {
    std::wstring name;
    std::wstring received;  // the download, e.g. "2 MiB/s"
    std::wstring sent;      // the upload, e.g. "1 MiB/s"
};

// The rows of the card in the core's order, at most maxRows (the reserved rows of the card). An empty list gives no rows.
std::vector<NetProcessLine> NetProcessLines(const PanelData& data, std::size_t maxRows);

}  // namespace vitalis
