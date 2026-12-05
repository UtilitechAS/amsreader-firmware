/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 *
 * Malformed frames must be rejected or cut to fit, never read or written past
 * the buffers they arrive in. Every input sits in a heap buffer of exactly its
 * own length, so with AddressSanitizer on the native env any access outside
 * the frame aborts the test run.
 */
#include <unity.h>
#include <stdlib.h>
#include <string.h>
#include "AmsData.h"
#include "IEC6205675.h"
#include "LNG.h"
#include "LNG2.h"
#include "GbtParser.h"
#include "HdlcParser.h"
#include "MbusParser.h"
#include "DsmrParser.h"
#include "GcmParser.h"
#include "Timezone.h"
#include "decoder_harness.h"

static uint8_t* exactCopy(const uint8_t* src, uint16_t len) {
    uint8_t* p = (uint8_t*) malloc(len);
    memcpy(p, src, len);
    return p;
}

static AmsData* decodeDlms(const uint8_t* payload, uint16_t len) {
    uint8_t* p = exactCopy(payload, len);
    MeterConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    DataParserContext ctx = {DATA_TAG_DLMS, len, 0, {}};
    static Timezone tz;
    static NullStream dbg;
    AmsData state;
    AmsData* d = new IEC6205675((const char*) p, &tz, AmsTypeUnknown, &cfg, ctx, state, &dbg);
    free(p);
    return d;
}

// ---------------------------------------------------------------------------
// IEC 62056-7-5 (DLMS/COSEM lists)
// ---------------------------------------------------------------------------

