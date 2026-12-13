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

// --- regression: mosh's diffs are RELATIVE within a row -------------------
// mosh's Display::append_move emits a backspace run ("\b\b") when the cursor
// has to step back a few columns within the same row. Applying such a diff
// twice therefore shifts the cursor left and rewrites the same text, which
// is what duplicated the typed character on the deck.
//
// This test pins the terminal's behaviour so the duplicate-guard in
// MoshClient (which drops a retransmitted diff) is the only thing standing
// between the grid and "llllls".
void test_relative_backspace_diff() {
  MoshTerminal t; t.init(2, 20);
  const char* e = "\x1b[1;5Hl";        // cursor to col 5, write "l"
  t.feed((const uint8_t*)e, strlen(e));
  TEST_ASSERT_EQUAL_STRING("    l", row(t, 0).c_str());

  // The next server state rewrites the cell: backspace one column, then
  // write "ls" (this is the shape of mosh's diff for a re-render).
  const char* d = "\bls";
  t.feed((const uint8_t*)d, strlen(d));
  TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());
}

// Applying the SAME relative diff twice is what corrupted the grid: the
// second application steps the cursor one column further left and writes the
// text again, so the character is duplicated ("l" -> "ll"). This is the
// "llllls" the deck showed. MoshClient's duplicate guard (dropping a
// retransmitted diff) is what prevents it.
void test_double_apply_relative_diff_corrupts() {
  MoshTerminal t; t.init(2, 20);
  const char* e = "\x1b[1;5Hl";
  t.feed((const uint8_t*)e, strlen(e));
  const char* d = "\bls";
  t.feed((const uint8_t*)d, strlen(d));
  TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());
  t.feed((const uint8_t*)d, strlen(d));   // retransmit applied twice
  TEST_ASSERT_EQUAL_STRING("    lls", row(t, 0).c_str());  // <- the "llllls" bug
}

// --- snapshot / rebase ----------------------------------------------------
// The real deck sequence was:
//     old=4 new=5  -> diff applied,  row reads "ls x"
//     old=4 new=6  -> the SAME diff,   row reads "lls x"
// The second diff's base (4) is older than our current state (5), so it must
// be rebased onto the snapshot taken before the 4->5 diff. Restoring the
// snapshot and re-applying yields the same correct row, not a duplicated one.
void test_snapshot_rebase_avoids_duplication() {
  MoshTerminal t; t.init(2, 20);
  const char* e = "\x1b[1;5Hl";
  t.feed((const uint8_t*)e, strlen(e));

  // Snapshot the grid at the base state (this is state "4").
  t.saveSnapshot();
  TEST_ASSERT_TRUE(t.hasSnapshot());

  // Apply the 4 -> 5 diff.
  const char* d = "\bls";
  t.feed((const uint8_t*)d, strlen(d));
  TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());

  // The server rewinds its base and re-sends the same diff as 4 -> 6.
  // Rebase it: restore the snapshot, then apply.
  t.restoreSnapshot();
  t.feed((const uint8_t*)d, strlen(d));
  TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());  // no duplication
}

void test_restore_snapshot_resets_cursor() {
  MoshTerminal t; t.init(2, 20);
  const char* e = "\x1b[1;5Hl";
  t.feed((const uint8_t*)e, strlen(e));
  TEST_ASSERT_EQUAL_UINT16(5, t.cursorCol());
  t.saveSnapshot();
  const char* d = "\bls";
  t.feed((const uint8_t*)d, strlen(d));
  TEST_ASSERT_EQUAL_UINT16(6, t.cursorCol());
  t.restoreSnapshot();
  TEST_ASSERT_EQUAL_UINT16(5, t.cursorCol());   // cursor back to the base
  TEST_ASSERT_EQUAL_STRING("    l", row(t, 0).c_str());
}

// The snapshot must survive a rebase: the server re-sends the SAME diff
// (same old_num) until it hears our ack, so a one-shot snapshot made the
// second copy unfindable — it was dropped, the server sent it again, and
// the grid never caught up. Rebasing twice onto the same snapshot must give
// the same result both times.
void test_snapshot_survives_repeated_rebase() {
  MoshTerminal t; t.init(2, 20);
  const char* e = "\x1b[1;5Hl";
  t.feed((const uint8_t*)e, strlen(e));
  t.saveSnapshot();                       // base state
  const char* d = "\bls";

  for (int i = 0; i < 3; i++) {
    t.restoreSnapshot();
    t.feed((const uint8_t*)d, strlen(d));
    TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());
  }
}

// The ring is two deep: the server rewinds its diff base by ONE when it
// re-sends, so a diff can arrive with old_num == applied-1 as well. The
// previous snapshot must be reachable for that.
//
// The sequence mirrors the deck trace:
//   state 60 -> 61 : diff D1, base 60  (snapshot A = state 60)
//   state 61 -> 62 : diff D2, base 60  (server rewound -> rebase onto A)
//   state 62 -> 63 : diff D3, base 61  (base advanced -> snapshot B = state 61)
void test_snapshot_ring_is_two_deep() {
  MoshTerminal t; t.init(2, 20);
  const char* e = "\x1b[1;5Hl";
  t.feed((const uint8_t*)e, strlen(e));
  t.saveSnapshot();                       // A = state 60: "l"

  const char* d1 = "\bls";                // 60 -> 61
  t.feed((const uint8_t*)d1, strlen(d1));
  TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());

  // The server rewound: the same diff arrives with base 60 again.
  t.restoreSnapshot();                    // back to state 60: "l"
  TEST_ASSERT_EQUAL_STRING("    l", row(t, 0).c_str());
  t.feed((const uint8_t*)d1, strlen(d1)); // reapply -> state 61 again
  TEST_ASSERT_EQUAL_STRING("    ls", row(t, 0).c_str());

  // The base advanced: a new snapshot is taken, the old one becomes B.
  t.saveSnapshot();                       // A = state 61, B = state 60
  TEST_ASSERT_TRUE(t.hasSnapshot());
  TEST_ASSERT_TRUE(t.hasPrevSnapshot());
  t.restorePrevSnapshot();                // back to state 60
  TEST_ASSERT_EQUAL_STRING("    l", row(t, 0).c_str());
}

void setup() {}
void loop() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_text_and_cup);
  RUN_TEST(test_utf8_codepoint);
  RUN_TEST(test_relative_backspace_diff);
  RUN_TEST(test_double_apply_relative_diff_corrupts);
  RUN_TEST(test_snapshot_rebase_avoids_duplication);
  RUN_TEST(test_restore_snapshot_resets_cursor);
  RUN_TEST(test_snapshot_survives_repeated_rebase);
  RUN_TEST(test_snapshot_ring_is_two_deep);
  return UNITY_END();
}
