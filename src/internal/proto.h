// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: hand-written protobuf mini-codec for mosh wire messages

#ifndef MOSHE_PROTO_H
#define MOSHE_PROTO_H

#include <cstdint>
#include <cstddef>
#include <string>

namespace mosh::proto {

// Append a base-128 varint encoding of v to s.
void put_varint(std::string& s, uint64_t v);

// Read a base-128 varint starting at p (advances p past it). p must be < end.
uint64_t get_varint(const uint8_t*& p, const uint8_t* end);

// Scan a flat sequence of protobuf fields in [buf, buf+len) and find the
// first length-delimited (wire type 2) field with the given field number.
// On success, *out points at the field's payload and *outlen is its length.
bool find_bytes(const uint8_t* buf, size_t len, int field, const uint8_t** out, size_t* outlen);

// Scan a flat sequence of protobuf fields in [buf, buf+len) and find the
// first varint (wire type 0) field with the given field number, or return
// dflt if not found.
uint64_t find_varint(const uint8_t* buf, size_t len, int field, uint64_t dflt);

// Build a TransportInstruction message (client -> server framing):
//   field1 protocol_version (varint), field2 old_num (varint),
//   field3 new_num (varint), field4 ack_num (varint),
//   field5 throwaway_num (varint), field6 diff (length-delimited, = userDiff)
std::string build_client_instruction(uint32_t protoVer, uint64_t oldNum, uint64_t newNum,
                                      uint64_t ackNum, uint64_t throwaway,
                                      const std::string& userDiff);

// UserMessage{ Instruction{ keystroke ext(field2) { keys(field4) } } }
std::string user_keystroke(const std::string& keys);

// UserMessage{ Instruction{ resize ext(field3) { width(field5), height(field6) } } }
std::string user_resize(int w, int h);

// Walk instr as an Instruction (field6=diff, length-delimited), interpret
// diff as a HostMessage (repeated field1=instruction), each instruction as
// hostbytes (field2, length-delimited), each hostbytes as a HostString
// (field4=hoststring). Concatenates every hoststring found into out.
// Returns true iff at least one hoststring byte was extracted.
bool extract_hoststring(const uint8_t* instr, size_t len, std::string& out);

// Read the transport instruction's state numbers (proto2 defaults: 0 when the
// field is absent):
//   old_num = field2 — the state this diff is relative to
//   new_num = field3 — the state this diff produces
// The client needs both: `new_num` identifies the state (and lets a
// retransmitted instruction be recognised and ignored), and `old_num` says
// which reference state the diff must be applied to.
void extract_state_nums(const uint8_t* instr, size_t len, uint64_t* oldNum, uint64_t* newNum);

// True when an incoming server diff must be dropped because its base state
// (old_num) is older than the state our screen model is already on. mosh's
// diffs are relative within a row and are only valid for a client sitting on
// their base state; the server may rewind its base and re-send a diff we have
// already applied (under a new new_num, so a new_num dedup misses it).
// Applying such a diff twice duplicates the typed text ("l" -> "ll" -> ...).
bool is_stale_diff(uint64_t oldNum, uint64_t appliedNum);

// True when the instruction is a verbatim retransmit of one we already
// applied: mosh's server re-sends unacked instructions with the SAME old_num
// and the SAME new_num, and upstream's client drops those by remembering
// which states it already holds. Applying a retransmit duplicates the typed
// text, because mosh's diffs are relative within a row.
bool is_duplicate_state(uint64_t newNum, uint64_t appliedNum);

} // namespace mosh::proto

#endif // MOSHE_PROTO_H