void test_iec_long_octet_string_is_cut_to_fit(void) {
    // Structure whose second element is a 255 byte octet string, copied into a
    // 64 byte buffer while looking for a list identifier.
    uint8_t buf[300];
    memset(buf, 0x41, sizeof(buf));
    buf[0] = CosemTypeStructure; buf[1] = 0x02;
    buf[2] = CosemTypeOctetString; buf[3] = 0xFF;
    AmsData* d = decodeDlms(buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(d->getListId().length() < 32);
    delete d;
}

void test_iec_walk_stays_inside_payload(void) {
    // A short list ending in a 2 byte octet string. Element lookups and the
    // OBIS search walked 900 bytes regardless of the frame, and compared 6 OBIS
    // bytes from a string that only has 2.
    const uint8_t buf[] = {
        CosemTypeStructure, 0x03,
        CosemTypeLongUnsigned, 0x00, 0x01,
        CosemTypeLongUnsigned, 0x00, 0x02,
        CosemTypeOctetString, 0x02, 0x01, 0x07,
    };
    AmsData* d = decodeDlms(buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(d);
    delete d;
}

void test_iec_truncated_kaifa_list(void) {
    // Kaifa list identifier announcing 13 elements, but the frame ends after it.
    // The decoder looks up elements that are not there.
    const uint8_t buf[] = {
        CosemTypeStructure, 0x0D,
        CosemTypeOctetString, 0x07, 'K', 'F', 'M', '_', '0', '0', '1',
    };
    AmsData* d = decodeDlms(buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_EQUAL_STRING("", d->getMeterId().c_str());
    delete d;
}

// ---------------------------------------------------------------------------
// Landis+Gyr proprietary formats
// ---------------------------------------------------------------------------

static LNG2* decodeLng2(const uint8_t* payload, uint16_t len) {
    uint8_t* p = exactCopy(payload, len);
    MeterConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    DataParserContext ctx = {DATA_TAG_DLMS, len, 0, {}};
    AmsData state;
    LNG2* d = new LNG2(state, (const char*) p, AmsTypeUnknown, &cfg, ctx);
    free(p);
    return d;
}

void test_lng2_long_meter_id_is_cut_to_fit(void) {
    // 0x0b list: the meter id string sits at offset 40. A 255 byte id was
    // copied into a 64 byte buffer.
    uint8_t buf[42 + 255];
    memset(buf, 0x42, sizeof(buf));
    buf[0] = CosemTypeStructure; buf[1] = 0x0b;
    buf[40] = CosemTypeString; buf[41] = 0xFF;
    LNG2* d = decodeLng2(buf, sizeof(buf));
    TEST_ASSERT_EQUAL(3, d->getListType());
    TEST_ASSERT_TRUE(d->getMeterId().length() > 0);
    delete d;

    // Same, but the frame ends 10 bytes into the id.
    d = decodeLng2(buf, 52);
    TEST_ASSERT_EQUAL_STRING("BBBBBBBBBB", d->getMeterId().c_str());
    delete d;

    // Frame shorter than the fixed part of the list.
    d = decodeLng2(buf, 30);
    TEST_ASSERT_EQUAL(0, d->getListType());
    delete d;
}

static LNG* decodeLng(const uint8_t* payload, uint16_t len) {
    uint8_t* p = exactCopy(payload, len);
    MeterConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    DataParserContext ctx = {DATA_TAG_DLMS, len, 0, {}};
    AmsData state;
    LNG* d = new LNG(state, (const char*) p, AmsTypeUnknown, &cfg, ctx);
    free(p);
    return d;
}

void test_lng_descriptors_past_frame_are_rejected(void) {
    // 255 descriptors of 18 bytes announced in a 16 byte frame
    uint8_t buf[16];
    memset(buf, 0, sizeof(buf));
    buf[0] = CosemTypeStructure; buf[1] = 0xFF;
    buf[2] = CosemTypeArray; buf[3] = 0xFF;
    LNG* d = decodeLng(buf, sizeof(buf));
    TEST_ASSERT_EQUAL(0, d->getListType());
    delete d;
}

void test_lng_value_past_frame_is_ignored(void) {
    // Two descriptors, the second is 96.1.0 (meter id), whose value is an octet
    // string announcing 255 bytes with only 2 left in the frame.
    uint8_t buf[4 + 2 * 18 + 4];
    memset(buf, 0, sizeof(buf));
    buf[0] = CosemTypeStructure; buf[1] = 0x02;
    buf[2] = CosemTypeArray; buf[3] = 0x02;
    const uint8_t obis[6] = {1, 0, 96, 1, 0, 255};
    memcpy(buf + 4 + 18 + 7, obis, sizeof(obis));
    uint8_t* data = buf + 4 + 2 * 18;
    data[0] = CosemTypeOctetString; data[1] = 0xFF; data[2] = 'A'; data[3] = 'B';
    LNG* d = decodeLng(buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("", d->getMeterId().c_str());
    delete d;
}

// ---------------------------------------------------------------------------
// General Block Transfer reassembly
// ---------------------------------------------------------------------------

// GBT block: E0, control (0x80 = last block), sequence, sequence ack, size, data
static uint8_t* gbtBlock(uint16_t sequence, bool last, uint8_t size, uint16_t frameLen) {
    uint8_t* p = (uint8_t*) malloc(frameLen);
    memset(p, 0x43, frameLen);
    p[0] = GBT_TAG;
    p[1] = last ? 0x80 : 0x00;
    p[2] = sequence >> 8; p[3] = sequence & 0xFF;
    p[4] = 0x00; p[5] = 0x00;
    p[6] = size;
    return p;
}

void test_gbt_reassembly_is_bounded(void) {
    GBTParser gbt;
    int8_t ret = DATA_PARSE_INTERMEDIATE_SEGMENT;
    for(uint16_t seq = 1; seq <= 6 && ret == DATA_PARSE_INTERMEDIATE_SEGMENT; seq++) {
        uint8_t* frame = gbtBlock(seq, false, 0xFF, 7 + 0xFF);
        DataParserContext ctx = {DATA_TAG_GBT, 7 + 0xFF, 0, {}};
        ret = gbt.parse(frame, ctx, 7 + 0xFF);
        free(frame);
    }
    TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, ret);
}

void test_gbt_block_larger_than_frame_is_rejected(void) {
    GBTParser gbt;
    uint8_t* frame = gbtBlock(1, true, 0xFF, 20);
    DataParserContext ctx = {DATA_TAG_GBT, 20, 0, {}};
    TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, gbt.parse(frame, ctx, 20));
    free(frame);
}

void test_gbt_reassembled_data_must_fit_caller_buffer(void) {
    for(uint16_t capacity = 300; capacity <= 400; capacity += 100) {
        GBTParser gbt;
        uint8_t* first = gbtBlock(1, false, 200, 207);
        DataParserContext ctx = {DATA_TAG_GBT, 207, 0, {}};
        TEST_ASSERT_EQUAL(DATA_PARSE_INTERMEDIATE_SEGMENT, gbt.parse(first, ctx, 207));
        free(first);

        uint8_t* last = gbtBlock(2, true, 200, capacity);
        ctx = {DATA_TAG_GBT, 207, 0, {}};
        int8_t ret = gbt.parse(last, ctx, capacity);
        if(capacity < 400) {
            TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, ret);
        } else {
            TEST_ASSERT_EQUAL(DATA_PARSE_OK, ret);
            TEST_ASSERT_EQUAL(400, ctx.length);
        }
        free(last);
    }
}

// ---------------------------------------------------------------------------
// HDLC
// ---------------------------------------------------------------------------

// HDLC type 3 frame with one byte addresses and zero HCS/FCS (not verified),
// carrying payloadLen bytes of 0x55. Segmented sets the more-segments bit.
static uint8_t* hdlcFrame(uint16_t payloadLen, bool segmented, uint16_t* frameLen) {
    uint16_t len = payloadLen + 11;
    uint8_t* p = (uint8_t*) malloc(len);
    memset(p, 0x55, len);
    p[0] = HDLC_FLAG;
    p[1] = (segmented ? 0xA8 : 0xA0) | (((len - 2) >> 8) & 0x07);
    p[2] = (len - 2) & 0xFF;
    p[3] = 0x41;            // destination address
    p[4] = 0x03;            // source address
    p[5] = 0x13;            // control
    p[6] = 0x00; p[7] = 0x00; // HCS
    p[len - 3] = 0x00; p[len - 2] = 0x00; // FCS
    p[len - 1] = HDLC_FLAG;
    *frameLen = len;
    return p;
}

void test_hdlc_unterminated_address_is_rejected(void) {
    // No address byte has its LSB set, so the address never ends
    const uint8_t frame[] = {0x7E, 0xA0, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E};
    uint8_t* p = exactCopy(frame, sizeof(frame));
    HDLCParser hdlc;
    DataParserContext ctx = {DATA_TAG_HDLC, sizeof(frame), 0, {}};
    TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, hdlc.parse(p, ctx, sizeof(frame)));
    free(p);
}

