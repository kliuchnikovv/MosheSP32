// SPDX-License-Identifier: GPL-3.0-or-later
#include <unity.h>
#include "internal/ssp.h"
using namespace mosh::ssp;
void test_make_and_parse_fragment(){
  std::string c="XY"; std::string f=make_fragment(1,0,true,c);
  const uint8_t exp_hdr[]={0,0,0,0,0,0,0,1, 0x80,0x00};
  TEST_ASSERT_EQUAL_MEMORY(exp_hdr, f.data(), 10);
  Fragment fr; TEST_ASSERT_TRUE(parse_fragment((const uint8_t*)f.data(),f.size(),fr));
  TEST_ASSERT_EQUAL_UINT64(1,fr.id); TEST_ASSERT_TRUE(fr.final); TEST_ASSERT_EQUAL(2,fr.len);
}
void test_reassemble_two_fragments(){
  Reassembler r; Fragment a,b;
  std::string f0=make_fragment(7,0,false,"AAA"), f1=make_fragment(7,1,true,"BB");
  parse_fragment((const uint8_t*)f0.data(),f0.size(),a);
  parse_fragment((const uint8_t*)f1.data(),f1.size(),b);
  TEST_ASSERT_EQUAL(-1, r.add(a));
  int total=r.add(b); TEST_ASSERT_EQUAL(5,total);
  TEST_ASSERT_EQUAL_MEMORY("AAABB", r.data(), 5);
}
void test_reassemble_overflow_aborts(){
  Reassembler r; Fragment big;
  std::string huge(Reassembler::CAP + 1, 'Z');
  std::string f0 = make_fragment(9, 0, true, huge);
  parse_fragment((const uint8_t*)f0.data(), f0.size(), big);
  TEST_ASSERT_EQUAL(-1, r.add(big));
}
void setup(){} void loop(){}
int main(){ UNITY_BEGIN(); RUN_TEST(test_make_and_parse_fragment); RUN_TEST(test_reassemble_two_fragments); RUN_TEST(test_reassemble_overflow_aborts); return UNITY_END(); }
