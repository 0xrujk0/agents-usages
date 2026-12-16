#include "../firmware/src/http_body.h"
#include <cassert>
#include <string>
#include <vector>

// Host stand-ins for StreamString and the decoded writes from HTTPClient.
struct Buffer : std::string {
  virtual size_t write(const uint8_t *data, size_t count) {
    append(reinterpret_cast<const char *>(data), count);
    return count;
  }
  virtual size_t write(uint8_t byte) { return write(&byte, 1); }
  bool reserve(size_t size) {
    std::string::reserve(size);
    return true;
  }
};

struct OutOfMemory : Buffer {
  bool reserve(size_t) { return false; }
  using Buffer::write;
  size_t write(const uint8_t *, size_t) override { return 0; }
};

struct Response {
  int declared;
  std::vector<std::string> chunks;
  bool interrupted = false;
  size_t writes = 0;
  size_t buffered = 0;

  int getSize() const { return declared; }
  int writeToStream(Buffer *sink) {
    for (const auto &chunk : chunks) {
      ++writes;
      auto data = reinterpret_cast<const uint8_t *>(chunk.data());
      size_t n = chunk.size() == 1 ? sink->write(*data) : sink->write(data, chunk.size());
      buffered = sink->length();
      if (n != chunk.size()) {
        // HTTPClient retries a short write. The sink must stay closed.
        assert(sink->write(data + n, chunk.size() - n) == 0);
        assert(sink->write('x') == 0);
        return -10;
      }
    }
    return interrupted ? -5 : (int)buffered;
  }
};

int main() {
  using namespace http_body;
  std::string body = "previous response";
  Response tooLarge{65537, {"not read"}};
  assert(read<Buffer>(tooLarge, 200, body) == 0);
  assert(body.empty() && !tooLarge.writes);

  Response noSpace{2, {"{}"}};
  assert(read<OutOfMemory>(noSpace, 200, body) == 0);
  assert(body.empty() && !noSpace.writes);
  Response failedWrite{-1, {"{}", "never read"}};
  assert(read<OutOfMemory>(failedWrite, 200, body) == 0);
  assert(body.empty() && failedWrite.writes == 1);

  for (int declared : {-1, 65536}) {
    Response exact{declared, {std::string(65535, 'a'), "b"}};
    assert(read<Buffer>(exact, 200, body) == 200);
    assert(body.size() == 65536 && body.back() == 'b');
  }
  Response overflow{-1, {std::string(65535, 'a'), "bc", "never read"}};
  assert(read<Buffer>(overflow, 200, body) == 0);
  assert(body.empty() && overflow.buffered == 65535 && overflow.writes == 2);

  Response shortBody{12, {"{}"}};
  assert(read<Buffer>(shortBody, 200, body) == 0 && body.empty());
  Response broken{-1, {"{}"}, true};
  assert(read<Buffer>(broken, 200, body) == 0 && body.empty());

  for (int code : {400, 401, 429, 503}) {
    Response exact{-1, {std::string(4096, 'a')}};
    assert(read<Buffer>(exact, code, body) == code && body.size() == 4096);
    Response oversized{-1, {std::string(4096, 'a'), "b"}};
    assert(read<Buffer>(oversized, code, body) == code);
    assert(body.empty() && oversized.buffered == 4096);
    Response skipped{4097, {"not read"}};
    assert(read<Buffer>(skipped, code, body) == code && !skipped.writes);
  }
}
