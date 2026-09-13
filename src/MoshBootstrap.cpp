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
         String& outPort, String& outKey, const char* moshServerPath) {
  String cmd = String("LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8 ") + moshServerPath +
               " new -s -c 8";

  ssh_session s = ssh_new();
  if (!s) return false;

  uint16_t p = sshPort;
  ssh_options_set(s, SSH_OPTIONS_HOST, host.toString().c_str());
  ssh_options_set(s, SSH_OPTIONS_PORT, &p);
  ssh_options_set(s, SSH_OPTIONS_USER, user);
  long tmo = 12000000;  // 12s
  ssh_options_set(s, SSH_OPTIONS_TIMEOUT_USEC, &tmo);

  if (ssh_connect(s) != SSH_OK) {
    ssh_free(s);
    return false;
  }
  if (ssh_userauth_password(s, nullptr, pass) != SSH_AUTH_SUCCESS) {
    ssh_disconnect(s);
    ssh_free(s);
    return false;
  }

  ssh_channel ch = ssh_channel_new(s);
  if (!ch || ssh_channel_open_session(ch) != SSH_OK) {
    if (ch) ssh_channel_free(ch);
    ssh_disconnect(s);
    ssh_free(s);
    return false;
  }
  if (ssh_channel_request_exec(ch, cmd.c_str()) != SSH_OK) {
    ssh_channel_close(ch);
    ssh_channel_free(ch);
    ssh_disconnect(s);
    ssh_free(s);
    return false;
  }

  String out;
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
    if (ssh_channel_is_eof(ch)) break;
  }

  ssh_channel_close(ch);
  ssh_channel_free(ch);
  ssh_disconnect(s);
  ssh_free(s);

  return parse_connect(out, outPort, outKey);
}

}  // namespace MoshBootstrap

#endif  // __has_include(<libssh/libssh.h>)
