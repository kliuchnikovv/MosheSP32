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

  void clearAll();
  void scroll();
  void nl();
  void put(uint32_t c);
  void csiFinal(char f);
  void putByte(uint8_t c);
};

#endif // MOSHE_TERMINAL_H
