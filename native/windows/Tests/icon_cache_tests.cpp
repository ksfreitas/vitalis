// IconCache tests (FR-014, US-008). A fake factory hands out fake handles and records
// every Create and Destroy, so no GDI call is made.
#include "TestHarness.h"

#include "Platform/IconCache.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace {

using vitalis::IconCache;
using vitalis::IconKey;
using vitalis::IconKeyHash;
using vitalis::IIconFactory;

class FakeIconFactory final : public IIconFactory {
public:
    HICON Create(const IconKey&) override
    {
        if (failNext_) {
            failNext_ = false;
            return nullptr;
        }
        ++created_;
        HICON icon = reinterpret_cast<HICON>(static_cast<std::uintptr_t>(++next_));
        handles_.push_back(icon);
        return icon;
    }

    void Destroy(HICON icon) override
    {
        ++destroyCalls_;
        ++destroyCounts_[reinterpret_cast<std::uintptr_t>(icon)];
    }

    void FailNextCreate()
    {
        failNext_ = true;
    }

    std::uint64_t Created() const
    {
        return created_;
    }

    std::uint64_t DestroyCalls() const
    {
        return destroyCalls_;
    }

    int DestroyCount(HICON icon) const
    {
        const auto found = destroyCounts_.find(reinterpret_cast<std::uintptr_t>(icon));
        return found == destroyCounts_.end() ? 0 : found->second;
    }

    // True when every icon ever created was destroyed exactly once.
    bool EveryCreatedIconDestroyedOnce() const
    {
        for (HICON icon : handles_) {
            if (DestroyCount(icon) != 1) {
                return false;
            }
        }
        return destroyCalls_ == created_;
    }

private:
    std::uintptr_t next_ = 0;
    std::uint64_t created_ = 0;
    std::uint64_t destroyCalls_ = 0;
    bool failNext_ = false;
    std::vector<HICON> handles_;
    std::map<std::uintptr_t, int> destroyCounts_;
};

// Distinct keys differ only by text, so n gives n different icons.
IconKey MakeKey(int n)
{
    IconKey key;
    key.indicator = "cpu";
    key.text = std::to_string(n);
    key.state = 0;
    key.style = 0;
    key.sizePx = 16;
    key.lightTheme = false;
    return key;
}

}  // namespace

TEST(icon_cache_miss_then_hit)
{
    FakeIconFactory factory;
    IconCache cache(factory);

    const HICON first = cache.Get(MakeKey(1));
    CHECK(first != nullptr);
    CHECK_EQ(cache.Misses(), std::uint64_t{1});
    CHECK_EQ(cache.Hits(), std::uint64_t{0});
    CHECK_EQ(factory.Created(), std::uint64_t{1});

    const HICON second = cache.Get(MakeKey(1));
    CHECK_EQ(second, first);
    CHECK_EQ(cache.Hits(), std::uint64_t{1});
    CHECK_EQ(cache.Misses(), std::uint64_t{1});
    CHECK_EQ(factory.Created(), std::uint64_t{1});
    CHECK_EQ(cache.Size(), std::size_t{1});
}

TEST(icon_cache_each_key_field_makes_a_distinct_entry)
{
    FakeIconFactory factory;
    IconCache cache(factory);
    const IconKey base = MakeKey(0);
    const HICON baseIcon = cache.Get(base);

    std::vector<IconKey> variants;
    IconKey variant = base;
    variant.indicator = "gpu";
    variants.push_back(variant);
    variant = base;
    variant.text = "1";
    variants.push_back(variant);
    variant = base;
    variant.state = 1;
    variants.push_back(variant);
    variant = base;
    variant.style = 1;
    variants.push_back(variant);
    variant = base;
    variant.sizePx = 20;
    variants.push_back(variant);
    variant = base;
    variant.lightTheme = true;
    variants.push_back(variant);
    variant = base;
    variant.alertColor = true;
    variants.push_back(variant);
    variant = base;
    variant.crisp = true;
    variants.push_back(variant);
    variant = base;
    variant.dataHash = 7;
    variants.push_back(variant);

    for (const IconKey& other : variants) {
        const HICON icon = cache.Get(other);
        CHECK(icon != nullptr);
        CHECK(icon != baseIcon);
    }
    CHECK_EQ(cache.Size(), variants.size() + 1);
    CHECK_EQ(cache.Misses(), static_cast<std::uint64_t>(variants.size() + 1));
    CHECK_EQ(cache.Hits(), std::uint64_t{0});
}

TEST(icon_cache_key_equality_and_hash_follow_every_field)
{
    const IconKey a = MakeKey(3);
    const IconKey same = MakeKey(3);
    CHECK(a == same);
    CHECK_EQ(IconKeyHash{}(a), IconKeyHash{}(same));

    IconKey other = MakeKey(3);
    other.lightTheme = true;
    CHECK(!(a == other));

    other = MakeKey(3);
    other.dataHash = 1;
    CHECK(!(a == other));

    other = MakeKey(4);
    CHECK(!(a == other));
}

