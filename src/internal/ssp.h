// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: mosh SSP packet framing + in-order fragment reassembly

#ifndef MOSHE_SSP_H
#define MOSHE_SSP_H

#include <cstdint>
#include <cstddef>
#include <string>

namespace mosh::ssp {

// Build the plaintext that goes inside the crypto Message:
// BE16(ts) + BE16(tsReply) + transportPayload.
std::string frame_payload(uint16_t ts, uint16_t tsReply, const std::string& transportPayload);

// A parsed fragment header + view into the contents (not owned).
struct Fragment {
  uint64_t id;
  uint16_t num;
  bool final;
  const uint8_t* data;
  size_t len;
};

// BE64(id) + BE16((final<<15)|num) + contents.
std::string make_fragment(uint64_t id, uint16_t num, bool final, const std::string& contents);

// Parse a fragment from [p, p+n). Returns false if n < 10 (too short for header).
bool parse_fragment(const uint8_t* p, size_t n, Fragment& out);

// In-order fragment reassembly for one Instruction at a time. A new frame
// starts when num == 0 (resets state); fragments are appended only while
// they arrive in order (num == expected). Any gap or id mismatch aborts the
// in-progress frame. add() returns the total assembled length once the
// final fragment is seen in order, else -1.
class Reassembler {
 public:
  static const size_t CAP = 32768;

  Reassembler();
  ~Reassembler();

  // Owns a raw CAP-byte buffer (PSRAM-preferred); copying would double-free.
  Reassembler(const Reassembler&) = delete;
  Reassembler& operator=(const Reassembler&) = delete;

  int add(const Fragment& frag);
  const uint8_t* data() const { return buf_; }
  size_t size() const { return len_; }

 private:
  uint8_t* buf_;   // CAP bytes, allocated off internal DRAM — see big_alloc.h
  uint64_t id_;
  uint16_t expect_;
  size_t len_;
  bool active_;
};

} // namespace mosh::ssp

#endif // MOSHE_SSP_H
