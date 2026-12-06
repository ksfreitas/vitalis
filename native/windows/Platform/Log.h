#pragma once
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

namespace vitalis {

// Ordered from most to least severe; a message is written when its level is
// at or above the configured one, i.e. its value is <= the configured value.
// Notice is the default: the indicator decisions and device attempts kept for support.
enum class LogLevel { Error, Notice, Info, Debug };

// Appends UTF-8 lines to vitalis.log. Thread-safe. Never throws. Keeps one
// previous generation (vitalis.log.1) once the file passes 1 MiB.
class Log {
public:
    explicit Log(std::filesystem::path logFile, LogLevel level = LogLevel::Notice);

    void setLevel(LogLevel level);

    // No personal data: process command lines, user names, file contents and
    // device identifiers must never be passed to log(). Use shortId() for
    // anything that identifies a device.
    void log(LogLevel level, std::string_view message);

private:
    void rollIfNeeded();

    std::mutex mutex_;
    std::filesystem::path logFile_;
    LogLevel level_;
};

// Stable "id-xxxxxxxx" token (FNV-1a 32-bit, lowercase hex) that lets logs
// correlate a device without writing its identifier.
std::string shortId(std::string_view identifier);

}  // namespace vitalis
