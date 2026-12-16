#include "../firmware/src/jwt.h"
#include <cassert>

int main() {
  const char *token = "header.eyJpYXQiOjEsImV4cCI6MjIwMDAwMDAwMCwic2NwIjpbImEiXSwiY2xpZW50X2lkIjoidGVzdCIs"
                      "Imh0dHBzOi8vYXBpLm9wZW5haS5jb20vYXV0aCI6eyJjaGF0Z3B0X3BsYW5fdHlwZSI6InBybyJ9"
                      "LCJvdGhlciI6InNlY3JldCJ9.signature";
  JsonDocument out;
  assert(jwt::readClaims(token) == 2200000000U);
  assert(jwt::readClaims(token, out.to<JsonObject>()) == 2200000000U);
  assert(out["exp"] == 2200000000U && out["iat"] == 1);
  assert(out["client_id"] == "test" && out["plan_claim"] == "pro" && out["scp"][0] == "a");
  assert(out.size() == 5 && out["other"].isUnbound());
  assert(jwt::readClaims("a.eyJleHAiOjQyfQ.b") == 42);
  assert(jwt::readClaims("a.eyJleHAiOjIzLCJ0ZXN0Ijoi8J-YgCJ9.b") == 23);
  for (auto bad : {"", "a", "a.", "a..b", "a.x.b", "a.eyJleHAiOjQyfR.b", "a.eyJleHAiOjQyf!.b",
                   "a.eyJleHAiOi0xfQ.b", "a.eyJleHAiOiI0MiJ9.b"}) {
    assert(jwt::readClaims(bad) == 0);
  }
}
