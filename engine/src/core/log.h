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

void log_set_json(bool enabled);
void log_set_min_level(LogLevel level);
void log_set_tick(uint64_t tick);

#if defined(__clang__) || defined(__GNUC__)
__attribute__((format(printf, 3, 4)))
#endif
void logf(LogLevel level, const char* category, const char* fmt, ...);

void log_message(LogLevel level, const char* category, const char* message);

} // namespace gamic

#define GAMIC_DEBUG(cat, ...) ::gamic::logf(::gamic::LogLevel::Debug, cat, __VA_ARGS__)
#define GAMIC_INFO(cat, ...) ::gamic::logf(::gamic::LogLevel::Info, cat, __VA_ARGS__)
#define GAMIC_WARN(cat, ...) ::gamic::logf(::gamic::LogLevel::Warn, cat, __VA_ARGS__)
#define GAMIC_ERROR(cat, ...) ::gamic::logf(::gamic::LogLevel::Error, cat, __VA_ARGS__)
