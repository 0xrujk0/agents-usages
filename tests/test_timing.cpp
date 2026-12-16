#include "../firmware/src/timing.h"
#include <cassert>

int main() {
  const time_t now = 1797422400;  // Wed, 16 Dec 2026 12:00:00 GMT
  assert(timing::clockSeconds(-1) == 0);
  assert(timing::clockSeconds(0) == 0);
  assert(timing::clockSeconds(35) == 0);  // cold boot without a network time sync
  assert(timing::clockSeconds(now) == now);
  assert(timing::utcSeconds(2026, 12, 16, 12, 0, 0) == now);
  assert(timing::retryDelay("Wed, 16 Dec 2026 13:15:00 GMT", now) == 4500);
  assert(timing::retryDelay("Wed, 16 Dec 2026 11:15:00 GMT", now) == 0);
  assert(timing::retryDelay("Thu, 17 Dec 2026 13:15:00 GMT", now) == 21600);
  assert(timing::retryDelay("9999999999999999999999999", now) == 21600);
  assert(timing::retryDelay("-1", now) == 0);
  assert(timing::retryDelay("9000s", now) == 0);

  timing::Retry first, second;
  assert(first.waitSeconds(false) == 600);
  assert(first.waitSeconds(true) == 1800);
  first.record(429, nullptr, now);
  assert(first.limited && first.waitSeconds(false) == 1800);
  first.record(429, "3600", now);
  assert(first.waitSeconds(false) == 3600);
  first.record(429, "15", now);
  assert(first.waitSeconds(false) == 3600);

  second.record(200, "7200", now);
  assert(!second.limited && second.waitSeconds(false) == 600);
  second.record(503, "4800", now);
  assert(!second.limited && second.waitSeconds(false) == 4800);
  second.record(429, "86400", now);
  assert(second.limited && second.waitSeconds(false) == 21600);
  assert(first.waitSeconds(false) == 3600);
}
