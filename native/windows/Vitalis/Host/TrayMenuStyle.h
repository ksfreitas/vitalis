#pragma once
// Context menu of the notification-area icons (FR-025, adr/0008). The menu stays a real HMENU shown with
// TrackPopupMenu, so the system draws it and keyboard and screen-reader support come with it. This file
// adds the two things the classic menu lacks on Windows 11: the dark-mode opt-in for popup menus
// (uxtheme.dll, undocumented ordinals 135 and 136) and one icon per item, rendered from the Segoe icon
// font into a 32-bit premultiplied bitmap. The bitmaps exist only while the menu is open.

#include "Platform/Log.h"
#include "Platform/TrayMenuModel.h"

#include <windows.h>

#include <string>
#include <vector>

namespace vitalis::host {

// Dark-mode opt-in for the process's popup menus. The two uxtheme.dll exports are resolved on the first
// Prepare call. A missing export leaves the menu in the classic look and is not an error. UI thread only.
class MenuStyle {
public:
    // log receives one Debug line when an export is missing. It may be null.
    explicit MenuStyle(Log* log);

    // Opts the process into AllowDark (dark where the app theme is dark) and flushes the menu theme. Only the
    // first call does the work. Call before TrackPopupMenu.
    void Prepare();

    // Flushes the menu theme after a system theme or DPI change. Does nothing before the first Prepare.
    void Refresh();

private:
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();

    // Loads uxtheme.dll and resolves both exports. Runs once, from Prepare.
    void Resolve();

    Log* log_;
    bool resolved_ = false;
    bool prepared_ = false;
    SetPreferredAppModeFn setPreferredAppMode_ = nullptr;
    FlushMenuThemesFn flushMenuThemes_ = nullptr;
};

// One item of the context menu: its command id, its text in the app language and its icon.
struct MenuItemSpec {
    UINT id = 0;
    std::wstring text;
    vitalis::MenuIcon icon = vitalis::MenuIcon::Settings;
};

// Owns an HMENU and the item bitmaps it shows. Destroying it destroys the menu first, then the bitmaps.
// The bitmaps are not owned by the menu, so they must outlive it, which this order guarantees.
class ContextMenu {
public:
    // An empty holder: no menu, nothing to release.
    ContextMenu() = default;
    // Takes ownership of menu, which may be nullptr.
    explicit ContextMenu(HMENU menu);
    ~ContextMenu();

    ContextMenu(ContextMenu&& other) noexcept;
    ContextMenu& operator=(ContextMenu&& other) noexcept;
    ContextMenu(const ContextMenu&) = delete;
    ContextMenu& operator=(const ContextMenu&) = delete;

    HMENU Handle() const { return menu_; }

    // Takes ownership of an item bitmap, which is deleted with the menu. nullptr is ignored.
    void AddBitmap(HBITMAP bitmap);

private:
    void Release();

    HMENU menu_ = nullptr;
    std::vector<HBITMAP> bitmaps_;
};

// Builds the context menu with one item per spec, in order. Each icon is rendered at the small icon size of
// the window's display, in the glyph color of the app theme. An item whose icon fails is text-only. The result
// has no handle when the menu itself cannot be created.
ContextMenu BuildContextMenu(HWND window, const std::vector<MenuItemSpec>& items);

}  // namespace vitalis::host
