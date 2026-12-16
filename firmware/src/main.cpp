// LILYGO T5 4.7 S3: Codex / Claude quota display, fetched directly over home Wi-Fi.
// Secrets live only in NVS, provisioned over USB serial. Never print them.
#ifndef BOARD_HAS_PSRAM
#error "Enable PSRAM (OPI)"
#endif

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <time.h>
#include "nvs.h"
#include "soc/soc.h"
#include "soc/usb_serial_jtag_reg.h"
#include "epd_driver.h"
#include "fonts/FontNumXL.h"
#include "fonts/FontTitle.h"
#include "fonts/FontLabel.h"
#include "fonts/FontBody.h"
#include "fonts/FontSmall.h"
#include "icons.h"
#include "ca_bundle.h"
#include "provisioning.h"
#include "quotas.h"
#include "timing.h"

static const uint32_t PROVISION_WINDOW_MS = 15000;
static const uint32_t STALE_AFTER_SECONDS = 25 * 60;
static const size_t MAX_LINE = 8192;
static const size_t MAX_BODY = 65536;
static const char *TZ_BRATISLAVA = "CET-1CEST,M3.5.0,M10.5.0/3";

struct Provider {
  const char *key;   // NVS prefix: "cx" / "cl"
  const char *name;
  quotas::Snapshot usage;
  uint32_t updated = 0;
  char status[24] = "pending";
  timing::Retry retry;
  Provider(const char *k, const char *n) : key(k), name(n) {}
};

static const int BATT_ADC_PIN = 14;  // battery through a 1/2 divider (LILYGO T5 S3)
static int gBattMv = 0;              // 0 = unknown / no battery
static bool gCharging = false;       // inferred: the board has no charge-status pin
RTC_DATA_ATTR static int lastBattMv = 0;   // survives deep sleep, to see the voltage trend
static int gRssi = 0;                // 0 = offline

static Preferences prefs;
static uint8_t *framebuffer = nullptr;
static Provider codex("cx", "Codex");
static Provider claude("cl", "Claude");

// ---------- NVS helpers ----------
static String nvsGet(const char *k) { return prefs.getString(k, ""); }

static uint32_t fnv(const String &s) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.length(); i++) { h ^= (uint8_t)s[i]; h *= 16777619u; }
  return h;
}

static String k(const Provider &p, const char *suffix) { return String(p.key) + "_" + suffix; }

static void loadCache(Provider &p) {
  p.usage.w5.pct = prefs.getInt(k(p, "p5").c_str(), -1);
  p.usage.w5.reset = prefs.getUInt(k(p, "r5").c_str(), 0);
  p.usage.w7.pct = prefs.getInt(k(p, "p7").c_str(), -1);
  p.usage.w7.reset = prefs.getUInt(k(p, "r7").c_str(), 0);
  p.updated = prefs.getUInt(k(p, "up").c_str(), 0);
  strlcpy(p.usage.plan, prefs.getString(k(p, "plan").c_str(), "").c_str(), sizeof p.usage.plan);
}

static void saveCache(const Provider &p) {
  prefs.putInt(k(p, "p5").c_str(), p.usage.w5.pct);
  prefs.putUInt(k(p, "r5").c_str(), p.usage.w5.reset);
  prefs.putInt(k(p, "p7").c_str(), p.usage.w7.pct);
  prefs.putUInt(k(p, "r7").c_str(), p.usage.w7.reset);
  prefs.putUInt(k(p, "up").c_str(), p.updated);
  prefs.putString(k(p, "plan").c_str(), p.usage.plan);
}

static uint32_t jwtExp(const String &jwt);
static void refreshTest(const String &which);
static void jwtClaimsInto(const String &jwt, JsonObject out);
static void diagTest();

// ---------- status report (never includes tokens, refresh tokens or Wi-Fi credentials) ----------
static void printStatus() {
  JsonDocument d;
  uint32_t now = timing::clockSeconds();
  d["clock_ok"] = now != 0;
  d["now"] = now;
  d["battery_mv"] = gBattMv;
  d["charging"] = gCharging;
  d["wifi_configured"] = nvsGet("ssid").length() > 0;
  d["last_cycle"] = prefs.getUInt("l_ts", 0);
  d["last_rssi"] = prefs.getInt("l_rssi", 0);
  d["last_wait_s"] = prefs.getUInt("l_wait", 0);
  d["free_heap"] = ESP.getFreeHeap();
  nvs_stats_t st;
  if (nvs_get_stats(NULL, &st) == ESP_OK) { d["nvs_used"] = st.used_entries; d["nvs_total"] = st.total_entries; }
  struct P { const char *name, *key; } list[] = {{"codex", "cx"}, {"claude", "cl"}};
  for (const P &p : list) {
    JsonObject o = d["providers"][p.name].to<JsonObject>();
    String tok = nvsGet((String(p.key) + "_tok").c_str()), ref = nvsGet((String(p.key) + "_ref").c_str());
    o["last_status"] = prefs.getString((String(p.key) + "_st").c_str(), "pending");
    o["plan"] = prefs.getString((String(p.key) + "_plan").c_str(), "");
    o["updated"] = prefs.getUInt((String(p.key) + "_up").c_str(), 0);
    o["pct_5h"] = prefs.getInt((String(p.key) + "_p5").c_str(), -1);
    o["pct_7d"] = prefs.getInt((String(p.key) + "_p7").c_str(), -1);
    o["has_access_token"] = tok.length() > 0;
    o["has_refresh_token"] = ref.length() > 0;
    o["access_expires"] = !strcmp(p.key, "cx") ? jwtExp(tok) : prefs.getUInt("cl_exp", 0);
    o["refresh_rejected"] = ref.length() && prefs.getUInt((String(p.key) + "_rbad").c_str(), 0) == fnv(ref);
    o["access_rejected"] = tok.length() && prefs.getUInt((String(p.key) + "_bad").c_str(), 0) == fnv(tok);
  }
  Serial.print("STATUS ");
  serializeJson(d, Serial);
  Serial.println();
}

