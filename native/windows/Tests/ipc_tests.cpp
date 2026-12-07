// Tests of the settings IPC (T105, FR-023, US-005): registered message ids, the resident lookup, the
// posted messages and the --page names. A fake transport records every call, so no test posts to a real
// window and the tests pass with or without a running resident process.
#include "TestHarness.h"

#include "Platform/SettingsIpc.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using vitalis::ipc::SettingsPage;

// Opaque window handles for the fake windows; they are never dereferenced.
const HWND kResidentWindow = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x1001));
const HWND kSettingsWindow = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(0x2002));

// Records the lookups and the posts. resident is what the class lookup returns (nullptr: no resident).
class FakeTransport final : public vitalis::ipc::IIpcTransport {
public:
    struct Posted {
        HWND target;
        UINT message;
        WPARAM wParam;
        LPARAM lParam;
    };

    HWND resident = nullptr;
    bool postSucceeds = true;
    std::vector<std::wstring> lookups;
    std::vector<Posted> posts;

    HWND FindWindowOfClass(const wchar_t* className) override
    {
        lookups.emplace_back(className);
        return resident;
    }

    bool Post(HWND target, UINT message, WPARAM wParam, LPARAM lParam) override
    {
        posts.push_back(Posted{target, message, wParam, lParam});
        return postSucceeds;
    }
};

// The page as a plain number. CHECK_EQ needs operator<<, which an enum class does not have.
unsigned indexOf(SettingsPage page)
{
    return static_cast<unsigned>(page);
}

}  // namespace

TEST(ipc_message_ids_are_registered_and_distinct)
{
    const UINT settings = vitalis::ipc::SettingsChangedMessage();
    const UINT capabilities = vitalis::ipc::CapabilitiesChangedMessage();
    const UINT open = vitalis::ipc::OpenSettingsMessage();

    CHECK(settings != 0);
    CHECK(capabilities != 0);
    CHECK(open != 0);
    CHECK(settings != capabilities);
    CHECK(settings != open);
    CHECK(capabilities != open);

    // Stable: the same name gives the same id again, and the functions agree with RegisterWindowMessageW.
    CHECK_EQ(settings, vitalis::ipc::SettingsChangedMessage());
    CHECK_EQ(settings, RegisterWindowMessageW(L"Vitalis.SettingsChanged"));
    CHECK_EQ(capabilities, RegisterWindowMessageW(L"Vitalis.CapabilitiesChanged"));
    CHECK_EQ(open, RegisterWindowMessageW(L"Vitalis.OpenSettings"));
}

TEST(ipc_resident_window_class_matches_the_contract)
{
    CHECK(std::wstring(vitalis::ipc::kResidentWindowClass) == L"Vitalis.Resident");
}

TEST(ipc_find_resident_window_looks_up_the_class)
{
    FakeTransport transport;
    transport.resident = kResidentWindow;
    CHECK(vitalis::ipc::FindResidentWindow(transport) == kResidentWindow);
    CHECK(transport.lookups == std::vector<std::wstring>{L"Vitalis.Resident"});
    CHECK(transport.posts.empty());
}

TEST(ipc_notify_without_resident_posts_nothing)
{
    FakeTransport transport;
    CHECK(!vitalis::ipc::NotifySettingsChanged(transport));
    CHECK(transport.posts.empty());
    CHECK(transport.lookups == std::vector<std::wstring>{L"Vitalis.Resident"});
}

