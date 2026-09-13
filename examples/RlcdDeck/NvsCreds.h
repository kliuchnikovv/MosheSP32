// SPDX-License-Identifier: GPL-3.0-or-later
// RlcdDeck example helper: reads WiFi + SSH connection credentials from the
// deck's NVS, exactly as the main deck firmware (src/main.cpp) and the m6
// prototype (src/mosh/m6/main.cpp) do (namespaces "wifi" / "ssh").
//
// Kept in its own header (rather than inline in RlcdDeck.ino) because the
// Arduino IDE/arduino-builder auto-generates forward prototypes for every
// top-level function in the .ino file and inserts them above all other
// code -- including above a struct type used as that function's return
// type. A function returning a locally-defined struct works fine in a
// plain header/cpp, so it lives here instead.
#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <WiFiMulti.h>

// Loads all saved WiFi APs (namespace "wifi") into `wifiMulti`. Returns the
// number of APs found.
static inline int loadWifiCreds(Preferences &prefs, WiFiMulti &wifiMulti) {
  prefs.begin("wifi", true);
  int n = prefs.getUChar("n", 0);
  if (n > 8) n = 8;
  for (int i = 0; i < n; i++) {
    char sk[4], pk[4];
    snprintf(sk, 4, "s%d", i);
    snprintf(pk, 4, "p%d", i);
    String s = prefs.getString(sk, ""), p = prefs.getString(pk, "");
    if (s.length()) wifiMulti.addAP(s.c_str(), p.c_str());
  }
  prefs.end();
  return n;
}

struct SshCreds { String host, user, pass; uint16_t port; bool ok; };

// Loads the `idx`-th saved SSH connection (namespace "ssh").
static inline SshCreds loadSshCreds(Preferences &prefs, int idx) {
  SshCreds c;
  c.ok = false;
  c.port = 22;
  prefs.begin("ssh", true);
  int n = prefs.getUChar("n", 0);
  if (idx < n) {
    char k[6];
    snprintf(k, 6, "h%d", idx); c.host = prefs.getString(k, "");
    snprintf(k, 6, "u%d", idx); c.user = prefs.getString(k, "");
    snprintf(k, 6, "w%d", idx); c.pass = prefs.getString(k, "");
    snprintf(k, 6, "p%d", idx); c.port = prefs.getUShort(k, 22);
    c.ok = c.host.length() && c.user.length();
  }
  prefs.end();
  return c;
}