// ---------- USB serial provisioning ----------
// One JSON command per line. A fresh nonce distinguishes this session from stale USB output.
static void handleLine(const String &line) {
  JsonDocument doc;
  if (deserializeJson(doc, line)) { Serial.println("ERR json"); return; }
  const char *cmd = doc["cmd"] | "";
  if (!strcmp(cmd, "hello")) {
    const char *nonce = doc["nonce"] | "";
    if (strlen(nonce) != 32 || strspn(nonce, "0123456789abcdef") != 32) {
      Serial.println("ERR nonce");
      return;
    }
    Serial.printf("HELLO agents-usages/lilygo-t5-s3/1 %s %012llx\r\n",
                  nonce, (unsigned long long)ESP.getEfuseMac());
    return;
  }
  if (!strcmp(cmd, "status")) { printStatus(); return; }
  if (!strcmp(cmd, "diag")) { diagTest(); return; }
  if (!strcmp(cmd, "refresh-test")) { refreshTest(doc["provider"] | "both"); return; }
  if (!strcmp(cmd, "clear")) { Serial.println(prefs.clear() ? "OK cleared" : "ERR storage"); return; }
  if (!strcmp(cmd, "provision")) {
    Serial.println(credentials::storeProvisioning(prefs, doc) ? "OK provisioned" : "ERR storage");
    return;
  }
  Serial.println("ERR cmd");
}

static void provisioningWindow() {
  String line;
  uint32_t start = millis();
  while (millis() - start < PROVISION_WINDOW_MS) {
    while (Serial.available()) {
      char c = (char)Serial.read();
      if (c == '\n') {
        if (line.length()) handleLine(line);
        line = "";
        start = millis();  // keep the window open while a host is talking
      } else if (c != '\r' && line.length() < MAX_LINE) {
        line += c;
      }
    }
    delay(5);
  }
}

// ---------- time ----------
static uint32_t readClock(bool online) {
  // The RTC can keep time through deep sleep even if Wi-Fi is down on this wake.
  if (online) {
    configTzTime(TZ_BRATISLAVA, "pool.ntp.org", "time.cloudflare.com");
    for (int i = 0; i < 40 && !timing::clockSeconds(); i++) delay(250);
  }
  return timing::clockSeconds();
}

// ---------- provider fetch ----------
static void setStatus(Provider &p, const char *s) { strlcpy(p.status, s, sizeof p.status); }

// Returns the HTTP status or a nonpositive transport error.
static int httpGet(const char *url, const std::vector<std::pair<const char *, String>> &headers,
                   String &body, timing::Retry &retry, const String *postBody = nullptr) {
  WiFiClientSecure client;
  client.setCACertBundle(CA_BUNDLE);
  client.setTimeout(15);
  HTTPClient http;
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);  // never replay credentials elsewhere
  const char *collect[] = {"Retry-After"};
  http.collectHeaders(collect, 1);
  if (!http.begin(client, url)) return 0;
  for (const auto &h : headers) http.addHeader(h.first, h.second);
  int code = postBody ? http.POST(*postBody) : http.GET();
  if (code > 0) {
    retry.record(code, http.header("Retry-After").c_str(), time(nullptr));
    if (code >= 200 && code < 300) {
      if (http.getSize() > (int)MAX_BODY) code = -2;
      else body = http.getString();
    } else if (code >= 400 && http.getSize() <= 4096) {
      body = http.getString();   // error text for the diag command
    }
  }
  http.end();
  return code;
}

static int codeToStatus(Provider &p, int code) {
  if (code == 401) setStatus(p, "reauth_required");
  else if (code == 403) setStatus(p, "access_denied");
  else if (code == 429) setStatus(p, "rate_limited");
  else if (code <= 0) setStatus(p, "network_error");
  else setStatus(p, "upstream_error");
  return code;
}

// ---------- OAuth refresh (device owns its own login; never share it with a desktop client) ----------
enum RefreshResult { REFRESH_OK, REFRESH_REJECTED, REFRESH_RATE_LIMITED, REFRESH_FAILED, REFRESH_STORAGE_ERROR };
static int gLastRefreshHttp = 0;   // diagnostics only (0 = no request was sent)
static bool gLastAccessChanged = false, gLastRefreshChanged = false;

static const char *refreshResultName(RefreshResult r) {
  if (r == REFRESH_OK) return "ok";
  if (r == REFRESH_REJECTED) return "rejected";
  if (r == REFRESH_RATE_LIMITED) return "rate_limited";
  if (r == REFRESH_STORAGE_ERROR) return "storage_error";
  return "failed";
}

static bool checkRefresh(Provider &p, RefreshResult r) {
  if (r == REFRESH_OK) return true;
  if (r == REFRESH_STORAGE_ERROR) setStatus(p, "storage_error");
  else if (r == REFRESH_RATE_LIMITED) setStatus(p, "rate_limited");
  else if (r == REFRESH_REJECTED) setStatus(p, "reauth_required");
  else setStatus(p, "network_error");
  return false;
}

