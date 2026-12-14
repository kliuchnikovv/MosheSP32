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
#include "MoshClient.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstdio>   // snprintf (buildRepaint cursor/position sequences)

#include "internal/proto.h"
#include "internal/zlib_stored.h"
#include "internal/inflate.h"
#include "internal/big_alloc.h"

using Crypto::Session;
using Crypto::Base64Key;
using Crypto::Nonce;
using Crypto::Message;
using Crypto::CryptoException;

MoshClient::MoshClient() {}

MoshClient::~MoshClient() {
  delete _sess;
  _sess = nullptr;
  mosh::big_free(_inflateBuf);
  _inflateBuf = nullptr;
}

bool MoshClient::begin(IPAddress host, uint16_t port, const char* key_b64,
                       uint16_t cols, uint16_t rows) {
  _host = host;
  _port = port;
  _cols = cols;
  _rows = rows;

  // Base64Key(bad_key) throws CryptoException and new Session can throw
  // std::bad_alloc (exceptions are enabled) — honor begin()'s bool contract.
  delete _sess;
  _sess = nullptr;
  try {
    _sess = new Session(Base64Key(std::string(key_b64)));
  } catch (const std::exception&) {
    return false;
  }

  if (!_udp.begin(60111)) return false;

  // inflate() output scratch (PSRAM-preferred). Allocated once per client and
  // reused across sessions; only re-tried here if a previous begin() failed.
  if (!_inflateBuf) {
    _inflateBuf = static_cast<uint8_t*>(mosh::big_alloc(mosh::ssp::Reassembler::CAP));
    if (!_inflateBuf) return false;
  }

  _term.init(rows, cols);

  if (!_txMtx) _txMtx = xSemaphoreCreateMutex();

  _seqOut = 1;
  _fragId = 1;
  _serverNewNum = 0;
  _userNum = 0;
  _frames = 0;
  _connected = false;
  _lastSend = 0;
  _lastUserDiff.clear();   // fresh accumulated UserStream for this session
  _pendingEvents.clear();
  _lastAckedUserNum = 0;
  _appliedServerNum = 0;  // no server state applied yet in this session
  _lastAppliedOldNum = 0;
  _snapOldNum = 0;
  _snapPrevNum = 0;
  _dupFrames = 0;
  _rebaseFrames = 0;
  _tsRecvStamp = 0;
  _tsRecvAt = 0;
  _tsRecvValid = false;

  // Initial resize: the server needs our size before it will render. This is
  // naturally the first user event, so _userNum advances 0 -> 1.
  pushUserDiff(mosh::proto::user_resize(cols, rows));
  _lastSend = millis();
  return true;
}

void MoshClient::pushUserDiff(const std::string& userDiff) {
  if (_txMtx) xSemaphoreTake(_txMtx, portMAX_DELAY);
  // _userNum must be strictly monotonic: mosh drops a regressed new_num, which
  // would wedge input. Always advance, never reset.
  _userNum++;
  // The UserStream must ACCUMULATE: state K's stream is *all* events so far,
  // so that state K nests state K-1 as a prefix (mosh's diff_from assumes the
  // newer state contains the older one). Sending only the latest single event
  // as the whole state (from old_num=0) makes successive states non-nesting,
  // which desyncs the server's UserStream after the first keystroke and stops
  // it feeding input to the PTY. Concatenating each event's single-instruction
  // UserMessage yields one valid multi-instruction UserMessage = the full diff
  // from the empty state 0. (`userDiff` is one such single-event UserMessage.)
  _pendingEvents.emplace_back(_userNum, userDiff);
  // Rebuild the outgoing diff from everything still unacked.
  _lastUserDiff.clear();
  for (auto& ev : _pendingEvents) _lastUserDiff += ev.second;
  sendUserStateLocked(_lastUserDiff, _userNum);
  _lastSend = millis();
  if (_txMtx) xSemaphoreGive(_txMtx);
}

