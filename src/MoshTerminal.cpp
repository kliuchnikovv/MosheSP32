// SPDX-License-Identifier: GPL-3.0-or-later
#include "MoshTerminal.h"

#include <cstring>

MoshTerminal::MoshTerminal() { clear(); }

void MoshTerminal::init(uint16_t rows, uint16_t cols) {
  R_ = rows > MAXR ? MAXR : rows;
  C_ = cols > MAXC ? MAXC : cols;
  sr_top_ = 0; sr_bot_ = R_ - 1;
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
  int top = sr_top_;
  int bot = (sr_bot_ < R_) ? sr_bot_ : R_ - 1;
  if (_onRowShift) _onRowShift(cell_[top], dim_[top], (uint16_t)C_);
  for (int r = top; r < bot; r++)
    for (int c = 0; c < C_; c++) { cell_[r][c] = cell_[r + 1][c]; dim_[r][c] = dim_[r + 1][c]; }
  for (int c = 0; c < C_; c++) { cell_[bot][c] = ' '; dim_[bot][c] = false; }
}

void MoshTerminal::nl() {
  cc_ = 0;
  int bot = (sr_bot_ < R_) ? sr_bot_ : R_ - 1;
  if (cr_ == bot) {
    scroll();           // at bottom of scroll region: scroll, cursor stays
  } else {
    if (++cr_ >= R_) cr_ = R_ - 1;
  }
}

// Character width, mirroring mosh's Terminal::print (src/terminal/terminal.cc):
//
//     const int chwidth = ch == L'\0' ? -1
//                        : ( Cell::isprint_iso8859_1( ch ) ? 1 : wcwidth( ch ) );
//
// mosh then handles the three cases:
//   width 1  -> one cell
//   width 2  -> the cell PLUS the next one is erased (a wide char covers two)
//   width 0  -> a combining mark, appended to the previous cell
//   width -1 -> NOT PRINTED AT ALL (the cursor does not move)
//
// The width -1 case matters a lot: it is what every Private Use Area codepoint
// gets (Nerd Font icons live at U+E000..U+F8FF and U+F0000..U+FFFFD). glibc's
// wcwidth() returns -1 for those, so mosh's server DROPS them — the grid it
// renders has no cell for them at all.
//
// We used to print them anyway, which put a glyph in the grid that the
// server's model does not have. Every later diff is computed against the
// server's model, so the columns after such a glyph were off by one and the
// rest of the line appeared to slide sideways.
//
// So: match mosh exactly. Unprintable (width -1) characters are skipped
// without moving the cursor, and wide characters occupy two cells.
static int mosh_char_width(uint32_t cp) {
  // ASCII / Latin-1 printable -> narrow. mosh's Cell::isprint_iso8859_1.
  if (cp >= 0x20 && cp < 0x7F) return 1;
  if (cp >= 0xA0 && cp <= 0xFF) return 1;
  // Combining marks and zero-width characters -> width 0.
  if (cp == 0) return -1;
  // Private Use Area: glibc's wcwidth() returns -1 for the whole range, and
  // mosh therefore never prints them. Nerd Font icons live here (U+E000..
  // U+F8FF) and in the supplementary planes (U+F0000..U+FFFFD).
  if ((cp >= 0xE000 && cp <= 0xF8FF) ||
      (cp >= 0xF0000 && cp <= 0xFFFFD) ||
      (cp >= 0x100000 && cp <= 0x10FFFD)) {
    return -1;
  }
  // The emoji planes are Private Use in the Unicode sense for the font's
  // purposes and glibc's wcwidth() returns -1 for the unassigned ones. mosh
  // drops those, so we must too — otherwise a glyph lands in our grid that
  // the server's model does not have and every later column drifts.
  if (cp >= 0x1F000 && cp <= 0x1FBFF) return -1;   // pictographs, symbols
  if (cp >= 0x1FC00 && cp <= 0x1FFFD) return -1;   // remaining supplementary
  // A handful of ranges that are narrow but outside Latin-1.
  if ((cp >= 0x2000 && cp <= 0x200F) ||   // general punctuation (spaces etc.)
      (cp >= 0x2010 && cp <= 0x2027) ||
      (cp >= 0x2030 && cp <= 0x205E) ||
      (cp >= 0x2190 && cp <= 0x2BFF) ||   // arrows, symbols, dingbats
      (cp >= 0x2500 && cp <= 0x27BF) ||   // box drawing, misc symbols
      (cp >= 0xFF01 && cp <= 0xFF60) ||   // fullwidth forms
      cp == 0x00AD) {                     // soft hyphen
    // The general-punctuation block is mostly narrow, but the arrows and the
    // misc-symbols blocks contain wide glyphs; treat those by codepoint.
    if (cp >= 0x2190 && cp <= 0x2BFF) {
      // A few wide ones live here (e.g. U+2E80.. is CJK, but U+231A.. is wide).
      if ((cp >= 0x231A && cp <= 0x231B) || (cp >= 0x2329 && cp <= 0x232A) ||
          (cp >= 0x23E9 && cp <= 0x23EC) || (cp >= 0x25FD && cp <= 0x25FE) ||
          (cp >= 0x2614 && cp <= 0x2615)) {
        return 2;
      }
      return 1;
    }
    if (cp >= 0xFF01 && cp <= 0xFF60) return 2;   // fullwidth forms
    return 1;
  }
  // CJK, Hangul, Hiragana/Katakana, fullwidth -> wide.
  if ((cp >= 0x1100 && cp <= 0x115F) ||          // Hangul Jamo
      (cp >= 0x2E80 && cp <= 0x303E) ||          // CJK radicals .. punctuation
      (cp >= 0x3041 && cp <= 0x33FF) ||          // Kana, CJK compat
      (cp >= 0x3400 && cp <= 0x4DBF) ||          // CJK ext A
      (cp >= 0x4E00 && cp <= 0x9FFF) ||          // CJK unified
      (cp >= 0xA000 && cp <= 0xA4CF) ||          // Yi
      (cp >= 0xAC00 && cp <= 0xD7A3) ||          // Hangul syllables
      (cp >= 0xF900 && cp <= 0xFAFF) ||          // CJK compat ideographs
      (cp >= 0xFE30 && cp <= 0xFE6F) ||          // CJK compat forms
      (cp >= 0xFF00 && cp <= 0xFF60) ||          // fullwidth forms
      (cp >= 0xFFE0 && cp <= 0xFFE6) ||          // fullwidth signs
      (cp >= 0x1F300 && cp <= 0x1F64F) ||        // emoji
      (cp >= 0x1F900 && cp <= 0x1F9FF) ||
      (cp >= 0x20000 && cp <= 0x3FFFD)) {        // CJK ext B+
    return 2;
  }
  // Combining marks -> width 0 (appended to the previous cell).
  if ((cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0483 && cp <= 0x0489) ||
      (cp >= 0x0591 && cp <= 0x05BD) || (cp >= 0x0610 && cp <= 0x061A) ||
      (cp >= 0x064B && cp <= 0x065F) || (cp >= 0x0670 && cp <= 0x0670) ||
      (cp >= 0x20D0 && cp <= 0x20F0) || (cp >= 0xFE20 && cp <= 0xFE2F)) {
    return 0;
  }
  return 1;
}

