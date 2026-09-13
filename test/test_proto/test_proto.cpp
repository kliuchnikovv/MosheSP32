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
void setup(){} void loop(){}
int main(){ UNITY_BEGIN(); RUN_TEST(test_varint_roundtrip); RUN_TEST(test_resize_bytes); RUN_TEST(test_extract_hoststring); return UNITY_END(); }
