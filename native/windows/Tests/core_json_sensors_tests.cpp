// Tests of the optional "sensors" object of capabilities.json (contracts.md, "Capabilities"): each source is read into a map as
// its status code. An absent or null object gives no entries, and a null source is left out. A value of another type refuses
// the document, as the other optional members of ParseCapabilities do. Non-ASCII text is written with \u escapes: the test
// sources are not compiled as UTF-8.
#include "TestHarness.h"

#include "Platform/CoreJson.h"

#include <cstddef>
#include <optional>
#include <string>

namespace {

// The code of a source, or an empty text when the map does not hold it.
std::wstring CodeOf(const vitalis::Capabilities& caps, const wchar_t* source)
{
    const auto found = caps.sensors.find(source);
    return found == caps.sensors.end() ? std::wstring() : found->second;
}

}  // namespace

TEST(capabilities_sensors_are_read_by_source)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"tmp": {"available": false, "reason": "no_sensor"}}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": {"cpu_temperature": "needs_elevation", "board": "unsupported", "memory_temperature": "ok", "power": "ok", "gpu_power": "no_sensor"}})json");
    CHECK(caps.has_value());
    if (!caps) {
        return;
    }
    CHECK_EQ(caps->sensors.size(), std::size_t{5});
    CHECK(CodeOf(*caps, L"cpu_temperature") == L"needs_elevation");
    CHECK(CodeOf(*caps, L"board") == L"unsupported");
    CHECK(CodeOf(*caps, L"memory_temperature") == L"ok");
    CHECK(CodeOf(*caps, L"power") == L"ok");
    CHECK(CodeOf(*caps, L"gpu_power") == L"no_sensor");
}

TEST(capabilities_sensors_absent_object_is_empty)
{
    // macOS writes no sensors object: the map is empty and the document is still valid.
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {"cpu": {"available": true}}, "gpus": [], "volumes": [], "fps": {"available": false}})json");
    CHECK(caps.has_value());
    if (caps) {
        CHECK(caps->sensors.empty());
    }
}

TEST(capabilities_sensors_null_object_is_empty)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": null})json");
    CHECK(caps.has_value());
    if (caps) {
        CHECK(caps->sensors.empty());
    }
}

TEST(capabilities_sensors_null_source_is_left_out)
{
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": {"board": null, "power": "ok"}})json");
    CHECK(caps.has_value());
    if (caps) {
        CHECK_EQ(caps->sensors.size(), std::size_t{1});
        CHECK(CodeOf(*caps, L"power") == L"ok");
    }
}

TEST(capabilities_sensors_unknown_code_is_kept_as_text)
{
    // The shell maps the codes it knows (GeneralPageModel SensorStateKey); a code it does not know is kept, not refused.
    const std::optional<vitalis::Capabilities> caps = vitalis::ParseCapabilities(
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": {"cpu_temperature": "future_code"}})json");
    CHECK(caps.has_value());
    if (caps) {
        CHECK(CodeOf(*caps, L"cpu_temperature") == L"future_code");
    }
}

TEST(capabilities_sensors_wrong_type_refuses_the_document)
{
    // An object that is not an object, or a source whose code is not text, refuses the whole document.
    const char* const documents[] = {
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": "ok"})json",
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": ["ok"]})json",
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": {"power": 1}})json",
        R"json({"schema": 1, "written_at_ms": 5, "modules": {}, "gpus": [], "volumes": [], "fps": {"available": false}, "sensors": {"power": true}})json",
    };
    for (const char* text : documents) {
        CHECK(!vitalis::ParseCapabilities(text).has_value());
    }
}
