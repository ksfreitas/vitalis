#include "DiskChipIcon.h"

#include <windows.h>

namespace vitalis {

TrayIconSpec DiskChipSpec(const std::wstring& label, const VolumeUsage& usage, std::optional<double> warn,
                          std::optional<double> crit, bool alertColor, bool lightTaskbar)
{
    TrayIconSpec spec;
    spec.label = label;
    spec.style = TrayIconSpec::Style::Bar;
    spec.sizePx = kDiskChipIconPx;
    spec.alertColor = alertColor;
    spec.lightTaskbar = lightTaskbar;

    // An unknown volume and a known volume with no size are both unavailable, as UsageLine says for them.
    if (!usage.known || usage.totalBytes == 0) {
        spec.state = 3;  // unavailable: the renderer draws a dash in place of the bar
        return spec;
    }
    const double fraction = UsedFraction(usage);
    spec.level = static_cast<float>(fraction);

    const double percent = fraction * 100.0;
    if (!warn || !crit) {
        spec.state = 0;
    } else if (percent >= *crit) {
        spec.state = 2;
    } else if (percent >= *warn) {
        spec.state = 1;
    } else {
        spec.state = 0;
    }
    return spec;
}

bool TaskbarUsesLightTheme()
{
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,
                                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status != ERROR_SUCCESS || value != 0;
}

}  // namespace vitalis
