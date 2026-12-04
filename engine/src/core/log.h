// Structured logging. Human-readable by default; `--log-json` switches to JSON lines on stderr so
// tools/agents can parse them. Every line carries the current simulation tick.
#pragma once

#include <cstdint>

namespace gamic {

enum class LogLevel
{
    Debug = 0,
    Info = 1,
    Warn = 2,
    Error = 3
};

// Switches output to one JSON object per line ({"level", "cat", "tick", "msg"}) instead of plain text.
void log_set_json(bool enabled);

// Drops messages below this level.
void log_set_min_level(LogLevel level);

// The simulation tick stamped on every following line (the app sets it each tick).
void log_set_tick(uint64_t tick);

// Logs a printf-style message under a category ("render", "physics", ...). Prefer the GAMIC_INFO etc. macros.
#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
void logf(LogLevel level, const char* category, const char* fmt, ...);

// Logs a message as it is (no formatting).
void log_message(LogLevel level, const char* category, const char* message);

} // namespace gamic

#define GAMIC_DEBUG(cat, ...) ::gamic::logf(::gamic::LogLevel::Debug, cat, __VA_ARGS__)
#define GAMIC_INFO(cat, ...) ::gamic::logf(::gamic::LogLevel::Info, cat, __VA_ARGS__)
#define GAMIC_WARN(cat, ...) ::gamic::logf(::gamic::LogLevel::Warn, cat, __VA_ARGS__)
#define GAMIC_ERROR(cat, ...) ::gamic::logf(::gamic::LogLevel::Error, cat, __VA_ARGS__)
