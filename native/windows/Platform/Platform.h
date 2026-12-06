#pragma once
// Windows platform adapter: a UI-free static library shared by the resident app and the tests.
// Placeholder until the real Platform sources (AppPaths, Log, efficiency, tray renderer) land.

// Returns the Platform library version. Exists only to prove that the library builds and links.
int PlatformVersion();
