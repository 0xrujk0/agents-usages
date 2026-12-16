#pragma once

#include <ArduinoJson.h>
#include <cstring>
#include <memory>
#include <new>

namespace jwt {

// For diagnostics only. Decoding the payload does not verify its signature.
inline uint32_t readClaims(const char *token, JsonObject out = JsonObject()) {
  const char *start = strchr(token, '.');
  if (!start || start == token) return 0;
  ++start;
  const char *end = strchr(start, '.');
  if (!end || end == start || (end - start) % 4 == 1) return 0;
  std::unique_ptr<char[]> raw(new (std::nothrow) char[(end - start) * 3 / 4]);
  if (!raw) return 0;

  uint32_t acc = 0;
  int bits = 0;
  size_t size = 0;
  for (const char *p = start; p < end; ++p) {
    char c = *p;
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 :
            c >= '0' && c <= '9' ? c - '0' + 52 : c == '-' ? 62 : c == '_' ? 63 : -1;
    if (v < 0) return 0;
    acc = (acc << 6) | v;
    bits += 6;
    if (bits >= 8) { bits -= 8; raw[size++] = (char)(acc >> bits); }
  }
  if (acc & ((1u << bits) - 1)) return 0;

  JsonDocument filter, doc;
  filter["exp"] = true;
  if (!out.isNull()) {
    filter["iat"] = true;
    filter["scp"] = true;
    filter["client_id"] = true;
    filter["https://api.openai.com/auth"]["chatgpt_plan_type"] = true;
  }
  if (filter.overflowed() || deserializeJson(doc, raw.get(), size, DeserializationOption::Filter(filter))) return 0;
  const uint32_t expires = doc["exp"] | uint32_t(0);
  if (!out.isNull()) {
    out["exp"] = expires;
    out["iat"] = doc["iat"] | uint32_t(0);
    out["scp"] = doc["scp"];
    out["client_id"] = doc["client_id"];
    out["plan_claim"] = doc["https://api.openai.com/auth"]["chatgpt_plan_type"];
  }
  return expires;
}

}  // namespace jwt
