/*
    Mosh: the mobile shell — ESP32 port of prng.h
    Original Copyright 2012 Keith Winstein, GPLv3+ (see PORTING.md).

    Upstream reads /dev/urandom via std::ifstream. On ESP32 there is no
    /dev/urandom; we use the SoC hardware RNG (esp_fill_random / esp_random),
    which is a true HW RNG once RF (WiFi/BT) is enabled. Same public API.
*/

#ifndef PRNG_HPP
#define PRNG_HPP

#include <string>
#include <stdint.h>
#include <stddef.h>

#include "crypto.h"

#include <esp_random.h>

using namespace Crypto;

class PRNG {
private:
  /* unimplemented to satisfy -Weffc++ */
  PRNG( const PRNG & );
  PRNG & operator=( const PRNG & );

public:
  PRNG() {}

  void fill( void *dest, size_t size ) {
    if ( 0 == size ) {
      return;
    }
    esp_fill_random( dest, size );
  }

  uint8_t uint8() {
    uint8_t x;
    fill( &x, 1 );
    return x;
  }

  uint32_t uint32() {
    uint32_t x;
    fill( &x, 4 );
    return x;
  }

  uint64_t uint64() {
    uint64_t x;
    fill( &x, 8 );
    return x;
  }
};

#endif
