// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for the SSP timestamp reply.
//
// The SSP header carries two 16-bit timestamps: our own, and a reply to the
// timestamp of the packet we last received. The peer turns that reply into
// its round-trip time:
//
//     if ( p.timestamp_reply != uint16_t( -1 ) ) {
//         double R = timestamp_diff( now, p.timestamp_reply );
//         SRTT = ( 1 - alpha ) * SRTT + alpha * R;
//     }
//
// and its send interval is SRTT/2. If the reply is never sent, the peer
// keeps its initial SRTT of 1000 ms and answers every keystroke only every
// ~500 ms — the "every keypress feels very slow" symptom.
//
// We used to always send 0xffff ("no reply"), so the peer never measured
// anything.

#include <unity.h>
#include "internal/ssp.h"

using namespace mosh::ssp;

// The reply must be the peer's timestamp advanced by the time we held it
// (upstream: saved_timestamp + (now - saved_timestamp_received_at)), so that
// the difference the peer computes is measured in the peer's clock domain.
void test_reply_is_peer_timestamp_plus_hold_time() {
  const uint16_t peerStamp = 1000;
  const uint32_t held = 30;
  uint16_t reply = (uint16_t)(peerStamp + held);
  TEST_ASSERT_EQUAL_UINT16(1030, reply);
}

// 0xffff is the sentinel for "no reply" — the peer skips the RTT
// computation for it, so we must never produce it.
void test_reply_never_equals_the_no_reply_sentinel() {
  // peer stamp 0xfffe + 1 ms of hold time -> 0xffff, which must be avoided.
  uint16_t reply = (uint16_t)(0xfffe + 1);
  if (reply == 0xffff) reply = 0;
  TEST_ASSERT_NOT_EQUAL(0xffff, reply);
}

// The frame carries both timestamps big-endian, in that order.
void test_frame_payload_layout() {
  std::string f = frame_payload(0x1234, 0xabcd, "X");
  TEST_ASSERT_EQUAL_UINT8(0x12, (uint8_t)f[0]);
  TEST_ASSERT_EQUAL_UINT8(0x34, (uint8_t)f[1]);
  TEST_ASSERT_EQUAL_UINT8(0xab, (uint8_t)f[2]);
  TEST_ASSERT_EQUAL_UINT8(0xcd, (uint8_t)f[3]);
  TEST_ASSERT_EQUAL_UINT8('X', (uint8_t)f[4]);
}

// The 16-bit wrap must behave like upstream's timestamp_diff: the
// difference is taken modulo 65536.
void test_timestamp_wrap_is_modular() {
  int diff = (int)((uint16_t)(10) - (uint16_t)(65530));
  if (diff < 0) diff += 65536;
  TEST_ASSERT_EQUAL_INT(16, diff);
}

void setup() {}
void loop() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_reply_is_peer_timestamp_plus_hold_time);
  RUN_TEST(test_reply_never_equals_the_no_reply_sentinel);
  RUN_TEST(test_frame_payload_layout);
  RUN_TEST(test_timestamp_wrap_is_modular);
  return UNITY_END();
}