void test_hdlc_reassembly_is_bounded(void) {
    HDLCParser hdlc;
    int8_t ret = DATA_PARSE_INTERMEDIATE_SEGMENT;
    for(int i = 0; i < 3 && ret == DATA_PARSE_INTERMEDIATE_SEGMENT; i++) {
        uint16_t len;
        uint8_t* p = hdlcFrame(589, true, &len);
        DataParserContext ctx = {DATA_TAG_HDLC, len, 0, {}};
        ret = hdlc.parse(p, ctx, len);
        free(p);
    }
    TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, ret);
}

void test_hdlc_reassembled_data_must_fit_caller_buffer(void) {
    for(int fits = 0; fits <= 1; fits++) {
        HDLCParser hdlc;
        uint16_t len;
        uint8_t* p = hdlcFrame(500, true, &len);
        DataParserContext ctx = {DATA_TAG_HDLC, len, 0, {}};
        TEST_ASSERT_EQUAL(DATA_PARSE_INTERMEDIATE_SEGMENT, hdlc.parse(p, ctx, len));
        free(p);

        p = hdlcFrame(500, false, &len);
        uint16_t capacity = fits ? 1000 : len;
        p = (uint8_t*) realloc(p, capacity);
        ctx = {DATA_TAG_HDLC, len, 0, {}};
        int8_t ret = hdlc.parse(p, ctx, capacity);
        if(fits) {
            TEST_ASSERT_EQUAL(DATA_PARSE_OK, ret);
            TEST_ASSERT_EQUAL(1000, ctx.length);
        } else {
            TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, ret);
        }
        free(p);
    }
}

// ---------------------------------------------------------------------------
// M-Bus reassembly
// ---------------------------------------------------------------------------

// Long M-Bus frame: 68 L L 68 C A CI STSAP DTSAP data CS 16, L = 5 + dataLen
static uint8_t* mbusFrame(uint8_t ci, uint8_t dataLen, uint16_t* frameLen) {
    uint8_t l = 5 + dataLen;
    uint16_t len = l + 6;
    uint8_t* p = (uint8_t*) malloc(len);
    memset(p, 0x44, len);
    p[0] = MBUS_START; p[1] = l; p[2] = l; p[3] = MBUS_START;
    p[4] = 0x53; p[5] = 0xFF; p[6] = ci; p[7] = 0x67; p[8] = 0x67;
    uint8_t cs = 0;
    for(uint16_t i = 4; i < 4 + l; i++) cs += p[i];
    p[len - 2] = cs;
    p[len - 1] = MBUS_END;
    *frameLen = len;
    return p;
}

