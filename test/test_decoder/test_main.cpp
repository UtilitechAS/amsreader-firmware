/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 *
 * Decoder unit tests — run on native with: pio test -e native
 */

#include <unity.h>
#include "HdlcParser.h"
#include "DataParser.h"
#include "AmsData.h"
#include "decoder_harness.h"

void setUp(void) {}
void tearDown(void) {}

#if defined(__SANITIZE_ADDRESS__)
// The decode path deletes AmsData subclasses (IEC6205675 etc.) through the base
// pointer, which trips ASAN's new-delete-type-mismatch check. That is benign on
// the target platforms and unrelated to what these tests guard. Suppress only
// that class so ASAN stays focused on memory-safety regressions (overflows).
// detect_leaks=0: the tests intentionally leak throwaway AmsData/buffers; we
// want ASAN here for buffer-overflow detection, not leak accounting.
extern "C" const char* __asan_default_options() { return "new_delete_type_mismatch=0:detect_leaks=0"; }
#endif

// ---------------------------------------------------------------------------
// Low-level parser guards
// ---------------------------------------------------------------------------

void test_hdlc_rejects_non_hdlc_buffer(void) {
    // Format nibble is not 0xA0 (frame format type 3) -> unknown data.
    HDLCParser parser;
    uint8_t buf[4] = {0x00, 0x00, 0x00, 0x00};
    DataParserContext ctx = {DATA_TAG_HDLC, 4, 0, {}};
    int8_t ret = parser.parse(buf, ctx, sizeof(buf));
    TEST_ASSERT_EQUAL(DATA_PARSE_UNKNOWN_DATA, ret);
}

void test_hdlc_rejects_short_buffer(void) {
    HDLCParser parser;
    uint8_t buf[2] = {0x7E, 0xA0};
    DataParserContext ctx = {DATA_TAG_HDLC, 2, 0, {}};
    int8_t ret = parser.parse(buf, ctx, sizeof(buf));
    TEST_ASSERT_EQUAL(DATA_PARSE_INCOMPLETE, ret);
}

// ---------------------------------------------------------------------------
// Smoke test: one unencrypted Iskra AM550 (Slovenia) frame decodes to a list
// ---------------------------------------------------------------------------

void test_decode_iskra_gh956(void) {
    AmsData* d = harness_decode_fixture("test/payloads/iskraemeco/gh956-1.hex");
    TEST_ASSERT_NOT_NULL(d);
    printf("gh956-1: listType=%d meterType=%d P+=%u L1V=%.1f id=%s\n",
           d->getListType(), d->getMeterType(), d->getActiveImportPower(),
           d->getL1Voltage(), d->getMeterId().c_str());
    TEST_ASSERT_GREATER_OR_EQUAL(1, d->getListType());
    delete d;
}

