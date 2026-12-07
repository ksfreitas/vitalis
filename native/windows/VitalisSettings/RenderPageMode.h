// Offscreen page renderer of VitalisSettings.exe: VitalisSettings.exe --render-page <page> --out <file.png> [options] draws one
// page of the settings window, or the developer gallery, into a PNG and exits. The command line is in
// Platform/RenderPageOptions.h, and the method is described at the top of RenderPageMode.cpp. Nothing here needs a display.
#pragma once

namespace vitalis::settings::render {

// True when the command line has --render-page. wWinMain then calls RunRenderPage instead of the normal start, and takes no
// single-instance mutex, so the render runs while the settings window is open.
bool RenderPageRequested();

// The render mode, called from wWinMain. A command line error gives exit code 3 at once, without the framework. Otherwise it
// starts the XAML framework and returns the exit code when the framework has left: 0 when the PNG is written, 1 when the page
// or the file failed.
int RunRenderPage();

// True while the render mode runs. App::OnLaunched checks it first and then calls StartRenderPage.
bool RenderPageActive();

// Builds the page's window off screen, renders it into the PNG and leaves the framework. Called from App::OnLaunched.
void StartRenderPage();

}  // namespace vitalis::settings::render
