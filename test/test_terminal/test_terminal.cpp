// SPDX-License-Identifier: GPL-3.0-or-later
#include <unity.h>
#include <cstring>
#include <string>
#include "MoshTerminal.h"

static std::string row(MoshTerminal& t, int r) {
  std::string s;
  for (int c = 0; c < t.cols(); c++) { uint32_t u = t.cell(r, c); s.push_back(u < 128 ? (char)u : '?'); }
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

void test_text_and_cup() {
  MoshTerminal t; t.init(4, 20);
  const char* e = "\x1b[2Jhello\x1b[2;1Hworld";
  t.feed((const uint8_t*)e, strlen(e));
  TEST_ASSERT_EQUAL_STRING("hello", row(t, 0).c_str());
  TEST_ASSERT_EQUAL_STRING("world", row(t, 1).c_str());
}

void test_utf8_codepoint() {
  MoshTerminal t; t.init(2, 10);
  const char* e = "A\xe2\x9c\x93"; // 'A' + U+2713 CHECK MARK
  t.feed((const uint8_t*)e, strlen(e));
  TEST_ASSERT_EQUAL_UINT32('A', t.cell(0, 0));
  TEST_ASSERT_EQUAL_UINT32(0x2713, t.cell(0, 1));
}

void setup() {}
void loop() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_text_and_cup);
  RUN_TEST(test_utf8_codepoint);
  return UNITY_END();
}
