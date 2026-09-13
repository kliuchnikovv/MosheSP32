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
#ifndef MOSHE_MOSHBOOTSTRAP_H
#define MOSHE_MOSHBOOTSTRAP_H

// MoshBootstrap — optional SSH bootstrap for MosheSP32. SSHes into a host
// (typically the mac a mosh terminal deck talks to), runs `mosh-server new`
// non-interactively, and parses the `MOSH CONNECT <port> <key>` line it
// prints so the caller can hand port+key to MoshClient::begin().
//
// This module needs LibSSH-ESP32 (https://github.com/ewpa/LibSSH-ESP32) as a
// project dependency. It is entirely guarded by `#if __has_include(<libssh/
// libssh.h>)` so that a project which does NOT depend on LibSSH-ESP32 can
// still build the rest of MosheSP32 unchanged (this header compiles out to
// nothing, and MoshBootstrap::run simply does not exist).
//
// Caller is responsible for calling `libssh_begin()` (from libssh_esp32.h)
// exactly once, before the first MoshBootstrap::run() call — MosheSP32 does
// not call it for you, since it is a global, one-time, ESP-only setup step.

#if __has_include(<libssh/libssh.h>)

#include <Arduino.h>
#include <IPAddress.h>

namespace MoshBootstrap {

// SSH into `host:sshPort` as `user`/`pass`, run
//   LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8 <moshServerPath> new -s -c 8
// and parse the resulting "MOSH CONNECT <port> <key>" line from stdout.
// `moshServerPath` defaults to "mosh-server" (relies on PATH); pass an
// absolute path (e.g. "/opt/homebrew/bin/mosh-server") for a non-interactive
// SSH session, which typically does not source the shell's Homebrew PATH.
// Returns true and fills outPort/outKey on success.
bool run(IPAddress host, uint16_t sshPort, const char* user, const char* pass,
         String& outPort, String& outKey,
         const char* moshServerPath = "mosh-server");

}  // namespace MoshBootstrap

#endif  // __has_include(<libssh/libssh.h>)

#endif  // MOSHE_MOSHBOOTSTRAP_H
