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
#include "MoshBootstrap.h"

#if __has_include(<libssh/libssh.h>)

#include <libssh_esp32.h>
#include <libssh/libssh.h>

namespace MoshBootstrap {

// Parse "MOSH CONNECT <port> <key>" out of the mosh-server stdout capture.
// Ported verbatim (logic-for-logic) from src/mosh/m6/main.cpp parse_connect().
static bool parse_connect(const String& out, String& port, String& key) {
  int i = out.indexOf("MOSH CONNECT ");
  if (i < 0) return false;
  int s = i + 13, e = out.indexOf('\n', s);
  String rest = e < 0 ? out.substring(s) : out.substring(s, e);
  rest.trim();
  int sp = rest.indexOf(' ');
  if (sp < 0) return false;
  port = rest.substring(0, sp);
  key = rest.substring(sp + 1);
  key.trim();
  return port.length() && key.length() == 22;
}

bool run(IPAddress host, uint16_t sshPort, const char* user, const char* pass,
         String& outPort, String& outKey, const char* moshServerPath,
         int preconnectedFd, void (*hsLock)(), void (*hsUnlock)(),
         const std::vector<std::string>& extraEnvs) {
  // -c 256: mosh must run its terminal in 256-colour mode so it preserves the
  // grey foregrounds (256-colour index 8 / grey ramp) that the deck renders as a
  // dither. With -c 8 mosh collapses fg=8 (zsh-autosuggestions) to the default
  // colour, so the client never sees it as grey. The panel is B/W, so the extra
  // colour info is only used for dim/grey detection — no downside.
  // SSH's non-interactive shell may not load the user's Homebrew PATH. Add
  // common Homebrew and Linux locations explicitly so the same deck build can
  // bootstrap against macOS and Linux hosts. Pick a UTF-8 locale that is
  // actually installed on the remote host (e.g. C.utf8 on Raspberry Pi OS).
  String cmd =
      String("PATH=/opt/homebrew/bin:/usr/local/bin:/usr/bin:/bin:$PATH; export PATH; "
      "DECK_UTF8_LOCALE=$(locale -a 2>/dev/null | grep -iE '^(C|en_US)\\.utf-?8$' | head -n 1); "
      "if [ -z \"$DECK_UTF8_LOCALE\" ]; then DECK_UTF8_LOCALE=en_US.UTF-8; fi; "
      "export LANG=\"$DECK_UTF8_LOCALE\" LC_ALL=\"$DECK_UTF8_LOCALE\"; exec ") +
      moshServerPath + " new -s -c 256";
  // Set env for the user's shell under mosh. Earlier we tried `-l NAME=VALUE`
  // (mosh-server locale forwarding), but that filters out non-standard LC_*
  // variables on at least some builds — the deck's LC_DECK et al. never
  // reached the shell. Workaround: use mosh-server's `-- COMMAND` to run the
  // shell wrapped in `env VAR=VAL $SHELL -l`, which bypasses that filter.
  if (!extraEnvs.empty()) {
    // Wrap the shell launch in `/bin/sh -c` so $SHELL gets expanded on the
    // remote side (mosh-server exec's `--` args directly without shell
    // interpretation, so a bare `"$SHELL"` would try to exec that literal
    // string). Build the inner command as a double-quoted sh -c payload with
    // single-quoted env values inside — sh handles single quotes verbatim, so
    // values with spaces survive without expansion.
    cmd += " -- /bin/sh -c \"exec env";
    for (const auto& kv : extraEnvs) {
      cmd += " '";
      for (char c : kv) {
        if (c == '\'') cmd += "'\\''";
        else cmd += c;
      }
      cmd += "'";
    }
    cmd += " \\\"\\$SHELL\\\" -l\"";
  }
  Serial.printf("[boot] mosh-server cmd: %s\r\n", cmd.c_str());

  ssh_session s = ssh_new();
  if (!s) { Serial.println("[boot] ssh_new failed"); return false; }

  uint16_t p = sshPort;
  ssh_options_set(s, SSH_OPTIONS_HOST, host.toString().c_str());
  ssh_options_set(s, SSH_OPTIONS_PORT, &p);
  ssh_options_set(s, SSH_OPTIONS_USER, user);
  long tmo = 12000000;  // 12s
  ssh_options_set(s, SSH_OPTIONS_TIMEOUT_USEC, &tmo);
  // Prefer fast Curve25519 / Ed25519 / ChaCha20-Poly1305 / AES128-CTR to cut
  // handshake CPU time on the 240 MHz ESP32-S3, keeping standard fallbacks.
  ssh_options_set(s, SSH_OPTIONS_KEY_EXCHANGE,
                  "curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256,diffie-hellman-group14-sha256");
  ssh_options_set(s, SSH_OPTIONS_CIPHERS_C_S,
                  "chacha20-poly1305@openssh.com,aes128-ctr,aes128-gcm@openssh.com,aes256-ctr");
  ssh_options_set(s, SSH_OPTIONS_CIPHERS_S_C,
                  "chacha20-poly1305@openssh.com,aes128-ctr,aes128-gcm@openssh.com,aes256-ctr");
  ssh_options_set(s, SSH_OPTIONS_HOSTKEYS,
                  "ssh-ed25519,ecdsa-sha2-nistp256,rsa-sha2-512,rsa-sha2-256");
  ssh_options_set(s, SSH_OPTIONS_COMPRESSION, "no");

  // Route the TCP through a tunnel: if the caller pre-connected the socket
  // (e.g. via the Tailscale WG stack), give libssh that fd so it skips its own
  // connect() and just runs the SSH protocol over it.
  if (preconnectedFd >= 0) {
    socket_t sfd = (socket_t)preconnectedFd;
    ssh_options_set(s, SSH_OPTIONS_FD, &sfd);
  }

  uint32_t tc = millis();
  Serial.printf("[boot] ssh_connect %s:%u (fd=%d) ...\n", host.toString().c_str(), p, preconnectedFd);
  // Serialize the SSH key exchange (SHA-heavy) against a concurrent DERP TLS
  // handshake — one hardware SHA, and the second esp-sha alloc fails otherwise.
  if (hsLock) hsLock();
  int rc = ssh_connect(s);
  if (hsUnlock) hsUnlock();
  if (rc != SSH_OK) {
    Serial.printf("[boot] ssh_connect FAIL rc=%d after %ums: %s\n",
                  rc, (unsigned)(millis() - tc), ssh_get_error(s));
    ssh_free(s);
    return false;
  }
  Serial.printf("[boot] ssh_connect OK in %ums\n", (unsigned)(millis() - tc));
  if (ssh_userauth_password(s, nullptr, pass) != SSH_AUTH_SUCCESS) {
    Serial.printf("[boot] auth FAIL: %s\n", ssh_get_error(s));
    ssh_disconnect(s);
    ssh_free(s);
    return false;
  }
  Serial.println("[boot] auth OK");

  ssh_channel ch = ssh_channel_new(s);
  if (!ch || ssh_channel_open_session(ch) != SSH_OK) {
    Serial.println("[boot] channel open FAIL");
    if (ch) ssh_channel_free(ch);
    ssh_disconnect(s);
    ssh_free(s);
    return false;
  }
  if (ssh_channel_request_exec(ch, cmd.c_str()) != SSH_OK) {
    Serial.printf("[boot] exec FAIL: %s\n", ssh_get_error(s));
    ssh_channel_close(ch);
    ssh_channel_free(ch);
    ssh_disconnect(s);
    ssh_free(s);
    return false;
  }
  Serial.println("[boot] exec sent, reading mosh-server output ...");

  String out;
  String err;
  char buf[257];
  uint32_t t0 = millis();
  while (millis() - t0 < 10000) {
    if (!ssh_channel_is_open(ch)) break;
    int n = ssh_channel_read_timeout(ch, buf, 256, 0, 200);
    if (n > 0) {
      buf[n] = 0;
      out += buf;
    } else if (n == SSH_ERROR) {
      break;
    }
    // Remote command errors (for example, mosh-server not found) are written
    // to stderr. Drain that stream too so bootstrap failures expose the actual
    // remote diagnostic instead of only reporting an empty stdout capture.
    n = ssh_channel_read_timeout(ch, buf, 256, 1, 200);
    if (n > 0) {
      buf[n] = 0;
      err += buf;
    } else if (n == SSH_ERROR) {
      break;
    }
    if (ssh_channel_is_eof(ch)) break;
  }

  ssh_channel_close(ch);
  ssh_channel_free(ch);
  ssh_disconnect(s);
  ssh_free(s);

  bool ok = parse_connect(out, outPort, outKey);
  Serial.printf("[boot] read %d bytes, parse=%s\n", (int)out.length(), ok ? "OK" : "FAIL");
  if (!ok && out.length()) {
    Serial.print("[boot] raw: ");
    Serial.println(out.substring(0, out.length() < 200 ? out.length() : 200));
  }
  if (err.length()) {
    Serial.print("[boot] stderr: ");
    Serial.println(err.substring(0, err.length() < 500 ? err.length() : 500));
  }
  return ok;
}

}  // namespace MoshBootstrap

#endif  // __has_include(<libssh/libssh.h>)