void test_mbus_reassembled_data_must_fit_caller_buffer(void) {
    MBUSParser mbus;
    uint16_t len;
    uint8_t* p = mbusFrame(0x00, 200, &len);
    DataParserContext ctx = {DATA_TAG_MBUS, len, 0, {}};
    TEST_ASSERT_EQUAL(DATA_PARSE_INTERMEDIATE_SEGMENT, mbus.parse(p, ctx));
    free(p);

    p = mbusFrame(0x11, 200, &len);
    ctx = {DATA_TAG_MBUS, len, 0, {}};
    TEST_ASSERT_EQUAL(DATA_PARSE_FINAL_SEGMENT, mbus.parse(p, ctx));
    TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, mbus.write(p, ctx, len));
    p = (uint8_t*) realloc(p, 400);
    TEST_ASSERT_EQUAL(DATA_PARSE_OK, mbus.write(p, ctx, 400));
    TEST_ASSERT_EQUAL(400, ctx.length);
    free(p);
}

// ---------------------------------------------------------------------------
// DSMR / P1
// ---------------------------------------------------------------------------

void test_dsmr_terminator_stays_inside_buffer(void) {
    // The terminating LF is the last byte received
    const char telegram[] = "/ABC5\r\n\r\n1-0:1.8.0(000001.000*kWh)\r\n!0000\r\n";
    uint16_t len = sizeof(telegram) - 1;
    uint8_t* p = exactCopy((const uint8_t*) telegram, len);
    DSMRParser dsmr(NULL);
    DataParserContext ctx = {DATA_TAG_DSMR, len, 0, {}};
    TEST_ASSERT_EQUAL(DATA_PARSE_OK, dsmr.parse(p, ctx, false, NULL));
    TEST_ASSERT_EQUAL(len - 1, ctx.length);
    TEST_ASSERT_EQUAL('\0', p[ctx.length]);
    free(p);
}

void test_dsmr_encrypted_without_body_is_rejected(void) {
    // With a key configured, the encrypted body runs from the end of the
    // first line to the CRC. Here the CRC comes before the first line ends.
    uint8_t key[16];
    memset(key, 0xAB, sizeof(key));
    GCMParser gcm(key, key);
    const char* telegrams[] = { "/AB!\r\n", "/AB!1234\n" };
    for(int i = 0; i < 2; i++) {
        uint16_t len = strlen(telegrams[i]);
        uint8_t* p = exactCopy((const uint8_t*) telegrams[i], len);
        DSMRParser dsmr(&gcm);
        DataParserContext ctx = {DATA_TAG_DSMR, len, 0, {}};
        TEST_ASSERT_EQUAL(DATA_PARSE_FAIL, dsmr.parse(p, ctx, false, NULL));
        free(p);
    }
}

void test_dsmr_encrypted_body_longer_than_any_buffer_is_incomplete(void) {
    // A 4-byte GCM length close to 2^32 must not wrap around and let the
    // telegram end at the '!' that follows
    const uint8_t telegram[] = {
        '/', 'E', 'G', 'M', '5', 'G', '1', '5', '\r', '\n', '\r', '\n',
        0x00, 0x84, 0xFF, 0xFF, 0xFF, 0xFF, 0x30, 0x00, 0x00, 0x00, 0x00,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0B, 0x0C, 0x0E, 0x0F,
        '!', '0', '0', '0', '0', '\r', '\n'
    };
    uint8_t key[16];
    memset(key, 0xAB, sizeof(key));
    GCMParser gcm(key, key);
    uint8_t* p = exactCopy(telegram, sizeof(telegram));
    DSMRParser dsmr(&gcm);
    DataParserContext ctx = {DATA_TAG_DSMR, sizeof(telegram), 0, {}};
    TEST_ASSERT_EQUAL(DATA_PARSE_INCOMPLETE, dsmr.parse(p, ctx, false, NULL));
    free(p);
}
