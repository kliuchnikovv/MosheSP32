/*
    MosheSP32 — mosh client for ESP32
    Copyright 2026

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mosh {

// Inflate a zlib-wrapped deflate stream using the ESP32 ROM's tinfl
// decompressor (no heap allocation for the decompressor state beyond what
// tinfl_decompress_mem_to_mem needs internally). `out`/`outcap` must be large
// enough to hold the fully decompressed output (non-wrapping output buffer).
// Returns false if decompression fails; on success, outlen holds the number
// of bytes written to `out`.
bool inflate(const uint8_t* in, size_t inlen, uint8_t* out, size_t outcap, size_t& outlen);

} // namespace mosh
