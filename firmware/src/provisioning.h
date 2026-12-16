#pragma once

#include <ArduinoJson.h>
#include <cstring>

namespace credentials {

template <typename Store>
bool removeIfPresent(Store &prefs, const char *key) {
  return !prefs.isKey(key) || prefs.remove(key);
}

template <typename Store>
bool storeString(Store &prefs, const char *key, const char *value) {
  // putString returns zero both on failure and for an empty string.
  // A missing password already means an open network.
  if (!*value) return !strcmp(key, "pass") && removeIfPresent(prefs, key);
  return prefs.putString(key, value) == strlen(value);
}

// Each provider is independent. A new access token without a refresh token
// switches that provider to desktop-managed access. Omitted providers keep their login.
template <typename Store>
bool storeProvisioning(Store &prefs, const JsonDocument &doc) {
  const bool codexAccess = doc["codex_token"].is<const char *>();
  const bool codexRefresh = doc["codex_refresh"].is<const char *>();
  const bool claudeAccess = doc["claude_token"].is<const char *>();
  const bool claudeRefresh = doc["claude_refresh"].is<const char *>();

  struct Map { const char *json, *nvs; };
  static const Map map[] = {{"ssid", "ssid"}, {"pass", "pass"}, {"codex_token", "cx_tok"},
                            {"codex_account", "cx_acc"}, {"claude_token", "cl_tok"},
                            {"codex_refresh", "cx_ref"}, {"claude_refresh", "cl_ref"}};
  for (const Map &m : map) {
    JsonVariantConst field = doc[m.json];
    if (field.isUnbound()) continue;
    if (codexRefresh && !strcmp(m.json, "codex_token")) continue;  // fetched fresh each cycle
    const char *value = field.as<const char *>();
    if (!value || !storeString(prefs, m.nvs, value)) return false;
  }

  if (!doc["claude_exp"].isUnbound()) {
    if (!doc["claude_exp"].is<uint32_t>() || !prefs.putUInt("cl_exp", doc["claude_exp"].as<uint32_t>())) return false;
  } else if (claudeAccess && !removeIfPresent(prefs, "cl_exp")) return false;

  // Finish all writes before removing credentials from the previous mode.
  if (codexAccess || codexRefresh) {
    if (!removeIfPresent(prefs, "cx_bad") || !removeIfPresent(prefs, "cx_rbad")) return false;
    if (!removeIfPresent(prefs, codexRefresh ? "cx_tok" : "cx_ref")) return false;
  }
  if (claudeAccess || claudeRefresh) {
    if (!removeIfPresent(prefs, "cl_bad") || !removeIfPresent(prefs, "cl_rbad")) return false;
    if (!claudeRefresh && !removeIfPresent(prefs, "cl_ref")) return false;
  }
  return true;
}

}  // namespace credentials
