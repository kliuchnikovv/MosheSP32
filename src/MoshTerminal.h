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

  uint16_t cursorRow() const { return (uint16_t)cr_; }
  uint16_t cursorCol() const { return (uint16_t)cc_; }
  bool cursorVisible() const { return cursorVisible_; }

  void clear();

 private:
  enum State { NORM, ESC, CSI };

  uint32_t cell_[MAXR][MAXC];
  int R_ = 24, C_ = 80;
  int cr_ = 0, cc_ = 0;
  State st_ = NORM;
  int par_[8]; int np_ = 0; bool priv_ = false;
  bool cursorVisible_ = true;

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
