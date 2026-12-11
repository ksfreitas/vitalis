#pragma once
// Offscreen panel renderer of Vitalis.exe (--render-panel and --render-row-graph; the command line is in
// Host/PanelSnapshotOptions.h). It draws one panel, or one floating row chart (Panels/RowGraphContent.h), into a Direct2D WIC
// bitmap with the window's own painting (Panels/PanelWindow.h, DrawPanelContent) and writes the
// bitmap as a PNG. It needs no window, no display, no core and no data folder: the panel's data comes from a built-in fixture or
// from a file. It creates no window, tray icon, mutex or event session, so it runs while the session is locked or the display
// is off. Lock-screen captures show nothing of the panel; this file is the way to look at it.

#include "PanelSnapshotOptions.h"

namespace vitalis::snapshot {

// Renders the request and returns kSnapshotExitOk, kSnapshotExitFailed or kSnapshotExitUsage. The log lines go to the standard
// error handle when the caller redirected it; the process has no console of its own.
int RunPanelSnapshot(const PanelSnapshotRequest& request);

}  // namespace vitalis::snapshot
