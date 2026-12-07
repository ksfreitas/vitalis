#pragma once
// The geometry of a generated icon key (UiIcons.xaml, ModuleIcons.xaml, merged in App.xaml) for the settings window: the
// navigation icons and the header icons of the cards. The keys are the output of tools/gen-assets and are not edited here.
#include "pch.h"

#include <string_view>

namespace vitalis::settings::ui {

// A new PathGeometry with the figures and segments of the geometry under key, as the Data of a Path or a PathIcon.
// Geometry from app resources must be copied via IconGeometryOf before it is set as Data. Empty when the key is missing.
winrt::Microsoft::UI::Xaml::Media::Geometry IconGeometryOf(std::wstring_view key);

// The number under key (for example the StrokeThickness of a stroke icon, Icon.Clock.StrokeWidth). 0 when it is missing.
double IconNumberOf(std::wstring_view key);

}  // namespace vitalis::settings::ui
