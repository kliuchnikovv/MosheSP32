// SPDX-License-Identifier: GPL-3.0-or-later
#include <unity.h>
#include "internal/proto.h"
using namespace mosh::proto;
void test_varint_roundtrip(){ std::string s; put_varint(s,300);
  const uint8_t* p=(const uint8_t*)s.data(); TEST_ASSERT_EQUAL_UINT64(300, get_varint(p,p+s.size())); }
void test_resize_bytes(){ // UserMessage{Instruction{resize 57x20}} == known bytes
  std::string u=user_resize(57,20);
  const uint8_t exp[]={0x0a,0x06,0x1a,0x04,0x28,57,0x30,20};
  TEST_ASSERT_EQUAL(sizeof(exp), u.size()); TEST_ASSERT_EQUAL_MEMORY(exp,u.data(),sizeof(exp)); }
void test_extract_hoststring(){ // Instruction{diff=HostMessage{Instruction{hostbytes{hoststring="Hi"}}}}
  std::string hs="Hi";
  std::string hostbytes; hostbytes.push_back(0x22); hostbytes.push_back(hs.size()); hostbytes+=hs; // field4 bytes
  std::string ins; ins.push_back(0x12); ins.push_back(hostbytes.size()); ins+=hostbytes;            // field2 (hostbytes)
  std::string hm; hm.push_back(0x0a); hm.push_back(ins.size()); hm+=ins;                            // HostMessage.instruction
  std::string instr; instr.push_back(0x32); instr.push_back(hm.size()); instr+=hm;                  // Instruction.diff=field6
  std::string out; TEST_ASSERT_TRUE(extract_hoststring((const uint8_t*)instr.data(),instr.size(),out));
  TEST_ASSERT_EQUAL_STRING("Hi", out.c_str()); }

// --- state numbers -------------------------------------------------------
// Build a transport instruction carrying old_num (field2) and new_num (field3).
static std::string make_instr(uint64_t oldNum, uint64_t newNum, const std::string& diff) {
  std::string s;
  s.push_back(0x10); put_varint(s, oldNum);   // field2 old_num
  s.push_back(0x18); put_varint(s, newNum);   // field3 new_num
  if (!diff.empty()) {
    s.push_back(0x32); put_varint(s, diff.size()); s += diff;  // field6 diff
  }
  return s;
}

void test_extract_state_nums(){
  std::string i = make_instr(4, 9, "");
  uint64_t o = 0, n = 0;
  extract_state_nums((const uint8_t*)i.data(), i.size(), &o, &n);
  TEST_ASSERT_EQUAL_UINT64(4, o);
  TEST_ASSERT_EQUAL_UINT64(9, n);
}

void test_extract_state_nums_absent(){
  // No field2/field3 -> proto2 defaults to 0.
  std::string i; i.push_back(0x08); put_varint(i, 2);  // only protocol_version
  uint64_t o = 99, n = 99;
  extract_state_nums((const uint8_t*)i.data(), i.size(), &o, &n);
  TEST_ASSERT_EQUAL_UINT64(0, o);
  TEST_ASSERT_EQUAL_UINT64(0, n);
}

// --- stale-diff detection -------------------------------------------------
// mosh's diffs are relative to a base state (old_num). The server may rewind
// its base and re-send a diff we already applied — under a NEW new_num, so a
// new_num dedup misses it. The base (old_num) is what tells us the diff is a
// replay.
void test_stale_diff_detected(){
  // The real sequence seen on the deck:
  //   old=4 new=5  applied  -> state becomes 5
  //   old=4 new=6  the SAME diff again -> old_num 4 < applied 5 -> stale
  TEST_ASSERT_TRUE(is_stale_diff(4, 5));
  TEST_ASSERT_TRUE(is_stale_diff(3, 5));    // even further behind
  TEST_ASSERT_FALSE(is_stale_diff(5, 5));   // base == current state: in sync
  TEST_ASSERT_FALSE(is_stale_diff(6, 5));   // base ahead: normal forward diff
}

void test_unknown_base_not_treated_as_stale(){
  // old_num absent -> we cannot tell what the diff is relative to; apply it
  // rather than risk dropping a real change.
  TEST_ASSERT_FALSE(is_stale_diff(0, 5));
}

// --- retransmit detection -------------------------------------------------
// mosh's server re-sends an unacked instruction verbatim: same old_num AND
// same new_num. Those must be dropped by new_num, before the stale-diff
// check gets a chance to rebase them.
void test_duplicate_state_detected(){
  TEST_ASSERT_TRUE(is_duplicate_state(9, 9));    // exact retransmit
  TEST_ASSERT_TRUE(is_duplicate_state(9, 10));   // already applied
  TEST_ASSERT_FALSE(is_duplicate_state(10, 9));  // genuinely newer
  TEST_ASSERT_FALSE(is_duplicate_state(0, 5));   // new_num absent
}

void setup(){} void loop(){}
int main(){ UNITY_BEGIN();
  RUN_TEST(test_varint_roundtrip);
  RUN_TEST(test_resize_bytes);
  RUN_TEST(test_extract_hoststring);
  RUN_TEST(test_extract_state_nums);
  RUN_TEST(test_extract_state_nums_absent);
  RUN_TEST(test_stale_diff_detected);
  RUN_TEST(test_unknown_base_not_treated_as_stale);
  RUN_TEST(test_duplicate_state_detected);
  return UNITY_END(); }
