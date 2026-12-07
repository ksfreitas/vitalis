#include "TestHarness.h"

#include "Platform/LoginItem.h"

#include <optional>
#include <string>

using vitalis::ILoginItemStore;
using vitalis::LoginItem;
using vitalis::LoginItemResult;

// Every test uses FakeStore, so no test reads or writes the real Run key.
namespace {

const std::wstring kExePath = L"C:\\Vitalis\\Vitalis.exe";
const std::wstring kExpected = L"\"C:\\Vitalis\\Vitalis.exe\" --background";
const std::wstring kOldValue = L"\"C:\\Old\\Vitalis.exe\" --background";
const std::wstring kOtherValue = L"\"C:\\Other\\app.exe\" --background";

// Scriptable store. Failures are set per test; corruptNextWrite stores a different
// command once, so the read-back differs while the restore write still succeeds.
class FakeStore : public ILoginItemStore {
public:
    std::optional<std::wstring> stored;
    bool failWrite = false;
    bool failRemove = false;
    bool corruptNextWrite = false;
    bool failWritesAfterFirst = false;  // the first write works, every later write is denied
    bool ignoreRemove = false;          // remove reports success and keeps the value
    bool silentRemoveFailure = false;   // remove reports failure without an error text
    int writes = 0;
    int removes = 0;

    std::optional<std::wstring> Read() override { return stored; }

