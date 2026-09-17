// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: mosh SSP packet framing + in-order fragment reassembly

#include "internal/ssp.h"

#include <cstring>

#include "internal/big_alloc.h"

namespace mosh::ssp {

std::string frame_payload(uint16_t ts, uint16_t tsReply, const std::string& transportPayload) {
  std::string out;
  out.push_back(static_cast<char>((ts >> 8) & 0xff));
  out.push_back(static_cast<char>(ts & 0xff));
  out.push_back(static_cast<char>((tsReply >> 8) & 0xff));
  out.push_back(static_cast<char>(tsReply & 0xff));
  out += transportPayload;
  return out;
}

std::string make_fragment(uint64_t id, uint16_t num, bool final, const std::string& contents) {
  std::string out;
  for (int shift = 56; shift >= 0; shift -= 8) {
    out.push_back(static_cast<char>((id >> shift) & 0xff));
  }
  uint16_t comb = static_cast<uint16_t>((final ? 0x8000 : 0x0000) | (num & 0x7fff));
  out.push_back(static_cast<char>((comb >> 8) & 0xff));
  out.push_back(static_cast<char>(comb & 0xff));
  out += contents;
  return out;
}

bool parse_fragment(const uint8_t* p, size_t n, Fragment& out) {
  if (n < 10) return false;
  uint64_t id = 0;
  for (int i = 0; i < 8; i++) id = (id << 8) | p[i];
  uint16_t comb = static_cast<uint16_t>((p[8] << 8) | p[9]);
  out.id = id;
  out.num = comb & 0x7fff;
  out.final = (comb & 0x8000) != 0;
  out.data = p + 10;
  out.len = n - 10;
  return true;
}

Reassembler::Reassembler()
    : buf_(static_cast<uint8_t*>(mosh::big_alloc(CAP))),
      id_(0), expect_(0), len_(0), active_(false) {}

Reassembler::~Reassembler() { mosh::big_free(buf_); }

int Reassembler::add(const Fragment& frag) {
  if (!buf_) return -1;   // allocation failed: never assemble into a null buffer
  if (frag.num == 0) {
    id_ = frag.id;
    active_ = true;
    expect_ = 0;
    len_ = 0;
  }
  if (!active_ || frag.id != id_ || frag.num != expect_) {
    active_ = false;
    return -1;
  }
  if (frag.len > 0) {
    if (len_ + frag.len > CAP) {
      // Overflow: never report a truncated frame as complete. Abort the
      // in-progress reassembly cleanly instead of silently dropping bytes.
      active_ = false;
      return -1;
    }
    std::memcpy(buf_ + len_, frag.data, frag.len);
    len_ += frag.len;
  }
  expect_++;
  if (frag.final) {
    active_ = false;
    return static_cast<int>(len_);
  }
  return -1;
}

} // namespace mosh::ssp
