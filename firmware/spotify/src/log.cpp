#include "log.h"
#include "spotify_api.h" // for DEBUG_MODE default

LogLevel g_logLevel = DEBUG_MODE ? LOG_LEVEL_DEBUG : LOG_LEVEL_INFO;

// Serializes writes from both cores so lines never tear mid-print.
// Created on first use — the first logs happen in setup() before the
// polling task exists, so lazy init is single-threaded in practice.
static SemaphoreHandle_t s_logMutex = nullptr;

void logWrite(LogLevel level, const char* tag, const char* fmt, ...) {
  if (level > g_logLevel) return;

  static const char kLevelChar[] = {'E', 'W', 'I', 'D'};

  char buf[256];
  unsigned long ms = millis();
  int n = snprintf(buf, sizeof(buf), "[%6lu.%03lu][%c][%u][%-5s] ",
                   ms / 1000UL, ms % 1000UL,
                   kLevelChar[level], (unsigned)xPortGetCoreID(), tag);
  if (n < 0) return;
  if (n > (int)sizeof(buf) - 2) n = sizeof(buf) - 2;

  va_list args;
  va_start(args, fmt);
  vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, args); // reserve 1 byte for \n
  va_end(args);

  size_t len = strlen(buf);
  buf[len++] = '\n';

  if (!s_logMutex) {
    s_logMutex = xSemaphoreCreateMutex();
  }
  if (s_logMutex && xSemaphoreTake(s_logMutex, 50 / portTICK_PERIOD_MS) == pdTRUE) {
    Serial.write((const uint8_t*)buf, len);
    xSemaphoreGive(s_logMutex);
  } else {
    // Mutex busy too long — a torn line beats a dropped one
    Serial.write((const uint8_t*)buf, len);
  }
}
