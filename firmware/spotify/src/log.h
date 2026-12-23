/*
 * Serial logging for Spotify Controller ESP32-S3
 *
 * One line per event, written atomically so output from Core 0 (polling
 * task) and Core 1 (loop) can't interleave mid-line:
 *
 *   [   123.456][I][0][auth ] token refreshed, expires in 3600 s
 *    uptime s    lvl core tag  message
 *
 * Levels: E error, W warn, I info, D debug. Debug lines are compiled in but
 * only printed when g_logLevel >= LOG_LEVEL_DEBUG (default follows the
 * DEBUG_MODE flag in spotify_api.h).
 */

#ifndef PLAYDECK_LOG_H
#define PLAYDECK_LOG_H

#include <Arduino.h>

enum LogLevel : uint8_t {
  LOG_LEVEL_ERROR = 0,
  LOG_LEVEL_WARN  = 1,
  LOG_LEVEL_INFO  = 2,
  LOG_LEVEL_DEBUG = 3,
};

// Runtime threshold — lines above this level are skipped.
extern LogLevel g_logLevel;

void logWrite(LogLevel level, const char* tag, const char* fmt, ...)
    __attribute__((format(printf, 3, 4)));

#define LOGE(tag, fmt, ...) logWrite(LOG_LEVEL_ERROR, tag, fmt, ##__VA_ARGS__)
#define LOGW(tag, fmt, ...) logWrite(LOG_LEVEL_WARN,  tag, fmt, ##__VA_ARGS__)
#define LOGI(tag, fmt, ...) logWrite(LOG_LEVEL_INFO,  tag, fmt, ##__VA_ARGS__)
#define LOGD(tag, fmt, ...) logWrite(LOG_LEVEL_DEBUG, tag, fmt, ##__VA_ARGS__)

#endif // PLAYDECK_LOG_H
