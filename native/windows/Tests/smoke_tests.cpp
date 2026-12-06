// Smoke test: proves that the Tests project compiles, links Platform and runs through the harness.
#include "TestHarness.h"

#include "Platform/Platform.h"

TEST(smoke_platform_version)
{
    CHECK(PlatformVersion() > 0);
}
