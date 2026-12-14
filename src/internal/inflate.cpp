/*
    MosheSP32 — mosh client for ESP32
    Copyright 2026

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.
*/
#include "internal/inflate.h"

#include <cstring>

#if defined(ARDUINO) && __has_include(<rom/miniz.h>)
// ESP32: the ROM's miniz. No RAM cost, no dependency.
#include <rom/miniz.h>

namespace mosh {

bool inflate(const uint8_t* in, size_t inlen, uint8_t* out, size_t outcap, size_t& outlen) {
    size_t r = tinfl_decompress_mem_to_mem(
        out, outcap, in, inlen,
        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (r == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
        return false;
    }
    outlen = r;
    return true;
}

} // namespace mosh

#else
// Host build: zlib does the same thing (both are raw DEFLATE with a zlib
// header). This is what lets the end-to-end test speak the real protocol.
#include <zlib.h>

namespace mosh {

bool inflate(const uint8_t* in, size_t inlen, uint8_t* out, size_t outcap, size_t& outlen) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit(&zs) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(in));
    zs.avail_in = static_cast<uInt>(inlen);
    zs.next_out = reinterpret_cast<Bytef*>(out);
    zs.avail_out = static_cast<uInt>(outcap);
    int r = inflate(&zs, Z_FINISH);
    size_t produced = outcap - zs.avail_out;
    inflateEnd(&zs);
    if (r != Z_STREAM_END && r != Z_OK && r != Z_BUF_ERROR) return false;
    outlen = produced;
    return true;
}

} // namespace mosh

#endif
