// SPDX-License-Identifier: GPL-3.0-or-later
// MoshSync — the mosh state-synchronisation logic, free of any transport.
//
// This is the part of the client that actually talks the mosh protocol: it
// takes the transport instruction the server sent, decides whether the diff
// can be applied to the screen model, applies it, and produces the ack the
// client must send back.
//
// It is deliberately free of Arduino/WiFi/FreeRTOS so it can be exercised
// natively: the end-to-end test drives a REAL mosh-server over a real UDP
// socket and checks both the screen contents and the round-trip latency.
//
// The rules it implements (all of them learned the hard way, see the
// comments at each site):
//
//   * A diff is RELATIVE to a base state. It is only valid for a client
//     that is sitting on exactly that base.
//   * The server may rewind its base by one and re-send the same diff; that
//     arrives as a stale diff and must be REBASED onto a snapshot of the
//     base, not applied to the current grid.
//   * A verbatim retransmit (same new_num) must be dropped.
//   * The ack must name the last state we really APPLIED, never one we
//     received but did not apply — otherwise the server stops resending
//     what we missed and the two models diverge for good.

#ifndef MOSHE_MOSHSYNC_H
#define MOSHE_MOSHSYNC_H

#include <cstdint>
#include <cstring>
#include <string>

#include "MoshTerminal.h"
#include "internal/proto.h"

namespace mosh {

class MoshSync {
 public:
  // What the transport layer must do with an instruction.
  enum class Action {
    kApply,    // apply the diff to the screen model
    kRebase,   // apply it onto the snapshot of its base state
    kDrop,     // ignore it (duplicate or unrebasable)
  };

  struct Verdict {
    Action action = Action::kApply;
    uint64_t oldNum = 0;
    uint64_t newNum = 0;
    size_t diffLen = 0;
  };

  void reset() {
    _appliedServerNum = 0;
    _lastAppliedOldNum = 0;
    _snapOldNum = 0;
    _snapPrevNum = 0;
    _dupFrames = 0;
    _rebaseFrames = 0;
    _droppedFrames = 0;
    _term.clear();
    _term.clearSnapshot();
  }

  // Decide what to do with an incoming instruction, and act on it.
  // `inst` is the raw transport instruction (as received); `diff` is its
  // host-string payload.
  Verdict apply(const uint8_t* inst, size_t len, const std::string& diff) {
    uint64_t oldNum = 0, newNum = 0;
    proto::extract_state_nums(inst, len, &oldNum, &newNum);

    Verdict v;
    v.oldNum = oldNum;
    v.newNum = newNum;
    v.diffLen = diff.size();

    // A verbatim retransmit: the server re-sends an unacked instruction
    // unchanged (same old_num AND same new_num). Upstream's client drops
    // those by remembering which states it already holds.
    if (proto::is_duplicate_state(newNum, _appliedServerNum)) {
      v.action = Action::kDrop;
      _dupFrames++;
      return v;
    }

    // A stale diff: the server rewound its base and re-sent something whose
    // relative moves we already consumed. Applying it to the current grid
    // would shift the cursor and rewrite the text ("l" -> "ll" -> "lll").
    if (proto::is_stale_diff(oldNum, _appliedServerNum)) {
      if (_snapOldNum == oldNum && _term.hasSnapshot()) {
        // Rebase onto the base we are sitting on.
        _term.restoreSnapshot();
        _term.feed((const uint8_t*)diff.data(), diff.size());
        v.action = Action::kRebase;
        _rebaseFrames++;
      } else if (_snapPrevNum == oldNum && _term.hasPrevSnapshot()) {
        // The server rewound one step further.
        _term.restorePrevSnapshot();
        _term.feed((const uint8_t*)diff.data(), diff.size());
        v.action = Action::kRebase;
        _rebaseFrames++;
      } else {
        // No base to rebase onto. Drop it and do NOT advance the applied
        // state: the ack must keep naming the state the grid is really at,
        // so the server keeps the frame and re-sends it.
        v.action = Action::kDrop;
        _droppedFrames++;
        return v;
      }
    } else {
      // Normal forward diff. Snapshot the grid BEFORE applying: it becomes
      // the base for any later diff that arrives with this old_num.
      if (oldNum && oldNum != _snapOldNum) {
        _term.saveSnapshot();
        _snapPrevNum = _snapOldNum;
        _snapOldNum = oldNum;
      }
      _term.feed((const uint8_t*)diff.data(), diff.size());
      v.action = Action::kApply;
    }

    if (newNum) {
      _appliedServerNum = newNum;
      _lastAppliedOldNum = oldNum;
    }
    return v;
  }

  // The ack to send: the last state we really applied to the grid.
  uint64_t ack() const { return _appliedServerNum; }
  uint64_t appliedState() const { return _appliedServerNum; }
  uint32_t duplicateFrames() const { return _dupFrames; }
  uint32_t rebasedFrames() const { return _rebaseFrames; }
  uint32_t droppedFrames() const { return _droppedFrames; }
  const MoshTerminal& screen() const { return _term; }

 private:
  MoshTerminal _term;
  uint64_t _appliedServerNum = 0;
  uint64_t _lastAppliedOldNum = 0;
  uint64_t _snapOldNum = 0;
  uint64_t _snapPrevNum = 0;
  uint32_t _dupFrames = 0;
  uint32_t _rebaseFrames = 0;
  uint32_t _droppedFrames = 0;
};

}  // namespace mosh

#endif  // MOSHE_MOSHSYNC_H
