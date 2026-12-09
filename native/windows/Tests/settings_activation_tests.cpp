// Tests of the second-start activation of the settings window (T015, FR-025): the restore of a minimized window, the
// foreground request and the fallback to ForceForeground. A fake window records each call in order, so no test touches
// a window.
#include "TestHarness.h"

#include "Platform/SettingsActivation.h"

#include <string>
#include <vector>

namespace {

using vitalis::ActivateSettingsWindow;

// The state is set by each test. calls holds the Restore, SetForeground and ForceForeground calls in order.
class FakeWindow final : public vitalis::IWindowOps {
public:
    bool minimized = false;
    bool foregroundAccepted = true;
    bool forceAccepted = true;
    std::vector<std::string> calls;

    bool IsMinimized() const override
    {
        return minimized;
    }

    void Restore() override
    {
        calls.push_back("Restore");
    }

    bool SetForeground() override
    {
        calls.push_back("SetForeground");
        return foregroundAccepted;
    }

    bool ForceForeground() override
    {
        calls.push_back("ForceForeground");
        return forceAccepted;
    }
};

}  // namespace

TEST(settings_activation_restores_a_minimized_window_before_foreground)
{
    FakeWindow window;
    window.minimized = true;
    CHECK(ActivateSettingsWindow(window));
    CHECK((window.calls == std::vector<std::string>{"Restore", "SetForeground"}));
}

TEST(settings_activation_does_not_restore_a_visible_window)
{
    FakeWindow window;
    window.minimized = false;
    CHECK(ActivateSettingsWindow(window));
    CHECK((window.calls == std::vector<std::string>{"SetForeground"}));
}

TEST(settings_activation_accepted_foreground_does_not_force)
{
    FakeWindow window;
    window.minimized = true;
    window.foregroundAccepted = true;
    CHECK(ActivateSettingsWindow(window));
    CHECK((window.calls == std::vector<std::string>{"Restore", "SetForeground"}));
}

TEST(settings_activation_refused_foreground_calls_force_once)
{
    FakeWindow window;
    window.foregroundAccepted = false;
    window.forceAccepted = true;
    CHECK(ActivateSettingsWindow(window));
    CHECK((window.calls == std::vector<std::string>{"SetForeground", "ForceForeground"}));
}

TEST(settings_activation_returns_the_force_result_when_refused)
{
    FakeWindow window;
    window.foregroundAccepted = false;
    window.forceAccepted = false;
    CHECK(!ActivateSettingsWindow(window));
    CHECK((window.calls == std::vector<std::string>{"SetForeground", "ForceForeground"}));
}

TEST(settings_activation_restores_before_a_forced_foreground)
{
    FakeWindow window;
    window.minimized = true;
    window.foregroundAccepted = false;
    window.forceAccepted = true;
    CHECK(ActivateSettingsWindow(window));
    CHECK((window.calls == std::vector<std::string>{"Restore", "SetForeground", "ForceForeground"}));
}