// defined in test_unencrypted.cpp
void harness_emit_golden(void);
void test_unencrypted_golden(void);
void test_iskra_am550_slovenia(void);
void test_iskra_ie5_croatia_tariffs(void);
void test_iskra_am550_slovenia_celje_22(void);
void test_aidon_norway_list2(void);
void test_energy_register_full_resolution(void);
void test_landisgyr_e450_slovenia(void);
void test_kamstrup_norway(void);
void test_kamstrup_timezone(void);
void test_meter_clock_is_timezone_independent(void);
void test_dsmr_accepts_lf_and_crlf(void);
// defined in test_encrypted.cpp
void test_encrypted_decode(void);
void test_encrypted_iskra_787(void);
void test_encrypted_landisgyr_501(void);
void test_encrypted_kaifa_905(void);
void test_encrypted_kamstrup_73(void);
void test_encrypted_framing_no_key(void);
void test_encrypted_decode_without_authkey(void);
// defined in test_plaintext_with_key.cpp
void test_plaintext_dsmr_with_key_does_not_overflow(void);
// defined in test_encrypted_dsmr.cpp
void test_encrypted_dsmr_block_may_contain_end_marker(void);
// defined in test_malformed.cpp
void test_iec_long_octet_string_is_cut_to_fit(void);
void test_iec_walk_stays_inside_payload(void);
void test_iec_truncated_kaifa_list(void);
void test_lng2_long_meter_id_is_cut_to_fit(void);
void test_lng_descriptors_past_frame_are_rejected(void);
void test_lng_value_past_frame_is_ignored(void);
void test_gbt_reassembly_is_bounded(void);
void test_gbt_block_larger_than_frame_is_rejected(void);
void test_gbt_reassembled_data_must_fit_caller_buffer(void);
void test_hdlc_unterminated_address_is_rejected(void);
void test_hdlc_reassembly_is_bounded(void);
void test_hdlc_reassembled_data_must_fit_caller_buffer(void);
void test_mbus_reassembled_data_must_fit_caller_buffer(void);
void test_dsmr_terminator_stays_inside_buffer(void);
void test_dsmr_encrypted_without_body_is_rejected(void);
void test_dsmr_encrypted_body_longer_than_any_buffer_is_incomplete(void);
// defined in test_stale_counter.cpp
void test_stale_fixture_pair_is_identical(void);
void test_stale_detector_flags_repeat_only(void);
void test_stale_reading_keeps_estimate_flagged(void);
void test_stale_detector_gives_up_after_two(void);
void test_stale_detector_needs_hourly_cadence(void);
void test_stale_flag_clears_on_subhour_packet(void);
void test_stale_detector_needs_integrated_evidence(void);
void test_stale_detector_ignores_small_estimate(void);
void test_stale_detector_flags_register_repeat_with_current_clock(void);
void test_stale_detector_flags_partial_repeat(void);
void test_stale_history_replay(void);

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "gen") == 0) {
        harness_emit_golden();   // regenerate test/test_decoder/expected_unencrypted.h
        return 0;
    }
    UNITY_BEGIN();
    RUN_TEST(test_hdlc_rejects_non_hdlc_buffer);
    RUN_TEST(test_hdlc_rejects_short_buffer);
    RUN_TEST(test_decode_iskra_gh956);
    RUN_TEST(test_iskra_am550_slovenia);
    RUN_TEST(test_iskra_ie5_croatia_tariffs);
    RUN_TEST(test_iskra_am550_slovenia_celje_22);
    RUN_TEST(test_aidon_norway_list2);
    RUN_TEST(test_landisgyr_e450_slovenia);
    RUN_TEST(test_kamstrup_norway);
    RUN_TEST(test_kamstrup_timezone);
    RUN_TEST(test_meter_clock_is_timezone_independent);
    RUN_TEST(test_dsmr_accepts_lf_and_crlf);
    RUN_TEST(test_energy_register_full_resolution);
    RUN_TEST(test_unencrypted_golden);
    RUN_TEST(test_encrypted_decode);
    RUN_TEST(test_encrypted_iskra_787);
    RUN_TEST(test_encrypted_landisgyr_501);
    RUN_TEST(test_encrypted_kaifa_905);
    RUN_TEST(test_encrypted_kamstrup_73);
    RUN_TEST(test_encrypted_framing_no_key);
    RUN_TEST(test_encrypted_decode_without_authkey);
    RUN_TEST(test_plaintext_dsmr_with_key_does_not_overflow);
    RUN_TEST(test_encrypted_dsmr_block_may_contain_end_marker);
    RUN_TEST(test_iec_long_octet_string_is_cut_to_fit);
    RUN_TEST(test_iec_walk_stays_inside_payload);
    RUN_TEST(test_iec_truncated_kaifa_list);
    RUN_TEST(test_lng2_long_meter_id_is_cut_to_fit);
    RUN_TEST(test_lng_descriptors_past_frame_are_rejected);
    RUN_TEST(test_lng_value_past_frame_is_ignored);
    RUN_TEST(test_gbt_reassembly_is_bounded);
    RUN_TEST(test_gbt_block_larger_than_frame_is_rejected);
    RUN_TEST(test_gbt_reassembled_data_must_fit_caller_buffer);
    RUN_TEST(test_hdlc_unterminated_address_is_rejected);
    RUN_TEST(test_hdlc_reassembly_is_bounded);
    RUN_TEST(test_hdlc_reassembled_data_must_fit_caller_buffer);
    RUN_TEST(test_mbus_reassembled_data_must_fit_caller_buffer);
    RUN_TEST(test_dsmr_terminator_stays_inside_buffer);
    RUN_TEST(test_dsmr_encrypted_without_body_is_rejected);
    RUN_TEST(test_dsmr_encrypted_body_longer_than_any_buffer_is_incomplete);
    RUN_TEST(test_stale_fixture_pair_is_identical);
    RUN_TEST(test_stale_detector_flags_repeat_only);
    RUN_TEST(test_stale_reading_keeps_estimate_flagged);
    RUN_TEST(test_stale_detector_gives_up_after_two);
    RUN_TEST(test_stale_detector_needs_hourly_cadence);
    RUN_TEST(test_stale_flag_clears_on_subhour_packet);
    RUN_TEST(test_stale_detector_needs_integrated_evidence);
    RUN_TEST(test_stale_detector_ignores_small_estimate);
    RUN_TEST(test_stale_detector_flags_register_repeat_with_current_clock);
    RUN_TEST(test_stale_detector_flags_partial_repeat);
    RUN_TEST(test_stale_history_replay);
    return UNITY_END();
}
