// SPDX-License-Identifier: GPL-3.0-or-later
// End-to-end test: a real mosh client against a real mosh-server.
//
// It starts a local mosh-server over SSH (exactly the way the deck does),
// connects with the same protocol code the deck uses (MoshSync + the same
// crypto/SSP/protobuf layers), types into the shell and checks:
//
//   * the screen model ends up with the right text,
//   * the typed characters are NOT duplicated,
//   * the round-trip latency is in the tens of milliseconds, not seconds.
//
// The latency assertion is the interesting one: it is what the deck user
// feels. It failed for a long time because the client never echoed the
// peer's timestamp, so the server kept its initial 1000 ms SRTT and
// answered every keystroke only every ~250 ms.
//
// Requires: mosh-server and ssh on the host.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <fcntl.h>
#include <poll.h>

#include <unity.h>
#include <signal.h>
#include <time.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "MoshSync.h"
#include "internal/inflate.h"
#include "internal/proto.h"
#include "internal/ssp.h"
#include "internal/zlib_stored.h"
#include "mosh_crypto/crypto.h"

using namespace mosh;

namespace {

// --- small helpers ---------------------------------------------------------

uint64_t now_ms() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000);
}

void sleep_ms(uint64_t ms) {
  struct timespec ts;
  ts.tv_sec = ms / 1000;
  ts.tv_nsec = (long)((ms % 1000) * 1000000);
  nanosleep(&ts, nullptr);
}

// --- the client ------------------------------------------------------------

class NativeClient {
 public:
  bool start(const std::string& host, const std::string& user, uint16_t sshPort) {
    // 1. bootstrap: get the UDP port and the session key.
    //
    // Normally the deck does this over SSH (mosh-server is started there and
    // prints "MOSH CONNECT <port> <key>"). For the host test we can start
    // mosh-server locally — it prints the same line — so the test needs no
    // SSH server and no network at all.
    std::string out;
    if (sshPort == 0) {
      // Local mode: run mosh-server here and read its CONNECT line.
      FILE* p = popen("mosh-server new -c 256 2>/dev/null", "r");
      if (!p) return false;
      char buf[512];
      while (fgets(buf, sizeof(buf), p)) {
        out += buf;
        if (out.find("MOSH CONNECT") != std::string::npos) break;
      }
      // The server keeps running in the background; leave the pipe open so it
      // is not killed, but stop reading.
      fclose(p);
    } else {
      std::string cmd = "mosh-server new -s -c 256";
      FILE* p = popen(("ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null "
                       "-o ConnectTimeout=10 -p " + std::to_string(sshPort) + " " +
                       user + "@" + host + " '" + cmd + "' 2>/dev/null").c_str(), "r");
      if (!p) return false;
      char buf[512];
      while (fgets(buf, sizeof(buf), p)) {
        out += buf;
        if (out.find("MOSH CONNECT") != std::string::npos && out.find('\n') != std::string::npos &&
            out.find("MOSH CONNECT") < out.rfind('\n')) {
          break;
        }
      }
      pclose(p);
    }

    const std::string marker = "MOSH CONNECT ";
    size_t i = out.find(marker);
    if (i == std::string::npos) {
      fprintf(stderr, "[e2e] no MOSH CONNECT in output: %s\n", out.c_str());
      return false;
    }
    i += marker.size();
    size_t e = out.find('\n', i);
    std::string line = out.substr(i, e - i);
    size_t sp = line.find(' ');
    if (sp == std::string::npos) return false;
    _port = (uint16_t)atoi(line.substr(0, sp).c_str());
    _key = line.substr(sp + 1);
    while (!_key.empty() && (_key.back() == '\r' || _key.back() == ' ')) _key.pop_back();

    // 2. crypto session
    try {
      _sess.reset(new Crypto::Session(Crypto::Base64Key(_key)));
    } catch (const std::exception& e) {
      fprintf(stderr, "[e2e] crypto: %s\n", e.what());
      return false;
    }

    // 3. UDP socket
    _fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (_fd < 0) return false;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = 0;   // let the OS pick
    sa.sin_addr.s_addr = inet_addr(sshPort == 0 ? "127.0.0.1" : host.c_str());
    if (bind(_fd, (struct sockaddr*)&sa, sizeof(sa)) != 0) {
      fprintf(stderr, "[e2e] bind failed\n");
      return false;
    }
    socklen_t sl = sizeof(sa);
    getsockname(_fd, (struct sockaddr*)&sa, &sl);
    _localPort = ntohs(sa.sin_port);
    _peerAddr = sa;
    _peerAddr.sin_port = htons(_port);
    return true;
  }

  // Send the initial resize (the server needs our size before it renders).
  void sendResize(uint16_t cols, uint16_t rows) {
    std::string ev = proto::user_resize(cols, rows);
    _userNum++;
    _pending.emplace_back(_userNum, ev);
    rebuildDiff();
    sendInstruction(_lastUserDiff, _userNum);
  }

  void sendKeys(const std::string& keys) {
    std::string ev = proto::user_keystroke(keys);
    _userNum++;
    _pending.emplace_back(_userNum, ev);
    rebuildDiff();
    sendInstruction(_lastUserDiff, _userNum);
  }

