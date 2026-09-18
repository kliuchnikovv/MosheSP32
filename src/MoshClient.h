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
#ifndef MOSHE_MOSHCLIENT_H
#define MOSHE_MOSHCLIENT_H

// MoshClient — the interactive public API of MosheSP32. Ties together crypto,
// SSP framing, protobuf, zlib-stored, inflate and MoshTerminal to speak mosh
// with a stock mosh-server over WiFiUDP. This is the integration/glue layer,
// so it uses Arduino types (IPAddress, WiFiUDP, millis, FreeRTOS) directly.

#include <Arduino.h>
#include <WiFiUdp.h>
#include <IPAddress.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>

#include "MoshTerminal.h"
#include "mosh_crypto/crypto.h"
#include "internal/ssp.h"

// How the client acks the server's screen state:
//   MOSH_INCREMENTAL   — ack the last received server new_num (normal mode).
//   MOSH_FULL_REPAINT  — always ack 0, so the server keeps sending full frames.
enum MoshAckMode { MOSH_INCREMENTAL, MOSH_FULL_REPAINT };

class MoshClient {
 public:
  MoshClient();
  ~MoshClient();

  // Owns a raw Crypto::Session* with a custom destructor; copying would
  // double-free. Non-copyable (rule of 3).
  MoshClient(const MoshClient&) = delete;
  MoshClient& operator=(const MoshClient&) = delete;

  // Open the UDP session to a running mosh-server: create the crypto session
  // from the base64 key, bind the local UDP port, size the terminal, and send
  // the initial resize so the server renders. Returns false on setup failure.
  bool begin(IPAddress host, uint16_t port, const char* key_b64,
             uint16_t cols, uint16_t rows);

  // Pump one iteration: send the ~200ms heartbeat/ack and drain any inbound
  // packets, decoding complete instructions into the terminal.
  void poll();

  // Queue a single keystroke / a run of keystrokes to the server.
  void sendKey(uint8_t c);
  void sendKeys(const uint8_t* d, size_t n);

  // Tell the server our new terminal size (also resizes the local model).
  void resize(uint16_t cols, uint16_t rows);

  void setAckMode(MoshAckMode m) { _ack = m; }

  // Spin poll() in a dedicated FreeRTOS task with a big stack (tinfl needs it).
  void beginTask(uint32_t stack = 32768, int core = 1);

  const MoshTerminal& screen() const { return _term; }
  bool connected() const { return _connected; }
  uint32_t framesReceived() const { return _frames; }

  void onFrame(std::function<void()> cb) { _onFrame = cb; }

  // Receive the raw host output bytes (terminal escape sequences) of each
  // decoded frame, for rendering with your own terminal emulator instead of
  // (or alongside) the built-in MoshTerminal. Called from poll()/the poll task.
  void onHostBytes(std::function<void(const uint8_t*, size_t)> cb) { _onHostBytes = cb; }

  // Fired once per genuine terminal bell. Because the client acks incrementally,
  // the server includes a BEL in its diff only when a new bell actually rang, so
  // this is edge-correct (no repeats from full-repaint resyncs). Called from
  // poll()/the poll task.
  void onBell(std::function<void()> cb) { _onBell = cb; }

 private:
  static const uint64_t DIRECTION_MASK = (uint64_t)1 << 63;
  static const uint64_t SEQUENCE_MASK  = ~DIRECTION_MASK;

  // Assemble + encrypt + send one transport instruction carrying userDiff at
  // state number newNum, per the mosh wire format. Caller MUST hold _txMtx;
  // this never takes it itself (no nested locking).
  void sendUserStateLocked(const std::string& userDiff, uint64_t newNum);

  // Advance the monotonic user state number, remember the diff (for idempotent
  // resends), and send it. Shared by resize() and sendKeys().
  void pushUserDiff(const std::string& userDiff);

  // Serialize the current MoshTerminal grid into a full-screen repaint escape
  // stream (clear + per-row text + cursor). Fed to onHostBytes in
  // MOSH_FULL_REPAINT mode so a downstream emulator always gets a drift-free
  // full frame while we still ack incrementally on the wire.
  void buildRepaint(std::string& out);

  static void taskTrampoline(void* arg);

  IPAddress _host;
  uint16_t  _port = 0;
  uint16_t  _cols = 80, _rows = 24;

  WiFiUDP          _udp;
  Crypto::Session* _sess = nullptr;
  MoshTerminal     _term;
  mosh::ssp::Reassembler _reasm;

  // inflate() output scratch, Reassembler::CAP bytes, allocated off internal
  // DRAM in begin() (see internal/big_alloc.h). A member, not a function-
  // static, so it isn't permanently resident when no mosh session runs.
  uint8_t* _inflateBuf = nullptr;

  // Serializes the send path: beginTask()'s poll task (heartbeat re-send)
  // and the app task (sendKey/sendKeys/resize) both call in concurrently.
  SemaphoreHandle_t _txMtx = nullptr;

  uint64_t _seqOut = 1;         // outgoing SSP sequence (nonce, direction bit 0)
  uint64_t _fragId = 1;         // fragment id, unique per transport instruction
  uint64_t _serverNewNum = 0;   // last server state number we've seen
  uint64_t _userNum = 0;        // monotonic user state number (advanced per event)
  std::string _lastUserDiff;    // idempotently re-sent until the server advances

  MoshAckMode _ack = MOSH_INCREMENTAL;
  uint32_t _frames = 0;
  uint32_t _lastSend = 0;
  bool _connected = false;

  std::function<void()> _onFrame;
  std::function<void(const uint8_t*, size_t)> _onHostBytes;
  std::function<void()> _onBell;
  uint32_t _bellSeen = 0;       // bells already delivered via _onBell
};

#endif // MOSHE_MOSHCLIENT_H
