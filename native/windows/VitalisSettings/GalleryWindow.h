// Developer gallery of the settings controls. VitalisSettings.exe --gallery opens it in place of the settings window.
// It is not part of the product flow: its English texts appear only with --gallery.
#pragma once
#include "pch.h"

namespace vitalis::settings::ui {

// True when the command line of VitalisSettings.exe has --gallery.
bool GalleryRequested();

// The gallery content, not shown. The offscreen page renderer (RenderPageMode.h) takes it as the content of its own window.
winrt::Microsoft::UI::Xaml::UIElement GalleryContent();

// Opens the gallery window. Closing it exits the application, as closing the settings window does.
void OpenGalleryWindow();

}  // namespace vitalis::settings::ui
