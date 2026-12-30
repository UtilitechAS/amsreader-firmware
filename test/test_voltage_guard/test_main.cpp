/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 */

// Voltage check for bus powered devices. The ranges are the ones used by loop():
// 0.1 cloud, prices and NTP, 0.2 MQTT, 0.35 WiFi.

#include <unity.h>
#include <math.h>

#include "VoltageGuard.h"

void setUp() {}
void tearDown() {}

void test_levels() {
    VoltageGuard g;
    TEST_ASSERT_TRUE(g.isOptimal(3.23f, 0.1f));
    TEST_ASSERT_FALSE(g.isOptimal(3.15f, 0.1f));
    TEST_ASSERT_TRUE(g.isOptimal(3.15f, 0.2f));
    TEST_ASSERT_FALSE(g.isOptimal(3.05f, 0.2f));
    TEST_ASSERT_TRUE(g.isOptimal(3.05f, 0.35f));
    TEST_ASSERT_FALSE(g.isOptimal(2.90f, 0.35f));
}

void test_dip_below_operating_range_is_a_drop() {
    VoltageGuard g;
    g.isOptimal(3.23f, 0.1f);
    TEST_ASSERT_FALSE(g.isOptimal(2.79f, 0.1f));
    TEST_ASSERT_FALSE(g.isOptimal(2.79f, 0.2f));
    TEST_ASSERT_FALSE(g.isOptimal(2.79f, 0.35f));
}

void test_still_active_after_dip() {
    VoltageGuard g;
    g.isOptimal(3.23f, 0.1f);
    g.isOptimal(2.79f, 0.1f);
    TEST_ASSERT_FALSE(g.isOptimal(2.90f, 0.35f));
    TEST_ASSERT_TRUE(g.isOptimal(3.23f, 0.1f));
    TEST_ASSERT_FALSE(g.isOptimal(3.05f, 0.2f));
}

void test_still_active_after_untrusted_reading() {
    float bad[] = {0.0f, 1.9f, 3.45f, NAN};
    for(float v : bad) {
        VoltageGuard g;
        g.isOptimal(3.23f, 0.1f);
        TEST_ASSERT_TRUE(g.isOptimal(v, 0.1f));
        TEST_ASSERT_FALSE(g.isOptimal(2.90f, 0.35f));
    }
}

void test_no_sensor_never_blocks() {
    VoltageGuard g;
    for(int i = 0; i < 100; i++) TEST_ASSERT_TRUE(g.isOptimal(0.0f, 0.01f));
}

void test_divider_reading_low_is_not_locked_out() {
    // Around the lower limit, starting below it
    VoltageGuard g;
    float v[] = {2.78f, 2.82f, 2.79f, 2.81f};
    for(float x : v) TEST_ASSERT_TRUE(g.isOptimal(x, 0.1f));
}

void test_low_start_follows_charging_capacitor() {
    VoltageGuard g;
    TEST_ASSERT_TRUE(g.isOptimal(2.60f, 0.01f));
    TEST_ASSERT_TRUE(g.isOptimal(2.95f, 0.01f));
    TEST_ASSERT_TRUE(g.isOptimal(3.23f, 0.01f));
    TEST_ASSERT_FALSE(g.isOptimal(2.85f, 0.35f));
}

void test_boot_waits_in_operating_range() {
    // setup() waits for the capacitor to charge
    VoltageGuard g;
    TEST_ASSERT_FALSE(g.isOptimal(2.90f, 0.07f));
    TEST_ASSERT_TRUE(g.isOptimal(3.25f, 0.07f));
}

void test_accepted_baseline() {
    // setup() gives up waiting and accepts the current level, also below the operating range
    float levels[] = {2.95f, 2.75f};
    for(float v : levels) {
        VoltageGuard g;
        g.isOptimal(2.85f, 0.07f);
        g.setBaseline(v);
        TEST_ASSERT_TRUE(g.isOptimal(v, 0.01f));
        TEST_ASSERT_FALSE(g.isOptimal(v - 0.15f, 0.1f));
    }
}

void test_baseline_is_capped() {
    VoltageGuard g;
    g.isOptimal(3.39f, 0.1f);
    TEST_ASSERT_TRUE(g.isOptimal(3.22f, 0.1f));
    g.setBaseline(3.39f);
    TEST_ASSERT_TRUE(g.isOptimal(3.22f, 0.1f));
}

int main(int argc, char** argv) {
    UNITY_BEGIN();
    RUN_TEST(test_levels);
    RUN_TEST(test_dip_below_operating_range_is_a_drop);
    RUN_TEST(test_still_active_after_dip);
    RUN_TEST(test_still_active_after_untrusted_reading);
    RUN_TEST(test_no_sensor_never_blocks);
    RUN_TEST(test_divider_reading_low_is_not_locked_out);
    RUN_TEST(test_low_start_follows_charging_capacitor);
    RUN_TEST(test_boot_waits_in_operating_range);
    RUN_TEST(test_accepted_baseline);
    RUN_TEST(test_baseline_is_capped);
    return UNITY_END();
}
