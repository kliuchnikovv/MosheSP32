# MosheSP32

A **mosh** (mobile shell) **client** library for ESP32, wire-compatible with a
stock `mosh-server`. It gives your ESP32-S3 sketch an interactive terminal
over UDP: keystrokes go out, the server's screen state comes back and is
reconstructed locally, survivable across WiFi hiccups the same way mosh is on
a laptop.

## Origin & license

MosheSP32 is **derived from [mosh](https://mosh.org/)** (Mobile Shell), the
UDP-based remote terminal created by **Keith Winstein** and the MIT mosh
project. The crypto (`src/mosh_crypto/`, vendored from mosh's `ae.cc`/OCB
code), the SSP transport framing, the protobuf-based transport diff format,
and the terminal-reconstruction state machine are all ports of mosh's own
design and, in places, its code — not a clean-room reimplementation.

Because it is a derivative work of mosh, **the entire library is licensed
GPL-3.0-or-later**, the same license as upstream mosh. See [LICENSE](LICENSE)
for the full text. Every source file added by this port carries an
`SPDX-License-Identifier: GPL-3.0-or-later` (or the GPLv3 header block); the
vendored `mosh_crypto` files keep mosh's own original license headers.

This is a client only — there is no `mosh-server` here. You still need a real
mosh-server (built from mosh, or `brew install mosh` on macOS) running on the
host you want to reach, and it must be **UTF-8** (mosh-server assumes a UTF-8
locale; MosheSP32's terminal decodes UTF-8 but does not yet render
non-ASCII glyphs — see Limitations).

## Features

- **Hardware-accelerated crypto** — AES-128 OCB via mbedTLS (ESP32's AES
  peripheral), matching mosh's on-the-wire encryption exactly.
- **SSP transport** — fragmentation/reassembly, the `zlib`-stored diff
  container, and the mosh transport protobuf, enough to speak the real
  protocol with an unmodified `mosh-server`.
- **Terminal reconstruction** (`MoshTerminal`) — a compact VT100/xterm-subset
  state machine that turns the server's escape-sequence stream into a 2D grid
  of Unicode codepoints, cursor position, and visibility.
- **Keystroke input** — `sendKey`/`sendKeys` push user input through mosh's
  monotonic diff/ack scheme, idempotently resent until the server catches up.
- **Optional SSH bootstrap** (`MoshBootstrap`) — SSHes into a host, runs
  `mosh-server new`, and parses the `MOSH CONNECT <port> <key>` line, so a
  device with no other input path can start a session on its own. Needs
  [LibSSH-ESP32](https://github.com/ewpa/LibSSH-ESP32) as a dependency; when
  that library isn't present, `MoshBootstrap.h` compiles out to nothing and
  the rest of MosheSP32 is unaffected.

## Quick start

```cpp
#include <MosheSP32.h>
#include <WiFi.h>

static MoshClient client;

void setup() {
  Serial.begin(115200);

  WiFi.mode(WIFI_STA);
  WiFi.begin("your-ssid", "your-pass");
  while (WiFi.status() != WL_CONNECTED) delay(250);

  // Get <port> and <key> however you like — MoshBootstrap::run(...) over SSH,
  // or paste them in from a `mosh-server new` you launched by hand.
  IPAddress host;
  host.fromString("192.168.0.90");
  uint16_t port = 60001;
  const char* key = "abcdefghijklmnopqrstuA=="; // base64, from MOSH CONNECT

  if (!client.begin(host, port, key, /*cols=*/80, /*rows=*/24)) {
    Serial.println("MoshClient::begin failed");
    return;
  }

  // poll() drives crypto/decrypt/decode and must run often. beginTask() spins
  // it in its own FreeRTOS task with a big stack — inflate/tinfl and the
  // protobuf decode need real stack depth, so give it >= 32KB.
  client.beginTask(32768, /*core=*/1);
}

void loop() {
  // Somewhere you have real keys (CardKB, Serial, whatever):
  // client.sendKey(k);

  // And somewhere you render client.screen() (a MoshTerminal) to a display
  // or dump it as text — see the examples for both.
  delay(20);
}
```

## API summary

**`MoshClient`** (`src/MoshClient.h`) — the interactive session.
- `begin(IPAddress host, uint16_t port, const char* key_b64, uint16_t cols, uint16_t rows)` — open the UDP session and send the initial resize.
- `poll()` — pump one iteration (heartbeat/ack + drain inbound packets). Call frequently, or use `beginTask()`.
- `beginTask(uint32_t stack = 32768, int core = 1)` — run `poll()` in a dedicated FreeRTOS task.
- `sendKey(uint8_t c)` / `sendKeys(const uint8_t* d, size_t n)` — send keystrokes.
- `resize(uint16_t cols, uint16_t rows)` — tell the server (and the local model) about a new terminal size.
- `setAckMode(MoshAckMode m)` — `MOSH_INCREMENTAL` (default) or `MOSH_FULL_REPAINT` (always ack 0, forcing full frames — useful when debugging rendering).
- `screen()` — the current `MoshTerminal` (const ref).
- `connected()`, `framesReceived()` — session status.
- `onFrame(std::function<void()> cb)` — callback fired when a new decoded frame is applied.

**`MoshTerminal`** (`src/MoshTerminal.h`) — the reconstructed screen model.
- `rows()`, `cols()`, `cell(r, c)` (a `uint32_t` Unicode codepoint, 0 = blank).
- `cursorRow()`, `cursorCol()`, `cursorVisible()`.
- `MAXR` / `MAXC` — the fixed-size grid bounds (40 x 100).

**`MoshBootstrap::run`** (`src/MoshBootstrap.h`, optional) — needs
LibSSH-ESP32 as a project dependency.
- `run(IPAddress host, uint16_t sshPort, const char* user, const char* pass, String& outPort, String& outKey, const char* moshServerPath = "mosh-server")` — SSH in, launch `mosh-server new`, parse `MOSH CONNECT`. Call `libssh_begin()` once yourself before the first call.

## Examples

- **`examples/Headless/`** — no display or keyboard required. Connects WiFi,
  reads `<port> <key>` from Serial, runs a `MoshClient` session, and dumps the
  reconstructed screen as boxed ASCII text over Serial every ~2s; anything
  typed into the Serial monitor is forwarded as keystrokes. Built for the
  ESP32-S3-Zero.
- **`examples/RlcdDeck/`** — the flagship example: renders the mac's mosh
  screen live on the deck's ST7305 reflective LCD (via U8g2) and forwards
  CardKB keystrokes back to the mac shell. WiFi and SSH credentials come from
  the deck's NVS; `MoshBootstrap::run` starts the session over SSH, then
  `MoshClient` takes over.

## Limitations / not yet implemented

- **No roaming/reconnect** — real mosh survives IP changes and reconnects
  transparently; MosheSP32 does not yet re-home a session if the client's
  network address changes mid-session.
- **No local-echo prediction** — mosh's signature "instant" local echo of
  typed characters (with server-side reconciliation) is not implemented;
  keystrokes are sent and the screen updates only once the server's diff
  arrives.
- **No UTF-8 glyph rendering in the examples** — `MoshTerminal` decodes UTF-8
  into Unicode codepoints correctly, but both example renderers (`RlcdDeck`,
  `Headless`) only draw codepoints < 128 and print `?` for anything else.
  Real glyph rendering (a font with box-drawing/Unicode coverage) is future
  work.
- **No mDNS/host discovery** — the mac's IP is read verbatim from NVS (or a
  manual override); if the mac's DHCP lease changes, nothing here notices or
  re-resolves it.

## Requirements

- Arduino framework for ESP32 (tested on ESP32-S3).
- A running `mosh-server` reachable over UDP, in a UTF-8 locale (`brew install
  mosh` on macOS installs one).
- Optional: [LibSSH-ESP32](https://github.com/ewpa/LibSSH-ESP32) if you use
  `MoshBootstrap`.

## Credits

Built on the design and, in part, the code of [mosh](https://mosh.org/) by
Keith Winstein et al. (MIT). MosheSP32 itself targets ESP32/Arduino and is not
affiliated with or endorsed by the mosh project.