TEST(ipc_notify_posts_settings_changed_to_resident)
{
    FakeTransport transport;
    transport.resident = kResidentWindow;
    CHECK(vitalis::ipc::NotifySettingsChanged(transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
    if (transport.posts.size() == 1) {
        CHECK(transport.posts[0].target == kResidentWindow);
        CHECK_EQ(transport.posts[0].message, vitalis::ipc::SettingsChangedMessage());
        CHECK_EQ(transport.posts[0].wParam, WPARAM{0});
        CHECK_EQ(transport.posts[0].lParam, LPARAM{0});
    }
}

TEST(ipc_notify_reports_a_failed_post)
{
    FakeTransport transport;
    transport.resident = kResidentWindow;
    transport.postSucceeds = false;
    CHECK(!vitalis::ipc::NotifySettingsChanged(transport));
}

TEST(ipc_broadcast_capabilities_uses_hwnd_broadcast)
{
    FakeTransport transport;
    CHECK(vitalis::ipc::BroadcastCapabilitiesChanged(transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
    if (transport.posts.size() == 1) {
        CHECK(transport.posts[0].target == HWND_BROADCAST);
        CHECK_EQ(transport.posts[0].message, vitalis::ipc::CapabilitiesChangedMessage());
    }
    // A broadcast reaches every top-level window, so it needs no resident lookup.
    CHECK(transport.lookups.empty());
}

TEST(ipc_request_open_settings_posts_page_index_to_resident)
{
    FakeTransport transport;
    transport.resident = kResidentWindow;
    CHECK(vitalis::ipc::RequestOpenSettings(SettingsPage::Disks, transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
    if (transport.posts.size() == 1) {
        CHECK(transport.posts[0].target == kResidentWindow);
        CHECK_EQ(transport.posts[0].message, vitalis::ipc::OpenSettingsMessage());
        CHECK_EQ(transport.posts[0].wParam, WPARAM{2});
    }
}

TEST(ipc_request_open_settings_without_resident_posts_nothing)
{
    FakeTransport transport;
    CHECK(!vitalis::ipc::RequestOpenSettings(SettingsPage::General, transport));
    CHECK(transport.posts.empty());
}

TEST(ipc_post_open_settings_targets_the_given_window)
{
    FakeTransport transport;
    CHECK(vitalis::ipc::PostOpenSettings(kSettingsWindow, SettingsPage::About, transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
    if (transport.posts.size() == 1) {
        CHECK(transport.posts[0].target == kSettingsWindow);
        CHECK_EQ(transport.posts[0].message, vitalis::ipc::OpenSettingsMessage());
        CHECK_EQ(transport.posts[0].wParam, WPARAM{4});
    }
    CHECK(transport.lookups.empty());
}

// Each function reports a failed post as false, not only NotifySettingsChanged.
TEST(ipc_broadcast_reports_a_failed_post)
{
    FakeTransport transport;
    transport.postSucceeds = false;
    CHECK(!vitalis::ipc::BroadcastCapabilitiesChanged(transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
}

TEST(ipc_request_open_settings_reports_a_failed_post)
{
    FakeTransport transport;
    transport.resident = kResidentWindow;
    transport.postSucceeds = false;
    CHECK(!vitalis::ipc::RequestOpenSettings(SettingsPage::About, transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
}

TEST(ipc_post_open_settings_reports_a_failed_post)
{
    FakeTransport transport;
    transport.postSucceeds = false;
    CHECK(!vitalis::ipc::PostOpenSettings(kSettingsWindow, SettingsPage::Indicators, transport));
    CHECK_EQ(transport.posts.size(), std::size_t{1});
}

// No window, no post: a null target is refused before the transport is used.
TEST(ipc_post_open_settings_to_null_window_posts_nothing)
{
    FakeTransport transport;
    CHECK(!vitalis::ipc::PostOpenSettings(nullptr, SettingsPage::General, transport));
    CHECK(transport.posts.empty());
}

TEST(ipc_page_indexes_match_the_contract)
{
    CHECK_EQ(indexOf(SettingsPage::General), 0u);
    CHECK_EQ(indexOf(SettingsPage::Indicators), 1u);
    CHECK_EQ(indexOf(SettingsPage::Disks), 2u);
    CHECK_EQ(indexOf(SettingsPage::Optional), 3u);
    CHECK_EQ(indexOf(SettingsPage::About), 4u);
    CHECK_EQ(vitalis::ipc::kSettingsPageCount, 5u);
}

TEST(ipc_page_index_round_trips_and_rejects_out_of_range)
{
    for (WPARAM index = 0; index < vitalis::ipc::kSettingsPageCount; ++index) {
        const std::optional<SettingsPage> page = vitalis::ipc::SettingsPageFromIndex(index);
        CHECK(page.has_value());
        if (page) {
            CHECK_EQ(vitalis::ipc::SettingsPageIndex(*page), index);
        }
    }
    CHECK(!vitalis::ipc::SettingsPageFromIndex(5).has_value());
    CHECK(!vitalis::ipc::SettingsPageFromIndex(~WPARAM{0}).has_value());
}

TEST(ipc_page_names_parse_both_ways)
{
    const struct {
        const wchar_t* name;
        SettingsPage page;
    } cases[] = {
        {L"general", SettingsPage::General},
        {L"indicators", SettingsPage::Indicators},
        {L"disks", SettingsPage::Disks},
        {L"optional", SettingsPage::Optional},
        {L"about", SettingsPage::About},
    };
    for (const auto& c : cases) {
        const std::optional<SettingsPage> parsed = vitalis::ipc::SettingsPageFromName(c.name);
        CHECK(parsed.has_value());
        if (parsed) {
            CHECK_EQ(indexOf(*parsed), indexOf(c.page));
        }
        CHECK(vitalis::ipc::SettingsPageName(c.page) == std::wstring_view(c.name));
    }
}

TEST(ipc_page_names_reject_unknown_values)
{
    CHECK(!vitalis::ipc::SettingsPageFromName(L"").has_value());
    CHECK(!vitalis::ipc::SettingsPageFromName(L"Disks").has_value());
    CHECK(!vitalis::ipc::SettingsPageFromName(L"advanced").has_value());
    CHECK(!vitalis::ipc::SettingsPageFromName(L"general ").has_value());
}
