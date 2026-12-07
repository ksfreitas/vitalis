// Pure parts of the tray context menu. Declarations and the design notes are in TrayMenuModel.h.
#include "TrayMenuModel.h"

namespace vitalis {

std::uint32_t MenuIconCodePoint(MenuIcon icon)
{
    switch (icon) {
    case MenuIcon::Settings:
        return 0xE713u;
    case MenuIcon::About:
        return 0xE946u;
    case MenuIcon::Quit:
        return 0xE711u;
    }
    return 0xE711u;
}

bool LightAppThemeFromValue(std::optional<std::uint32_t> value)
{
    return !value.has_value() || *value != 0;
}

}  // namespace vitalis
