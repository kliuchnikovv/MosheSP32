// MosheSP32 optional-module smoke test — build-verifies MoshBootstrap
// compiles and links against LibSSH-ESP32 (via `pio ci --lib=.` with
// LibSSH-ESP32 in lib_deps). Not flashed as part of normal firmware.
#include <MosheSP32.h>
#include <libssh_esp32.h>

void setup() {
  Serial.begin(115200);
  delay(1500);

  libssh_begin();

  String port, key;
  bool ok = MoshBootstrap::run(IPAddress(192, 168, 0, 215), 22, "user", "pass",
                                port, key, "/opt/homebrew/bin/mosh-server");
  (void)ok;

  Serial.println("smoke_ssh build ok");
}

void loop() {}
