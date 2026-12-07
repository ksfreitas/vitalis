// Start at login with the elevated mode task (ADR 0010, table C): when the task is installed the Run value stays absent
// and the result reports that the task controls the setting. Every test uses a fake store, so the Run key is untouched.
#include "TestHarness.h"

#include "Platform/LoginItem.h"

#include <optional>
#include <string>

namespace {

const std::wstring kExePath = L"C:\\Vitalis\\Vitalis.exe";
const std::wstring kExpected = L"\"C:\\Vitalis\\Vitalis.exe\" --background";

class FakeTaskStore : public vitalis::ILoginItemStore {
public:
    std::optional<std::wstring> stored;
    bool failRemove = false;          // remove reports failure with an error text
    bool silentRemoveFailure = false; // remove reports failure without an error text
    bool ignoreRemove = false;        // remove reports success and keeps the value
    int writes = 0;
    int removes = 0;

    std::optional<std::wstring> Read() override { return stored; }

    bool Write(const std::wstring& value, std::wstring&) override
    {
        ++writes;
        stored = value;
        return true;
    }

    bool Remove(std::wstring& error) override
    {
        ++removes;
        if (silentRemoveFailure) {
            return false;
        }
        if (failRemove) {
            error = L"remove denied";
            return false;
        }
        if (!ignoreRemove) {
            stored.reset();
        }
        return true;
    }
};

}  // namespace

// With the task installed, enabling never writes the Run value: the task starts Vitalis instead.
TEST(login_item_task_installed_never_writes_run_value)
{
    FakeTaskStore store;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(true, true);
    CHECK(result.ok);
    CHECK(!result.enabled);
    CHECK(result.controlledByTask);
    CHECK(!store.stored.has_value());
    CHECK_EQ(store.writes, 0);
}

// A stale value left from before the task is removed, so the logon does not start a second, unelevated copy.
TEST(login_item_task_installed_removes_stale_run_value)
{
    FakeTaskStore store;
    store.stored = kExpected;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(true, true);
    CHECK(result.ok);
    CHECK(result.controlledByTask);
    CHECK(!store.stored.has_value());
    CHECK_EQ(store.removes, 1);
    CHECK_EQ(store.writes, 0);
}

TEST(login_item_task_installed_with_absent_value_does_not_touch_store)
{
    FakeTaskStore store;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(false, true);
    CHECK(result.ok);
    CHECK(result.controlledByTask);
    CHECK_EQ(store.writes, 0);
    CHECK_EQ(store.removes, 0);
}

// A stale value that cannot be removed is an error of the result, with the store's text.
TEST(login_item_task_installed_remove_failure_reports_error)
{
    FakeTaskStore store;
    store.stored = kExpected;
    store.failRemove = true;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(false, true);
    CHECK(!result.ok);
    CHECK(result.controlledByTask);
    CHECK(result.error == L"remove denied");
    CHECK(store.stored.has_value());
}

// Remove reports success but the value stays: the result is an error, not a silent success.
TEST(login_item_task_installed_remove_success_with_value_still_present_is_error)
{
    FakeTaskStore store;
    store.stored = kExpected;
    store.ignoreRemove = true;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(false, true);
    CHECK(!result.ok);
    CHECK(result.error == L"The Run value is still present after removal");
}

// A failed removal with no text gets the fallback text.
TEST(login_item_task_installed_silent_remove_failure_gets_fallback_text)
{
    FakeTaskStore store;
    store.stored = kExpected;
    store.silentRemoveFailure = true;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(false, true);
    CHECK(!result.ok);
    CHECK(result.error == L"The Run value could not be removed");
}

// Without the task the behavior is Apply, as before the elevated mode.
TEST(login_item_without_task_writes_run_value_when_wanted)
{
    FakeTaskStore store;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(true, false);
    CHECK(result.ok);
    CHECK(result.enabled);
    CHECK(!result.controlledByTask);
    CHECK(store.stored == std::optional<std::wstring>(kExpected));
    CHECK_EQ(store.writes, 1);
}

TEST(login_item_without_task_removes_run_value_when_not_wanted)
{
    FakeTaskStore store;
    store.stored = kExpected;
    vitalis::LoginItem item(store, kExePath);
    const vitalis::LoginItemResult result = item.ApplyForTask(false, false);
    CHECK(result.ok);
    CHECK(!result.enabled);
    CHECK(!result.controlledByTask);
    CHECK(!store.stored.has_value());
}
