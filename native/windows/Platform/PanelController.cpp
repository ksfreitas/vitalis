#include "PanelController.h"

namespace vitalis {
namespace {

PanelCommand Open(const std::string& module, std::uint16_t slot)
{
    PanelCommand command;
    command.kind = PanelCommandKind::Open;
    command.module = module;
    command.slot = slot;
    return command;
}

PanelCommand Switch(const std::string& module, std::uint16_t slot)
{
    PanelCommand command;
    command.kind = PanelCommandKind::Switch;
    command.module = module;
    command.slot = slot;
    return command;
}

PanelCommand Simple(PanelCommandKind kind)
{
    PanelCommand command;
    command.kind = kind;
    return command;
}

}  // namespace

std::vector<PanelCommand> PanelController::Select(const std::string& module, std::uint16_t slot, std::uint64_t nowMs)
{
    if (open_) {
        if (slot == slot_) {
            // The same indicator again: the toggle closes the panel.
            ResetPanel();
            return {Simple(PanelCommandKind::Close)};
        }
        module_ = module;
        slot_ = slot;
        return {Switch(module, slot), Simple(PanelCommandKind::Activate)};
    }
    if (closedByDeactivation_ && slot == closedSlot_ && nowMs - closedAtMs_ < kToggleWindowMs) {
        // The click that closed this panel by deactivation: consumed, no reopen. The record is not cleared, so every
        // NIN_SELECT of the slot within kToggleWindowMs is consumed.
        return {};
    }
    closedByDeactivation_ = false;
    open_ = true;
    module_ = module;
    slot_ = slot;
    return {Open(module, slot)};
}

std::vector<PanelCommand> PanelController::Deactivate(std::uint64_t nowMs)
{
    if (!open_) {
        return {};
    }
    closedByDeactivation_ = true;
    closedSlot_ = slot_;
    closedAtMs_ = nowMs;
    ResetPanel();
    return {Simple(PanelCommandKind::Close)};
}

std::vector<PanelCommand> PanelController::Escape()
{
    if (!open_) {
        return {};
    }
    ResetPanel();
    return {Simple(PanelCommandKind::Close)};
}

void PanelController::AbandonOpen()
{
    ResetPanel();
}

void PanelController::ResetPanel()
{
    open_ = false;
    module_.clear();
    slot_ = 0;
}

}  // namespace vitalis