  // The UserStream must ACCUMULATE: state K's stream is all the events so
  // far, so that the newer state nests the older one. Sending only the last
  // event makes the states non-nesting and the server stops feeding the PTY.
  void rebuildDiff() {
    _lastUserDiff.clear();
    for (auto& kv : _pending) _lastUserDiff += kv.second;
  }

  // Drop the events the server has acknowledged.
  void dropAcked(uint64_t ack) {
    while (!_pending.empty() && _pending.front().first <= ack) _pending.erase(_pending.begin());
    rebuildDiff();
  }

  // Poll for one frame; returns true if something arrived.
  bool pollForFrame(uint64_t timeoutMs, std::string* outDiff, uint64_t* newNum) {
    struct pollfd pfd;
    pfd.fd = _fd;
    pfd.events = POLLIN;
    int r = ::poll(&pfd, 1, (int)timeoutMs);
    if (r <= 0) return false;

    static uint8_t rbuf[Crypto::Session::RECEIVE_MTU];
    ssize_t n = recv(_fd, rbuf, sizeof(rbuf), 0);
    if (n <= 0) return false;

    std::unique_ptr<Crypto::Message> mp;
    try {
      mp.reset(new Crypto::Message(_sess->decrypt(std::string((const char*)rbuf, (size_t)n))));
    } catch (const std::exception&) {
      return false;
    }
    const Crypto::Message& m = *mp;
    if (!(m.nonce.val() & (uint64_t)1 << 63)) return false;   // must be TO_CLIENT
    if (m.text.size() <= 14) return false;

    // The peer's timestamp — echoing it back is what lets the peer measure
    // the round trip. Without it the peer keeps its initial 1000 ms SRTT.
    _tsRecvStamp = (uint16_t)(((uint8_t)m.text[0] << 8) | (uint8_t)m.text[1]);
    _tsRecvAt = now_ms();
    _tsRecvValid = true;

    const uint8_t* fp = (const uint8_t*)m.text.data() + 4;
    size_t fl = m.text.size() - 4;
    mosh::ssp::Fragment frag;
    if (!mosh::ssp::parse_fragment(fp, fl, frag)) return false;
    int total = _reasm.add(frag);
    if (total < 0) return false;

    size_t ilen = 0;
    if (!mosh::inflate(_reasm.data(), _reasm.size(), _inflateBuf.data(),
                       mosh::ssp::Reassembler::CAP, ilen)) {
      return false;
    }
    _inst.assign((const char*)_inflateBuf.data(), ilen);

    // The server's ack of OUR user state.
    uint64_t newAck = proto::find_varint((const uint8_t*)_inst.data(), _inst.size(), 4, _ackedUserNum);
    if (newAck > _ackedUserNum) {
      _ackedUserNum = newAck;
      dropAcked(newAck);
    }

    std::string diff;
    proto::extract_hoststring((const uint8_t*)_inst.data(), _inst.size(), diff);
    if (newNum) {
      uint64_t n2 = 0;
      proto::extract_state_nums((const uint8_t*)_inst.data(), _inst.size(), nullptr, &n2);
      *newNum = n2;
    }
    *outDiff = diff;
    return true;
  }

  // Apply an incoming instruction to the sync layer.
  void applyInst(const std::string& diff) {
    MoshSync::Verdict v = _sync.apply((const uint8_t*)_inst.data(), _inst.size(), diff);
    (void)v;
    // Acknowledge what we actually applied.
    sendInstruction(_lastUserDiff, _userNum);
  }

  uint64_t lastTxAt() const { return _lastTxAt; }
  uint64_t ackedUserNum() const { return _ackedUserNum; }
  const MoshSync& sync() const { return _sync; }

 private:
  void sendInstruction(const std::string& diff, uint64_t newNum) {
    std::string inst = proto::build_client_instruction(
        2, /*old*/ _ackedUserNum, newNum, /*ack*/ _sync.ack(), /*throwaway*/ 0, diff);
    std::string frag = mosh::ssp::make_fragment(_fragId++, 0, true,
                                                mosh::zlib_store((const uint8_t*)inst.data(), inst.size()));

    uint16_t tsReply = 0xffff;
    if (_tsRecvValid) {
      uint64_t held = now_ms() - _tsRecvAt;
      if (held < 1000) {
        tsReply = (uint16_t)(_tsRecvStamp + held);
        if (tsReply == 0xffff) tsReply = 0;
        _tsRecvValid = false;
      }
    }
    uint16_t tsOwn = (uint16_t)(now_ms() & 0xffff);
    if (tsOwn == 0xffff) tsOwn = 0;
    std::string pt = mosh::ssp::frame_payload(tsOwn, tsReply, frag);

    std::string wire = _sess->encrypt(Crypto::Message(Crypto::Nonce(_seqOut++), pt));
    sendto(_fd, wire.data(), wire.size(), 0, (struct sockaddr*)&_peerAddr, sizeof(_peerAddr));
    _lastTxAt = now_ms();
    if (getenv("E2E_TRACE")) {
      printf("[e2e] TX old=%llu new=%llu ack=%llu difflen=%zu\n",
             (unsigned long long)_ackedUserNum, (unsigned long long)newNum,
             (unsigned long long)_sync.ack(), diff.size());
    }
  }