void MoshClient::sendUserStateLocked(const std::string& userDiff, uint64_t newNum) {
  if (!_sess) return;

  // Acknowledge the last state we ACTUALLY APPLIED to the grid — not the last
  // one we received.
  //
  // This is the heart of mosh's state sync. The server keeps a queue of the
  // states it sent and drops those below our ack_num
  // (TransportSender::process_acknowledgment_through). It then computes the
  // next diff against the OLDEST state still in that queue
  // (update_assumed_receiver_state). So:
  //
  //   ack = last RECEIVED state
  //       -> we tell the server "I have state N" even when we DROPPED that
  //          diff, so it stops sending what we missed and the divergence is
  //          permanent. The server then sends diffs that skip the lost
  //          content, and stale cells stay on screen forever.
  //
  //   ack = last APPLIED state
  //       -> the server keeps the states we are missing in its queue and
  //          re-sends them, so a rebased diff catches us up.
  //
  // _appliedServerNum tracks exactly that: it only advances when a diff is
  // applied to the grid.
  const uint64_t ack = _appliedServerNum;

  // old = highest state the server has acked. The outgoing diff carries only
  // events after that state, matching the "nest previous" rule without the
  // unbounded accumulation the pre-ack-tracking version did.
  std::string inst =
      mosh::proto::build_client_instruction(2, /*old*/ _lastAckedUserNum, newNum, ack,
                                            /*throwaway*/ 0, userDiff);

  std::string frag = mosh::ssp::make_fragment(
      _fragId++, 0, true,
      mosh::zlib_store((const uint8_t*)inst.data(), inst.size()));

  // The SSP frame carries two timestamps: our own, and a reply to the
  // timestamp of the packet we last RECEIVED.
  //
  // That reply is how the peer measures the round-trip time. Upstream's
  // Connection::new_packet does exactly this:
  //
  //     uint16_t outgoing_timestamp_reply = -1;
  //     if ( now - saved_timestamp_received_at < 1000 ) {
  //         outgoing_timestamp_reply = saved_timestamp + ( now - saved_timestamp_received_at );
  //         saved_timestamp = -1;
  //         saved_timestamp_received_at = 0;
  //     }
  //
  // and the peer turns it into its SRTT:
  //
  //     if ( p.timestamp_reply != uint16_t( -1 ) ) {
  //         double R = timestamp_diff( now, p.timestamp_reply );
  //         SRTT = ( 1 - alpha ) * SRTT + alpha * R;
  //     }
  //
  // We used to send 0xffff ("no reply") always, so the peer NEVER measured
  // an RTT and kept its initial SRTT of 1000 ms. Its send interval is
  // SRTT/2, so it replied to every keystroke only every ~500 ms — that was
  // the "every keypress feels very slow" symptom.
  uint16_t tsReply = 0xffff;
  if (_tsRecvValid) {
    uint32_t held = (uint32_t)(millis() - _tsRecvAt);
    if (held < 1000) {
      tsReply = (uint16_t)(_tsRecvStamp + held);   // 16-bit wrap is fine
      // 0xffff means "no reply" to the peer, so it must not be used here.
      // Upstream's Network::timestamp16() bumps it for the same reason.
      if (tsReply == 0xffff) tsReply = 0;
      _tsRecvValid = false;
    }
  }
  uint16_t tsOwn = (uint16_t)(millis() & 0xffff);
  if (tsOwn == 0xffff) tsOwn = 0;   // same rule as upstream
  std::string pt = mosh::ssp::frame_payload(tsOwn, tsReply, frag);

  std::string wire =
      _sess->encrypt(Message(Nonce(_seqOut++ & SEQUENCE_MASK), pt));

  _udp.beginPacket(_useUdpProxy ? _proxyHost : _host,
                   _useUdpProxy ? _proxyPort : _port);
  if (_useUdpProxy) {
    const uint8_t header[6] = {
      _host[0], _host[1], _host[2], _host[3],
      (uint8_t)(_port >> 8), (uint8_t)(_port & 0xff)
    };
    _udp.write(header, sizeof(header));
  }
  _udp.write((const uint8_t*)wire.data(), wire.size());
  _udp.endPacket();
  _lastTxAt = millis();
}

void MoshClient::resize(uint16_t cols, uint16_t rows) {
  _cols = cols;
  _rows = rows;
  _term.init(rows, cols);
  pushUserDiff(mosh::proto::user_resize(cols, rows));
}

void MoshClient::sendKeys(const uint8_t* d, size_t n) {
  if (!d || n == 0) return;
  pushUserDiff(mosh::proto::user_keystroke(std::string((const char*)d, n)));
}

void MoshClient::sendKey(uint8_t c) {
  sendKeys(&c, 1);
}

