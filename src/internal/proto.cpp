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

} // namespace mosh::proto
