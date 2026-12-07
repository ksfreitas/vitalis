// The geometry of a generated icon key for the settings window. See IconGeometry.h.
#include "pch.h"

#include "IconGeometry.h"

namespace vitalis::settings::ui {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;

// The application resource under key. Empty when the key is missing.
winrt::Windows::Foundation::IInspectable ResourceOf(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key }));
}

}  // namespace

xaml::Media::Geometry IconGeometryOf(std::wstring_view key)
{
    const auto source = ResourceOf(key).try_as<xaml::Media::PathGeometry>();
    if (!source) {
        return nullptr;
    }

    xaml::Media::PathGeometry copy;
    copy.FillRule(source.FillRule());
    for (xaml::Media::PathFigure const& figure : source.Figures()) {
        xaml::Media::PathFigure part;
        part.StartPoint(figure.StartPoint());
        part.IsClosed(figure.IsClosed());
        part.IsFilled(figure.IsFilled());
        for (xaml::Media::PathSegment const& segment : figure.Segments()) {
            if (const auto bezier = segment.try_as<xaml::Media::BezierSegment>()) {
                xaml::Media::BezierSegment copied;
                copied.Point1(bezier.Point1());
                copied.Point2(bezier.Point2());
                copied.Point3(bezier.Point3());
                part.Segments().Append(copied);
            }
            else if (const auto line = segment.try_as<xaml::Media::LineSegment>()) {
                xaml::Media::LineSegment copied;
                copied.Point(line.Point());
                part.Segments().Append(copied);
            }
        }
        copy.Figures().Append(part);
    }
    return copy;
}

double IconNumberOf(std::wstring_view key)
{
    const auto found = ResourceOf(key);
    if (!found) {
        return 0.0;
    }
    return winrt::unbox_value<double>(found);
}

}  // namespace vitalis::settings::ui
