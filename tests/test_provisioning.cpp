// Host-side tests using the same ArduinoJson headers as the firmware.
#include "../firmware/src/provisioning.h"
#include <cassert>
#include <map>
#include <string>

struct FakePreferences {
  std::map<std::string, std::string> data;
  std::string failKey;

  bool isKey(const char *key) const { return data.count(key); }
  bool remove(const char *key) { return key != failKey && data.erase(key); }
  size_t putString(const char *key, const char *value) {
    if (key == failKey) return 0;
    data[key] = value;
    return strlen(value);
  }
  size_t putUInt(const char *key, uint32_t value) {
    if (key == failKey) return 0;
    data[key] = std::to_string(value);
    return sizeof(value);
  }
};

static bool provision(FakePreferences &store, const char *payload) {
  JsonDocument doc;
  assert(!deserializeJson(doc, payload));
  return !strcmp(credentials::provision(store, doc), "OK provisioned");
}

int main() {
  const char *codex = R"({"codex_token":"desktop","codex_account":"account"})";
  const char *claude = R"({"claude_token":"desktop"})";
  FakePreferences initial;
  initial.data = {
    {"cx_ref","cx-old"}, {"cx_acc","account"}, {"cx_bad","1"}, {"cx_rbad","2"},
    {"cl_ref","cl-old"}, {"cl_tok","old"}, {"cl_exp","123"}, {"cl_bad","3"}, {"cl_rbad","4"},
  };

  // Switching one provider must leave the other provider's entire state intact.
  auto store = initial;
  assert(provision(store, codex));
  auto expected = initial.data;
  expected["cx_tok"] = "desktop";
  for (auto key : {"cx_ref", "cx_bad", "cx_rbad"}) expected.erase(key);
  assert(store.data == expected);
  assert(provision(store, codex));  // repeated desktop update
  assert(provision(store, R"({"codex_token":"large","codex_account":"account","codex_refresh":"new"})"));
  assert(store.data.at("cx_ref") == "new" && !store.isKey("cx_tok"));
  assert(provision(store, R"({"codex_account":"account","codex_refresh":"rotated"})"));
  assert(store.data.at("cx_ref") == "rotated" && !store.isKey("cx_tok"));

  store = initial;
  assert(provision(store, claude));
  expected = initial.data;
  expected["cl_tok"] = "desktop";
  for (auto key : {"cl_ref", "cl_exp", "cl_bad", "cl_rbad"}) expected.erase(key);
  assert(store.data == expected);
  assert(provision(store, R"({"claude_token":"first","claude_refresh":"new","claude_exp":456})"));
  assert(store.data.at("cl_exp") == "456" && store.data.at("cl_ref") == "new");
  assert(provision(store, R"({"claude_token":"second","claude_refresh":"next"})"));
  assert(!store.isKey("cl_exp") && store.data.at("cl_ref") == "next");

  store = initial;
  assert(provision(store, R"({"ssid":"network","pass":""})"));
  expected = initial.data;
  expected["ssid"] = "network";
  assert(store.data == expected);

  for (auto payload : {
      R"({})", R"({"pass":"orphan"})", R"({"ssid":"missing password"})",
      R"({"ssid":"123456789012345678901234567890123","pass":""})",
      R"({"ssid":"network","pass":123})", R"({"ssid":"network","pass":"bad\u0000suffix"})",
      R"({"codex_account":"id"})", R"({"codex_token":"token"})",
      R"({"codex_account":"id\r\nextra","codex_token":"token"})",
      R"({"claude_refresh":"orphan"})", R"({"claude_token":"","claude_exp":456})",
      R"({"ssid":"new","pass":"new","claude_token":"new","claude_exp":-1})",
      R"({"codex_account":"new","codex_refresh":"new","claude_token":null})"}) {
    store = initial;
    JsonDocument doc;
    assert(!deserializeJson(doc, payload));
    assert(!strcmp(credentials::provision(store, doc), "ERR credentials"));
    assert(store.data == initial.data);
  }

  for (auto key : {"cx_tok", "cx_acc", "cl_tok", "cl_exp", "cx_ref", "cl_ref"}) {
    store = initial;
    store.failKey = key;
    const bool isCodex = key[1] == 'x';
    assert(!provision(store, isCodex ? codex : claude));
    assert(store.data.at("cx_ref") == "cx-old" && store.data.at("cl_ref") == "cl-old");
  }
}
