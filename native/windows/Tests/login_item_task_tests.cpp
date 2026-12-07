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
    int writes = 0;
    int removes = 0;

    std::optional<std::wstring> Read() override { return stored; }

    bool Write(const std::wstring& value, std::wstring&) override
    {
        ++writes;
        stored = value;
        return true;
    }

    bool Remove(std::wstring&) override
    {
        ++removes;
        stored.reset();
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
