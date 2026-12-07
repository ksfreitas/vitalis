#pragma once
// Windows platform adapter: a UI-free static library shared by the resident app and the tests. The other headers of this
// folder hold the rules and the Win32 services that the shells call (tray, panels, settings, elevated mode).

// Returns the Platform library version. The smoke test checks that it is positive; it has no other use.
int PlatformVersion();
