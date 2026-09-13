/* Hand-written config.h for the ESP32 mosh port (replaces autotools output).
   See PORTING.md. Only what the crypto layer needs for M1. */
#ifndef MOSH_ESP_CONFIG_H
#define MOSH_ESP_CONFIG_H

/* AES backend: use mbedTLS (hardware AES on ESP32-S3) via ocb_internal.cc. */
#define USE_MBEDTLS_AES 1

/* Everything else (HAVE_ENDIAN_H, HAVE_POSIX_MEMALIGN, HAVE_DECL_BE64TOH, ...)
   is intentionally left undefined so mosh falls back to its portable,
   endianness-neutral / malloc-based implementations. */

#endif
