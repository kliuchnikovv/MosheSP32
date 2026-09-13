// MosheSP32 library smoke test — build-verifies that the vendored mosh
// crypto (mbedTLS OCB) and the ROM-tinfl inflate wrapper compile and link
// together as an Arduino library (via `pio ci --lib=.`). Not flashed as
// part of normal firmware; kept as a build fixture (extended by later
// milestone tasks).
#include <MosheSP32.h>

#include <string>

using namespace Crypto;

void setup() {
  Serial.begin(115200);
  delay(1500);

  // Crypto smoke: construct a Session from a known 22-char base64 AES-128
  // key (same key used by the proven M1 milestone).
  Session sess(Base64Key(std::string("gQ1KoOcrXD8qqS5uVU5AXw")));
  (void)sess;

  // Inflate smoke: `78 9c e3 60 02 00 00 14 00 0b` is the zlib-wrapped
  // deflate stream for the two bytes `08 02`.
  static const uint8_t zbuf[] = {0x78, 0x9c, 0xe3, 0x60, 0x02, 0x00,
                                 0x00, 0x14, 0x00, 0x0b};
  uint8_t out[16];
  size_t outlen = 0;
  bool ok = mosh::inflate(zbuf, sizeof(zbuf), out, sizeof(out), outlen);

  bool inflate_ok = ok && outlen == 2 && out[0] == 0x08 && out[1] == 0x02;

  Serial.println(inflate_ok ? "smoke ok" : "smoke FAILED");

  // MoshClient smoke: build-verify the interactive API links (no network).
  MoshClient c;
  c.begin(IPAddress(192, 168, 0, 215), 60001, "gQ1KoOcrXD8qqS5uVU5AXw", 57, 20);
  (void)c;
}

void loop() {}
