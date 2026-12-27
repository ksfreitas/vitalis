#pragma once
// Rules of the tray context menu (ADR 0008) that need no Win32 or XAML, so tests.exe checks them without a display.

#include <cstddef>
#include <optional>

namespace vitalis {

// The keys that move between the rows of the menu.
enum class TrayMenuKey { Up, Down, Home, End };

// The row that takes the focus after key, in a menu of count rows (count > 0). focused is the row that has the focus, if any.
// Down and Up move to the next and the previous row and wrap at either end; with no row focused, Down takes the first and Up
// the last. Home takes the first row and End the last.
std::size_t TrayMenuRowAfterKey(TrayMenuKey key, std::optional<std::size_t> focused, std::size_t count);

// Where a request to show the menu goes.
enum class TrayMenuRoute { Fallback, Wait, Post };

// unavailable: the XAML menu cannot be shown any more (no thread, no runtime, no window, or the thread ended).
// hasDispatcher: the menu thread has started its application. Unavailable wins.
TrayMenuRoute TrayMenuShowRoute(bool unavailable, bool hasDispatcher);

}  // namespace vitalis