TEST(icon_cache_holds_at_most_64_entries)
{
    FakeIconFactory factory;
    IconCache cache(factory);
    for (int i = 0; i < 64; ++i) {
        cache.Get(MakeKey(i));
    }
    CHECK_EQ(cache.Size(), std::size_t{64});
    CHECK_EQ(factory.DestroyCalls(), std::uint64_t{0});

    cache.Get(MakeKey(64));
    CHECK_EQ(cache.Size(), std::size_t{64});
    CHECK_EQ(factory.DestroyCalls(), std::uint64_t{1});
}

TEST(icon_cache_evicts_least_recently_used_first)
{
    FakeIconFactory factory;
    IconCache cache(factory);
    std::vector<HICON> icons;
    for (int i = 0; i < 64; ++i) {
        icons.push_back(cache.Get(MakeKey(i)));
    }

    // Key 0 is the oldest, so the 65th key evicts it and nothing else.
    cache.Get(MakeKey(64));
    CHECK_EQ(factory.DestroyCount(icons[0]), 1);
    CHECK_EQ(factory.DestroyCount(icons[1]), 0);

    // Key 1 is now the oldest: key 0 misses again and evicts key 1.
    const std::uint64_t missesBefore = cache.Misses();
    cache.Get(MakeKey(0));
    CHECK_EQ(cache.Misses(), missesBefore + 1);
    CHECK_EQ(factory.DestroyCount(icons[1]), 1);

    // Key 2 survived both evictions, so it is still a hit.
    const std::uint64_t hitsBefore = cache.Hits();
    CHECK_EQ(cache.Get(MakeKey(2)), icons[2]);
    CHECK_EQ(cache.Hits(), hitsBefore + 1);
}

TEST(icon_cache_hit_refreshes_recency)
{
    FakeIconFactory factory;
    IconCache cache(factory);
    std::vector<HICON> icons;
    for (int i = 0; i < 64; ++i) {
        icons.push_back(cache.Get(MakeKey(i)));
    }

    // The hit moves key 0 to the most recent position, so key 1 becomes the eviction victim.
    CHECK_EQ(cache.Get(MakeKey(0)), icons[0]);
    cache.Get(MakeKey(64));
    CHECK_EQ(factory.DestroyCount(icons[0]), 0);
    CHECK_EQ(factory.DestroyCount(icons[1]), 1);
    CHECK_EQ(cache.Get(MakeKey(0)), icons[0]);
    CHECK_EQ(cache.Hits(), std::uint64_t{2});
    CHECK_EQ(factory.Created(), std::uint64_t{65});
}

TEST(icon_cache_destroys_each_created_icon_exactly_once)
{
    FakeIconFactory factory;
    IconCache cache(factory);
    for (int i = 0; i < 70; ++i) {
        cache.Get(MakeKey(i));
    }
    // Keys 60 to 69 are still cached, so these are hits.
    for (int i = 60; i < 70; ++i) {
        cache.Get(MakeKey(i));
    }
    CHECK_EQ(factory.Created(), std::uint64_t{70});
    CHECK_EQ(factory.DestroyCalls(), std::uint64_t{6});

    cache.Clear();
    CHECK_EQ(factory.DestroyCalls(), std::uint64_t{70});
    CHECK(factory.EveryCreatedIconDestroyedOnce());
}

TEST(icon_cache_clear_destroys_everything_and_empties_the_cache)
{
    FakeIconFactory factory;
    IconCache cache(factory);
    for (int i = 0; i < 5; ++i) {
        cache.Get(MakeKey(i));
    }

    cache.Clear();
    CHECK_EQ(cache.Size(), std::size_t{0});
    CHECK_EQ(factory.DestroyCalls(), std::uint64_t{5});
    CHECK(factory.EveryCreatedIconDestroyedOnce());

    // The counters survive Clear, and a key cached before Clear misses again.
    CHECK_EQ(cache.Misses(), std::uint64_t{5});
    cache.Get(MakeKey(0));
    CHECK_EQ(cache.Misses(), std::uint64_t{6});
    CHECK_EQ(cache.Size(), std::size_t{1});
}

TEST(icon_cache_destructor_destroys_everything)
{
    FakeIconFactory factory;
    {
        IconCache cache(factory);
        for (int i = 0; i < 3; ++i) {
            cache.Get(MakeKey(i));
        }
        CHECK_EQ(factory.DestroyCalls(), std::uint64_t{0});
    }
    CHECK_EQ(factory.DestroyCalls(), std::uint64_t{3});
    CHECK(factory.EveryCreatedIconDestroyedOnce());
}

TEST(icon_cache_failed_render_is_not_cached)
{
    FakeIconFactory factory;
    IconCache cache(factory);

    factory.FailNextCreate();
    CHECK(cache.Get(MakeKey(0)) == nullptr);
    CHECK_EQ(cache.Size(), std::size_t{0});
    CHECK_EQ(cache.Misses(), std::uint64_t{1});

    // The next request renders again instead of returning the failure.
    CHECK(cache.Get(MakeKey(0)) != nullptr);
    CHECK_EQ(cache.Size(), std::size_t{1});
    CHECK_EQ(factory.Created(), std::uint64_t{1});
}
