// Template for LOCAL, git-ignored WiFi + target credentials used by the
// Headless example. Copy this file to `secrets.h` next to it (same
// directory) and fill in real values. `secrets.h` is git-ignored — never
// commit real credentials.
#pragma once

#define DECK_WIFI_SSID "your-wifi-ssid"
#define DECK_WIFI_PASS "your-wifi-password"

// IP address of the mac running mosh-server (the SSH/mosh target).
#define MAC_IP "192.168.0.215"
