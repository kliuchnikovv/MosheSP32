// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: zlib stream builder with uncompressed stored blocks

#include "internal/zlib_stored.h"

namespace mosh {

uint32_t adler32(const uint8_t* d, size_t n) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n; i++) {
    a = (a + d[i]) % 65521;
    b = (b + a) % 65521;
  }
  return (b << 16) | a;
}

std::string zlib_store(const uint8_t* d, size_t n) {
  std::string s;
  s.push_back(0x78);
  s.push_back(0x01);  // zlib header (no dict, fastest)

  size_t off = 0;
  do {                // stored blocks, max 65535 each
    size_t len = n - off;
    bool last = true;
    if (len > 65535) {
      len = 65535;
      last = false;
    }
    s.push_back(last ? 0x01 : 0x00);        // BFINAL=last, BTYPE=00 (stored)
    s.push_back(len & 0xff);                // LEN (LE)
    s.push_back((len >> 8) & 0xff);
    s.push_back(~len & 0xff);               // NLEN
    s.push_back((~len >> 8) & 0xff);
    s.append((const char*)d + off, len);
    off += len;
  } while (off < n);

  uint32_t ad = adler32(d, n);              // adler32 big-endian
  s.push_back((ad >> 24) & 0xff);
  s.push_back((ad >> 16) & 0xff);
  s.push_back((ad >> 8) & 0xff);
  s.push_back(ad & 0xff);

  return s;
}

}  // namespace mosh
