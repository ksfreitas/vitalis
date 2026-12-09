Detail panel that opens with a click or from the keyboard on an indicator in the Windows tray or the Mac menu bar. Hovering shows only the tooltip.

The consumer provides the indicator position and the module panel; the system decides the screen limit.

- Open with a click or from the keyboard; close when the panel loses focus. Hovering shows only the tooltip, without opening the panel.
- On the Mac the panel drops down from the menu bar; on Windows it rises from the taskbar. Center it on the indicator and keep an 8 px margin from the screen edge.
- The panel is 340 px wide and shows the same content as `ModuleDetails`.
- Every indicator has an `aria-label` with the module name and the value.
- Do not open the panel on a timer without interaction.
