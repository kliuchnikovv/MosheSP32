/*
    MosheSP32 — mosh client for ESP32
    Copyright 2026

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/
//
// RlcdDeck — MosheSP32's flagship interactive example: the mac's mosh screen
// rendered live on the deck's ST7305 reflective LCD, with CardKB keystrokes
// forwarded back to the mac shell.
//
// This is `src/mosh/m6/main.cpp` (the proven "first visual win" prototype in
// the parent repo) REFACTORED onto the MosheSP32 library API: all the
// hand-rolled crypto/SSP/protobuf/TermGrid plumbing from m6 is replaced with
// `MoshBootstrap::run(...)` + `MoshClient` + `MoshClient::screen()`. Only the
// display driver (ST7305_U8g2, copied verbatim next to this .ino — the
// library core has no display dependency) and the CardKB/NVS glue remain
// example-local.
//
// Autonomous like the main firmware: WiFi + SSH credentials come from the
// deck's NVS (namespaces "wifi" / "ssh", written by the main firmware's
// wifi_select / SSH-connection UI) rather than from secrets.h. secrets.h is
// only used as a build-time fallback MAC IP override (see below) and for
// anything genuinely not in NVS; copy secrets.example.h -> secrets.h to
// build. secrets.h is git-ignored — never commit real values.

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiMulti.h>
#include <Wire.h>
#include <Preferences.h>
#include <libssh_esp32.h>
#include <U8g2lib.h>

#include <MosheSP32.h>

#include "ST7305_U8g2.h"
#include "NvsCreds.h"
#include "secrets.h"

// --------------------------- hardware pins (deck, per src/main.cpp / m6) ---------------------------
// ST7305 SPI: SCK,MOSI,DC,CS,RST — matches the proven m6 prototype and the
// main deck firmware (src/mosh/m6/main.cpp, src/main.cpp).
static constexpr int LCD_SCK = 11, LCD_MOSI = 12, LCD_DC = 5, LCD_CS = 40, LCD_RST = 41;
static constexpr int SCREEN_W = 400, SCREEN_H = 300;

// CardKB I2C: confirmed on real hardware in src/main.cpp (I2C_SDA/I2C_SCL,
// CARDKB_ADDR) — NOT the CLAUDE.md placeholder guess.
static constexpr int I2C_SDA = 13, I2C_SCL = 14;
static constexpr uint8_t CARDKB_ADDR = 0x5F;

// mosh-server on the mac; needs an absolute path since a non-interactive SSH
// session typically doesn't source the shell's Homebrew PATH (see m6/M3).
static const char *MAC_MOSH_SERVER = "/opt/homebrew/bin/mosh-server";

// Terminal grid sized for profont15 on the 400x300 ST7305 (matches m6).
static constexpr int TERM_COLS = 57, TERM_ROWS = 20;

static ST7305_U8g2 lcd(LCD_SCK, LCD_MOSI, LCD_DC, LCD_CS, LCD_RST);
static U8G2 *u8g2 = nullptr;

static Preferences prefs;
static WiFiMulti wifi_multi;
static MoshClient client;

// --------------------------- status / render (ST7305 via U8G2) ---------------------------
static void status(const char *msg) {
  u8g2->clearBuffer();
  u8g2->setFont(u8g2_font_profont15_tf);
  u8g2->drawStr(4, 20, "mosh on RLCD deck");
  u8g2->drawStr(4, 44, msg);
  u8g2->sendBuffer();
}

// Draws MoshClient::screen() (a MoshTerminal) onto the ST7305. Codepoints
// below 128 render as their ASCII glyph; anything else (multi-byte UTF-8,
// box-drawing, etc.) is a TODO(unicode-glyphs) and renders as '?' for now —
// this is expected/acceptable per the task brief, real UTF-8 glyph mapping
// is later polish.
static void render(const MoshTerminal &term) {
  u8g2->clearBuffer();
  u8g2->setFont(u8g2_font_profont15_tf);
  int chH = u8g2->getMaxCharHeight();
  int base = chH - 2;

  uint16_t rows = term.rows(), cols = term.cols();
  char line[MoshTerminal::MAXC + 1];
  for (uint16_t r = 0; r < rows; r++) {
    int last = (int)cols - 1;
    while (last >= 0 && term.cell(r, (uint16_t)last) == ' ') last--;
    int m = 0;
    for (int c = 0; c <= last; c++) {
      uint32_t cp = term.cell(r, (uint16_t)c);
      line[m++] = (cp == 0) ? ' ' : (cp < 128 ? (char)cp : '?');  // TODO(unicode-glyphs)
    }
    line[m] = 0;
    if (m) u8g2->drawStr(0, base + r * chH, line);
  }
  u8g2->sendBuffer();
}

// --------------------------- CardKB poll (I2C 0x5F, 1 byte = ASCII, 0 = none) ---------------------------
static uint8_t pollCardKB() {
  Wire.requestFrom((uint8_t)CARDKB_ADDR, (uint8_t)1);
  if (Wire.available()) {
    uint8_t k = Wire.read();
    return k;
  }
  return 0;
}

// --------------------------- main task ---------------------------
static void mosh_task(void *) {
  libssh_begin();

  WiFi.mode(WIFI_STA);
  if (loadWifiCreds(prefs, wifi_multi) == 0) { status("no wifi in NVS"); vTaskDelete(nullptr); return; }
  status("connecting wifi...");
  uint32_t t0 = millis();
  while (wifi_multi.run() != WL_CONNECTED && millis() - t0 < 20000) delay(250);
  if (WiFi.status() != WL_CONNECTED) { status("wifi FAILED"); vTaskDelete(nullptr); return; }
  Serial.printf("[RlcdDeck] wifi ip=%s\n", WiFi.localIP().toString().c_str());

  SshCreds cr = loadSshCreds(prefs, 0);
  if (!cr.ok) { status("no SSH conn in NVS"); vTaskDelete(nullptr); return; }
  Serial.printf("[RlcdDeck] ssh %s@%s:%u\n", cr.user.c_str(), cr.host.c_str(), cr.port);
  status("ssh bootstrap...");

  // TODO(mDNS): cr.host comes from NVS and may be a stale DHCP-leased IP if
  // the mac's address changed since the SSH connection was saved. m6 uses
  // the NVS host verbatim with no mDNS/resolution fallback; mirroring that
  // here rather than inventing new behavior. MAC_IP_OVERRIDE (secrets.h) is
  // provided purely as a manual escape hatch while debugging.
  IPAddress macIp;
#ifdef MAC_IP_OVERRIDE
  macIp.fromString(MAC_IP_OVERRIDE);
#else
  macIp.fromString(cr.host);
#endif

  String port, key;
  if (!MoshBootstrap::run(macIp, cr.port, cr.user.c_str(), cr.pass.c_str(), port, key,
                           MAC_MOSH_SERVER)) {
    status("bootstrap failed");
    vTaskDelete(nullptr);
    return;
  }
  Serial.printf("[RlcdDeck] bootstrap ok port=%s\n", port.c_str());
  status("mosh session...");

  if (!client.begin(macIp, (uint16_t)port.toInt(), key.c_str(), TERM_COLS, TERM_ROWS)) {
    status("mosh begin failed");
    vTaskDelete(nullptr);
    return;
  }
  client.beginTask();

  Serial.println("[RlcdDeck] session running");
  uint32_t last_render = 0;
  while (true) {
    uint8_t k = pollCardKB();
    if (k != 0) client.sendKey(k);

    if (millis() - last_render > 120) {
      render(client.screen());
      last_render = millis();
    }
    delay(20);
  }
}

void setup() {
  Serial.begin(115200);
  delay(800);
  Serial.println("\n#### MosheSP32 RlcdDeck example ####");

  lcd.begin(0, U8G2_R1);
  u8g2 = lcd.getU8g2();
  status("starting...");

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000);

  xTaskCreatePinnedToCore(mosh_task, "mosh", 32 * 1024, nullptr, 5, nullptr, 1);
}

void loop() { delay(1000); }
