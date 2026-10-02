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
#include <string>
#include <vector>

namespace MoshBootstrap {

// SSH into `host:sshPort` as `user`/`pass`, run
//   LANG=en_US.UTF-8 LC_ALL=en_US.UTF-8 <moshServerPath> new -s -c 256
// and parse the resulting "MOSH CONNECT <port> <key>" line from stdout.
// `moshServerPath` defaults to "mosh-server" (relies on PATH); pass an
// absolute path (e.g. "/opt/homebrew/bin/mosh-server") for a non-interactive
// SSH session, which typically does not source the shell's Homebrew PATH.
// Returns true and fills outPort/outKey on success.
//
// `preconnectedFd`: if >= 0, an ALREADY-CONNECTED TCP socket to host:sshPort is
// handed to libssh via SSH_OPTIONS_FD instead of libssh doing its own connect().
// Use this to route the SSH bootstrap through a VPN/tunnel stack (e.g. a
// Tailscale WG netif) whose handshake a cold connect() would not trigger. libssh
// takes ownership of the fd and closes it on ssh_free(). Default -1 = libssh
// connects to host:sshPort itself (plain LAN/Internet path).
// `hsLock`/`hsUnlock`: optional callbacks wrapped tightly around ssh_connect()
// (the SSH key exchange — the SHA-heavy phase). Use them to serialize this KEX
// against another hardware-SHA user (e.g. a DERP TLS handshake) on chips with a
// single SHA accelerator, so the second esp-sha DMA-buffer alloc doesn't fail.
// `extraEnvs`: each item "KEY=VALUE" is passed to mosh-server as `-l KEY=VALUE`,
// which sets it in the child shell's environment. sshd's AcceptEnv does NOT
// cover mosh (sshd only forwards env to the bootstrap command, not to the
// mosh-server UDP child), so this is how a caller propagates e.g. LC_DECK or a
// per-connection session name to the user's shell under mosh.
bool run(IPAddress host, uint16_t sshPort, const char* user, const char* pass,
         String& outPort, String& outKey,
         const char* moshServerPath = "mosh-server",
         int preconnectedFd = -1,
         void (*hsLock)() = nullptr, void (*hsUnlock)() = nullptr,
         const std::vector<std::string>& extraEnvs = {});

}  // namespace MoshBootstrap

#endif  // __has_include(<libssh/libssh.h>)

#endif  // MOSHE_MOSHBOOTSTRAP_H
