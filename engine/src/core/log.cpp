#include "core/log.h"

#include <cstdarg>
#include <cstdio>
#include <string>
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace gamic {
namespace {
bool g_json = false;
LogLevel g_min_level = LogLevel::Debug;
uint64_t g_tick = 0;

const char* level_name(LogLevel level)
{
    switch (level)
    {
    case LogLevel::Debug:
        return "debug";
    case LogLevel::Info:
        return "info";
    case LogLevel::Warn:
        return "warn";
    case LogLevel::Error:
        return "error";
    }
    return "?";
}

std::string json_escape(const char* s)
{
    std::string out;
    for (; *s; ++s)
    {
        char c = *s;
        switch (c)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(c) < 0x20)
            {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            }
            else
            {
                out += c;
            }
        }
    }
    return out;
}
} // namespace

void log_set_json(bool enabled)
{
    g_json = enabled;
}
void log_set_min_level(LogLevel level)
{
    g_min_level = level;
}
void log_set_tick(uint64_t tick)
{
    g_tick = tick;
}

void log_message(LogLevel level, const char* category, const char* message)
{
    if (level < g_min_level)
    {
        return;
    }
#ifdef __ANDROID__
    // Android drops stdout/stderr: logcat, tag "gamic" (adb logcat -s gamic)
    const int prio = level == LogLevel::Error  ? ANDROID_LOG_ERROR
                     : level == LogLevel::Warn ? ANDROID_LOG_WARN
                     : level == LogLevel::Info ? ANDROID_LOG_INFO
                                               : ANDROID_LOG_DEBUG;
    __android_log_print(prio, "gamic", "[%s] [t=%llu] %s", category, static_cast<unsigned long long>(g_tick),
                        message);
    return;
#endif
    if (g_json)
    {
        std::fprintf(stderr, "{\"level\":\"%s\",\"cat\":\"%s\",\"tick\":%llu,\"msg\":\"%s\"}\n",
                     level_name(level), category, static_cast<unsigned long long>(g_tick),
                     json_escape(message).c_str());
    }
    else
    {
        std::fprintf(stderr, "[%-5s] [%s] [t=%llu] %s\n", level_name(level), category,
                     static_cast<unsigned long long>(g_tick), message);
    }
}

void logf(LogLevel level, const char* category, const char* fmt, ...)
{
    if (level < g_min_level)
    {
        return;
    }
    char buf[2048];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    log_message(level, category, buf);
}

} // namespace gamic
