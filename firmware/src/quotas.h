#pragma once

#include <ArduinoJson.h>
#include <stdio.h>
#include "timing.h"

namespace quotas {

enum class WindowState { NoData, LastKnown, Idle, Active };

struct Window {
  int pct = -1;  // no limit for this window
  uint32_t reset = 0;

  WindowState stateAt(uint32_t now) const {
    if (pct < 0) return WindowState::NoData;
    if (!now) return WindowState::LastKnown;
    if (!reset) return WindowState::Idle;
    return reset > now ? WindowState::Active : WindowState::NoData;
  }
};

struct Snapshot {
  Window w5, w7;
  char plan[16] = "";
};

inline bool readPercent(JsonVariantConst value, Window &out) {
  if (!value.is<double>()) return false;
  double pct = value.as<double>();
  if (!(pct >= 0 && pct <= 100)) return false;
  out.pct = (int)(pct + 0.5);
  return true;
}

// Validate into a temporary snapshot so a bad second window cannot replace the first.
inline bool parseCodex(const char *body, Snapshot &out) {
  JsonDocument filter, doc;
  filter["rate_limit"]["primary_window"] = true;
  filter["rate_limit"]["secondary_window"] = true;
  filter["plan_type"] = true;
  if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return false;
  JsonObjectConst limits = doc["rate_limit"].as<JsonObjectConst>();
  if (limits.isNull()) return false;

  Snapshot next;
  for (const char *name : {"primary_window", "secondary_window"}) {
    JsonVariantConst w = limits[name];
    if (w.isNull()) continue;  // a weekly-only plan can have a null secondary window
    if (!w.is<JsonObjectConst>() || !w["limit_window_seconds"].is<uint32_t>()) return false;
    uint32_t seconds = w["limit_window_seconds"].as<uint32_t>();
    Window *target = seconds == 18000 ? &next.w5 : seconds == 604800 ? &next.w7 : nullptr;
    if (!target || target->pct >= 0) return false;  // unknown or duplicate window
    if (!readPercent(w["used_percent"], *target) || !w["reset_at"].is<uint32_t>()) return false;
    target->reset = w["reset_at"].as<uint32_t>();
    if (!target->reset) return false;
  }
  if (next.w5.pct < 0 && next.w7.pct < 0) return false;
  if (!doc["plan_type"].isNull()) {
    const char *plan = doc["plan_type"].as<const char *>();
    if (!plan) return false;
    snprintf(next.plan, sizeof next.plan, "%s", plan);
  }
  out = next;
  return true;
}

inline bool readDigits(const char *&s, int count, int &value) {
  value = 0;
  while (count--) {
    if (*s < '0' || *s > '9') return false;
    value = value * 10 + (*s++ - '0');
  }
  return true;
}

// Claude timestamps include a zone (Z or +/-HH:MM) and optional fractional seconds.
inline uint32_t parseIso(const char *s) {
  int y, mo, d, h, mi, sec;
  if (!s || !readDigits(s, 4, y) || *s++ != '-' || !readDigits(s, 2, mo) || *s++ != '-' ||
      !readDigits(s, 2, d) || *s++ != 'T' || !readDigits(s, 2, h) || *s++ != ':' ||
      !readDigits(s, 2, mi) || *s++ != ':' || !readDigits(s, 2, sec)) return 0;
  static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  bool leap = y % 4 == 0 && (y % 100 != 0 || y % 400 == 0);
  if (mo < 1 || mo > 12 || d < 1 || d > days[mo - 1] + (mo == 2 && leap) ||
      h > 23 || mi > 59 || sec > 59) return 0;

  if (*s == '.') {
    ++s;
    if (*s < '0' || *s > '9') return 0;
    while (*s >= '0' && *s <= '9') ++s;
  }
  int offset = 0;
  if (*s == '+' || *s == '-') {
    int sign = *s++ == '-' ? -1 : 1;
    int oh, om;
    if (!readDigits(s, 2, oh) || *s++ != ':' || !readDigits(s, 2, om) || oh > 23 || om > 59) return 0;
    offset = sign * (oh * 60 + om) * 60;
  } else if (*s++ != 'Z') return 0;
  if (*s) return 0;
  int64_t t = timing::utcSeconds(y, mo, d, h, mi, sec) - offset;
  return t > 0 && t <= UINT32_MAX ? (uint32_t)t : 0;
}

inline bool readClaudeWindow(JsonVariantConst w, Window &out) {
  if (w.isUnbound()) return false;
  if (w.isNull()) {
    out.pct = 0;  // explicit null means no active window
    return true;
  }
  if (!w.is<JsonObjectConst>()) return false;
  JsonVariantConst usage = w["utilization"], reset = w["resets_at"];
  if (usage.isUnbound() || reset.isUnbound()) return false;
  if (reset.isNull()) {
    if (!usage.isNull() && (!usage.is<double>() || usage.as<double>() != 0)) return false;
    out.pct = 0;
    return true;
  }
  if (!readPercent(usage, out)) return false;
  out.reset = parseIso(reset.as<const char *>());
  return out.reset != 0;
}

inline bool parseClaude(const char *body, Snapshot &out) {
  JsonDocument filter, doc;
  filter["five_hour"] = true;
  filter["seven_day"] = true;
  if (deserializeJson(doc, body, DeserializationOption::Filter(filter))) return false;
  Snapshot next;
  if (!readClaudeWindow(doc["five_hour"], next.w5) ||
      !readClaudeWindow(doc["seven_day"], next.w7)) return false;
  out = next;
  return true;
}

}  // namespace quotas