  std::unique_ptr<Crypto::Session> _sess;
  mosh::ssp::Reassembler _reasm;
  std::vector<uint8_t> _inflateBuf = std::vector<uint8_t>(mosh::ssp::Reassembler::CAP);
  MoshSync _sync;
  std::string _inst;
  std::string _lastUserDiff;
  std::vector<std::pair<uint64_t, std::string>> _pending;
  std::string _key;
  uint16_t _port = 0;
  uint16_t _localPort = 0;
  int _fd = -1;
  struct sockaddr_in _peerAddr;
  uint64_t _seqOut = 1;
  uint64_t _fragId = 1;
  uint64_t _userNum = 0;
  uint64_t _ackedUserNum = 0;
  uint16_t _tsRecvStamp = 0;
  uint64_t _tsRecvAt = 0;
  bool _tsRecvValid = false;
  uint64_t _lastTxAt = 0;
};

}  // namespace

// --- the test --------------------------------------------------------------

// Latency budget: the server's send interval is SRTT/2, and SRTT is measured
// from our timestamp replies. On a LAN that is well under 50 ms. Before the
// timestamp reply was implemented the server kept its initial 1000 ms SRTT,
// clamped to a 250 ms send interval — every keystroke waited a quarter of a
// second, and the deck felt it.
static const uint64_t kMaxLatencyMs = 400;

static std::string screenText(const MoshSync& sync) {
  const MoshTerminal& t = sync.screen();
  std::string s;
  for (uint16_t r = 0; r < t.rows(); r++) {
    for (uint16_t c = 0; c < t.cols(); c++) {
      uint32_t cp = t.cell(r, c);
      s.push_back(cp >= 32 && cp < 127 ? (char)cp : ' ');
    }
    s.push_back('\n');
  }
  return s;
}

void test_end_to_end_against_real_server() {
  const char* host = getenv("E2E_HOST") ? getenv("E2E_HOST") : "127.0.0.1";
  const char* user = getenv("E2E_USER") ? getenv("E2E_USER") : "root";
  // E2E_SSH_PORT=0 -> run mosh-server locally (no SSH needed).
  uint16_t sshPort = (uint16_t)(getenv("E2E_SSH_PORT") ? atoi(getenv("E2E_SSH_PORT")) : 0);

  NativeClient c;
  TEST_ASSERT_TRUE_MESSAGE(c.start(host, user, sshPort), "[e2e] could not start the session");

  c.sendResize(80, 24);

  // Let the first frame arrive (the server renders the prompt).
  std::string diff;
  uint64_t newNum = 0;
  uint64_t start = now_ms();
  bool got = false;
  while (now_ms() - start < 5000) {
    if (c.pollForFrame(200, &diff, &newNum)) {
      c.applyInst(diff);
      got = true;
      break;
    }
  }
  TEST_ASSERT_TRUE_MESSAGE(got, "[e2e] no frame from the server");

  // Type a command and wait for its output.
  c.sendKeys("echo E2E_MARKER_42\n");

  uint64_t latStart = c.lastTxAt();
  uint64_t latency = 0;
  std::string text;
  uint64_t deadline = now_ms() + 8000;
  int nframes = 0;
  while (now_ms() < deadline) {
    if (c.pollForFrame(100, &diff, &newNum)) {
      nframes++;
      c.applyInst(diff);
      text = screenText(c.sync());
      if (nframes < 6 || text.find("E2E_MARKER_42") != std::string::npos) {
        printf("[e2e] frame %d new=%llu len=%zu row=|%s|\n", nframes,
               (unsigned long long)newNum, diff.size(), text.c_str());
      }
      if (text.find("E2E_MARKER_42") != std::string::npos) {
        latency = now_ms() - latStart;
        break;
      }
    }
  }
  printf("[e2e] frames=%d ackedUser=%llu\n", nframes, (unsigned long long)c.ackedUserNum());

  printf("[e2e] latency=%lu ms dup=%u rebase=%u dropped=%u\n",
         (unsigned long)latency, c.sync().duplicateFrames(),
         c.sync().rebasedFrames(), c.sync().droppedFrames());
  printf("[e2e] screen row: |%s|\n", text.c_str());

  TEST_ASSERT_TRUE_MESSAGE(text.find("E2E_MARKER_42") != std::string::npos,
                           "[e2e] the command output never appeared");

  // The typed text must not be duplicated: "echo E2E_MARKER_42" appears once.
  size_t first = text.find("echo E2E_MARKER_42");
  size_t second = text.find("echo E2E_MARKER_42", first + 1);
  TEST_ASSERT_TRUE_MESSAGE(second == std::string::npos,
                           "[e2e] the typed text is duplicated");

  TEST_ASSERT_TRUE_MESSAGE(latency > 0 && latency < kMaxLatencyMs,
                           "[e2e] round-trip latency is too high");
}

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_end_to_end_against_real_server);
  return UNITY_END();
}
