#pragma once

#include <stddef.h>
#include <stdint.h>
#include <utility>

namespace http_body {

constexpr size_t maxBody = 64 * 1024;
constexpr size_t maxError = 4 * 1024;

// HTTPClient decodes chunked transfers before writing to this StreamString.
// It retries short writes, so a failed sink must reject all subsequent writes.
template <typename Buffer>
class BoundedStream final : public Buffer {
  const size_t limit;
  bool failed = false;

 public:
  explicit BoundedStream(size_t limit) : limit(limit) {}

  size_t write(const uint8_t *data, size_t count) override {
    if (failed || count > limit - this->length() || Buffer::write(data, count) != count) {
      failed = true;
      return 0;
    }
    return count;
  }

  size_t write(uint8_t byte) override { return write(&byte, 1); }

  bool complete(int received, int expected) const {
    return !failed && received >= 0 && (size_t)received == this->length() &&
           (expected == -1 || received == expected);
  }
};

// Only publish a complete body. Error text is optional, but the original HTTP
// status still controls authentication and rate limiting if that text is lost.
template <typename Buffer, typename Client, typename Text>
int read(Client &http, int code, Text &body) {
  body.clear();
  const bool success = code >= 200 && code < 300;
  if (!success && code < 400) return code;

  const size_t limit = success ? maxBody : maxError;
  const int failure = success ? 0 : code;
  const int expected = http.getSize();
  if (expected == 0) return code;
  if (expected < -1 || expected > (int)limit) return failure;

  BoundedStream<Buffer> sink(limit);
  if (expected > 0 && !sink.reserve(expected + 1)) return failure;
  const int received = http.writeToStream(&sink);
  if (!sink.complete(received, expected)) return failure;
  body = std::move(sink);
  return code;
}

}  // namespace http_body
