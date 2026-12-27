# Feature Specification: Taskbar mode as the Windows default, left position and missing Settings icons

**Feature Branch**: `taskbar-widget-left-position`
**Input**: Owner request of 2026-12-27, typed in the conversation. Four items: promote the Windows taskbar mode to the default of new installations, add the missing icon of the Display card, add a left position for the taskbar widget, and add the missing icon of the Listed processes card after checking macOS.

## Context and Understanding

Version 0.1.1 added a Windows 11 display mode that draws the indicators as one widget on the taskbar. It is labeled experimental and is off by default. The owner now wants it to be the normal way to use Vitalis on Windows.

What is missing today:

- **The default and the label hold the mode back.** `display_mode` defaults to `tray` (`crates/vitalis-core/src/settings.rs:378`), and Settings calls the other option "Taskbar (experimental)" (`native/windows/Strings/en-US/Settings.General.resw:44` and `:50`, with the pt-BR pair on the same lines).
- **The widget has one position.** It sits beside the notification area, in the span between the last app button and the tray (`native/windows/Platform/TaskbarGeometry.cpp:56-75`). On a centered taskbar, the large free area at the left cannot be used.
- **Two General cards have no icon on Windows.** Display and Listed processes reserve the icon column and leave it empty (`native/windows/VitalisSettings/GeneralPage.xaml.cpp:435` and `:445`). The design package says that every card has one (`design/vitalis-design-system/components/WindowsSettings/README.md:9`).

Result of the macOS check: Listed processes has no icon there either (`native/macos/Vitalis/Settings/GeneralPage.swift:184`), but neither does any other row of the General page. On macOS, only the sidebar, the disk rows and the menu bar item rows have a leading picture, and the design preview of the macOS settings draws its rows without icons. It is the pattern of that platform, not a gap of one row. macOS has no Display setting.

## Feature Description

On Windows 11, a person who installs Vitalis for the first time sees the indicators on the taskbar, with nothing to configure. A person with saved settings keeps the mode they have. The mode is no longer called experimental.

In taskbar mode, the person chooses the side of the widget. At the right, it stays beside the notification area, as today. At the left, it starts at the left end of the taskbar or, when the Windows Widgets button is there, right after that button. Both positions follow the taskbar in the same way: the widget never covers a button, it drops indicators when room is short, and it brings them back when there is room.

Every card of the Windows General page has an icon in the Vitalis style, including the new position card.

## Requirements *(mandatory)*

### Proposed solution

- **US-001**: As a new Windows 11 user, I want the indicators on the taskbar from the first start, so that I see them without opening Settings.
- **US-002**: As a user with saved settings, I want an update to keep my display mode, so that my desktop does not change by itself.
- **US-003**: As a user of a centered taskbar, I want to place the widget at the left, so that it uses the free area there.
- **US-004**: As a user with the Windows Widgets button on, I want the widget to sit beside that button and follow it, so that neither covers the other.
- **US-005**: As a user of the settings window, I want every card of the General page to have an icon, so that I can scan the page.

### Functional Requirements

**Default mode and label**

- **FR-001**: On a new installation on Windows 11, the system MUST start in taskbar mode.
- **FR-002**: An update MUST NOT change the display mode of an existing installation, including one whose settings file was written before the display mode existed. An installation with no settings file counts as new (decision D-001).
- **FR-003**: The mode given to a new installation MUST stay the same on later starts, even if the user never changes a setting.
- **FR-004**: On Windows versions without taskbar mode, a new installation MUST show the tray icons, and Settings MUST show that choice, as today.
- **FR-005**: A settings file that is corrupt or cannot be read MUST NOT count as a new installation in the start that finds it. A corrupt file is moved aside and replaced by settings with `tray`, so later starts keep the tray.
- **FR-006**: Resetting the General section MUST restore the default of a new installation: taskbar mode, with the widget at the right.
- **FR-007**: No current user-visible text or current document may call the mode experimental or say that it is off by default. This covers Settings in pt-BR and en-US, the user guide, the README, the architecture document, the design package and the API reference. Released changelog entries, release notes and archived specs keep the word, because it was true for those versions.
- **FR-008**: The first-run hint about hidden tray icons, and the similar hint on the About page, MUST NOT tell a user in taskbar mode to look for indicators in the notification area.
- **FR-009**: The macOS behavior MUST NOT change. macOS keeps ignoring the display mode and ignores the position.

**Position of the widget**

- **FR-010**: In taskbar mode, the user MUST be able to choose the left or the right position, on a taskbar with centered alignment. The right position is the current one and is the default.
- **FR-011**: At the left, the widget MUST start at the left end of the taskbar. When the Widgets button is there, the widget MUST start right after it, between that button and Start.
- **FR-012**: At the left, the widget MUST use only the free room before Start and the app buttons, with the same margins as the right position.
- **FR-013**: The widget MUST follow, without a restart, the Widgets button being turned on, turned off or resized, Start and the app buttons moving, and a change of taskbar alignment.
- **FR-014**: When room is short, the left position MUST follow the rules of the right one: indicators leave from the end of the user's order, return after the same delay, and the single Vitalis icon appears in the notification area when none fits.
- **FR-015**: The order of the indicators MUST be the same in both positions.
- **FR-016**: The left position MUST apply only while the taskbar alignment is centered. On a left-aligned taskbar, the widget MUST stay at the right, and the position card MUST be disabled with a short explanation. The stored choice MUST be kept and MUST apply again, without a restart, when the alignment returns to centered.
- **FR-017**: The widget MUST NOT cover the Widgets button in either position. This includes the current right position.
- **FR-018**: On a vertical taskbar, "left" MUST mean the start of the taskbar (top) and "right" its end (bottom).
- **FR-019**: A change of position MUST apply at once, without a restart, and MUST be kept across restarts and updates.
- **FR-020**: Panels and the context menu MUST open next to the widget and inside the screen in both positions.
- **FR-021**: Full screen, auto-hide and Explorer restart MUST behave the same in both positions.
- **FR-022**: The left position MUST NOT add a timer, a thread or a periodic reading. Outside taskbar mode, it costs nothing.

