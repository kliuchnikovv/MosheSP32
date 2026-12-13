// SPDX-License-Identifier: GPL-3.0-or-later
// Regression tests for the mosh state-acknowledgement semantics.
//
// The server keeps a queue of the states it sent and drops those below our
// ack_num (TransportSender::process_acknowledgment_through). It then computes
// the next diff against the OLDEST state still in that queue
// (update_assumed_receiver_state).
//
// So the ack must name the last state the client REALLY applied to its
// screen. Acknowledging a state that was received but dropped (a stale diff
// that could not be rebased) tells the server "I have this state", so it
// stops sending what we missed — the grids then diverge for good and stale
// text stays on the screen.
//
// These tests pin the decision rules that implement that.

#include <unity.h>
#include "internal/proto.h"

using namespace mosh::proto;

// The state the grid is really at.
static const uint64_t kApplied = 13;

// A diff whose base is older than our state: the server rewound and re-sent
// something we already consumed. Must be treated as stale.
void test_stale_when_base_older_than_applied() {
  TEST_ASSERT_TRUE(is_stale_diff(12, kApplied));
  TEST_ASSERT_TRUE(is_stale_diff(0 + 1, kApplied));
}

// A diff whose base is exactly our state: the normal case, apply it.
void test_not_stale_when_base_equals_applied() {
  TEST_ASSERT_FALSE(is_stale_diff(kApplied, kApplied));
}

// A diff whose base is ahead of our state: can that happen? The server only
// diffs against states we acknowledged, so no. Treat as not stale so we do
// not drop a genuine update.
void test_not_stale_when_base_ahead() {
  TEST_ASSERT_FALSE(is_stale_diff(kApplied + 1, kApplied));
}

// The state-number extraction must give us old_num and new_num, because the
// stale check is driven by old_num (the diff's base), NOT by new_num.
void test_state_nums_drive_the_stale_check() {
  std::string s;
  s.push_back(0x10); put_varint(s, 12);   // field2 old_num
  s.push_back(0x18); put_varint(s, 15);   // field3 new_num
  uint64_t o = 0, n = 0;
  extract_state_nums((const uint8_t*)s.data(), s.size(), &o, &n);
  TEST_ASSERT_EQUAL_UINT64(12, o);
  TEST_ASSERT_EQUAL_UINT64(15, n);
  // old_num 12 < applied 13 -> stale, even though new_num 15 > applied.
  TEST_ASSERT_TRUE(is_stale_diff(o, kApplied));
}

void setup() {}
void loop() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_stale_when_base_older_than_applied);
  RUN_TEST(test_not_stale_when_base_equals_applied);
  RUN_TEST(test_not_stale_when_base_ahead);
  RUN_TEST(test_state_nums_drive_the_stale_check);
  return UNITY_END();
}
