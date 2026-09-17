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
  _lastUserDiff += userDiff;
  sendUserStateLocked(_lastUserDiff, _userNum);
  _lastSend = millis();
  if (_txMtx) xSemaphoreGive(_txMtx);
}

void MoshClient::sendUserStateLocked(const std::string& userDiff, uint64_t newNum) {
  if (!_sess) return;

  const uint64_t ack = (_ack == MOSH_INCREMENTAL) ? _serverNewNum : 0;

  std::string inst =
      mosh::proto::build_client_instruction(2, /*old*/ 0, newNum, ack,
                                            /*throwaway*/ 0, userDiff);

  std::string frag = mosh::ssp::make_fragment(
      _fragId++, 0, true,
      mosh::zlib_store((const uint8_t*)inst.data(), inst.size()));

  std::string pt =
      mosh::ssp::frame_payload((uint16_t)(millis() & 0xffff), 0xffff, frag);

  std::string wire =
      _sess->encrypt(Message(Nonce(_seqOut++ & SEQUENCE_MASK), pt));

  _udp.beginPacket(_host, _port);
  _udp.write((const uint8_t*)wire.data(), wire.size());
  _udp.endPacket();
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
  // Heartbeat/ack: idempotently re-send the last user diff at its state number
  // every ~200ms. This keeps our ack current and re-drives unacked input.
  if (millis() - _lastSend > 200) {
    if (_txMtx) xSemaphoreTake(_txMtx, portMAX_DELAY);
    sendUserStateLocked(_lastUserDiff, _userNum);
    _lastSend = millis();
    if (_txMtx) xSemaphoreGive(_txMtx);
  }

  if (_udp.parsePacket() > 0) {
    static uint8_t rbuf[Crypto::Session::RECEIVE_MTU];
    int n = _udp.read(rbuf, sizeof(rbuf));
    if (n <= 0) return;

    try {
      Message m = _sess->decrypt(std::string((const char*)rbuf, (size_t)n));
      // Require TO_CLIENT direction and room for the 4-byte SSP timestamps.
      if (!(m.nonce.val() & DIRECTION_MASK) || m.text.size() <= 14) return;

      const uint8_t* fp = (const uint8_t*)m.text.data() + 4;  // skip BE16 ts x2
      size_t fl = m.text.size() - 4;

      mosh::ssp::Fragment frag;
      if (!mosh::ssp::parse_fragment(fp, fl, frag)) return;

      int total = _reasm.add(frag);
      if (total < 0) return;  // not complete yet

      uint8_t* inst = _inflateBuf;   // CAP-byte PSRAM scratch, owned by begin()
      size_t ilen = 0;
      if (!mosh::inflate(_reasm.data(), _reasm.size(), inst,
                         mosh::ssp::Reassembler::CAP, ilen)) {
        return;
      }

      _serverNewNum = mosh::proto::find_varint(inst, ilen, 3, _serverNewNum);

      std::string out;
      if (mosh::proto::extract_hoststring(inst, ilen, out) && !out.empty()) {
        _term.feed((const uint8_t*)out.data(), out.size());
        // Hand the raw host bytes (terminal escapes) to a consumer that wants
        // to render with its own emulator (e.g. one with richer glyph support)
        // instead of, or in addition to, the built-in MoshTerminal.
        if (_onHostBytes) _onHostBytes((const uint8_t*)out.data(), out.size());
      }

      _frames++;
      _connected = true;
      if (_onFrame) _onFrame();
    } catch (const CryptoException&) {
      // Bad/forged packet — ignore and keep polling.
    }
  }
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
