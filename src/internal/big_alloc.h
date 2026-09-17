// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: large-buffer allocation that prefers external PSRAM.
//
// The ESP32-S3 has ~320KB of internal DRAM but 8MB of PSRAM. FreeRTOS task
// stacks, BLE (NimBLE) and the VPN (WireGuard/MicroLink) stack can only live
// in internal DRAM, so on a deck running BT + VPN + mosh at once the internal
// heap is the scarce resource — a large internal buffer is what makes the
// mosh task's stack allocation fail. mosh's big scratch buffers (SSP frame
// reassembly, inflate output) are consumed a byte at a time, so PSRAM's higher
// latency is irrelevant; move them off internal DRAM.
//
// Falls back to the internal / native heap when PSRAM is absent (a board
// without SPIRAM, or the host during native unit tests).
#ifndef MOSHE_INTERNAL_BIG_ALLOC_H
#define MOSHE_INTERNAL_BIG_ALLOC_H

#include <cstddef>
#include <cstdlib>

#if defined(ARDUINO) && __has_include(<esp_heap_caps.h>)
#include <esp_heap_caps.h>
#define MOSHE_HAS_HEAP_CAPS 1
#endif

namespace mosh {

// Allocate n bytes, PSRAM-preferred. Returns nullptr on failure; callers must
// check (an out-of-memory deck should fail the session, not crash).
inline void* big_alloc(size_t n) {
#ifdef MOSHE_HAS_HEAP_CAPS
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (p) return p;
  // No PSRAM (or it's full): fall back to internal DRAM so behaviour is
  // unchanged on boards without SPIRAM.
  return heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
  return std::malloc(n);
#endif
}

inline void big_free(void* p) {
#ifdef MOSHE_HAS_HEAP_CAPS
  heap_caps_free(p);   // valid for any heap_caps_malloc region
#else
  std::free(p);
#endif
}

}  // namespace mosh

#endif  // MOSHE_INTERNAL_BIG_ALLOC_H
