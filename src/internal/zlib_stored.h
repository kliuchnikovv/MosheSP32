// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: zlib stream builder with uncompressed stored blocks

#ifndef MOSHE_ZLIB_STORED_H
#define MOSHE_ZLIB_STORED_H

#include <cstdint>
#include <string>

namespace mosh {
  // Compute adler32 checksum of data
  uint32_t adler32(const uint8_t* d, size_t n);

  // Build a valid zlib stream with a stored (uncompressed) block
  // Returns: 0x78 0x01 + stored block(s) + adler32 checksum
  // When inflated, yields exactly the input data
  std::string zlib_store(const uint8_t* d, size_t n);
}

#endif // MOSHE_ZLIB_STORED_H
