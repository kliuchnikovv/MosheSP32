// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32: compact terminal screen model — applies mosh's escape sequences
// (a subset of VT100/xterm) and stores decoded Unicode codepoints per cell.
// Ported from the proven reference `TermGrid` (src/mosh/m6/main.cpp), with
// two changes: cells hold uint32_t codepoints (UTF-8 decoded), and cursor
// visibility is tracked via DECTCEM (?25h/?25l).

#ifndef MOSHE_TERMINAL_H
#define MOSHE_TERMINAL_H

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <functional>

class MoshTerminal {
 public:
  static const int MAXR = 40;
  static const int MAXC = 100;

  MoshTerminal();

  void init(uint16_t rows, uint16_t cols);
  void feed(const uint8_t* p, size_t n);

  uint16_t rows() const { return R_; }
  uint16_t cols() const { return C_; }
  uint32_t cell(uint16_t r, uint16_t c) const;
  // Per-cell "dim" (grey) attribute, tracked from SGR so the local full-repaint
  // reconstruction can re-emit it (deck renders dim cells as a dither).
  bool cellDim(uint16_t r, uint16_t c) const;

  uint16_t cursorRow() const { return (uint16_t)cr_; }
  uint16_t cursorCol() const { return (uint16_t)cc_; }
  bool cursorVisible() const { return cursorVisible_; }

  // Monotonic count of BEL (0x07) bytes seen in ground state. Under incremental
  // ack the server's diff carries a BEL only on a genuine new bell, so a rise
  // in this count is an edge-correct "ring now" signal. OSC-string terminators
  // (ESC ] ... 0x07) are consumed in OSC state and NOT counted.
  uint32_t bellCount() const { return bell_count_; }

  void clear();

  // Fires just before scroll() discards the top row from the internal grid,
  // handing the caller the row about to disappear (cells + per-cell dim +
  // width). Lets a consumer (e.g. deck's app-ssh) capture scrollback history
  // that would otherwise be lost — mosh's on-wire protocol carries the target
  // screen state, not a scroll stream, so this is the only point where the
  // outgoing row content is still available. Set to nullptr / empty to disable.
  void onRowShift(std::function<void(const uint32_t*, const bool*, uint16_t)> cb) {
    _onRowShift = std::move(cb);
  }

  // Also fire onRowShift for every non-blank row of the current grid just
  // BEFORE a full-screen clear (\x1b[2J / \x1b[3J). Mosh often emits a diff
  // as "clear + repaint" for large changes (fast scroll bursts like `seq 1000`
  // or `cat big-file`), which loses the scroll semantics; enabling this
  // preserves the pre-clear content in the caller's scrollback. Off by
  // default because it can duplicate rows when the repaint reproduces the
  // same content (e.g. some full-frame prompt redraws).
  void setPreserveOnClear(bool on) { _preserveOnClear = on; }

  // Scrolls the internal grid did since last takeScrollCount(). Read-and-reset —
  // MoshClient uses this in MOSH_SCROLL_REPAINT mode to prepend the same number
  // of "\n" bytes to the emitted frame so a downstream emulator scrolls its own
  // grid identically and its scrollback hook (if any) fires the right number of
  // times. Naturally-clamped to what actually happened in this internal grid.
  uint32_t takeScrollCount() { uint32_t n = _scrollsSinceRead; _scrollsSinceRead = 0; return n; }

