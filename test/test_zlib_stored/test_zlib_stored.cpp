#include <unity.h>
#include <string>
#include <zlib.h>          // host zlib as the oracle (uncompress)
#include "internal/zlib_stored.h"

void test_roundtrips_via_real_zlib() {
  const char* msg = "hello mosh stored block";
  std::string z = mosh::zlib_store((const uint8_t*)msg, strlen(msg));
  unsigned char out[128]; uLongf outlen = sizeof(out);
  int rc = uncompress(out, &outlen, (const Bytef*)z.data(), z.size());
  TEST_ASSERT_EQUAL(Z_OK, rc);
  TEST_ASSERT_EQUAL(strlen(msg), outlen);
  TEST_ASSERT_EQUAL_MEMORY(msg, out, outlen);
}
void test_adler32_matches_zlib() {
  const char* m = "abc";
  TEST_ASSERT_EQUAL_UINT32(::adler32(1, (const Bytef*)m, 3), mosh::adler32((const uint8_t*)m,3));
}
void setup(){} void loop(){}
int main(){ UNITY_BEGIN(); RUN_TEST(test_roundtrips_via_real_zlib); RUN_TEST(test_adler32_matches_zlib); return UNITY_END(); }
