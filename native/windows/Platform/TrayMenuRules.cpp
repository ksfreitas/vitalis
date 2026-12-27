#include "TrayMenuRules.h"

namespace vitalis {

std::size_t TrayMenuRowAfterKey(TrayMenuKey key, std::optional<std::size_t> focused, std::size_t count)
{
    // count is at least 1, so the last row exists.
    const std::size_t last = count - 1;
    switch (key) {
    case TrayMenuKey::Home:
        return 0;
    case TrayMenuKey::End:
        return last;
    case TrayMenuKey::Down:
        if (!focused.has_value()) {
            return 0;
        }
        return *focused + 1 < count ? *focused + 1 : 0;
    case TrayMenuKey::Up:
        if (!focused.has_value()) {
            return last;
        }
        return *focused == 0 ? last : *focused - 1;
    }
    return 0;
}

TrayMenuRoute TrayMenuShowRoute(bool unavailable, bool hasDispatcher)
{
    if (unavailable) {
        return TrayMenuRoute::Fallback;
    }
    return hasDispatcher ? TrayMenuRoute::Post : TrayMenuRoute::Wait;
}

}  // namespace vitalis
