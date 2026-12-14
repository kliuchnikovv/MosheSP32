/* Hand-written config.h for the ESP32 mosh port (replaces autotools output).
   See PORTING.md. Only what the crypto layer needs for M1. */
#ifndef MOSH_ESP_CONFIG_H
#define MOSH_ESP_CONFIG_H

/* AES backend: use mbedTLS (hardware AES on ESP32-S3) via ocb_internal.cc.
   On a host build (the native test suite) there is no mbedTLS, so use
   OpenSSL instead — the same OCB-AES construction, and it lets the
   end-to-end test speak the real protocol to a real mosh-server. */
#if defined(ARDUINO)
#define USE_MBEDTLS_AES 1
#else
#define USE_OPENSSL_AES 1
#endif

/* Everything else (HAVE_ENDIAN_H, HAVE_POSIX_MEMALIGN, HAVE_DECL_BE64TOH, ...)
   is intentionally left undefined so mosh falls back to its portable,
   endianness-neutral / malloc-based implementations. */

#endif
