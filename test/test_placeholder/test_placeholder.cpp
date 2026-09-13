#include <unity.h>

// Placeholder test — proves Unity harness works on native platform.
// Remove when real tests land.

void test_sanity(void) {
    TEST_ASSERT_TRUE(true);
}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_sanity);
    return UNITY_END();
}
