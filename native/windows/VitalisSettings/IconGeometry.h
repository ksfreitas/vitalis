#pragma once
// The geometry of a generated icon key (UiIcons.xaml, ModuleIcons.xaml, merged in App.xaml) for the settings window: the
// navigation icons and the header icons of the cards. The keys are the output of tools/gen-assets and are not edited here.
#include "pch.h"

#include <string_view>

namespace vitalis::settings::ui {

// A new PathGeometry with the figures and segments of the geometry under key, as the Data of a Path or a PathIcon. The
// resource geometry itself is not used there: on Windows App SDK 2.5.1 in this build, setting it as Data throws
// E_INVALIDARG (found with Path.Data and PathIcon.Data, 2026-12-07), while a PathGeometry with the same figures is
// accepted. Empty when the key is missing. Other pages that set a resource geometry as Data need the same copy.
winrt::Microsoft::UI::Xaml::Media::Geometry IconGeometryOf(std::wstring_view key);

// The number under key (for example the StrokeThickness of a stroke icon, Icon.Clock.StrokeWidth). 0 when it is missing.
double IconNumberOf(std::wstring_view key);

}  // namespace vitalis::settings::ui
