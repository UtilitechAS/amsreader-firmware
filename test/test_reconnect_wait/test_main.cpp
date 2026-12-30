/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 */

// When a bus powered device without network may try to connect.
// connectToNetwork() asks every 10 seconds.

#include <unity.h>

#include "ReconnectWait.h"

void setUp() {}
void tearDown() {}

// Seconds until the first attempt, or -1 if there is none within `limit` seconds
static int firstAttempt(ReconnectWait& w, uint32_t start, bool optimal, bool sufficient, int limit) {
    for(int s = 0; s <= limit; s += 10) {
        if(w.mayConnect(start + s * 1000, optimal, sufficient)) return s;
    }
    return -1;
}

void test_optimal_connects_at_once() {
    ReconnectWait w;
    TEST_ASSERT_TRUE(firstAttempt(w, 5000, true, true, 600) == 0);
}

void test_low_voltage_connects_after_wait() {
    ReconnectWait w;
    TEST_ASSERT_TRUE(firstAttempt(w, 5000, false, true, 600) == 60);
}

void test_too_low_voltage_keeps_waiting() {
    ReconnectWait w;
    TEST_ASSERT_TRUE(firstAttempt(w, 5000, false, false, 600) == -1);
}

void test_connects_when_too_low_voltage_recovers() {
    ReconnectWait w;
    TEST_ASSERT_TRUE(firstAttempt(w, 0, false, false, 120) == -1);
    TEST_ASSERT_TRUE(w.mayConnect(130000, false, true));
}

void test_optimal_during_wait_connects_at_once() {
    ReconnectWait w;
    TEST_ASSERT_FALSE(w.mayConnect(0, false, true));
    TEST_ASSERT_TRUE(w.mayConnect(10000, true, true));
}

void test_failed_attempts_are_paced() {
    ReconnectWait w;
    int attempts = 0;
    for(uint32_t t = 0; t <= 600000; t += 10000) {
        if(w.mayConnect(t, false, true)) attempts++;
    }
    TEST_ASSERT_TRUE(attempts >= 8 && attempts <= 10);
}

void test_new_outage_gets_full_wait() {
    ReconnectWait w;
    w.mayConnect(0, false, true);
    w.reset();
    TEST_ASSERT_TRUE(firstAttempt(w, 3600000, false, true, 600) == 60);
}

void test_millis_overflow() {
    ReconnectWait w;
    TEST_ASSERT_TRUE(firstAttempt(w, 0xFFFFFFFFu - 25000, false, true, 600) == 60);
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_optimal_connects_at_once);
    RUN_TEST(test_low_voltage_connects_after_wait);
    RUN_TEST(test_too_low_voltage_keeps_waiting);
    RUN_TEST(test_connects_when_too_low_voltage_recovers);
    RUN_TEST(test_optimal_during_wait_connects_at_once);
    RUN_TEST(test_failed_attempts_are_paced);
    RUN_TEST(test_new_outage_gets_full_wait);
    RUN_TEST(test_millis_overflow);
    return UNITY_END();
}
