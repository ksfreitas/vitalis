#include "IconCache.h"

#include <cstdint>
#include <functional>
#include <string>

namespace vitalis {

namespace {

// Boost-style hash combine. The constant is the 32-bit golden-ratio value. The hash lives in this process only, so its
// value need not match across builds.
void HashCombine(std::size_t& seed, std::size_t value)
{
    seed ^= value + static_cast<std::size_t>(0x9e3779b9u) + (seed << 6) + (seed >> 2);
}

}  // namespace

bool operator==(const IconKey& a, const IconKey& b)
{
    // Cheap fields first, so the string comparisons run only when the rest match.
    return a.state == b.state && a.style == b.style && a.sizePx == b.sizePx && a.lightTheme == b.lightTheme &&
           a.alertColor == b.alertColor && a.crisp == b.crisp && a.dataHash == b.dataHash &&
           a.indicator == b.indicator && a.text == b.text;
}

std::size_t IconKeyHash::operator()(const IconKey& key) const
{
    std::size_t seed = std::hash<std::string>{}(key.indicator);
    HashCombine(seed, std::hash<std::string>{}(key.text));
    HashCombine(seed, std::hash<std::uint64_t>{}(key.dataHash));
    HashCombine(seed, static_cast<std::size_t>(key.state));
    HashCombine(seed, static_cast<std::size_t>(key.style));
    HashCombine(seed, static_cast<std::size_t>(key.sizePx));
    const std::size_t flags = (key.lightTheme ? 1u : 0u) | (key.alertColor ? 2u : 0u) | (key.crisp ? 4u : 0u);
    HashCombine(seed, flags);
    return seed;
}

IconCache::IconCache(IIconFactory& factory)
    : factory_(factory)
{
}

IconCache::~IconCache()
{
    Clear();
}

HICON IconCache::Get(const IconKey& key)
{
    const auto found = index_.find(key);
    if (found != index_.end()) {
        ++hits_;
        // Splicing keeps the list iterator valid, so the index needs no update.
        entries_.splice(entries_.begin(), entries_, found->second);
        return found->second->icon;
    }

    ++misses_;
    HICON icon = factory_.Create(key);
    if (icon == nullptr) {
        return nullptr;
    }

    if (entries_.size() >= kMaxEntries) {
        // The victim is the back entry. The icon returned here is inserted at the front, so it is never the victim.
        const Entry& victim = entries_.back();
        index_.erase(victim.key);
        factory_.Destroy(victim.icon);
        entries_.pop_back();
    }
    entries_.push_front(Entry{key, icon});
    index_.emplace(key, entries_.begin());
    return icon;
}

void IconCache::Clear()
{
    for (const Entry& entry : entries_) {
        factory_.Destroy(entry.icon);
    }
    entries_.clear();
    index_.clear();
}

std::size_t IconCache::Size() const
{
    return entries_.size();
}

std::uint64_t IconCache::Hits() const
{
    return hits_;
}

std::uint64_t IconCache::Misses() const
{
    return misses_;
}

}  // namespace vitalis
