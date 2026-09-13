// Template for LOCAL, git-ignored overrides used by the RlcdDeck example.
// Copy this file to `secrets.h` next to it (same directory) to build.
//
// RlcdDeck gets its real WiFi + SSH credentials from the deck's NVS
// (namespaces "wifi" / "ssh", written by the main firmware's wifi_select /
// SSH-connection UI) — NOT from this file. This file exists only for a
// manual debugging escape hatch: if the mac's SSH-saved IP in NVS is stale
// (DHCP re-lease), define MAC_IP_OVERRIDE below to force a specific IP
// instead of touching NVS. Leave it undefined to use the NVS host as-is.
#pragma once

// #define MAC_IP_OVERRIDE "192.168.0.215"