static uint32_t jwtExp(const String &jwt) {
  int a = jwt.indexOf('.'), b = jwt.indexOf('.', a + 1);
  if (a < 0 || b < 0) return 0;
  std::vector<uint8_t> out;
  uint32_t acc = 0;
  int bits = 0;
  for (int i = a + 1; i < b; i++) {
    char c = jwt[i];
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
          : c == '-' || c == '+' ? 62 : c == '_' || c == '/' ? 63 : -1;
    if (v < 0) continue;
    acc = (acc << 6) | v;
    bits += 6;
    if (bits >= 8) { bits -= 8; out.push_back((acc >> bits) & 0xFF); }
  }
  JsonDocument filter, doc;
  filter["exp"] = true;
  if (deserializeJson(doc, (const char *)out.data(), out.size(), DeserializationOption::Filter(filter))) return 0;
  return doc["exp"] | 0;
}

// Persist the rotated refresh token FIRST: if power drops afterwards, the new token is already safe.
static RefreshResult refreshToken(Provider &p, const char *url, JsonDocument &req,
                                  const std::vector<std::pair<const char *, String>> &headers, bool hasExpiresIn,
                                  bool persistAccess, String *accessOut) {
  gLastRefreshHttp = 0;
  if (p.retry.limited) return REFRESH_RATE_LIMITED;
  String refKey = k(p, "ref"), tokKey = k(p, "tok"), badKey = k(p, "bad"), rbadKey = k(p, "rbad");
  String ref = nvsGet(refKey.c_str());
  if (!ref.length() || prefs.getUInt(rbadKey.c_str(), 0) == fnv(ref)) return REFRESH_REJECTED;
  req["grant_type"] = "refresh_token";
  req["refresh_token"] = ref;
  String payload, body;
  serializeJson(req, payload);
  int code = httpGet(url, headers, body, p.retry, &payload);
  gLastRefreshHttp = code;
  payload = "";
  if (code == 400 || code == 401) { prefs.putUInt(rbadKey.c_str(), fnv(ref)); return REFRESH_REJECTED; }
  if (code == 429) return REFRESH_RATE_LIMITED;
  if (code < 200 || code >= 300) return REFRESH_FAILED;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return REFRESH_FAILED;
  const char *newTok = doc["access_token"].as<const char *>();
  if (!newTok || !*newTok) return REFRESH_FAILED;
  const char *fresh = doc["refresh_token"].as<const char *>();
  gLastRefreshChanged = fresh && *fresh && ref != fresh;
  // Never erase the previous refresh token to make space for a replacement.
  if (gLastRefreshChanged && !credentials::storeString(prefs, refKey.c_str(), fresh)) return REFRESH_STORAGE_ERROR;

  // A Codex access token is several kB: rewriting it in NVS fails once pages fragment, so it stays in RAM.
  if (persistAccess) {
    gLastAccessChanged = nvsGet(tokKey.c_str()) != newTok;
    if (!credentials::storeString(prefs, tokKey.c_str(), newTok)) return REFRESH_STORAGE_ERROR;
  }
  if (hasExpiresIn) {
    uint32_t life = doc["expires_in"] | 0;
    uint32_t expires = life ? (uint32_t)time(nullptr) + life : 0;
    if (!prefs.putUInt(k(p, "exp").c_str(), expires)) return REFRESH_STORAGE_ERROR;
  }
  if (!credentials::removeIfPresent(prefs, badKey.c_str())) return REFRESH_STORAGE_ERROR;
  if (accessOut) *accessOut = newTok;
  return REFRESH_OK;
}

static RefreshResult refreshCodex(Provider &p, String *accessOut) {
  JsonDocument req;
  req["client_id"] = "app_EMoamEEZ73f0CkXaXp7hrann";
  req["scope"] = "openid profile email";
  return refreshToken(p, "https://auth.openai.com/oauth/token", req,
                      {{"Content-Type", "application/json"}, {"Accept", "application/json"},
                       {"User-Agent", "codex_cli_rs/0.167.1 (agents-usages/0.1)"}}, false, false, accessOut);
}

static RefreshResult refreshClaude(Provider &p, String *accessOut = nullptr) {
  JsonDocument req;
  req["client_id"] = "9d1c250a-e61b-44d9-88ed-5944d1962f5e";
  return refreshToken(p, "https://platform.claude.com/v1/oauth/token", req,
                      {{"Content-Type", "application/json"}, {"Accept", "application/json"},
                       {"User-Agent", "agents-usages/0.1"}}, true, true, accessOut);
}

// Returns false (status set) when no usable access token can be obtained.
static bool prepareClaudeToken(Provider &p, String &token, bool haveRef) {
  uint32_t exp = prefs.getUInt("cl_exp", 0);
  if (haveRef && (!token.length() || (exp && exp < (uint32_t)time(nullptr) + 900))) {
    RefreshResult r = refreshClaude(p);
    if (r == REFRESH_FAILED && token.length()) return true;  // still try the cached token
    if (!checkRefresh(p, r)) return false;
    token = nvsGet("cl_tok");
  }
  if (!token.length()) { setStatus(p, "not_configured"); return false; }
  return true;
}

