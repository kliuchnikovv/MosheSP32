// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for character width handling.
//
// mosh's server and our client must agree on how wide each character is,
// because the server computes diffs against ITS grid model and we apply them
// to OURS. If the widths disagree, every column after the character is off
// by one and the line appears to slide sideways.
//
// mosh's rule (src/terminal/terminal.cc):
//     chwidth = isprint_iso8859_1(ch) ? 1 : wcwidth(ch)
//   width  1 -> one cell
//   width  2 -> the char plus the next cell (which is erased)
//   width  0 -> a combining mark, appended to the previous cell
//   width -1 -> NOT PRINTED, the cursor does not move
//
// The width -1 case is what every Private Use Area codepoint gets — that is
// where Nerd Font icons live (U+E000..U+F8FF, U+F0000..U+FFFFD). glibc's
// wcwidth() returns -1 for them, so mosh's server drops them entirely and
// its grid has no cell for them.

#include <unity.h>
#include <cstring>
#include <string>
#include "MoshTerminal.h"

static std::string row(MoshTerminal& t, int r, int n) {
  std::string s;
  for (int c = 0; c < n; c++) {
    uint32_t u = t.cell(r, c);
    if (u == 0) s.push_back('~');                 // empty / wide continuation
    else if (u < 128) s.push_back((char)u);
    else s.push_back('#');
  }
  return s;
}

// A Nerd Font folder icon (U+1F07C, an emoji-plane codepoint) followed by text.
// mosh's server does not print it: its model has no cell for it, so the text
// starts right at column 0. If we printed it, every later diff would be off
// by one and the line would slide.
void test_private_use_not_printed() {
  MoshTerminal t; t.init(2, 20);
  // U+F07C as UTF-8 (the classic Nerd Font folder glyph). The bytes are
  // written as separate escapes because "\x9c\xbc" would be read as ONE
  // hex escape (\x9cbc) by the C preprocessor.
  const char* s = "\xf3\xb0\x9c" "\xbc" "Documents";
  t.feed((const uint8_t*)s, strlen(s));
  // Nothing printed, nothing shifted: "Documents" starts at column 0 and the
  // cursor ends up after it (9 columns) — the glyph consumed no cell at all.
  TEST_ASSERT_EQUAL_STRING("Documents", row(t, 0, 9).c_str());
  TEST_ASSERT_EQUAL_UINT16(9, t.cursorCol());
}

// The same for the classic Powerline range (U+E0B0 etc).
void test_powerline_glyph_not_printed() {
  MoshTerminal t; t.init(2, 20);
  const char* s = "\xee\x82\xb0" "hi";
  t.feed((const uint8_t*)s, strlen(s));
  TEST_ASSERT_EQUAL_STRING("hi", row(t, 0, 2).c_str());
  TEST_ASSERT_EQUAL_UINT16(2, t.cursorCol());
}

// A CJK character is WIDE: it occupies two cells. If we treated it as one,
// the column after it would drift.
void test_cjk_occupies_two_cells() {
  MoshTerminal t; t.init(2, 20);
  const char* s = "A\xe7\x9c\x9f" "B";   // A, U+771F, B
  t.feed((const uint8_t*)s, strlen(s));
  // A at 0, wide char at 1 (continuation at 2), B at 3.
  TEST_ASSERT_EQUAL_UINT32('A', t.cell(0, 0));
  TEST_ASSERT_EQUAL_UINT32(0x771F, t.cell(0, 1));
  TEST_ASSERT_EQUAL_UINT32(0, t.cell(0, 2));       // continuation
  TEST_ASSERT_EQUAL_UINT32('B', t.cell(0, 3));
  TEST_ASSERT_EQUAL_UINT16(4, t.cursorCol());
}

// A combining mark (U+0301) attaches to the previous cell and does not move
// the cursor, so the following letter lands right after the base character.
void test_combining_mark_does_not_advance() {
  MoshTerminal t; t.init(2, 20);
  const char* s = "e\xcc\x81" "x";                  // e + U+0301 + x
  t.feed((const uint8_t*)s, strlen(s));
  TEST_ASSERT_EQUAL_UINT16(2, t.cursorCol());       // "e" and "x", mark is free
  TEST_ASSERT_EQUAL_UINT32('e', t.cell(0, 0));
  TEST_ASSERT_EQUAL_UINT32('x', t.cell(0, 1));      // x right after e
}

// Plain ASCII still works as before.
void test_ascii_unchanged() {
  MoshTerminal t; t.init(2, 20);
  const char* s = "hello";
  t.feed((const uint8_t*)s, strlen(s));
  TEST_ASSERT_EQUAL_STRING("hello", row(t, 0, 5).c_str());
  TEST_ASSERT_EQUAL_UINT16(5, t.cursorCol());
}

// A wide char must not be split across the right edge: it wraps first.
void test_wide_char_wraps_before_the_edge() {
  MoshTerminal t; t.init(3, 20);
  // fill 19 columns, then a wide char -> it must wrap to the next row
  std::string s(19, 'x');
  s += "\xe7\x9c\x9f";
  t.feed((const uint8_t*)s.data(), s.size());
  TEST_ASSERT_EQUAL_UINT16(1, t.cursorRow());     // wrapped to the next row
  TEST_ASSERT_EQUAL_UINT16(2, t.cursorCol());     // and occupies two cells there
  TEST_ASSERT_EQUAL_UINT32(0x771F, t.cell(1, 0));
  TEST_ASSERT_EQUAL_UINT32(0, t.cell(1, 1));      // continuation
}

void setup() {}
void loop() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_private_use_not_printed);
  RUN_TEST(test_powerline_glyph_not_printed);
  RUN_TEST(test_cjk_occupies_two_cells);
  RUN_TEST(test_combining_mark_does_not_advance);
  RUN_TEST(test_ascii_unchanged);
  RUN_TEST(test_wide_char_wraps_before_the_edge);
  return UNITY_END();
}
