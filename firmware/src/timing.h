#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

namespace timing {

constexpr uint32_t normal = 600;
constexpr uint32_t backoff = 1800;
constexpr uint32_t maxDelay = 21600;

// Zero means the clock is unavailable, including a cold boot before the first sync.
inline uint32_t clockSeconds(time_t value = time(nullptr)) {
  if (value < 1704067200 || (uint64_t)value > UINT32_MAX) return 0;  // 2024-01-01 UTC
  return (uint32_t)value;
}

// UTC civil date to Unix time. mktime would apply the board's local time zone.
inline int64_t utcSeconds(int y, int mo, int d, int h, int mi, int sec) {
  y -= mo <= 2;
  int era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = y - era * 400;
  unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  int64_t days = (int64_t)era * 146097 + (int)doe - 719468;
  return days * 86400 + h * 3600 + mi * 60 + sec;
}

// HTTPClient trims header whitespace. Accept delay-seconds or a GMT HTTP date.
inline uint32_t retryDelay(const char *value, time_t now) {
  if (!value || !*value) return 0;
  if (*value >= '0' && *value <= '9') {
    char *end;
    unsigned long seconds = strtoul(value, &end, 10);
    if (*end) return 0;
    return seconds > maxDelay ? maxDelay : seconds;
  }
  struct tm date = {};
  const char *end = strptime(value, "%a, %d %b %Y %H:%M:%S GMT", &date);
  if (!end || *end) return 0;
  int64_t seconds = utcSeconds(date.tm_year + 1900, date.tm_mon + 1, date.tm_mday,
                               date.tm_hour, date.tm_min, date.tm_sec) - now;
  if (seconds <= 0) return 0;
  return seconds > maxDelay ? maxDelay : (uint32_t)seconds;
}

// One instance per provider and wake cycle, shared by diagnostics, OAuth and usage.
struct Retry {
  bool limited = false;
  uint32_t seconds = normal;

  void record(int code, const char *header, time_t now) {
    if (code != 429 && code != 503) return;
    if (code == 429) limited = true;
    uint32_t delay = retryDelay(header, now);
    if (limited && delay < backoff) delay = backoff;
    if (delay > seconds) seconds = delay;
  }

  uint32_t waitSeconds(bool reauth) const {
    return reauth && seconds < backoff ? backoff : seconds;
  }
};

}  // namespace timing