**Settings and icons**

- **FR-023**: The position MUST have its own card on the General page, right after Display, in pt-BR and en-US. While the tray mode is selected, the card MUST be visible and disabled.
- **FR-024**: On Windows, the Display, position and Listed processes cards MUST each have their own icon.
- **FR-025**: The new icons MUST be original art and follow the icon rules of the design package (grid, stroke, single ink), and MUST be readable in the light, dark and high-contrast themes.
- **FR-026**: The design package MUST include the three icons and show the three cards in its Windows settings preview, which has none of them today.
- **FR-027**: On macOS, the Listed processes row MUST stay without an icon, like every other row of that page.

## Success Criteria *(mandatory)*

### Measurable Outcomes

- **SC-001**: On Windows 11 with no Vitalis data, the first start shows the indicators on the taskbar with zero settings changed, and so does the second start.
- **SC-002**: After an update, 100% of the tested existing profiles keep their mode: file with `tray`, file with `taskbar` and file without the member.
- **SC-003**: At the left, with the Widgets button on and off, the widget overlaps no taskbar button (0 pixels) once the taskbar settles.
- **SC-004**: After the Widgets button is turned on or off, the left position settles within the time the right position takes to follow an app button on the same PC.
- **SC-005**: As app buttons are opened until the room at the left ends, indicators leave one by one from the end of the order, and all of them return after the buttons are closed.
- **SC-006**: On the Windows General page, 100% of the cards have an icon, in both themes.
- **SC-007**: A search of the current texts and documents listed in FR-007 finds no "experimental" that refers to this mode.
- **SC-008**: With nothing changing on the taskbar, the left position causes no more readings of the taskbar than the right one.

### How it is tested

- Automated: the default and the existing-installation cases in the core, the placement math of both positions with recorded and synthetic taskbar layouts, the settings page model, string parity between the two languages, and the checks that generated icon files are current.
- Hands-on, on Windows 11, recorded with Pass or Fail per item: SC-001, SC-003, SC-004 and SC-005. These cover the new behavior. They are not a condition for removing the experimental label (D-006).

## Clarification Needed

None open. The owner answered every question on 2026-12-27.

### Decisions

- **D-001 (new installation)**: A missing settings file means a new installation. This is the rule that ADR 0015 set for the network unit. Accepted effect: a person who used Vitalis on Windows 11 and never saved a setting moves to taskbar mode on update.
- **D-002 (left-aligned taskbar)**: The left position is valid only when Start is centered. The owner set the condition. That the widget then stays at the right, with the card disabled and the choice kept, is how this spec applies it.
- **D-003 (Widgets button)**: The right position also avoids the Widgets button, in this feature.
- **D-004 (position card)**: The card is visible and disabled while the tray mode is selected.
- **D-005 (macOS)**: No icon on Listed processes.
- **D-006 (experimental label)**: No extra check is required before the label goes away. The owner has been testing the mode for weeks and asked that documents saying otherwise be corrected.

## Notes

- **Facts measured on the owner's PC (2026-12-10, build 26300, 125%, centered):** the Widgets button at x 8 with width 190, Start at x 1452 (`specs/archived/taskbar-widget/validation/spike/uia-bottom-noautohide-dark.json:63`, `spike-record.md:32`). That is about 1,250 px of free room at the left with 16 app buttons open.
- **State of that PC on 2026-12-27:** centered, with the Widgets button turned off. The hands-on checks need it turned on and off.
- **Not known yet:** where Windows draws the Widgets button on a left-aligned taskbar, and what other elements can appear at the left end. Only build 26300 has recorded element names. The alignment itself was measured on 2026-12-27 (`validation/taskbar-alignment-2026-12-27.md`): a change of alignment raised no structure event.
- **Measured values:** no CPU or memory value of the taskbar mode may be written before it is measured.
- **Alignment:** the position now depends on the Windows taskbar alignment, which no native code reads today (only `tools/windows/validate/taskbar-spike.ps1:1105` does). The design has to say how a change is noticed without polling (FR-013, FR-022).
- **Failure at start:** if the widget window cannot be created, the shell keeps only the single Vitalis icon (`native/windows/Vitalis/Host/App.cpp:559-563`). This was acceptable for an optional mode. The design should say whether it still is for the default.
- **Decision records:** ADR 0021 describes the mode as experimental and off by default, and its placement rule covers the tray side only. ADR 0022 covers what is read from the taskbar. Both need amendments, not rewrites.
- **Icons:** the design package has no glyph for a taskbar, a side or a list. Its rules forbid tracing or copying from other applications or system icon sets.
- **Out of scope:** taskbars of secondary monitors, free dragging of the widget, changing Windows taskbar settings, and replacing existing icons. The administrator card uses the network icon, which could be reviewed later.