void MoshClient::poll() {
  // Heartbeat: idempotently re-send the last user diff at its state number
  // every ~200ms, so unacked input keeps being re-driven and the server keeps
  // seeing us. The ACK of the server's screen state is NOT sent from here —
  // it goes out as soon as a frame is received (see poll() below), which is
  // what keeps the server from re-sending the same diff over and over.
  if (millis() - _lastSend > 200) {
    if (_txMtx) xSemaphoreTake(_txMtx, portMAX_DELAY);
    sendUserStateLocked(_lastUserDiff, _userNum);
    _lastSend = millis();
    if (_txMtx) xSemaphoreGive(_txMtx);
  }

  bool needAck = false;
  bool needRender = false;
  int pktBudget = 16;
  while (pktBudget-- > 0 && _udp.parsePacket() > 0) {
    static uint8_t rbuf[Crypto::Session::RECEIVE_MTU];
    int n = _udp.read(rbuf, sizeof(rbuf));
    if (n <= 0) continue;

    try {
      Message m = _sess->decrypt(std::string((const char*)rbuf, (size_t)n));
      // Require TO_CLIENT direction and room for the 4-byte SSP timestamps.
      if (!(m.nonce.val() & DIRECTION_MASK) || m.text.size() <= 14) continue;

      // Remember the peer's timestamp so the next outgoing frame can echo it
      // back — that reply is how the peer measures our round-trip time (see
      // sendUserStateLocked). Without it the peer keeps its initial 1000 ms
      // SRTT and answers every keystroke only every ~250 ms.
      _tsRecvStamp = (uint16_t)(((uint8_t)m.text[0] << 8) | (uint8_t)m.text[1]);
      _tsRecvAt = millis();
      _tsRecvValid = true;
      _lastRxAt = millis();
      // Round-trip sample: how long between our last send and this arrival.
      if (_lastTxAt && _lastRxAt > _lastTxAt) {
        uint32_t r = _lastRxAt - _lastTxAt;
        if (r < 2000) { _rttSum += r; _rttSamples++; }
      }

      const uint8_t* fp = (const uint8_t*)m.text.data() + 4;  // skip BE16 ts x2
      size_t fl = m.text.size() - 4;

      mosh::ssp::Fragment frag;
      if (!mosh::ssp::parse_fragment(fp, fl, frag)) continue;

      int total = _reasm.add(frag);
      if (total < 0) continue;  // not complete yet

      uint8_t* inst = _inflateBuf;   // CAP-byte PSRAM scratch, owned by begin()
      size_t ilen = 0;
      if (!mosh::inflate(_reasm.data(), _reasm.size(), inst,
                         mosh::ssp::Reassembler::CAP, ilen)) {
        continue;
      }

      // The transport instruction carries the state numbers:
      //   field2 old_num — the state this diff is RELATIVE TO (its base)
      //   field3 new_num — the state this diff produces
      //
      // mosh's diffs are computed against a base state and are RELATIVE
      // within a row (CR / BS / CUF), so they are only valid for a client
      // that is sitting on exactly that base state.
      //
      // The server picks the base from its own belief about our screen
      // (assumed_receiver_state), and it may REWIND that belief
      // (TransportSender::attempt_prospective_resend_optimization resets
      // assumed_receiver_state to sent_states.begin() when a resend would be
      // cheaper). It then re-sends the very same diff under a NEW new_num.
      // Observed on the deck:
      //     old=4 new=5  -> the diff is applied, the row reads "ls x"
      //     old=4 new=6  -> the SAME diff again, the row reads "lls x"
      // The second frame is not a retransmit (its new_num differs), so a
      // dedup on new_num does not catch it — but its old_num (4) is BELOW the
      // state we already applied (5), which means the diff replays something
      // we have already consumed.
      //
      // Upstream mosh handles this by keeping a history of states and
      // applying each diff to its exact reference state; we keep a single
      // grid, so the equivalent rule is: apply the diff only when the grid
      // is sitting on the diff's base state.
      uint64_t oldNum = 0, newNum = 0;
      mosh::proto::extract_state_nums(inst, ilen, &oldNum, &newNum);

      bool frameDropped = false;
      bool isDuplicate = false;
      bool rebased = false;
      std::string out;
      mosh::proto::extract_hoststring(inst, ilen, out);

      // Retransmit? mosh's server re-sends an unacked instruction VERBATIM:
      // TransportSender::send_to_receiver keeps `new_num = sent_states.back().num`
      // when the current state equals the last one sent, so a resend carries
      // the SAME old_num AND the SAME new_num.
      //
      // Upstream's client drops those by checking whether it already holds
      // that state:
      //
      //     for (states) if (inst.new_num() == i->num) return;
      //
      // We must do the same. Without it a retransmit reaches the stale-diff
      // path below, gets rebased (a 16 KB snapshot memcpy) and re-applied —
      // pure waste. The deck trace showed 45 rebases out of 91 frames, which
      // is where most of the sluggishness came from.
      if (mosh::proto::is_duplicate_state(newNum, _appliedServerNum)) {
        frameDropped = true;
        isDuplicate = true;
        _dupFrames++;
        // Still process the ack below so the server stops resending.
        _serverNewNum = newNum ? newNum : _serverNewNum;
      } else if (mosh::proto::is_stale_diff(oldNum, _appliedServerNum)) {
        // This diff's base state is older than the state our grid is on: the
        // server rewound its base and is re-sending a diff whose relative
        // moves we have already consumed. Applying it to the current grid
        // would shift the cursor left and rewrite the same text, duplicating
        // the typed characters ("l" -> "ll" -> "lll").
        //
        // Upstream mosh keeps a history of states and applies each diff to
        // its exact reference state. We keep a two-deep ring of snapshots
        // instead: the base we are sitting on, and the one before it.
        //
        // The server's base rewinds by ONE when it re-sends (its
        // attempt_prospective_resend_optimization picks sent_states.front(),
        // the oldest unacked state, which trails our ack by one). The deck
        // trace showed exactly that pattern:
        //
        //     old=60 new=61  APPLY     <- normal
        //     old=60 new=62  REBASE    <- base rewound by one
        //
        // so a diff arrives with old_num == applied (the current snapshot) or
        // old_num == applied - 1 (the previous one). Both are rebasable.
        //
        // The snapshot must SURVIVE the rebase: the server re-sends the
        // same diff until it hears our ack, so a one-shot snapshot meant the
        // second copy found no snapshot, was dropped, and the server sent it
        // again — a livelock that left the grid permanently out of step
        // with the server's (overlapping text, wrong scroll).
        if (_snapOldNum == oldNum && _term.hasSnapshot()) {
          _term.restoreSnapshot();
          _term.feed((const uint8_t*)out.data(), out.size());
          _rebaseFrames++;
          rebased = true;
          if (newNum) _appliedServerNum = newNum;
        } else if (_snapPrevNum == oldNum && _term.hasPrevSnapshot()) {
          // The server rewound one step further: rebase onto the older
          // snapshot instead of dropping the frame.
          _term.restorePrevSnapshot();
          _term.feed((const uint8_t*)out.data(), out.size());
          _rebaseFrames++;
          rebased = true;
          if (newNum) _appliedServerNum = newNum;
        } else {
          // No snapshot for this base — we cannot rebase it, and the grid has
          // already diverged from the server's model. Applying the diff would
          // shift the cursor and rewrite text on top of stale cells.
          //
          // Drop the frame and do NOT clear the grid: the server only sends
          // the cells that CHANGED against its own model, so clearing ours
          // would wipe the screen and the next (partial) diff would not
          // repaint it — the screen would just go blank.
          //
          // Crucially, we also do NOT advance _appliedServerNum: the ack we
          // send must name the last state we actually applied to the grid.
          // Acknowledging a state we dropped tells the server "I have this
          // state", so it stops sending what we missed and the divergence
          // becomes permanent.
          frameDropped = true;
          _dupFrames++;
        }
        // NOTE: _appliedServerNum is deliberately NOT advanced on a dropped
        // frame — it must keep naming the state the grid is really at.
        _serverNewNum = newNum ? newNum : _serverNewNum;
      } else {
        _serverNewNum = newNum ? newNum : _serverNewNum;
        if (!out.empty()) {
          // Snapshot the grid BEFORE applying: it becomes the base state for
          // any later diff that arrives with old_num == the state we are on.
          //
          // The ring keeps the previous base as well, because the server
          // rewinds by one when it re-sends.
          if (oldNum && oldNum != _snapOldNum) {
            _term.saveSnapshot();
            _snapPrevNum = _snapOldNum;
            _snapOldNum = oldNum;
          }
          _term.feed((const uint8_t*)out.data(), out.size());
          if (newNum) {
            _appliedServerNum = newNum;
            _lastAppliedOldNum = oldNum;
          }
        } else if (newNum) {
          // An instruction with no host string (e.g. an empty ack frame): it
          // carries no screen change, but it still advances the state counter.
          _appliedServerNum = newNum;
          _lastAppliedOldNum = oldNum;
        }
      }

      // Wire trace: state numbers and the raw diff bytes. Reveals whether the
      // server is resending a state (old < applied) and whether the diff is
      // relative (BS/CR) or absolute (CUP). Printed AFTER the decision so the
      // verdict matches what actually happened.
      if (_traceWire) {
        char hex[80];
        size_t hn = 0;
        for (size_t i = 0; i < out.size() && hn < sizeof(hex) - 3; i++) {
          static const char* d = "0123456789abcdef";
          hex[hn++] = d[(unsigned char)out[i] >> 4];
          hex[hn++] = d[(unsigned char)out[i] & 15];
        }
        hex[hn] = 0;
        Serial.printf("[wire] old=%llu new=%llu applied=%llu len=%u %s%s\n",
                      (unsigned long long)oldNum, (unsigned long long)newNum,
                      (unsigned long long)_appliedServerNum, (unsigned)out.size(),
                      rebased ? "REBASE" : (frameDropped ? "DROP  " : "APPLY "), hex);
      }

      // field4 ack_num = highest client user_state the server has processed.
      // Drop every pending event up to that point and track it so subsequent
      // outgoing frames carry only unacked events (bounded diff).
      uint64_t newAck = mosh::proto::find_varint(inst, ilen, 4, _lastAckedUserNum);
      if (newAck > _lastAckedUserNum) {
        if (_txMtx) xSemaphoreTake(_txMtx, portMAX_DELAY);
        _lastAckedUserNum = newAck;
        while (!_pendingEvents.empty() && _pendingEvents.front().first <= newAck)
          _pendingEvents.erase(_pendingEvents.begin());
        _lastUserDiff.clear();
        for (auto& ev : _pendingEvents) _lastUserDiff += ev.second;
        if (_txMtx) xSemaphoreGive(_txMtx);
      }

      // Acknowledge the server state IMMEDIATELY.
      //
      // The server's ack_num is what tells it "I have state N, stop resending
      // it". Upstream's client acknowledges the moment it receives a state
      // (networktransport-impl.h: `sender.set_ack_num(received_states.back().num)`)
      // and the ack rides out in the next outgoing packet. We only sent it
      // from the 200 ms heartbeat, so between heartbeats the server kept
      // re-sending the same diff — the deck trace showed the same (old=53,
      // new=55) frame arriving 5 times in a row, and each repeat cost a
      // snapshot rebase (a 16 KB memcpy) plus a re-render. That is the
      // "every keypress feels slow" symptom.
      //
      // Sending an ack per received frame is cheap (the packet is small and
      // the link is idle) and it lets the server advance immediately.
      //
      // The ack value itself is _appliedServerNum — the last state we really
      // applied to the grid (see sendUserStateLocked). Acknowledging a state
      // we dropped would make the server stop sending what we missed.
      // Send an ack for every applied frame AND for duplicate retransmits
      // (we already hold that state, so acking stops the server from resending
      // it repeatedly). Only skip the ack when a frame was genuinely dropped
      // because we missed an earlier state and cannot rebase.
      if (newNum && (!frameDropped || isDuplicate)) {
        needAck = true;
      }

      if (!frameDropped && !out.empty()) {
        // Latency probe: how long between the last outgoing packet and this
        // incoming one. On the deck this is what the user feels.
        if (_lastTxAt) {
          uint32_t now = millis();
          if (now > _lastTxAt) _lastFrameLatency = now - _lastTxAt;
        }
        if (_traceWire) {
          Serial.printf("[lat] frame after %ums (len=%u)\n",
                        (unsigned)_lastFrameLatency, (unsigned)out.size());
        }
        // Ring for each genuine new bell. Incremental ack makes the server's BEL
        // edge-correct, so a rise in _term.bellCount() is exactly one real bell.
        while (_bellSeen < _term.bellCount()) { _bellSeen++; if (_onBell) _onBell(); }

        // Hand host bytes to a downstream emulator. In FULL_REPAINT and
        // SCROLL_REPAINT modes we send a locally reconstructed full frame
        // (drift-free, and BEL-free so it doesn't double-ring); SCROLL_REPAINT
        // additionally prepends "\n" bytes so downstream sees real scrolls.
        // In INCREMENTAL we forward the raw server diff.
        if (_onHostBytes) {
          if (_ack == MOSH_FULL_REPAINT || _ack == MOSH_SCROLL_REPAINT) {
            std::string rp;
            uint32_t scrolls = (_ack == MOSH_SCROLL_REPAINT) ? _term.takeScrollCount() : 0;
            buildRepaint(rp, scrolls);
            _onHostBytes((const uint8_t*)rp.data(), rp.size());
          } else {
            _onHostBytes((const uint8_t*)out.data(), out.size());
          }
        }
      }

      _frames++;
      _connected = true;
      if (!frameDropped) needRender = true;
    } catch (const CryptoException&) {
      // Bad/forged packet — ignore and keep polling.
    }
  }

  if (needAck) {
    if (_txMtx) xSemaphoreTake(_txMtx, portMAX_DELAY);
    sendUserStateLocked(_lastUserDiff, _userNum);
    _lastSend = millis();
    if (_txMtx) xSemaphoreGive(_txMtx);
  }
  if (needRender && _onFrame) _onFrame();
}

