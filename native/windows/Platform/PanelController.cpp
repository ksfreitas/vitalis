#include "PanelController.h"

namespace vitalis {
namespace {

PanelCommand Open(const std::string& module, std::uint16_t slot, bool activate)
{
    PanelCommand command;
    command.kind = PanelCommandKind::Open;
    command.module = module;
    command.slot = slot;
    command.activate = activate;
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

PanelCommand StartCloseTimer()
{
    PanelCommand command;
    command.kind = PanelCommandKind::StartCloseTimer;
    command.delayMs = PanelController::kCloseDelayMs;
    return command;
}

}  // namespace

std::vector<PanelCommand> PanelController::IconPopupOpen(const std::string& module, std::uint16_t slot)
{
    iconHover_ = true;
    std::vector<PanelCommand> commands;
    if (!open_) {
        open_ = true;
        activated_ = false;
        module_ = module;
        slot_ = slot;
        commands.push_back(Open(module, slot, false));
        return commands;
    }
    // The pointer is back on an icon: a pending close is cancelled.
    if (closePending_) {
        closePending_ = false;
        commands.push_back(Simple(PanelCommandKind::CancelCloseTimer));
    }
    if (module != module_ || slot != slot_) {
        module_ = module;
        slot_ = slot;
        commands.push_back(Switch(module, slot));
    }
    return commands;
}

std::vector<PanelCommand> PanelController::IconPopupClose(bool pointerOnIndicator)
{
    iconHover_ = pointerOnIndicator;
    if (pointerOnIndicator) {
        // A late close of an earlier icon: the pointer is on an indicator, and the open of that indicator decides the panel.
        if (closePending_) {
            closePending_ = false;
            return {Simple(PanelCommandKind::CancelCloseTimer)};
        }
        return {};
    }
    if (open_ && !panelHover_ && !closePending_) {
        closePending_ = true;
        return {StartCloseTimer()};
    }
    return {};
}

std::vector<PanelCommand> PanelController::PanelMouseEnter()
{
    if (!open_) {
        return {};
    }
    panelHover_ = true;
    if (closePending_) {
        closePending_ = false;
        return {Simple(PanelCommandKind::CancelCloseTimer)};
    }
    return {};
}

std::vector<PanelCommand> PanelController::PanelMouseLeave()
{
    if (!open_) {
        return {};
    }
    panelHover_ = false;
    if (!iconHover_ && !closePending_) {
        closePending_ = true;
        return {StartCloseTimer()};
    }
    return {};
}

std::vector<PanelCommand> PanelController::KeySelect(const std::string& module, std::uint16_t slot)
{
    if (!open_) {
        open_ = true;
        activated_ = true;
        module_ = module;
        slot_ = slot;
        return {Open(module, slot, true)};
    }
    std::vector<PanelCommand> commands;
    // Keyboard use keeps the panel open: a pending close is cancelled.
    if (closePending_) {
        closePending_ = false;
        commands.push_back(Simple(PanelCommandKind::CancelCloseTimer));
    }
    if (module != module_ || slot != slot_) {
        module_ = module;
        slot_ = slot;
        commands.push_back(Switch(module, slot));
    }
    if (!activated_) {
        activated_ = true;
        commands.push_back(Simple(PanelCommandKind::Activate));
    }
    return commands;
}

std::vector<PanelCommand> PanelController::Select(const std::string& module, std::uint16_t slot)
{
    return KeySelect(module, slot);
}

std::vector<PanelCommand> PanelController::Escape()
{
    if (!open_) {
        return {};
    }
    ResetPanel();
    return {Simple(PanelCommandKind::Close)};
}

std::vector<PanelCommand> PanelController::TimerFired()
{
    if (!closePending_) {
        return {};
    }
    closePending_ = false;
    // Defensive: a pending close is always cancelled when either part is hovered again.
    if (!open_ || iconHover_ || panelHover_) {
        return {};
    }
    ResetPanel();
    return {Simple(PanelCommandKind::Close)};
}

void PanelController::ResetPanel()
{
    open_ = false;
    activated_ = false;
    panelHover_ = false;
    closePending_ = false;
    module_.clear();
    slot_ = 0;
}

}  // namespace vitalis