static bool fetchCodex(Provider &p) {
  String account = nvsGet("cx_acc"), token;
  bool haveRef = nvsGet("cx_ref").length();
  if (!account.length() || (!haveRef && !nvsGet("cx_tok").length())) { setStatus(p, "not_configured"); return false; }
  if (haveRef) {
    // The access token is too large to rewrite in NVS every cycle, so it lives in RAM: one refresh per cycle
    // also keeps the plan claims current after a subscription change.
    if (!checkRefresh(p, refreshCodex(p, &token))) return false;
  } else {
    token = nvsGet("cx_tok");
    if (prefs.getUInt("cx_bad", 0) == fnv(token)) { setStatus(p, "reauth_required"); return false; }
  }
  String body;
  int code = httpGet("https://chatgpt.com/backend-api/wham/usage",
                     {{"Authorization", "Bearer " + token}, {"ChatGPT-Account-Id", account},
                      {"Accept", "application/json"},
                      {"User-Agent", "codex_cli_rs/0.167.1 (agents-usages/0.1)"},
                      {"OpenAI-Beta", "codex-1"}, {"originator", "codex_cli_rs"}},
                     body, p.retry);
  if (code < 200 || code >= 300) {
    codeToStatus(p, code);
    if (code == 401 && !haveRef) prefs.putUInt("cx_bad", fnv(token));
    return false;
  }
  if (quotas::parseCodex(body.c_str(), p.usage)) return true;
  setStatus(p, "invalid_payload");
  return false;
}

static bool fetchClaude(Provider &p) {
  String token = nvsGet("cl_tok");
  bool haveRef = nvsGet("cl_ref").length();
  if (!token.length() && !haveRef) { setStatus(p, "not_configured"); return false; }
  if (!haveRef && prefs.getUInt("cl_bad", 0) == fnv(token)) { setStatus(p, "reauth_required"); return false; }
  if (!prepareClaudeToken(p, token, haveRef)) return false;
  String body;
  int code = 0;
  for (int attempt = 0; attempt < 2; attempt++) {
    code = httpGet("https://api.anthropic.com/api/oauth/usage",
                   {{"Authorization", "Bearer " + token}, {"Accept", "application/json"},
                    {"User-Agent", "agents-usages/0.1"}, {"anthropic-beta", "oauth-2025-04-20"}},
                   body, p.retry);
    if (code != 401 || !haveRef || attempt) break;
    if (!checkRefresh(p, refreshClaude(p))) return false;
    token = nvsGet("cl_tok");
  }
  if (code < 200 || code >= 300) {
    codeToStatus(p, code);
    if (code == 401 && !haveRef) prefs.putUInt("cl_bad", fnv(token));
    return false;
  }
  if (quotas::parseClaude(body.c_str(), p.usage)) return true;
  setStatus(p, "invalid_payload");
  return false;
}

static void collect(Provider &p, bool (*fetch)(Provider &), bool canFetch) {
  loadCache(p);
  if (p.retry.limited) setStatus(p, "rate_limited");  // already received 429 during USB diagnostics
  else if (!canFetch) setStatus(p, "network_error");
  else if (fetch(p)) {
    setStatus(p, "ok");
    p.updated = (uint32_t)time(nullptr);
    saveCache(p);
  }
  prefs.putString(k(p, "st").c_str(), p.status);
}

// ---------- rendering ----------
static const uint8_t INK = 0x00, MID = 0x80, TRACK = 0xD0, CARD = 0xF0, PAPER = 0xFF;
#define F_NUM ((GFXfont *)&FontNumXL)
#define F_TITLE ((GFXfont *)&FontTitle)
#define F_LABEL ((GFXfont *)&FontLabel)
#define F_BODY ((GFXfont *)&FontBody)
#define F_SMALL ((GFXfont *)&FontSmall)

static int textWidth(const GFXfont *f, const char *s) {
  int32_t x = 0, y = 0, x1, y1, w, h;
  get_text_bounds(f, s, &x, &y, &x1, &y1, &w, &h, nullptr);
  return w;
}

// Draws at baseline y; returns the x after the text.
static int text(const GFXfont *f, const char *s, int x, int y, bool right = false) {
  int32_t cx = right ? x - textWidth(f, s) : x, cy = y;
  write_string(f, s, &cx, &cy, framebuffer);
  return cx;
}

