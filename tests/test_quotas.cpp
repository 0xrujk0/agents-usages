#include "../firmware/src/quotas.h"
#include <cassert>
#include <cstring>

using quotas::Snapshot;

static void expectInvalid(bool (*parse)(const char *, Snapshot &), const char *body) {
  Snapshot saved = {{37, 1800000000}, {68, 1800100000}, "plus"};
  assert(!parse(body, saved));
  assert(saved.w5.pct == 37 && saved.w5.reset == 1800000000);
  assert(saved.w7.pct == 68 && saved.w7.reset == 1800100000);
  assert(!strcmp(saved.plan, "plus"));
}

int main() {
  using quotas::WindowState;
  const quotas::Window measured{42, 1800000000}, idle{0, 0}, missing{};
  assert(measured.stateAt(0) == WindowState::LastKnown);
  assert(measured.stateAt(1799999999) == WindowState::Active);
  assert(measured.stateAt(1800000000) == WindowState::NoData);
  assert(measured.stateAt(1800000001) == WindowState::NoData);
  assert(idle.stateAt(0) == WindowState::LastKnown);
  assert(idle.stateAt(1800000000) == WindowState::Idle);
  assert(missing.stateAt(0) == WindowState::NoData);
  assert(missing.stateAt(1800000000) == WindowState::NoData);

  Snapshot out;
  assert(quotas::parseCodex(R"({
    "plan_type":"plus","rate_limit":{
      "primary_window":{"limit_window_seconds":604800,"used_percent":100,"reset_at":1800100000},
      "secondary_window":{"limit_window_seconds":18000,"used_percent":12.5,"reset_at":1800000000}
    }})", out));
  assert(out.w5.pct == 13 && out.w7.pct == 100 && !strcmp(out.plan, "plus"));
  assert(quotas::parseCodex(R"({
    "plan_type":"prolite","rate_limit":{
      "primary_window":{"limit_window_seconds":604800,"used_percent":0,"reset_at":1800100000},
      "secondary_window":null
    }})", out));
  assert(out.w5.pct == -1 && out.w5.reset == 0 && out.w7.pct == 0);
  assert(!strcmp(out.plan, "prolite"));
  for (const char *body : {
    "", "{", "{}", R"({"rate_limit":{}})", R"({"rate_limit":false})",
    R"({"rate_limit":{"primary_window":null,"secondary_window":null}})",
    R"({"rate_limit":{"primary_window":{"limit_window_seconds":60,"used_percent":1,"reset_at":10}}})",
    R"({"rate_limit":{"primary_window":{"limit_window_seconds":18000,"used_percent":"1","reset_at":10}}})",
    R"({"rate_limit":{"primary_window":{"limit_window_seconds":18000,"used_percent":5,"reset_at":-1}}})",
    R"({"rate_limit":{"primary_window":{"limit_window_seconds":18000,"used_percent":5,"reset_at":0}}})",
    R"({"rate_limit":{"primary_window":{"limit_window_seconds":18000,"used_percent":5,"reset_at":10},
                      "secondary_window":{"limit_window_seconds":18000,"used_percent":9,"reset_at":20}}})",
    R"({"plan_type":"free","rate_limit":{
      "primary_window":{"limit_window_seconds":18000,"used_percent":5,"reset_at":10},
      "secondary_window":{"limit_window_seconds":604800,"used_percent":101,"reset_at":20}}})"
  }) expectInvalid(quotas::parseCodex, body);

  assert(quotas::parseClaude(R"({
    "five_hour":{"utilization":1.5,"resets_at":"2026-12-16T13:00:00.123456+01:00"},
    "seven_day":{"utilization":97,"resets_at":"2026-12-16T12:00:00Z"},
    "unrelated": {}
  })", out));
  assert(out.w5.pct == 2 && out.w7.pct == 97);
  assert(out.w5.reset == 1797422400 && out.w7.reset == out.w5.reset);
  for (const char *body : {
    R"({"five_hour":null,"seven_day":null})",
    R"({"five_hour":{"utilization":0,"resets_at":null},"seven_day":{"utilization":null,"resets_at":null}})"
  }) {
    assert(quotas::parseClaude(body, out));
    assert(out.w5.pct == 0 && out.w7.pct == 0 && !out.w5.reset && !out.w7.reset);
  }
  for (const char *body : {
    "{}", R"({"five_hour":null})", R"({"seven_day":null})",
    R"({"five_hour":"oops","seven_day":{}})", R"({"five_hour":null,"seven_day":[]})",
    R"({"five_hour":null,"seven_day":{"utilization":0}})",
    R"({"five_hour":null,"seven_day":{"resets_at":null}})",
    R"({"five_hour":null,"seven_day":{"utilization":1,"resets_at":null}})",
    R"({"five_hour":null,"seven_day":{"utilization":false,"resets_at":null}})",
    R"({"five_hour":null,"seven_day":{"utilization":-1,"resets_at":"2026-12-16T12:00:00Z"}})",
    R"({"five_hour":{"utilization":5,"resets_at":"2026-12-16T12:00:00Z"},
        "seven_day":{"utilization":20,"resets_at":"not a date"}})"
  }) expectInvalid(quotas::parseClaude, body);

  assert(quotas::parseIso("2026-12-16T08:30:00-03:30") == 1797422400);
  assert(quotas::parseIso("2028-02-29T00:00:00Z") != 0);
  for (const char *invalid : {
    "", "2026-02-29T12:00:00Z", "2026-02-31T12:00:00Z", "2026-12-16T24:00:00Z",
    "2026-12-16T1:2:3", "2026-12-16T12:00:00", "2026-12-16T12:00:00.Z",
    "2026-12-16T12:00:00Zbad", "2026-12-16T12:00:00+01:60", "9999-12-16T12:00:00Z"
  }) assert(quotas::parseIso(invalid) == 0);
}
