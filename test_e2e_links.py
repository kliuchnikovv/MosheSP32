"""PlatformIO pre-build script for the native (host) environment.

The host build needs zlib and OpenSSL:
  * zlib     — the inflate() backend (the ESP32 uses the ROM's miniz)
  * OpenSSL  — the OCB-AES backend for the crypto layer (the ESP32 uses
                mbedTLS and the S3's hardware AES)

PlatformIO's build_flags does not take library flags reliably, so they are
added here via the LINKFLAGS/EXTRA_LIBS environment variables.
"""
import os
import sys

Import("env")  # noqa: F821  (injected by PlatformIO)


def _find_lib_dir(name):
    """Return the directory containing lib<name>.dylib, or None."""
    candidates = [
        "/opt/homebrew/lib",
        "/usr/local/lib",
        "/usr/lib",
    ]
    for d in candidates:
        if os.path.exists(os.path.join(d, "lib%s.dylib" % name)) or \
           os.path.exists(os.path.join(d, "lib%s.so" % name)):
            return d
    return None


links = []
for lib in ("z", "crypto"):
    d = _find_lib_dir(lib)
    if d:
        links.append("-L%s" % d)
    links.append("-l%s" % lib)

env.Append(LINKFLAGS=links)
env.Append(PIOPLATFORM_LIB_EXTRA_LDFLAGS=links)

# The native build also needs the OpenSSL/zlib headers.
for inc in ("/opt/homebrew/include", "/usr/local/include"):
    if os.path.isdir(inc):
        env.Append(CPPPATH=[inc])

print("[pre] native links:", " ".join(links))