static const char *DAYS[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

// ----- shapes -----
static void fillRound(int x, int y, int w, int h, int r, uint8_t c) {
  r = min(r, min(w, h) / 2);
  for (int j = 0; j < h; j++) {
    float dy = j < r ? r - (j + 0.5f) : (j >= h - r ? (j + 0.5f) - (h - r) : 0.0f);
    int inset = dy > 0 ? (int)lroundf(r - sqrtf(max((float)(r * r) - dy * dy, 0.0f))) : 0;
    epd_draw_hline(x + inset, y + j, w - 2 * inset, c, framebuffer);
  }
}

static void strokeRound(int x, int y, int w, int h, int r, int t, uint8_t c, uint8_t inner) {
  fillRound(x, y, w, h, r, c);
  fillRound(x + t, y + t, w - 2 * t, h - 2 * t, max(r - t, 1), inner);
}

static void thickLine(int x0, int y0, int x1, int y1, uint8_t c) {
  for (int d = 0; d < 3; d++) epd_draw_line(x0 + d, y0, x1 + d, y1, c, framebuffer);
}

// ----- provider logos (Simple Icons bitmaps, ink coverage blended onto the card colour) -----
static void blitIcon(const uint8_t *icon, int x, int y) {
  for (int j = 0; j < ICON_SIZE; j++)
    for (int i = 0; i < ICON_SIZE; i++) {
      uint8_t a = icon[j * ICON_SIZE + i];
      if (a) epd_draw_pixel(x + i, y + j, (uint8_t)(CARD * (255 - a) / 255), framebuffer);
    }
}

// ----- status bar widgets -----
static void drawBolt(int cx, int cy, uint8_t c) {   // 8x14 lightning bolt centred on cx,cy
  epd_fill_triangle(cx + 3, cy - 7, cx - 4, cy + 1, cx + 1, cy + 1, c, framebuffer);
  epd_fill_triangle(cx - 3, cy - 1, cx + 4, cy - 1, cx - 1, cy + 7, c, framebuffer);
}

static void drawBattery(int x, int y, int pct, bool charging) {   // 46x22 icon at x,y
  epd_fill_rect(x + 42, y + 7, 4, 8, INK, framebuffer);
  strokeRound(x, y, 42, 22, 5, 2, INK, PAPER);
  if (pct > 0) fillRound(x + 5, y + 5, max(32 * pct / 100, 2), 12, 2, pct <= 15 ? MID : INK);
  if (charging) {   // white bolt with a black outline: readable over both the fill and the empty part
    int cx = x + 21, cy = y + 11;
    for (int dx = -1; dx <= 1; dx++)
      for (int dy = -1; dy <= 1; dy++) drawBolt(cx + dx, cy + dy, INK);
    drawBolt(cx, cy, PAPER);
  }
}

static void drawWifi(int x, int y, int bars) {      // bars 0..4; 29x22 icon at x,y, same height as the battery
  for (int i = 0; i < 4; i++) {
    int h = 7 + i * 5;
    fillRound(x + i * 8, y + 22 - h, 5, h, 2, i < bars ? INK : TRACK);
  }
}

static void drawStatusBar(uint32_t now, uint32_t nextAt) {
  const int base = 29, iconY = 9;   // text and icons share one size: body font, 22 px icons
  char buf[48];
  int leftEnd;
  if (now) {
    struct tm tm;
    time_t t = now;
    localtime_r(&t, &tm);
    snprintf(buf, sizeof buf, "%s %d.%d.  %02d:%02d", DAYS[tm.tm_wday], tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
    leftEnd = text(F_BODY, buf, 28, base);
  } else {
    leftEnd = text(F_BODY, "time unknown", 28, base);
  }

  // right group, built from the edge inwards: battery, wifi
  int x = EPD_WIDTH - 28;
  int pct = gBattMv >= 2500 ? constrain((gBattMv - 3300) * 100 / (4150 - 3300), 0, 100) : -1;
  if (pct >= 0) {
    snprintf(buf, sizeof buf, "%d %%", pct);
    text(F_BODY, buf, x, base, true);
    x -= textWidth(F_BODY, buf) + 12;
    drawBattery(x - 46, iconY, pct, gCharging);
    x -= 46 + 22;
    if (!gCharging && pct <= 15) { text(F_BODY, "low battery", x, base, true); x -= textWidth(F_BODY, "low battery") + 22; }
  } else {
    text(F_BODY, "USB", x, base, true);
    x -= textWidth(F_BODY, "USB") + 22;
  }
  int bars = gRssi == 0 ? 0 : gRssi > -55 ? 4 : gRssi > -65 ? 3 : gRssi > -75 ? 2 : gRssi > -85 ? 1 : 0;
  drawWifi(x - 29, iconY, bars);
  int rightStart = x - 29;
  if (gRssi == 0) { text(F_BODY, "offline", x - 41, base, true); rightStart = x - 41 - textWidth(F_BODY, "offline"); }

  if (now) {   // centred in the free space between the two groups
    struct tm tm;
    time_t t = nextAt;
    localtime_r(&t, &tm);
    snprintf(buf, sizeof buf, "next update %02d:%02d", tm.tm_hour, tm.tm_min);
    int w = textWidth(F_BODY, buf);
    int free0 = leftEnd + 24, free1 = rightStart - 24;
    if (free1 - free0 >= w) text(F_BODY, buf, free0 + (free1 - free0 - w) / 2, base);
  }
}

// ----- provider card -----
static const char *statusLabel(const char *s) {
  if (!strcmp(s, "ok")) return "";
  if (!strcmp(s, "not_configured")) return "not set up";
  if (!strcmp(s, "reauth_required")) return "login expired";
  if (!strcmp(s, "access_denied")) return "access denied";
  if (!strcmp(s, "rate_limited")) return "rate limited";
  if (!strcmp(s, "network_error")) return "network error";
  if (!strcmp(s, "storage_error")) return "storage error";
  if (!strcmp(s, "invalid_payload")) return "unexpected response";
  return "service error";
}

static int drawChip(int rightX, int y, const char *label, bool ok) {   // pill, right-aligned at rightX; returns its left edge
  int w = textWidth(F_SMALL, label) + (ok ? 38 : 28);
  int x = rightX - w;
  if (ok) {
    fillRound(x, y, w, 28, 14, TRACK);
    epd_fill_circle(x + 15, y + 14, 5, INK, framebuffer);
    text(F_SMALL, label, x + 28, y + 20);
  } else {
    strokeRound(x, y, w, 28, 14, 2, INK, CARD);
    text(F_SMALL, label, x + 14, y + 20);
  }
  return x;
}

static void planLabel(const char *plan, char *out, size_t n) {   // "prolite" -> "Pro Lite"
  static const struct { const char *id, *label; } known[] = {{"free", "Free"}, {"plus", "Plus"}, {"pro", "Pro"},
    {"prolite", "Pro Lite"}, {"team", "Team"}, {"business", "Business"}, {"enterprise", "Enterprise"}, {"edu", "Edu"}};
  for (auto &k : known) if (!strcasecmp(plan, k.id)) { strlcpy(out, k.label, n); return; }
  strlcpy(out, plan, n);
  if (n > 1 && out[0] >= 'a' && out[0] <= 'z') out[0] -= 32;
}

static int drawPlanChip(int x, int y, const char *label) {   // filled pill, left edge at x; returns its right edge
  int w = textWidth(F_SMALL, label) + 28;
  fillRound(x, y, w, 28, 14, TRACK);
  text(F_SMALL, label, x + 14, y + 20);
  return x + w;
}

// Draws right-aligned text only if it leaves at least `minX` free on the left; returns whether it fit.
static bool textRightIfFits(const GFXfont *f, const char *s, int rightX, int y, int minX) {
  if (rightX - textWidth(f, s) < minX) return false;
  text(f, s, rightX, y, true);
  return true;
}

static void drawWindow(const char *label, const quotas::Window &w, bool withDay, bool stale, uint32_t now, int x, int y, int width) {
  const auto state = w.stateAt(now);
  const bool known = state != quotas::WindowState::NoData;
  char buf[64], left[24];
  text(F_LABEL, label, x, y + 26);
  int labelEnd = x + textWidth(F_LABEL, label);
  int numBase = y + 120;
  if (known) {
    // Reset time + countdown share the title row, so they can never collide with the big number.
    if (state == quotas::WindowState::LastKnown) {
      textRightIfFits(F_SMALL, "last known", x + width, y + 24, labelEnd + 20);
    } else if (state == quotas::WindowState::Idle) {
      if (w.pct == 0) textRightIfFits(F_SMALL, "no usage", x + width, y + 24, labelEnd + 20);
    } else {
      time_t t = w.reset;
      struct tm tm;
      localtime_r(&t, &tm);
      unsigned secs = w.reset - now;
      if (secs >= 86400) snprintf(left, sizeof left, "in %u d %u h", secs / 86400, secs % 86400 / 3600);
      else snprintf(left, sizeof left, "in %u h %02u min", secs / 3600, secs % 3600 / 60);
      char at[24];
      if (withDay) snprintf(at, sizeof at, "%s %02d:%02d", DAYS[tm.tm_wday], tm.tm_hour, tm.tm_min);
      else snprintf(at, sizeof at, "%02d:%02d", tm.tm_hour, tm.tm_min);
      snprintf(buf, sizeof buf, "resets %s · %s", at, left);
      if (!textRightIfFits(F_SMALL, buf, x + width, y + 24, labelEnd + 20))
        textRightIfFits(F_SMALL, left, x + width, y + 24, labelEnd + 20);
    }

    snprintf(buf, sizeof buf, "%d", w.pct);
    int after = text(F_NUM, buf, x, numBase);
    int numEnd = text(F_TITLE, "%", after + 4, numBase);
    snprintf(buf, sizeof buf, "%d %% left", 100 - w.pct);   // only when there is room beside the number
    if (!textRightIfFits(F_BODY, buf, x + width, numBase, numEnd + 20))
      textRightIfFits(F_SMALL, buf, x + width, numBase, numEnd + 20);
  } else {
    text(F_NUM, "--", x, numBase);
    text(F_SMALL, "no data", x + width, y + 24, true);
  }

  int barY = y + 140, barH = 20;
  fillRound(x, barY, width, barH, barH / 2, TRACK);
  if (known && w.pct > 0) {
    int fillW = max((width * w.pct) / 100, 4);
    fillRound(x, barY, fillW, barH, min(barH / 2, fillW / 2), stale ? MID : INK);
  }
}

static void drawProvider(const Provider &p, bool isClaude, uint32_t now, int x, int width) {
  const int top = 52, height = 468, pad = 22;
  if (now < p.updated) now = 0;  // a clock behind the cached measurement cannot time its reset
  bool stale = !now || !p.updated || now - p.updated > STALE_AFTER_SECONDS || strcmp(p.status, "ok");
  fillRound(x, top, width, height, 18, CARD);
  int ix = x + pad, iw = width - 2 * pad;

  blitIcon(isClaude ? kClaudeIcon : kOpenAIIcon, ix, top + 14);
  int nameEnd = text(F_TITLE, p.name, ix + 58, top + 52);
  const char *label = statusLabel(p.status);
  int chipLeft = *label ? drawChip(ix + iw, top + 24, label, false)
                 : stale ? drawChip(ix + iw, top + 24, "outdated", false)
                         : drawChip(ix + iw, top + 24, "current", true);
  char plan[24] = "";
  if (p.usage.plan[0]) {   // subscription next to the name, only if it fits before the status chip
    planLabel(p.usage.plan, plan, sizeof plan);
    if (nameEnd + 14 + textWidth(F_SMALL, plan) + 28 <= chipLeft - 10) drawPlanChip(nameEnd + 14, top + 24, plan);
  }

  epd_fill_rect(ix, top + 76, iw, 2, TRACK, framebuffer);
  // Once data exists, a window the plan does not have (pct -1) is not applicable rather than unknown.
  bool absent5 = p.updated != 0 && p.usage.w5.pct < 0, absent7 = p.updated != 0 && p.usage.w7.pct < 0;
  if (absent5 != absent7) {   // exactly one limit applies (e.g. Codex Pro: weekly only): one large, centred block
    bool only7 = absent5;
    drawWindow(only7 ? "7 days" : "5 hours", only7 ? p.usage.w7 : p.usage.w5, only7, stale, now, ix, top + 150, iw);
    char note[64];
    snprintf(note, sizeof note, "%s%s has no %s limit", plan[0] ? "Plan " : "This plan", plan[0] ? plan : "",
             only7 ? "5-hour" : "weekly");
    text(F_SMALL, note, ix, top + 150 + 196);
  } else {
    drawWindow("5 hours", p.usage.w5, false, stale, now, ix, top + 80, iw);
    epd_fill_rect(ix, top + 252, iw, 2, TRACK, framebuffer);
    drawWindow("7 days", p.usage.w7, true, stale, now, ix, top + 256, iw);
  }

  if (p.updated) {
    time_t t = p.updated;
    struct tm tm;
    localtime_r(&t, &tm);
    char buf[40];
    snprintf(buf, sizeof buf, "measured %d.%d. at %02d:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_hour, tm.tm_min);
    text(F_SMALL, buf, ix, top + height - 16);
  }
}

// A computer/hub sends a start-of-frame packet every millisecond; the counter only moves while one is attached.
static bool usbHostPresent() {
  uint32_t a = REG_READ(USB_SERIAL_JTAG_FRAM_NUM_REG);
  delay(5);
  return REG_READ(USB_SERIAL_JTAG_FRAM_NUM_REG) != a;
}

static void render(uint32_t now, uint32_t waitSeconds) {
  if (usbHostPresent()) gCharging = true;   // sampled late: the host needs a moment to enumerate after wake-up
  memset(framebuffer, 0xFF, EPD_WIDTH * EPD_HEIGHT / 2);
  drawStatusBar(now, now + waitSeconds);
  drawProvider(codex, false, now, 24, 444);
  drawProvider(claude, true, now, 492, 444);
  epd_poweron();
  epd_clear();
  epd_clear();   // second pass: removes ghosting left by a single clear
  epd_draw_grayscale_image(epd_full_screen(), framebuffer);
  epd_poweroff_all();
}

static void renderMessage(const char *line1, const char *line2) {
  memset(framebuffer, 0xFF, EPD_WIDTH * EPD_HEIGHT / 2);
  fillRound(120, 170, 720, 200, 18, CARD);
  text(F_TITLE, line1, 160, 250);
  text(F_BODY, line2, 160, 310);
  epd_poweron();
  epd_clear();
  epd_clear();
  epd_draw_grayscale_image(epd_full_screen(), framebuffer);
  epd_poweroff_all();
}

// Small "working" pill in the status bar, drawn as a partial update right after wake-up. The full
// dashboard replaces it once the cycle finishes. (A bootloader/download-mode boot runs none of this code.)
static void showBootBadge() {
  const int x = 380, y = 6, w = 200, h = 30;   // x and w stay even: the panel packs two pixels per byte
  memset(framebuffer, 0xFF, EPD_WIDTH * EPD_HEIGHT / 2);
  fillRound(x + 20, y, w - 40, h, h / 2, TRACK);
  const char *label = "obnovujem…";
  text(F_BODY, label, x + (w - textWidth(F_BODY, label)) / 2, y + 22);
  static uint8_t part[(w / 2) * h];
  for (int j = 0; j < h; j++) memcpy(part + j * (w / 2), framebuffer + (y + j) * (EPD_WIDTH / 2) + x / 2, w / 2);
  Rect_t area = {x, y, w, h};
  epd_poweron();
  epd_draw_grayscale_image(area, part);
  epd_poweroff();
}

// Runs a real refresh now (connects Wi-Fi, syncs the clock first: TLS needs it) and reports only
// the outcome. A successful refresh rotates the refresh token, which is stored before anything else.
static bool connectWifi();
static void refreshTest(const String &which) {
  bool online = connectWifi();
  uint32_t now = readClock(online);
  JsonDocument d;
  d["online"] = online;
  d["clock_ok"] = now != 0;
  struct T { const char *name; Provider *provider; } list[] = {{"codex", &codex}, {"claude", &claude}};
  for (const T &t : list) {
    if (which != "both" && which != t.name) continue;
    JsonObject o = d["providers"][t.name].to<JsonObject>();
    if (!online || !now) { o["result"] = "skipped_no_network_or_clock"; continue; }
    String ram;
    Provider &p = *t.provider;
    bool isCodex = &p == &codex;
    RefreshResult r = isCodex ? refreshCodex(p, &ram) : refreshClaude(p, &ram);
    o["result"] = refreshResultName(r);
    o["http"] = gLastRefreshHttp;   // 0 = no request sent
    if (r == REFRESH_RATE_LIMITED) o["retry_after_s"] = p.retry.seconds;
    if (r == REFRESH_OK || r == REFRESH_STORAGE_ERROR) o["store_ok"] = r == REFRESH_OK;
    if (r == REFRESH_OK) {
      if (!isCodex) o["access_changed"] = gLastAccessChanged;
      o["refresh_changed"] = gLastRefreshChanged;
      if (isCodex) jwtClaimsInto(ram, o["claims"].to<JsonObject>());
      else o["access_expires"] = prefs.getUInt("cl_exp", 0);
    }
  }
  if (online) WiFi.disconnect(true);
  d["now"] = timing::clockSeconds();
  nvs_stats_t st;
  if (nvs_get_stats(NULL, &st) == ESP_OK) { d["nvs_used"] = st.used_entries; d["nvs_free"] = st.free_entries; d["nvs_total"] = st.total_entries; }
  Serial.print("REFRESH ");
  serializeJson(d, Serial);
  Serial.println();
}

// Reports what the services answer to the stored credentials: HTTP code, the server's error text (4xx only,
// never the body of a successful response) and non-secret JWT claims. No tokens are printed.
static void jwtClaimsInto(const String &jwt, JsonObject out) {
  int a = jwt.indexOf('.'), b = jwt.indexOf('.', a + 1);
  if (a < 0 || b < 0) return;
  std::vector<uint8_t> raw;
  uint32_t acc = 0;
  int bits = 0;
  for (int i = a + 1; i < b; i++) {
    char c = jwt[i];
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
          : c == '-' || c == '+' ? 62 : c == '_' || c == '/' ? 63 : -1;
    if (v < 0) continue;
    acc = (acc << 6) | v;
    bits += 6;
    if (bits >= 8) { bits -= 8; raw.push_back((acc >> bits) & 0xFF); }
  }
  JsonDocument filter, doc;
  filter["iat"] = true; filter["exp"] = true; filter["scp"] = true; filter["client_id"] = true;
  filter["https://api.openai.com/auth"]["chatgpt_plan_type"] = true;
  if (deserializeJson(doc, (const char *)raw.data(), raw.size(), DeserializationOption::Filter(filter))) return;
  out["iat"] = doc["iat"] | 0;
  out["exp"] = doc["exp"] | 0;
  out["scp"] = doc["scp"];
  out["client_id"] = doc["client_id"];
  out["plan_claim"] = doc["https://api.openai.com/auth"]["chatgpt_plan_type"];
}

static void diagTest() {
  bool online = connectWifi();
  uint32_t now = readClock(online);
  JsonDocument d;
  d["online"] = online;
  d["clock_ok"] = now != 0;
  d["now"] = now;
  if (online && now) {
    String tok, acc = nvsGet("cx_acc");
    JsonObject o = d["codex"].to<JsonObject>();
    if (codex.retry.limited) {
      o["refresh_result"] = "rate_limited";
    } else if (nvsGet("cx_ref").length()) {
      o["refresh_result"] = refreshResultName(refreshCodex(codex, &tok));
      o["refresh_http"] = gLastRefreshHttp;
    } else tok = nvsGet("cx_tok");
    if (tok.length()) {
      jwtClaimsInto(tok, o["claims"].to<JsonObject>());
      String body;
      int code = httpGet("https://chatgpt.com/backend-api/wham/usage",
                         {{"Authorization", "Bearer " + tok}, {"ChatGPT-Account-Id", acc}, {"Accept", "application/json"},
                          {"User-Agent", "codex_cli_rs/0.167.1 (agents-usages/0.1)"},
                          {"OpenAI-Beta", "codex-1"}, {"originator", "codex_cli_rs"}}, body, codex.retry);
      o["http"] = code;
      if (code >= 400) o["error"] = body.substring(0, 200);
    }
    if (codex.retry.limited) o["retry_after_s"] = codex.retry.seconds;
    o["account_id_len"] = acc.length();
  }
  if (online) WiFi.disconnect(true);
  Serial.print("DIAG ");
  serializeJson(d, Serial);
  Serial.println();
}

// ---------- main ----------
[[noreturn]] static void sleepFor(uint32_t seconds) {
  Serial.flush();
  esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
  esp_deep_sleep_start();
  while (true) {}
}

static bool connectWifi() {
  String ssid = nvsGet("ssid");
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), nvsGet("pass").c_str());
  for (int i = 0; i < 80 && WiFi.status() != WL_CONNECTED; i++) delay(250);
  return WiFi.status() == WL_CONNECTED;
}

void setup() {
  // Cached measurement times need local formatting even on a cold, offline boot.
  setenv("TZ", TZ_BRATISLAVA, 1);
  tzset();
  Serial.setRxBufferSize(16384);  // provisioning lines carry multi-KB tokens; default is 256 B
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // never block when no host is attached
  prefs.begin("usage", false);
  if (nvsGet("cx_ref").length()) prefs.remove("cx_tok");   // stale multi-kB token from the old design
  analogSetPinAttenuation(BATT_ADC_PIN, ADC_11db);
  gBattMv = analogReadMilliVolts(BATT_ADC_PIN) * 2;   // read before Wi-Fi: ADC2 conflicts with it
  // No charge-status pin: a voltage rising between cycles means a charger is attached.
  gCharging = gBattMv >= 2500 && lastBattMv >= 2500 && gBattMv >= lastBattMv + 8;
  lastBattMv = gBattMv;

  framebuffer = (uint8_t *)ps_calloc(EPD_WIDTH * EPD_HEIGHT / 2, 1);
  if (!framebuffer) sleepFor(timing::normal);
  epd_init();

  if (nvsGet("ssid").length()) showBootBadge();
  provisioningWindow();

  if (!nvsGet("ssid").length()) {
    renderMessage("Not set up", "Connect USB and run: npm run provision:device");
    // Stay awake: USB disappears in deep sleep, so the host could not reach us.
    while (!nvsGet("ssid").length()) provisioningWindow();
    ESP.restart();
  }

  bool online = connectWifi();
  gRssi = online ? WiFi.RSSI() : 0;
  const bool canFetch = online && readClock(online) != 0;  // TLS needs a valid clock
  collect(codex, fetchCodex, canFetch);
  collect(claude, fetchClaude, canFetch);
  if (online) WiFi.disconnect(true);

  uint32_t wait = timing::normal;
  for (const Provider *p : {&codex, &claude}) {
    uint32_t delay = p->retry.waitSeconds(!strcmp(p->status, "reauth_required"));
    if (delay > wait) wait = delay;
  }

  const uint32_t now = timing::clockSeconds();
  prefs.putUInt("l_ts", now);
  prefs.putInt("l_rssi", gRssi);
  prefs.putUInt("l_wait", wait);
  render(now, wait);
  sleepFor(wait);
}

void loop() {}