void MoshTerminal::put(uint32_t c) {
  const int width = mosh_char_width(c);

  // width -1: mosh does not print it at all and the cursor does not move.
  if (width < 0) return;

  // width 0: a combining mark. mosh appends it to the previous cell
  // (Cell::append) and leaves the cursor where it is.
  if (width == 0) {
    if (cc_ > 0 && cr_ >= 0 && cr_ < R_ && cc_ - 1 < C_) {
      // Keep the base character's codepoint; the mark cannot be rendered by
      // the deck's B/W fonts anyway, but the cell must not be overwritten.
    }
    return;
  }

  if (cc_ + width > C_) nl();          // wrap before the char, like mosh
  if (cr_ >= 0 && cr_ < R_ && cc_ >= 0 && cc_ < C_) {
    cell_[cr_][cc_] = c;
    dim_[cr_][cc_] = dim_pen_;
    // A wide char covers the next cell too — mosh erases it
    // (fb.reset_cell(fb.get_mutable_cell(row, col + 1))).
    if (width == 2 && cc_ + 1 < C_) {
      cell_[cr_][cc_ + 1] = 0;        // 0 = "continuation of the cell before"
      dim_[cr_][cc_ + 1] = false;
    }
  }
  cc_ += width;
}

void MoshTerminal::csiFinal(char f) {
  int p0 = np_ > 0 ? par_[0] : 0;
  int p1 = np_ > 1 ? par_[1] : 0;
  int bot = (sr_bot_ < R_) ? sr_bot_ : R_ - 1;
  switch (f) {
    case 'H': case 'f': cr_ = (p0 ? p0 : 1) - 1; cc_ = (p1 ? p1 : 1) - 1; break;
    case 'A': cr_ -= (p0 ? p0 : 1); break;
    case 'B': cr_ += (p0 ? p0 : 1); break;
    case 'C': cc_ += (p0 ? p0 : 1); break;
    case 'D': cc_ -= (p0 ? p0 : 1); break;
    case 'E': cr_ += (p0 ? p0 : 1); cc_ = 0; break;   // CNL: cursor next line
    case 'F': cr_ -= (p0 ? p0 : 1); cc_ = 0; break;   // CPL: cursor prev line
    case 'G': cc_ = (p0 ? p0 : 1) - 1; break;
    case 'd': cr_ = (p0 ? p0 : 1) - 1; break;
    // SCP / RCP: save & restore cursor
    case 's': sc_r_ = cr_; sc_c_ = cc_; break;
    case 'u': cr_ = sc_r_; cc_ = sc_c_; break;
    // DECSTBM: set scroll region + home cursor
    case 'r': if (!priv_) {
        int top = (p0 ? p0 : 1) - 1;
        int nb  = (p1 ? p1 : R_) - 1;
        if (top < 0) top = 0;
        if (nb  >= R_) nb = R_ - 1;
        if (top < nb) { sr_top_ = top; sr_bot_ = nb; }
        else          { sr_top_ = 0;   sr_bot_ = R_ - 1; }
        cr_ = 0; cc_ = 0;
      }
      break;
    // SU: scroll up n lines within scroll region
    case 'S': if (!priv_) {
        int n = p0 ? p0 : 1;
        for (int i = 0; i < n; i++) scroll();
      }
      break;
    // IL: insert n blank lines at cursor row (push region down)
    case 'L': {
        int n = p0 ? p0 : 1;
        if (cr_ < sr_top_ || cr_ > bot) break;
        if (n > bot - cr_ + 1) n = bot - cr_ + 1;
        for (int r = bot; r >= cr_ + n; r--)
          for (int c = 0; c < C_; c++) { cell_[r][c] = cell_[r-n][c]; dim_[r][c] = dim_[r-n][c]; }
        for (int r = cr_; r < cr_ + n; r++)
          for (int c = 0; c < C_; c++) { cell_[r][c] = ' '; dim_[r][c] = false; }
        break;
    }
    // DL: delete n lines at cursor row (shift region up, blank at bottom)
    case 'M': {
        int n = p0 ? p0 : 1;
        if (cr_ < sr_top_ || cr_ > bot) break;
        if (n > bot - cr_ + 1) n = bot - cr_ + 1;
        if (_onRowShift) for (int i = cr_; i < cr_ + n; i++) _onRowShift(cell_[i], dim_[i], (uint16_t)C_);
        for (int r = cr_; r + n <= bot; r++)
          for (int c = 0; c < C_; c++) { cell_[r][c] = cell_[r+n][c]; dim_[r][c] = dim_[r+n][c]; }
        for (int r = bot - n + 1; r <= bot; r++)
          for (int c = 0; c < C_; c++) { cell_[r][c] = ' '; dim_[r][c] = false; }
        _scrollsSinceRead += n;
        break;
    }
    // DCH: delete n chars at cursor column (shift line left)
    case 'P': {
        int n = p0 ? p0 : 1;
        if (cr_ < 0 || cr_ >= R_) break;
        if (n > C_ - cc_) n = C_ - cc_;
        for (int i = cc_; i + n < C_; i++) { cell_[cr_][i] = cell_[cr_][i+n]; dim_[cr_][i] = dim_[cr_][i+n]; }
        for (int i = C_ - n; i < C_; i++) { cell_[cr_][i] = ' '; dim_[cr_][i] = false; }
        break;
    }
    // ICH: insert n blank chars at cursor column (shift line right)
    case '@': {
        int n = p0 ? p0 : 1;
        if (cr_ < 0 || cr_ >= R_) break;
        if (n > C_ - cc_) n = C_ - cc_;
        for (int i = C_ - 1; i >= cc_ + n; i--) { cell_[cr_][i] = cell_[cr_][i-n]; dim_[cr_][i] = dim_[cr_][i-n]; }
        for (int i = cc_; i < cc_ + n; i++) { cell_[cr_][i] = ' '; dim_[cr_][i] = false; }
        break;
    }
    // ECH: erase n chars at cursor (no shift)
    case 'X': {
        int n = p0 ? p0 : 1;
        if (cr_ < 0 || cr_ >= R_) break;
        for (int i = cc_; i < cc_ + n && i < C_; i++) { cell_[cr_][i] = ' '; dim_[cr_][i] = false; }
        break;
    }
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
      else if (p0 == 1) {
        for (int c = 0; c <= cc_ && c < C_; c++) { cell_[cr_][c] = ' '; dim_[cr_][c] = false; }
        for (int r = 0; r < cr_; r++) for (int c = 0; c < C_; c++) { cell_[r][c] = ' '; dim_[r][c] = false; }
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