// Encode one Unicode codepoint as UTF-8 onto `s`.
static void append_utf8(std::string& s, uint32_t cp) {
  if (cp < 0x80) {
    s.push_back((char)cp);
  } else if (cp < 0x800) {
    s.push_back((char)(0xC0 | (cp >> 6)));
    s.push_back((char)(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    s.push_back((char)(0xE0 | (cp >> 12)));
    s.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back((char)(0x80 | (cp & 0x3F)));
  } else {
    s.push_back((char)(0xF0 | (cp >> 18)));
    s.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
    s.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back((char)(0x80 | (cp & 0x3F)));
  }
}

void MoshClient::buildRepaint(std::string& out, uint32_t scrollsHint) {
  out.clear();
  const uint16_t R = _term.rows(), C = _term.cols();
  // MOSH_SCROLL_REPAINT: nudge the downstream emulator to scroll before we
  // clear its grid. The extra "\n"s are emitted at (R, 1) so each one lands
  // in row R's overflow and drives the downstream's scroll_up path — its
  // scrollback hook fires with the rows about to be discarded, then our
  // "\x1b[2J" wipes the frame and we redraw. Capped at R because more than a
  // full-screen's worth of scrolls can't carry meaningful history anyway (the
  // outgoing rows are already blank in the downstream).
  if (scrollsHint > 0) {
    if (scrollsHint > R) scrollsHint = R;
    char seq[16]; int n = snprintf(seq, sizeof seq, "\x1b[%u;1H", (unsigned)R);
    out.append(seq, n);
    for (uint32_t i = 0; i < scrollsHint; i++) out += '\n';
  }
  out += "\x1b[H\x1b[2J\x1b[m";           // cursor home + clear + reset SGR (dim off)
  char seq[24];
  bool dimOn = false;                     // mirrors the emitted SGR dim state
  for (uint16_t r = 0; r < R; r++) {
    int last = -1;
    for (uint16_t c = 0; c < C; c++) if (_term.cell(r, c) != ' ') last = c;
    int n = snprintf(seq, sizeof seq, "\x1b[%u;1H\x1b[K", (unsigned)(r + 1));
    out.append(seq, n);
    if (last < 0) continue;
    for (int c = 0; c <= last; c++) {
      bool d = _term.cellDim(r, (uint16_t)c);
      if (d != dimOn) { out += d ? "\x1b[2m" : "\x1b[22m"; dimOn = d; }  // grey run toggle
      uint32_t cp = _term.cell(r, (uint16_t)c);
      append_utf8(out, cp ? cp : ' ');
    }
  }
  if (dimOn) out += "\x1b[22m";           // leave SGR clean
  // Restore cursor position + visibility to match the live screen.
  int n = snprintf(seq, sizeof seq, "\x1b[%u;%uH",
                   (unsigned)(_term.cursorRow() + 1), (unsigned)(_term.cursorCol() + 1));
  out.append(seq, n);
  out += _term.cursorVisible() ? "\x1b[?25h" : "\x1b[?25l";
}

void MoshClient::taskTrampoline(void* arg) {
  MoshClient* self = static_cast<MoshClient*>(arg);
  for (;;) {
    self->poll();
    vTaskDelay(3);
  }
}

void MoshClient::beginTask(uint32_t stack, int core) {
  xTaskCreatePinnedToCore(&MoshClient::taskTrampoline, "mosh", stack, this, 5,
                          nullptr, core);
}
