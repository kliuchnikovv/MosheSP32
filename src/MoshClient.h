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
#include <utility>
#include <vector>

#include "MoshTerminal.h"
#include "mosh_crypto/crypto.h"
#include "internal/ssp.h"

// How the client acks the server's screen state AND reconstructs the diff it
// forwards to a downstream emulator:
//   MOSH_INCREMENTAL         — ack the last received server new_num, and
//                              forward the raw server diff bytes as-is.
//                              Minimal traffic; downstream must be a full VT
//                              emulator (a simplified one may drift).
//   MOSH_FULL_REPAINT        — ack 0 so the server sends full frames every
//                              time, and forward a locally-reconstructed
//                              `\x1b[H\x1b[2J` + rewrite. Drift-free but
//                              loses scroll semantics: downstream never sees
//                              a "\n" that overflowed the grid, so it can't
//                              distinguish scrolls from clears — its own
//                              scrollback / dirty tracking sees each frame as
//                              a full clear.
//   MOSH_SCROLL_REPAINT      — full-frame repaint like above, but prefixed
//                              with as many "\n" bytes as the internal
//                              MoshTerminal scrolled since the last frame,
//                              so a downstream emulator that has a scrollback
//                              hook or a scroll_up path sees a real scroll
//                              and archives the correct rows. Cost: a handful
//                              of extra bytes per frame with scrolls.
enum MoshAckMode { MOSH_INCREMENTAL, MOSH_FULL_REPAINT, MOSH_SCROLL_REPAINT };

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

  // Route the UDP transport through a deck-side proxy while preserving the
  // actual mosh server endpoint passed to begin(). The proxy frame is
  // destination IPv4 octets + destination port (network order) + mosh packet.
  void setUdpProxy(IPAddress proxyHost, uint16_t proxyPort) {
    _proxyHost = proxyHost;
    _proxyPort = proxyPort;
    _useUdpProxy = true;
  }

  // Pump one iteration: send the ~200ms heartbeat/ack and drain any inbound
  // packets, decoding complete instructions into the terminal.
  void poll();

  // Queue a single keystroke / a run of keystrokes to the server.
  void sendKey(uint8_t c);
  void sendKeys(const uint8_t* d, size_t n);

  // Tell the server our new terminal size (also resizes the local model).
  void resize(uint16_t cols, uint16_t rows);

  void setAckMode(MoshAckMode m) { _ack = m; }

  // Log every incoming instruction's state numbers and raw diff bytes to
  // Serial. Diagnostic aid for protocol/resync issues (e.g. the grid showing
  // duplicated text); off by default.
  void setWireTrace(bool on) { _traceWire = on; }

  // Spin poll() in a dedicated FreeRTOS task with a big stack (tinfl needs it).
  void beginTask(uint32_t stack = 32768, int core = 1);

  const MoshTerminal& screen() const { return _term; }
  bool connected() const { return _connected; }
  uint32_t framesReceived() const { return _frames; }
  // Server frames dropped as retransmits/duplicates (same new_num as one we
  // already applied). Non-zero means the link is losing packets — the server
  // resends unacked states, and we correctly ignore them.
  uint32_t duplicateFramesDropped() const { return _dupFrames; }
  // Stale diffs that were successfully rebased onto the state snapshot.
  uint32_t rebasedFrames() const { return _rebaseFrames; }
  // User events sent but not yet acked by the server. A growing count means
  // every outgoing packet re-sends the whole backlog, which inflates latency.
  uint32_t pendingEventCount() const { return (uint32_t)_pendingEvents.size(); }
  // Size of the outgoing (unacked) user diff — the payload of every packet.
  uint32_t outgoingDiffSize() const { return (uint32_t)_lastUserDiff.size(); }
  uint64_t lastAckedUserState() const { return _lastAckedUserNum; }
  // Highest server state number applied to the screen model.
  uint64_t appliedServerState() const { return _appliedServerNum; }
  // Average observed round-trip time in ms (0 if nothing measured yet).
  uint32_t averageRtt() const {
    return _rttSamples ? (_rttSum / _rttSamples) : 0;
  }
  // Time since the last packet arrived from the server.
  uint32_t lastRxAge() const { return millis() - _lastRxAt; }
  // Milliseconds between the last outgoing packet and the frame that
  // followed it — the round trip the user actually feels.
  uint32_t lastFrameLatency() const { return _lastFrameLatency; }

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

  // Fires per row scrolled off the top of the internal terminal grid (see
  // MoshTerminal::onRowShift). Lets the app maintain its own scrollback
  // history — mosh's protocol has no history of its own, so this hook is the
  // only place the row content is still available before it's dropped. Passes
  // through to the internal MoshTerminal.
  void onRowShift(std::function<void(const uint32_t*, const bool*, uint16_t)> cb) {
    _term.onRowShift(std::move(cb));
  }

  // Also archive non-blank rows through onRowShift right before every full
  // clear (\x1b[2J / \x1b[3J). See MoshTerminal::setPreserveOnClear — opt-in,
  // useful for mosh sessions where fast bursts arrive as clear+repaint diffs
  // rather than \n-driven scrolls.
  void setPreserveOnClear(bool on) { _term.setPreserveOnClear(on); }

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
  // MOSH_FULL_REPAINT / MOSH_SCROLL_REPAINT modes so a downstream emulator
  // always gets a drift-free full frame while we still ack incrementally on
  // the wire. `scrollsHint` (used by SCROLL_REPAINT) prepends that many "\n"
  // bytes at the bottom of the visible area so a downstream emulator's own
  // scroll_up path fires and archives the outgoing rows into its scrollback
  // BEFORE the frame's `\x1b[2J` clear wipes them. 0 = plain full repaint.
  void buildRepaint(std::string& out, uint32_t scrollsHint = 0);

  static void taskTrampoline(void* arg);

  IPAddress _host;
  uint16_t  _port = 0;
  IPAddress _proxyHost;
  uint16_t  _proxyPort = 0;
  bool      _useUdpProxy = false;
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

  // Highest server state number whose diff we have applied to _term. This is
  // also what we acknowledge (ack_num): the server drops the states below our
  // ack from its queue and diffs against the oldest one still in it, so
  // acknowledging a state we did NOT apply would make the server stop sending
  // what we missed and the divergence would become permanent.
  uint64_t _appliedServerNum = 0;
  // old_num of the last applied instruction — the state that diff was relative
  // to. Kept for diagnostics and to detect a gap in the state chain.
  uint64_t _lastAppliedOldNum = 0;
  // The base state of the snapshot held by MoshTerminal (see saveSnapshot).
  // A diff arriving with this old_num can be rebased onto the snapshot.
  uint64_t _snapOldNum = 0;
  // The base state one step further back — the server rewinds by one when
  // it re-sends a diff.
  uint64_t _snapPrevNum = 0;
  uint32_t _dupFrames = 0;      // retransmitted/duplicate frames dropped
  uint32_t _rebaseFrames = 0;   // stale diffs rebased onto the snapshot

  // Timestamp of the last received packet and when we received it. The next
  // outgoing frame echoes it back in the SSP header's reply field, which is
  // how the peer measures the round-trip time. Without it the peer keeps its
  // initial 1000 ms SRTT and sends its replies only every ~500 ms.
  uint16_t _tsRecvStamp = 0;
  uint32_t _tsRecvAt = 0;
  bool     _tsRecvValid = false;
  // When the last packet arrived, and when we last sent one — used to report
  // the observed round-trip time (diagnostics).
  uint32_t _lastRxAt = 0;
  uint32_t _lastTxAt = 0;
  uint32_t _rttSamples = 0;
  uint32_t _rttSum = 0;
  // Milliseconds between the last outgoing packet and the frame that
  // followed it (the round trip the user feels).
  uint32_t _lastFrameLatency = 0;

  // Unacked user events in state-order: (state_num, event_bytes). On each
  // outgoing frame we concat the bytes to form the current UserStream diff
  // "from last-acked state"; when a server frame acks a higher user state we
  // drop everything up to that state so the diff stays bounded regardless of
  // how long the burst runs. Without this the diff grows unbounded, blows
  // past the UDP MTU, and the chip never gets its own packets through.
  std::vector<std::pair<uint64_t, std::string>> _pendingEvents;
  uint64_t _lastAckedUserNum = 0;

  MoshAckMode _ack = MOSH_INCREMENTAL;
  uint32_t _frames = 0;
  uint32_t _lastSend = 0;
  bool _connected = false;
  bool _traceWire = false;    // log state numbers + raw diff to Serial

  std::function<void()> _onFrame;
  std::function<void(const uint8_t*, size_t)> _onHostBytes;
  std::function<void()> _onBell;
  uint32_t _bellSeen = 0;       // bells already delivered via _onBell
};

#endif // MOSHE_MOSHCLIENT_H
