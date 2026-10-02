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
  for (int r = 0; r < MAXR; r++)
    for (int c = 0; c < MAXC; c++) { cell_[r][c] = ' '; dim_[r][c] = false; }
  cr_ = cc_ = 0;
}

void MoshTerminal::scroll() {
  _scrollsSinceRead++;
  // Hand the row about to be discarded to the consumer (scrollback capture).
  // Runs BEFORE the shift so cell_[0] still holds the outgoing content.
  if (_onRowShift) _onRowShift(cell_[0], dim_[0], (uint16_t)C_);
  for (int r = 0; r + 1 < R_; r++)
    for (int c = 0; c < C_; c++) { cell_[r][c] = cell_[r + 1][c]; dim_[r][c] = dim_[r + 1][c]; }
  for (int c = 0; c < C_; c++) { cell_[R_ - 1][c] = ' '; dim_[R_ - 1][c] = false; }
}

void MoshTerminal::nl() {
  cc_ = 0;
  if (++cr_ >= R_) { scroll(); cr_ = R_ - 1; }
}

void MoshTerminal::put(uint32_t c) {
  if (cc_ >= C_) nl();
  if (cr_ >= 0 && cr_ < R_ && cc_ >= 0 && cc_ < C_) { cell_[cr_][cc_] = c; dim_[cr_][cc_] = dim_pen_; }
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
      if (p0 == 2 || p0 == 3) {
        // Full-screen clear: mosh often uses this instead of \n scrolls to
        // repaint after a fast burst (seq 1000, cat big-file, …), which loses
        // the scroll semantics. If setPreserveOnClear(true), hand every
        // non-blank row to the scrollback consumer BEFORE the clear so the
        // history isn't destroyed. Opt-in because it can duplicate rows when
        // the repaint reproduces the same content.
        if (_preserveOnClear && _onRowShift) {
          for (int r = 0; r < R_; r++) {
            bool blank = true;
            for (int c = 0; c < C_; c++) {
              if (cell_[r][c] && cell_[r][c] != (uint32_t)' ') { blank = false; break; }
            }
            if (!blank) _onRowShift(cell_[r], dim_[r], (uint16_t)C_);
          }
        }
        clearAll();
      }
      else if (p0 == 0) {
        for (int c = cc_; c < C_; c++) { cell_[cr_][c] = ' '; dim_[cr_][c] = false; }
        for (int r = cr_ + 1; r < R_; r++) for (int c = 0; c < C_; c++) { cell_[r][c] = ' '; dim_[r][c] = false; }
      }
      break;
    case 'K':
      if (p0 == 0) { for (int c = cc_; c < C_; c++) { cell_[cr_][c] = ' '; dim_[cr_][c] = false; } }
      else if (p0 == 1) { for (int c = 0; c <= cc_ && c < C_; c++) { cell_[cr_][c] = ' '; dim_[cr_][c] = false; } }
      else { for (int c = 0; c < C_; c++) { cell_[cr_][c] = ' '; dim_[cr_][c] = false; } }
      break;
    case 'm': {
      // B/W: track only "dim" (grey), mirroring the deck's term_feed SGR logic
      // so the grey attribute survives the local repaint reconstruction.
      if (np_ == 0) { dim_pen_ = false; break; }
      for (int i = 0; i < np_; i++) {
        int p = par_[i];
        if      (p == 0 || p == 22 || p == 39) dim_pen_ = false;
        else if (p == 2 || p == 90)            dim_pen_ = true;
        else if (p == 38 && i + 2 < np_ && par_[i + 1] == 5) {
          int idx = par_[i + 2];
          dim_pen_ = (idx == 8) || (idx >= 234 && idx <= 250);
          i += 2;
        }
        else if (p == 38 && i + 4 < np_ && par_[i + 1] == 2) {
          int luma = (par_[i + 2] * 77 + par_[i + 3] * 150 + par_[i + 4] * 29) >> 8;
          dim_pen_ = (luma >= 64 && luma <= 176);
          i += 4;
        }
        else if (p == 38) dim_pen_ = true;
      }
      break;
    }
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
        else if (c == 0x07) { bell_count_++; }   // ground-state BEL = real bell
        else if (c >= 32) { putByte(c); }
        break;
      case ESC:
        if (c == '[') { st_ = CSI; np_ = 0; par_[0] = 0; priv_ = false; }
        else if (c == ']') { st_ = OSC; }                         // OSC string (e.g. window title)
        else if (c == '(' || c == ')' || c == '*' || c == '+') { st_ = SCS; }  // charset select: 1 byte follows
        else st_ = NORM;                                          // incl. ST '\\' after OSC->ESC
        break;
      case OSC:
        // Swallow the OSC string until BEL or ST (ESC '\'). The terminating BEL
        // is NOT a bell — do not count it. ESC hands off to the ESC state, where
        // the following '\' (ST) falls through to NORM.
        if (c == 0x07) { st_ = NORM; }
        else if (c == 0x1b) { st_ = ESC; }
        break;
      case SCS:
        st_ = NORM;                                               // consume the charset id byte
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

bool MoshTerminal::cellDim(uint16_t r, uint16_t c) const {
  if (r >= (uint16_t)R_ || c >= (uint16_t)C_) return false;
  return dim_[r][c];
}
