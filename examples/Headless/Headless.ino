// SPDX-License-Identifier: GPL-3.0-or-later
// MosheSP32 — Headless example.
//
// No display: connects WiFi, reads `<port> <key>` from Serial (the mac side
// launches `mosh-server` and feeds those over Serial — see the parent repo's
// src/mosh/m5/main.cpp and its orchestrator for the pattern this mirrors),
// then runs MoshClient against a real mosh-server and dumps the reconstructed
// screen (MoshTerminal) as text over Serial every ~2s. Anything typed into
// the host Serial monitor is forwarded to the mac shell via sendKeys(), so
// you can drive an interactive session purely over USB Serial — no display
// or keyboard hardware required. Intended for the ESP32-S3-Zero.
//
// Copy secrets.example.h -> secrets.h (same directory) and fill in your WiFi
// credentials and the mac's IP before building. secrets.h is git-ignored.

#include <MosheSP32.h>
#include <WiFi.h>

#include "secrets.h"

static MoshClient g_client;

static bool wifiConnect() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(DECK_WIFI_SSID, DECK_WIFI_PASS);
  Serial.printf("[wifi] connecting to %s ...\n", DECK_WIFI_SSID);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(250);
  }
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[wifi] FAILED");
    return false;
  }
  Serial.printf("[wifi] OK ip=%s\n", WiFi.localIP().toString().c_str());
  return true;
}

// Blocks (with a generous timeout) until a line "<port> <key>" is read from
// Serial, e.g. sent by a mac-side orchestrator after launching mosh-server.
static bool readCreds(uint16_t &port, String &key, uint32_t timeout_ms = 300000) {
  Serial.println(">>> send: <port> <key>");
  String line;
  uint32_t t0 = millis();
  while (millis() - t0 < timeout_ms) {
    while (Serial.available()) {
      char c = (char)Serial.read();
      if (c == '\n' || c == '\r') {
        line.trim();
        if (line.length()) {
          int sp = line.indexOf(' ');
          if (sp > 0) {
            port = (uint16_t)line.substring(0, sp).toInt();
            key = line.substring(sp + 1);
            key.trim();
            if (port != 0 && key.length()) return true;
          }
          Serial.println("[creds] malformed line, expected: <port> <key>");
        }
        line = "";
      } else {
        line += c;
      }
    }
    delay(10);
  }
  return false;
}

// Renders the current MoshTerminal screen as boxed ASCII text over Serial.
static void dumpScreen(const MoshTerminal &term) {
  uint16_t rows = term.rows(), cols = term.cols();
  Serial.print('+');
  for (uint16_t c = 0; c < cols; c++) Serial.print('-');
  Serial.println('+');

  for (uint16_t r = 0; r < rows; r++) {
    char line[MoshTerminal::MAXC + 1];
    uint16_t len = 0;
    for (uint16_t c = 0; c < cols; c++) {
      uint32_t cp = term.cell(r, c);
      line[len++] = (cp != 0 && cp < 128) ? (char)cp : ((cp == 0) ? ' ' : '?');
    }
    line[len] = '\0';
    // Trim trailing spaces.
    while (len > 0 && line[len - 1] == ' ') line[--len] = '\0';

    Serial.print('|');
    Serial.print(line);
    for (uint16_t c = len; c < cols; c++) Serial.print(' ');
    Serial.println('|');
  }

  Serial.print('+');
  for (uint16_t c = 0; c < cols; c++) Serial.print('-');
  Serial.println('+');
  Serial.printf("cursor=(%u,%u) visible=%d frames=%u\n", term.cursorRow(),
                term.cursorCol(), term.cursorVisible(), g_client.framesReceived());
}

void setup() {
  Serial.begin(115200);
  delay(1500);
  Serial.println("\n#### MosheSP32 Headless example ####");

  if (!wifiConnect()) {
    Serial.println("[fatal] no WiFi, halting");
    while (true) delay(1000);
  }

  uint16_t port = 0;
  String key;
  if (!readCreds(port, key)) {
    Serial.println("[fatal] no <port> <key> received, halting");
    while (true) delay(1000);
  }

  IPAddress macIp;
  if (!macIp.fromString(MAC_IP)) {
    Serial.printf("[fatal] bad MAC_IP '%s'\n", MAC_IP);
    while (true) delay(1000);
  }

  Serial.printf("[mosh] connecting to %s:%u\n", macIp.toString().c_str(), port);
  if (!g_client.begin(macIp, port, key.c_str(), /*cols=*/57, /*rows=*/20)) {
    Serial.println("[fatal] MoshClient::begin failed");
    while (true) delay(1000);
  }
  g_client.beginTask();
  Serial.println("[mosh] session task started");
}

void loop() {
  static uint32_t lastDump = 0;

  // Forward anything typed into the host Serial monitor to the mac shell.
  if (Serial.available()) {
    static uint8_t buf[256];
    size_t n = 0;
    while (Serial.available() && n < sizeof(buf)) {
      buf[n++] = (uint8_t)Serial.read();
    }
    if (n) g_client.sendKeys(buf, n);
  }

  if (millis() - lastDump > 2000) {
    dumpScreen(g_client.screen());
    lastDump = millis();
  }

  delay(20);
}