    bool Write(const std::wstring& value, std::wstring& error) override
    {
        ++writes;
        if (failWrite || (failWritesAfterFirst && writes > 1)) {
            error = L"write denied";
            return false;
        }
        stored = corruptNextWrite ? kOtherValue : value;
        corruptNextWrite = false;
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

bool storedIs(const FakeStore& store, const std::wstring& value)
{
    return store.stored.has_value() && *store.stored == value;
}

}  // namespace

TEST(login_item_enable_writes_exact_quoted_command_with_background)
{
    FakeStore store;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(result.ok);
    CHECK(result.enabled);
    CHECK(result.error.empty());
    CHECK(storedIs(store, kExpected));
    CHECK(item.IsEnabled());
}

TEST(login_item_enable_with_spaces_in_path_writes_quoted_command)
{
    FakeStore store;
    LoginItem item(store, L"C:\\Program Files\\Vitalis\\Vitalis.exe");

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(result.ok);
    CHECK(storedIs(store, L"\"C:\\Program Files\\Vitalis\\Vitalis.exe\" --background"));
}

TEST(login_item_disable_deletes_value)
{
    FakeStore store;
    store.stored = kExpected;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(false);
    CHECK(result.ok);
    CHECK(!result.enabled);
    CHECK(!store.stored.has_value());
    CHECK(!item.IsEnabled());
}

TEST(login_item_enable_write_failure_keeps_previous_state)
{
    FakeStore store;
    store.stored = kOldValue;
    store.failWrite = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(!result.ok);
    CHECK(!result.enabled);
    CHECK(result.error == L"write denied");
    CHECK(storedIs(store, kOldValue));
    // Nothing changed, so no restore write is attempted.
    CHECK_EQ(store.writes, 1);
}

TEST(login_item_enable_write_failure_without_previous_stays_absent)
{
    FakeStore store;
    store.failWrite = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(!result.ok);
    CHECK(!result.enabled);
    CHECK(result.error == L"write denied");
    CHECK(!store.stored.has_value());
}

TEST(login_item_enable_readback_mismatch_restores_previous)
{
    FakeStore store;
    store.stored = kOldValue;
    store.corruptNextWrite = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(!result.ok);
    CHECK(!result.enabled);
    CHECK(!result.error.empty());
    CHECK(storedIs(store, kOldValue));
    CHECK(!item.IsEnabled());
}

TEST(login_item_enable_readback_mismatch_without_previous_removes_value)
{
    FakeStore store;
    store.corruptNextWrite = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(!result.ok);
    CHECK(!result.enabled);
    CHECK(!result.error.empty());
    CHECK(!store.stored.has_value());
    CHECK_EQ(store.removes, 1);
}

// The read-back differs and the restore write fails too: the value left behind is named, and the error says both.
TEST(login_item_enable_readback_mismatch_and_failed_restore_reports_both)
{
    FakeStore store;
    store.stored = kOldValue;
    store.corruptNextWrite = true;
    store.failWritesAfterFirst = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(true);
    CHECK(!result.ok);
    CHECK(!result.enabled);
    CHECK(result.error.find(L"restoring the previous value failed") != std::wstring::npos);
    CHECK(storedIs(store, kOtherValue));
    CHECK_EQ(store.writes, 2);
}

// Remove reports success but the value stays: the result is a failure and the verified state is still enabled.
TEST(login_item_disable_remove_success_with_value_still_present_is_failure)
{
    FakeStore store;
    store.stored = kExpected;
    store.ignoreRemove = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(false);
    CHECK(!result.ok);
    CHECK(result.enabled);
    CHECK(result.error == L"The Run value is still present after removal");
    CHECK(storedIs(store, kExpected));
}

// A failed removal with no text gets the fallback text, so the error is never empty.
TEST(login_item_disable_silent_remove_failure_gets_fallback_text)
{
    FakeStore store;
    store.stored = kExpected;
    store.silentRemoveFailure = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(false);
    CHECK(!result.ok);
    CHECK(result.error == L"The Run value could not be removed");
}

TEST(login_item_disable_when_absent_is_ok)
{
    FakeStore store;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(false);
    CHECK(result.ok);
    CHECK(!result.enabled);
    CHECK(result.error.empty());
}

TEST(login_item_disable_failure_reports_verified_state)
{
    FakeStore store;
    store.stored = kExpected;
    store.failRemove = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.SetEnabled(false);
    CHECK(!result.ok);
    // The value is still there, so the verified state is still enabled.
    CHECK(result.enabled);
    CHECK(result.error == L"remove denied");
    CHECK(storedIs(store, kExpected));
}

TEST(login_item_expected_command_quotes_path_with_spaces)
{
    CHECK(LoginItem::ExpectedCommand(L"C:\\Program Files\\Vitalis\\Vitalis.exe") ==
          L"\"C:\\Program Files\\Vitalis\\Vitalis.exe\" --background");
    CHECK(LoginItem::ExpectedCommand(kExePath) == kExpected);
}

TEST(login_item_is_enabled_false_for_other_or_stale_command)
{
    FakeStore store;
    store.stored = kOtherValue;
    LoginItem item(store, kExePath);

    CHECK(!item.IsEnabled());
    // A stale entry from another install path is not treated as ours.
    store.stored = kOldValue;
    CHECK(!item.IsEnabled());
}

TEST(login_item_apply_enable_is_idempotent)
{
    FakeStore store;
    LoginItem item(store, kExePath);

    const LoginItemResult first = item.Apply(true);
    const LoginItemResult second = item.Apply(true);
    CHECK(first.ok);
    CHECK(second.ok);
    CHECK(second.enabled);
    CHECK(storedIs(store, kExpected));
    // The second call finds the expected value and must not write again.
    CHECK_EQ(store.writes, 1);
}

TEST(login_item_apply_disable_when_absent_does_not_touch_store)
{
    FakeStore store;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.Apply(false);
    CHECK(result.ok);
    CHECK(!result.enabled);
    CHECK_EQ(store.writes, 0);
    CHECK_EQ(store.removes, 0);
}

TEST(login_item_apply_disable_removes_value_once)
{
    FakeStore store;
    store.stored = kExpected;
    LoginItem item(store, kExePath);

    const LoginItemResult first = item.Apply(false);
    const LoginItemResult second = item.Apply(false);
    CHECK(first.ok);
    CHECK(!first.enabled);
    CHECK(second.ok);
    CHECK(!store.stored.has_value());
    CHECK_EQ(store.removes, 1);
}

TEST(login_item_apply_rewrites_stale_path_value)
{
    FakeStore store;
    store.stored = kOldValue;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.Apply(true);
    CHECK(result.ok);
    CHECK(result.enabled);
    CHECK(storedIs(store, kExpected));
    CHECK_EQ(store.writes, 1);
}

TEST(login_item_apply_disable_removes_stale_path_value)
{
    FakeStore store;
    store.stored = kOldValue;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.Apply(false);
    CHECK(result.ok);
    CHECK(!result.enabled);
    CHECK(!store.stored.has_value());
}

TEST(login_item_apply_reports_write_failure)
{
    FakeStore store;
    store.failWrite = true;
    LoginItem item(store, kExePath);

    const LoginItemResult result = item.Apply(true);
    CHECK(!result.ok);
    CHECK(!result.enabled);
    CHECK(result.error == L"write denied");
}