  // --- state snapshots (mosh diff base) ----------------------------------
  //
  // mosh's diffs are computed against a base state and are RELATIVE within a
  // row (CR / BS / CUF), so they only apply to a client sitting on exactly
  // that base. The server may rewind its base and re-send a diff whose base
  // is older than our current state (seen on the deck as old=4 new=6 right
  // after old=4 new=5). Applying such a diff to the current grid shifts the
  // cursor and rewrites text, duplicating the typed characters.
  //
  // Upstream mosh keeps a history of states and applies each diff to its
  // exact reference state. We keep a small ring of snapshots instead.
  //
  // Two deep is enough: the server's base either stays where it is, or it
  // rewinds by one -- its attempt_prospective_resend_optimization picks
  // sent_states.front(), the oldest unacked state, which is one step behind
  // our ack. The deck trace showed exactly that pattern:
  //
  //     old=60 new=61  APPLY     <- normal
  //     old=60 new=62  REBASE    <- base rewound by one
  //     old=61 new=63  APPLY
  //     old=61 new=64  REBASE    <- rewound by one again
  //
  // so a diff arrives with old_num == applied (normal) or old_num ==
  // applied - 1 (rewound). Both are rebasable with a two-deep ring.
  //
  // saveSnapshot() pushes the current grid into the ring; restoreSnapshot()
  // puts a chosen entry back.
  void saveSnapshot() {
    // Shift the ring: the older entry falls off.
    memcpy(_snapCellsB, _snapCellsA, sizeof(_snapCellsA));
    memcpy(_snapDimB, _snapDimA, sizeof(_snapDimA));
    _snapCrB = _snapCrA; _snapCcB = _snapCcA;
    _snapCursorVisibleB = _snapCursorVisibleA;
    _snapHasB = _snapHasA;
    // The new entry is the current grid.
    memcpy(_snapCellsA, cell_, sizeof(_snapCellsA));
    memcpy(_snapDimA, dim_, sizeof(_snapDimA));
    _snapCrA = cr_; _snapCcA = cc_;
    _snapCursorVisibleA = cursorVisible_;
    _snapHasA = true;
  }
  // Restore the newest snapshot (the base we are sitting on).
  bool hasSnapshot() const { return _snapHasA; }
  // Restore the previous one (the base the server may have rewound to).
  bool hasPrevSnapshot() const { return _snapHasB; }
  void clearSnapshot() { _snapHasA = false; _snapHasB = false; }
  void restoreSnapshot() {
    if (!_snapHasA) return;
    memcpy(cell_, _snapCellsA, sizeof(_snapCellsA));
    memcpy(dim_, _snapDimA, sizeof(_snapDimA));
    cr_ = _snapCrA; cc_ = _snapCcA;
    cursorVisible_ = _snapCursorVisibleA;
  }
  void restorePrevSnapshot() {
    if (!_snapHasB) return;
    memcpy(cell_, _snapCellsB, sizeof(_snapCellsB));
    memcpy(dim_, _snapDimB, sizeof(_snapDimB));
    cr_ = _snapCrB; cc_ = _snapCcB;
    cursorVisible_ = _snapCursorVisibleB;
  }

 private:
  enum State { NORM, ESC, CSI, OSC, SCS };

  uint32_t cell_[MAXR][MAXC];
  bool dim_[MAXR][MAXC];        // per-cell grey attribute (parallel to cell_)
  int R_ = 24, C_ = 80;
  int cr_ = 0, cc_ = 0;
  State st_ = NORM;
  int par_[8]; int np_ = 0; bool priv_ = false;
  bool cursorVisible_ = true;
  bool dim_pen_ = false;        // current SGR dim state applied to new cells
  uint32_t bell_count_ = 0;

  // UTF-8 decode state
  uint32_t u8cp_ = 0; int u8need_ = 0; int u8have_ = 0;

  // Scroll region (DECSTBM). Rows are 0-indexed; sr_bot_ is inclusive.
  // Initialised to full screen in init(); CSI r updates them.
  int sr_top_ = 0, sr_bot_ = MAXR - 1;

  // Saved cursor (SCP/RCP, ?1049)
  int sc_r_ = 0, sc_c_ = 0;

  std::function<void(const uint32_t*, const bool*, uint16_t)> _onRowShift;
  bool     _preserveOnClear = false;
  uint32_t _scrollsSinceRead = 0;

  // Ring of two grid snapshots: the base we are sitting on (A) and the one
  // before it (B), which is where the server's base can rewind to.
  uint32_t _snapCellsA[MAXR][MAXC];
  bool     _snapDimA[MAXR][MAXC];
  int      _snapCrA = 0, _snapCcA = 0;
  bool     _snapCursorVisibleA = true;
  bool     _snapHasA = false;
  uint32_t _snapCellsB[MAXR][MAXC];
  bool     _snapDimB[MAXR][MAXC];
  int      _snapCrB = 0, _snapCcB = 0;
  bool     _snapCursorVisibleB = true;
  bool     _snapHasB = false;

  void clearAll();
  void scroll();
  void nl();
  void put(uint32_t c);
  void csiFinal(char f);
  void putByte(uint8_t c);
};

#endif // MOSHE_TERMINAL_H
