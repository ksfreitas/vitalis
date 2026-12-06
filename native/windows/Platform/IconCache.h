#pragma once
// Tray icon cache for the resident shell (FR-014, US-008). A miss renders the icon
// through an IIconFactory, a hit returns the stored HICON, so an unchanged reading
// is never redrawn. Bounded to kMaxEntries with least-recently-used eviction;
// every icon the cache owns is destroyed through the factory exactly once.
//
// Lifetime rule: an HICON returned by Get stays valid until the next Get call,
// because Get is the only place that evicts. The tray host passes the icon to
// Shell_NotifyIcon (NIM_ADD or NIM_MODIFY) before it calls Get again.
// No pinning is needed, so there is no Pin/Unpin: Shell_NotifyIcon copies the icon
// during NIM_ADD and NIM_MODIFY, so the shell keeps showing its own copy after the
// cache destroys this one. Clear() is the other way icons are destroyed; the tray
// host calls it on DPI or theme change, then re-adds every icon.
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>

namespace vitalis {

// Everything that changes the pixels of a tray icon. Equal keys produce identical
// icons, so the cache may reuse one for the other.
struct IconKey {
    std::string indicator;           // stable indicator id, e.g. "cpu" or "gpu.0"
    std::string text;                // rendered text, e.g. "42" or "1.2G"
    std::uint8_t state = 0;          // reading state (normal, warning, critical, ...)
    std::uint8_t style = 0;          // number, bar or columns
    std::uint32_t sizePx = 0;        // icon edge in pixels for the current DPI
    bool lightTheme = false;         // taskbar ink (SystemUsesLightTheme)
    bool alertColor = false;         // alert color enabled
    bool crisp = false;              // crisp mode (3 x 5 master at 16 px)
    // Column samples hash (columns style) or bar level quantized to the pixel (bar style).
    // Zero for the number style, where the text already decides the pixels.
    std::uint64_t dataHash = 0;
};

bool operator==(const IconKey& a, const IconKey& b);

struct IconKeyHash {
    std::size_t operator()(const IconKey& key) const;
};

// Rendering seam. The Direct2D renderer implements it; tests use a fake so no GDI is needed.
struct IIconFactory {
    virtual ~IIconFactory() = default;
    // Renders the icon for key. Returns nullptr on failure; failures are not cached.
    virtual HICON Create(const IconKey& key) = 0;
    // Destroys an icon returned by Create. Called exactly once per created icon.
    virtual void Destroy(HICON icon) = 0;
};

class IconCache {
public:
    static constexpr std::size_t kMaxEntries = 64;

    // The factory must outlive the cache, because the destructor destroys every icon through it.
    explicit IconCache(IIconFactory& factory);
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    // Returns the cached icon, or renders one on a miss. A hit makes the entry the most recent one.
    // Eviction on a miss destroys the least recent entry, never the icon returned by this call.
    HICON Get(const IconKey& key);

    // Destroys every icon and empties the cache. The hit and miss counters are kept.
    void Clear();

    std::size_t Size() const;
    std::uint64_t Hits() const;
    // Counts every Get that was not a hit, including failed renders.
    std::uint64_t Misses() const;

private:
    struct Entry {
        IconKey key;
        HICON icon;
    };
    using EntryList = std::list<Entry>;  // front is the most recently used entry

    IIconFactory& factory_;
    EntryList entries_;
    std::unordered_map<IconKey, EntryList::iterator, IconKeyHash> index_;
    std::uint64_t hits_ = 0;
    std::uint64_t misses_ = 0;
};

}  // namespace vitalis
