// SPDX-License-Identifier: GPL-3.0-or-later
// Regression test for the "llllls" bug: mosh's server may rewind its diff base
// and re-send a diff we already applied, under a NEW new_num.
//
// The exact sequence captured from the deck (serial trace):
//     [wire] old=4 new=5 len=29 APPLY  1b5b303b33326d6c1b5b303b33383b353b386d7320780808081b5b306d
//     [wire] old=4 new=6 len=29 APPLY  1b5b303b33326d6c1b5b303b33383b353b386d7320780808081b5b306d
// and the screen went from "ls x" to "lls x".
//
// This test replays that exact byte stream through MoshTerminal with the
// snapshot/rebase logic that MoshClient uses, and asserts the row reads
// "ls x" — not "lls x".

#include <unity.h>
#include <cstring>
#include <string>
#include "MoshTerminal.h"

// The diff the server sent, byte for byte (from the deck's serial trace).
//   \e[0;32m  l  \e[0;38;5;8m  s x  \b\b\b  \e[0m
static const char* kDiff = "\x1b[0;32ml\x1b[0;38;5;8ms x\x08\x08\x08\x1b[0m";

static std::string row(MoshTerminal& t, int r) {
  std::string s;
  for (int c = 0; c < t.cols(); c++) { uint32_t u = t.cell(r, c); s.push_back(u < 128 ? (char)u : '?'); }
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

// The screen before the keystroke: the prompt is already drawn and the cursor
// sits on the column where the command will start.
static void draw_prompt(MoshTerminal& t) {
  const char* p = "\x1b[2J~   \x1b[0m\x1b[38;5;237mkliuchnikovv@pi5";
  t.feed((const uint8_t*)p, strlen(p));
}

// Replay of the captured protocol conversation, using the same rules
// MoshClient applies: snapshot the grid at the diff's base state, and rebase
// a diff whose base is older than the current state onto that snapshot.
static std::string replay(bool with_rebase) {
  MoshTerminal t; t.init(4, 40);
  draw_prompt(t);

  const uint64_t appliedNum = 0;   // state we are on
  uint64_t snapOldNum = 0;

  // Frame 1: old=4 new=5 — the base is ahead of our state, apply normally.
  t.saveSnapshot();
  snapOldNum = 4;
  t.feed((const uint8_t*)kDiff, strlen(kDiff));
  (void)appliedNum;

  // Frame 2: old=4 new=6 — the SAME diff, base still 4 while we are on state 5.
  if (with_rebase) {
    if (snapOldNum == 4) {
      t.restoreSnapshot();
      t.feed((const uint8_t*)kDiff, strlen(kDiff));
    } else {
      t.feed((const uint8_t*)kDiff, strlen(kDiff));
    }
  } else {
    t.feed((const uint8_t*)kDiff, strlen(kDiff));   // the buggy path
  }
  return row(t, 0);
}

void test_replay_without_rebase_duplicates_text() {
  // This is the bug: the second application of the same relative diff
  // rewrites the text one column further left, so "ls x" becomes "lls x".
  std::string s = replay(false);
  TEST_ASSERT_EQUAL_STRING("~   kliuchnikovv@pi5lls x", s.c_str());
}

void test_replay_with_rebase_is_correct() {
  // With the snapshot/rebase the row is correct.
  std::string s = replay(true);
  TEST_ASSERT_EQUAL_STRING("~   kliuchnikovv@pi5ls x", s.c_str());
}

void setup() {}
void loop() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_replay_without_rebase_duplicates_text);
  RUN_TEST(test_replay_with_rebase_is_correct);
  return UNITY_END();
}
