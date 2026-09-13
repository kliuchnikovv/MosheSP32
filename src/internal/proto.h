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

} // namespace mosh::proto

#endif // MOSHE_PROTO_H
