// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: hand-written protobuf mini-codec for mosh wire messages

#include "internal/proto.h"

namespace mosh::proto {

void put_varint(std::string& s, uint64_t v) {
  while (v >= 0x80) {
    s.push_back(static_cast<char>((v & 0x7f) | 0x80));
    v >>= 7;
  }
  s.push_back(static_cast<char>(v & 0x7f));
}

uint64_t get_varint(const uint8_t*& p, const uint8_t* end) {
  uint64_t v = 0;
  int sh = 0;
  while (p < end) {
    uint8_t b = *p++;
    v |= (uint64_t)(b & 0x7f) << sh;
    if (!(b & 0x80)) break;
    sh += 7;
  }
  return v;
}

// Generic flat-field walker: for each top-level field in [buf, buf+len),
// invoke cb(field, wiretype, payload, paylen, value). For length-delimited
// fields (wire==2), payload/paylen describe the payload and value is 0.
// For varint fields (wire==0), value carries the decoded 64-bit varint and
// payload/paylen are null/0. cb returns true to stop the walk.
template <typename Cb>
static void walk_fields(const uint8_t* buf, size_t len, Cb cb) {
  const uint8_t* p = buf;
  const uint8_t* e = buf + len;
  while (p < e) {
    uint64_t k = get_varint(p, e);
    int field = static_cast<int>(k >> 3);
    int wire = static_cast<int>(k & 7);
    if (wire == 2) {
      uint64_t l = get_varint(p, e);
      if ((size_t)(e - p) < l) return; // malformed, bail
      if (cb(field, wire, p, (size_t)l, (uint64_t)0)) return;
      p += l;
    } else if (wire == 0) {
      uint64_t v = get_varint(p, e);
      if (cb(field, wire, nullptr, (size_t)0, v)) return;
    } else if (wire == 1) {
      if ((size_t)(e - p) < 8) return;
      p += 8;
    } else if (wire == 5) {
      if ((size_t)(e - p) < 4) return;
      p += 4;
    } else {
      return; // unsupported wire type, stop
    }
  }
}

bool find_bytes(const uint8_t* buf, size_t len, int field, const uint8_t** out, size_t* outlen) {
  bool found = false;
  walk_fields(buf, len, [&](int f, int w, const uint8_t* payload, size_t paylen, uint64_t /*value*/) {
    if (w == 2 && f == field) {
      *out = payload;
      *outlen = paylen;
      found = true;
      return true;
    }
    return false;
  });
  return found;
}

uint64_t find_varint(const uint8_t* buf, size_t len, int field, uint64_t dflt) {
  uint64_t result = dflt;
  walk_fields(buf, len, [&](int f, int w, const uint8_t* /*payload*/, size_t /*paylen*/, uint64_t value) {
    if (w == 0 && f == field) {
      result = value;
      return true;
    }
    return false;
  });
  return result;
}

std::string build_client_instruction(uint32_t protoVer, uint64_t oldNum, uint64_t newNum,
                                      uint64_t ackNum, uint64_t throwaway,
                                      const std::string& userDiff) {
  std::string out;
  out.push_back(0x08); put_varint(out, protoVer);
  out.push_back(0x10); put_varint(out, oldNum);
  out.push_back(0x18); put_varint(out, newNum);
  out.push_back(0x20); put_varint(out, ackNum);
  out.push_back(0x28); put_varint(out, throwaway);
  out.push_back(0x32); put_varint(out, userDiff.size());
  out += userDiff;
  return out;
}

std::string user_keystroke(const std::string& keys) {
  // Keystroke{ keys(field4) } -> tag 0x22
  std::string keystroke;
  keystroke.push_back(0x22);
  put_varint(keystroke, keys.size());
  keystroke += keys;

  // Instruction{ keystroke ext(field2) } -> tag 0x12
  std::string instr;
  instr.push_back(0x12);
  put_varint(instr, keystroke.size());
  instr += keystroke;

  // UserMessage{ instruction(field1) } -> tag 0x0a
  std::string msg;
  msg.push_back(0x0a);
  put_varint(msg, instr.size());
  msg += instr;
  return msg;
}

std::string user_resize(int w, int h) {
  // ResizeMessage{ width(field5), height(field6) } -> tags 0x28, 0x30
  std::string resize;
  resize.push_back(0x28); put_varint(resize, (uint64_t)(uint32_t)w);
  resize.push_back(0x30); put_varint(resize, (uint64_t)(uint32_t)h);

  // Instruction{ resize ext(field3) } -> tag 0x1a
  std::string instr;
  instr.push_back(0x1a);
  put_varint(instr, resize.size());
  instr += resize;

  // UserMessage{ instruction(field1) } -> tag 0x0a
  std::string msg;
  msg.push_back(0x0a);
  put_varint(msg, instr.size());
  msg += instr;
  return msg;
}

bool extract_hoststring(const uint8_t* instr, size_t len, std::string& out) {
  const uint8_t* diff = nullptr;
  size_t dl = 0;
  if (!find_bytes(instr, len, 6, &diff, &dl) || !dl) return false;

  bool any = false;
  // HostMessage: repeated Instruction instruction = 1 (length-delimited)
  const uint8_t* q = diff;
  const uint8_t* qe = diff + dl;
  while (q < qe) {
    uint64_t k = get_varint(q, qe);
    int f = static_cast<int>(k >> 3);
    int w = static_cast<int>(k & 7);
    if (w != 2) {
      if (w == 0) get_varint(q, qe);
      else if (w == 1) q += 8;
      else if (w == 5) q += 4;
      else break;
      continue;
    }
    uint64_t l = get_varint(q, qe);
    if ((size_t)(qe - q) < l) break;
    const uint8_t* ins = q;
    q += l;
    if (f != 1) continue;

    // Instruction: hostbytes HostBytes hostbytes = 2 (length-delimited)
    const uint8_t* r = ins;
    const uint8_t* re = ins + l;
    while (r < re) {
      uint64_t k2 = get_varint(r, re);
      int f2 = static_cast<int>(k2 >> 3);
      int w2 = static_cast<int>(k2 & 7);
      if (w2 != 2) {
        if (w2 == 0) get_varint(r, re);
        else if (w2 == 1) r += 8;
        else if (w2 == 5) r += 4;
        else break;
        continue;
      }
      uint64_t l2 = get_varint(r, re);
      if ((size_t)(re - r) < l2) break;
      const uint8_t* hb = r;
      r += l2;
      if (f2 != 2) continue;

      // HostBytes: HostString hoststring = 4 (length-delimited)
      const uint8_t* s = hb;
      const uint8_t* se = hb + l2;
      while (s < se) {
        uint64_t k3 = get_varint(s, se);
        int f3 = static_cast<int>(k3 >> 3);
        int w3 = static_cast<int>(k3 & 7);
        if (w3 != 2) {
          if (w3 == 0) get_varint(s, se);
          else if (w3 == 1) s += 8;
          else if (w3 == 5) s += 4;
          else break;
          continue;
        }
        uint64_t l3 = get_varint(s, se);
        if ((size_t)(se - s) < l3) break;
        const uint8_t* hs = s;
        s += l3;
        if (f3 == 4 && l3) {
          out.append(reinterpret_cast<const char*>(hs), (size_t)l3);
          any = true;
        }
      }
    }
  }
  return any;
}

void extract_state_nums(const uint8_t* instr, size_t len, uint64_t* oldNum, uint64_t* newNum) {
  uint64_t o = 0, n = 0;
  walk_fields(instr, len, [&](int f, int w, const uint8_t* /*payload*/, size_t /*paylen*/, uint64_t value) {
    if (w == 0 && f == 2) { o = value; return false; }
    if (w == 0 && f == 3) { n = value; return false; }
    return false;
  });
  if (oldNum) *oldNum = o;
  if (newNum) *newNum = n;
}

// Decide whether an incoming server diff must be dropped because its base
// state is older than the state our screen model is already on.
//
// mosh's diffs are computed against a base state and are RELATIVE within a
// row (CR / BS / CUF), so a diff is only meaningful for a client sitting on
// exactly that base state. The server picks the base from its own belief
// about our screen (assumed_receiver_state) and may REWIND that belief
// (TransportSender::attempt_prospective_resend_optimization resets
// assumed_receiver_state to sent_states.begin() when a resend would be
// cheaper), then re-sends the same diff under a NEW new_num.
//
// Seen on the deck:
//     old=4 new=5  -> diff applied, row reads "ls x"
//     old=4 new=6  -> SAME diff again, row reads "lls x"
// The second frame is not a retransmit (new_num differs), so a dedup on
// new_num misses it. Its old_num (4) is below the state already applied (5),
// which means the diff replays moves we have already consumed. Applying it
// again shifts the cursor one column left and rewrites the same text, so a
// single typed character grows to "l", "ll", "lll", "llll".
//
// Upstream mosh keeps a history of states and applies each diff to its exact
// reference state; with a single grid the equivalent rule is to apply a diff
// only when the grid is on the diff's base state.
//
// Returns true when the diff must be dropped.
bool is_stale_diff(uint64_t oldNum, uint64_t appliedNum) {
  // oldNum == 0 means the field was absent (proto2 default): we cannot tell
  // what the diff is relative to, so apply it rather than risk dropping a
  // genuine screen change.
  if (oldNum == 0) return false;
  // The diff's base is behind our current state: we already consumed it.
  return oldNum < appliedNum;
}

// True when this instruction is a verbatim retransmit of one we already
// applied.
//
// mosh's server re-sends an unacked instruction unchanged: its
// TransportSender::send_to_receiver keeps `new_num = sent_states.back().num`
// when the current state equals the last one sent, so the resend carries the
// SAME old_num AND the SAME new_num. Upstream's client drops those:
//
//     for (states) if (inst.new_num() == i->num) return;
//
// Applying a retransmit twice is not harmless: the diffs are relative within
// a row, so the second application shifts the cursor and rewrites the same
// text ("l" -> "ll" -> "lll"), and a stale diff would additionally be rebased
// — a 16 KB snapshot memcpy per copy.
bool is_duplicate_state(uint64_t newNum, uint64_t appliedNum) {
  // newNum == 0 means the field was absent (proto2 default): we cannot tell
  // whether this state was seen, so apply it rather than risk dropping a
  // genuine screen change.
  if (newNum == 0) return false;
  return newNum <= appliedNum;
}

} // namespace mosh::proto
