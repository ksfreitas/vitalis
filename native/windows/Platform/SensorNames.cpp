#include "SensorNames.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace vitalis {
namespace {

// The string keys of the sensor rows. The shell's string table gives the words for them.
constexpr std::wstring_view kZoneCpu = L"panel.tmp.zone.cpu";
constexpr std::wstring_view kZoneCcd = L"panel.tmp.zone.ccd";
constexpr std::wstring_view kZoneBoard = L"panel.tmp.zone.board";
constexpr std::wstring_view kZoneMemory = L"panel.tmp.zone.memory";
constexpr std::wstring_view kFan = L"panel.tmp.fan";
constexpr std::wstring_view kPowerPackage = L"panel.tmp.power.package";
constexpr std::wstring_view kPowerCores = L"panel.tmp.power.cores";
constexpr std::wstring_view kPowerDram = L"panel.tmp.power.dram";
constexpr std::wstring_view kPowerGpu = L"panel.tmp.power.gpu";

// The prefixes of the indexed ids.
constexpr std::wstring_view kPrefixCcd = L"amd:ccd";
constexpr std::wstring_view kPrefixIte = L"ite:";
constexpr std::wstring_view kPrefixTemp = L"temp";
constexpr std::wstring_view kPrefixFan = L"fan";
constexpr std::wstring_view kPrefixSpd = L"spd:";
constexpr std::wstring_view kPrefixGpu = L"gpu:";

// The longest index that ParseDecimal reads (six digits), so the number fits an int. The longest hex text of an address or a
// chip id is eight digits, so it fits an unsigned int.
constexpr std::size_t kMaxDecimalDigits = 6;
constexpr std::size_t kMaxHexDigits = 8;

// The SPD5118 addresses of the memory modules (contracts.md): 0x50 is module 1 and 0x57 is module 8.
constexpr unsigned kSpdFirstAddress = 0x50u;
constexpr unsigned kSpdLastAddress = 0x57u;

// The value of a hex digit, or -1 for another character.
int HexDigitValue(wchar_t c)
{
    if (c >= L'0' && c <= L'9') {
        return static_cast<int>(c - L'0');
    }
    if (c >= L'a' && c <= L'f') {
        return static_cast<int>(c - L'a') + 10;
    }
    if (c >= L'A' && c <= L'F') {
        return static_cast<int>(c - L'A') + 10;
    }
    return -1;
}

// True for a non-empty text of hex digits, at most kMaxHexDigits long.
bool IsHexText(std::wstring_view text)
{
    if (text.empty() || text.size() > kMaxHexDigits) {
        return false;
    }
    for (const wchar_t c : text) {
        if (HexDigitValue(c) < 0) {
            return false;
        }
    }
    return true;
}

// The value of a hex text (IsHexText). False for any other text.
bool ParseHex(std::wstring_view text, unsigned& out)
{
    if (!IsHexText(text)) {
        return false;
    }
    unsigned value = 0;
    for (const wchar_t c : text) {
        value = value * 16u + static_cast<unsigned>(HexDigitValue(c));
    }
    out = value;
    return true;
}

// The value of a decimal text. False for an empty text, another character or more than kMaxDecimalDigits digits.
bool ParseDecimal(std::wstring_view text, int& out)
{
    if (text.empty() || text.size() > kMaxDecimalDigits) {
        return false;
    }
    int value = 0;
    for (const wchar_t c : text) {
        if (c < L'0' || c > L'9') {
            return false;
        }
        value = value * 10 + static_cast<int>(c - L'0');
    }
    out = value;
    return true;
}

// A name with its key and number.
SensorName Named(std::wstring_view key, int number, const std::wstring& rawId)
{
    SensorName name;
    name.key = std::wstring(key);
    name.number = number;
    name.raw = rawId;
    return name;
}

// A name with no key: the raw id is shown as the label.
SensorName Unmapped(const std::wstring& rawId)
{
    SensorName name;
    name.raw = rawId;
    return name;
}

}  // namespace

SensorName ClassifySensor(const std::wstring& rawId)
{
    const std::wstring_view id(rawId);

    // Fixed ids: the processor temperature and the processor power parts.
    if (id == L"amd:tctl" || id == L"intel:package") {
        return Named(kZoneCpu, -1, rawId);
    }
    if (id == L"cpu:package") {
        return Named(kPowerPackage, -1, rawId);
    }
    if (id == L"cpu:cores") {
        return Named(kPowerCores, -1, rawId);
    }
    if (id == L"cpu:dram") {
        return Named(kPowerDram, -1, rawId);
    }

    // Indexed ids: the text after the prefix is the index, or the address for an SPD module.
    int index = 0;
    if (id.starts_with(kPrefixCcd)) {
        return ParseDecimal(id.substr(kPrefixCcd.size()), index) ? Named(kZoneCcd, index, rawId) : Unmapped(rawId);
    }
    if (id.starts_with(kPrefixIte)) {
        const std::wstring_view rest = id.substr(kPrefixIte.size());
        const std::size_t colon = rest.find(L':');
        if (colon == std::wstring_view::npos || !IsHexText(rest.substr(0, colon))) {
            return Unmapped(rawId);
        }
        const std::wstring_view sensor = rest.substr(colon + 1);
        if (sensor.starts_with(kPrefixTemp) && ParseDecimal(sensor.substr(kPrefixTemp.size()), index)) {
            return Named(kZoneBoard, index, rawId);
        }
        if (sensor.starts_with(kPrefixFan) && ParseDecimal(sensor.substr(kPrefixFan.size()), index)) {
            return Named(kFan, index, rawId);
        }
        return Unmapped(rawId);
    }
    if (id.starts_with(kPrefixSpd)) {
        unsigned address = 0;
        if (ParseHex(id.substr(kPrefixSpd.size()), address) && address >= kSpdFirstAddress && address <= kSpdLastAddress) {
            return Named(kZoneMemory, static_cast<int>(address - kSpdFirstAddress) + 1, rawId);
        }
        return Unmapped(rawId);
    }
    if (id.starts_with(kPrefixGpu)) {
        return ParseDecimal(id.substr(kPrefixGpu.size()), index) ? Named(kPowerGpu, index, rawId) : Unmapped(rawId);
    }

    // ACPI names such as \_tz.tz10 and the macOS names are not mapped.
    return Unmapped(rawId);
}

}  // namespace vitalis
