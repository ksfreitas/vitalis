#pragma once
// Module code to panel content. A module gets its layout by one line in CreatePanelContent; a module without a
// layout yet gets PlaceholderPanelContent. Every content receives its module code through SetModule.

#include "IPanelContent.h"

#include <memory>
#include <string>

namespace vitalis {

std::unique_ptr<IPanelContent> CreatePanelContent(const std::string& module);

}  // namespace vitalis
