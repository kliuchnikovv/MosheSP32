// SPDX-License-Identifier: GPL-3.0-or-later
#include "MoshTerminal.h"

#include <cstring>

MoshTerminal::MoshTerminal() { clear(); }

void MoshTerminal::init(uint16_t rows, uint16_t cols) {
  R_ = rows > MAXR ? MAXR : rows;
  C_ = cols > MAXC ? MAXC : cols;
  clear();
}

void MoshTerminal::clear() { clearAll(); }

void MoshTerminal::clearAll() {
  for (int r = 0; r < MAXR; r++) for (int c = 0; c < MAXC; c++) cell_[r][c] = ' ';
  cr_ = cc_ = 0;
}

void MoshTerminal::scroll() {
  for (int r = 0; r + 1 < R_; r++)
    for (int c = 0; c < C_; c++) cell_[r][c] = cell_[r + 1][c];
  for (int c = 0; c < C_; c++) cell_[R_ - 1][c] = ' ';
}

void MoshTerminal::nl() {
  cc_ = 0;
  if (++cr_ >= R_) { scroll(); cr_ = R_ - 1; }
}

void MoshTerminal::put(uint32_t c) {
  if (cc_ >= C_) nl();
  if (cr_ >= 0 && cr_ < R_ && cc_ >= 0 && cc_ < C_) cell_[cr_][cc_] = c;
  cc_++;
}

void MoshTerminal::csiFinal(char f) {
  int p0 = np_ > 0 ? par_[0] : 0;
  int p1 = np_ > 1 ? par_[1] : 0;
  switch (f) {
    case 'H': case 'f': cr_ = (p0 ? p0 : 1) - 1; cc_ = (p1 ? p1 : 1) - 1; break;
    case 'A': cr_ -= (p0 ? p0 : 1); break;
    case 'B': cr_ += (p0 ? p0 : 1); break;
    case 'C': cc_ += (p0 ? p0 : 1); break;
    case 'D': cc_ -= (p0 ? p0 : 1); break;
    case 'G': cc_ = (p0 ? p0 : 1) - 1; break;
    case 'd': cr_ = (p0 ? p0 : 1) - 1; break;
    case 'J':
      if (p0 == 2 || p0 == 3) clearAll();
      else if (p0 == 0) {
        for (int c = cc_; c < C_; c++) cell_[cr_][c] = ' ';
        for (int r = cr_ + 1; r < R_; r++) for (int c = 0; c < C_; c++) cell_[r][c] = ' ';
      }
      break;
    case 'K':
      if (p0 == 0) { for (int c = cc_; c < C_; c++) cell_[cr_][c] = ' '; }
      else if (p0 == 1) { for (int c = 0; c <= cc_ && c < C_; c++) cell_[cr_][c] = ' '; }
      else { for (int c = 0; c < C_; c++) cell_[cr_][c] = ' '; }
      break;
    case 'h': if (priv_ && p0 == 25) cursorVisible_ = true; break;
    case 'l': if (priv_ && p0 == 25) cursorVisible_ = false; break;
    default: break;
  }
  if (cr_ < 0) cr_ = 0;
  if (cr_ >= R_) cr_ = R_ - 1;
  if (cc_ < 0) cc_ = 0;
  if (cc_ > C_) cc_ = C_;
}

void MoshTerminal::putByte(uint8_t c) {
  // UTF-8 decode: accumulate continuation bytes into a codepoint.
  if ((c & 0x80) == 0x00) {
    put((uint32_t)c);
  } else if ((c & 0xe0) == 0xc0) {
    u8cp_ = c & 0x1f; u8need_ = 1; u8have_ = 0;
  } else if ((c & 0xf0) == 0xe0) {
    u8cp_ = c & 0x0f; u8need_ = 2; u8have_ = 0;
  } else if ((c & 0xf8) == 0xf0) {
    u8cp_ = c & 0x07; u8need_ = 3; u8have_ = 0;
  } else if ((c & 0xc0) == 0x80) {
    if (u8need_ > 0) {
      u8cp_ = (u8cp_ << 6) | (c & 0x3f);
      u8have_++;
      if (u8have_ >= u8need_) { put(u8cp_); u8need_ = 0; u8have_ = 0; }
    } else {
      // stray continuation byte with no lead byte
      put(0xFFFD);
    }
  } else {
    // invalid lead byte
    put(0xFFFD);
  }
}

void MoshTerminal::feed(const uint8_t* p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    uint8_t c = p[i];
    switch (st_) {
      case NORM:
        if (c == 0x1b) { st_ = ESC; }
        else if (c == '\r') { cc_ = 0; }
        else if (c == '\n') { nl(); }
        else if (c == '\b') { if (cc_ > 0) cc_--; }
        else if (c == '\t') { cc_ = (cc_ + 8) & ~7; if (cc_ >= C_) cc_ = C_ - 1; }
        else if (c >= 32) { putByte(c); }
        break;
      case ESC:
        if (c == '[') { st_ = CSI; np_ = 0; par_[0] = 0; priv_ = false; }
        else st_ = NORM;
        break;
      case CSI:
        if (c == '?' || c == '>' || c == '=') { priv_ = true; }
        else if (c >= '0' && c <= '9') { par_[np_] = par_[np_] * 10 + (c - '0'); }
        else if (c == ';') { if (np_ < 7) { np_++; par_[np_] = 0; } }
        else { np_++; csiFinal((char)c); st_ = NORM; }
        break;
    }
  }
}

uint32_t MoshTerminal::cell(uint16_t r, uint16_t c) const {
  if (r >= (uint16_t)R_ || c >= (uint16_t)C_) return ' ';
  return cell_[r][c];
}
