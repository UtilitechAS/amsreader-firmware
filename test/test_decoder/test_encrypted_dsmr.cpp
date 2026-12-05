/**
 * @copyright Utilitech AS 2023-2026
 * License: Fair Source
 *
 * Encrypted DSMR telegram in the layout Elgama GAMA 150/350 meters send on
 * Stoen Operator (Poland): an identification line, then a binary GCM block
 * with an empty system title, then the "!" trailer. The ciphertext can contain
 * '!' followed by a LF by chance, and that must not be taken for the end of
 * the telegram.
 *
 * The telegram is encrypted here at runtime. The test key was picked so that
 * the ciphertext contains such a false end marker.
 */
#include <unity.h>
#include <string.h>
#include "AmsData.h"
#include "decoder_harness.h"

#if defined(HAVE_MBEDTLS)
#include <mbedtls/gcm.h>

static const char IDENTIFICATION[] = "/EGM5G15\r\n\r\n";
static const char PLAINTEXT[] =
    "0-0:1.0.0(261204120000W)\r\n"
    "1-0:1.8.0(001234.567*kWh)\r\n"
    "1-0:2.8.0(000000.000*kWh)\r\n"
    "1-0:1.7.0(01.234*kW)\r\n"
    "1-0:2.7.0(00.000*kW)\r\n"
    "1-0:32.7.0(231.0*V)\r\n"
    "1-0:52.7.0(232.0*V)\r\n"
    "1-0:72.7.0(233.0*V)\r\n"
    "1-0:31.7.0(001*A)\r\n"
    "1-0:51.7.0(002*A)\r\n"
    "1-0:71.7.0(003*A)\r\n";
static const char TRAILER[] = "!0000\r\n";

static const uint8_t SECURITY_CONTROL = 0x30;
static const uint8_t GCM_TAG_LENGTH = 12;

// Returns the telegram length
static uint16_t buildTelegram(uint8_t* out, const uint8_t* ek, const uint8_t* ak) {
    uint16_t plaintextLength = sizeof(PLAINTEXT) - 1;
    uint16_t blockLength = 1 + 4 + plaintextLength + GCM_TAG_LENGTH;
    uint8_t iv[12] = {0};
    uint8_t aad[17];
    aad[0] = SECURITY_CONTROL;
    memcpy(aad + 1, ak, 16);

    uint8_t* p = out;
    memcpy(p, IDENTIFICATION, sizeof(IDENTIFICATION) - 1);
    p += sizeof(IDENTIFICATION) - 1;
    *p++ = 0x00;
    *p++ = 0x82;
    *p++ = blockLength >> 8;
    *p++ = blockLength & 0xFF;
    *p++ = SECURITY_CONTROL;
    memset(p, 0, 4);
    p += 4;

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    TEST_ASSERT_EQUAL(0, mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, ek, 128));
    TEST_ASSERT_EQUAL(0, mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, plaintextLength,
        iv, sizeof(iv), aad, sizeof(aad), (const uint8_t*) PLAINTEXT, p,
        GCM_TAG_LENGTH, p + plaintextLength));
    mbedtls_gcm_free(&gcm);
    p += plaintextLength + GCM_TAG_LENGTH;

    memcpy(p, TRAILER, sizeof(TRAILER) - 1);
    p += sizeof(TRAILER) - 1;
    return p - out;
}

static bool hasFalseEndMarker(const uint8_t* block, uint16_t length) {
    const uint8_t* bang = (const uint8_t*) memchr(block, '!', length);
    return bang != NULL && memchr(bang, '\n', length - (bang - block)) != NULL;
}
#endif

void test_encrypted_dsmr_block_may_contain_end_marker(void) {
#if !defined(HAVE_MBEDTLS)
    TEST_IGNORE_MESSAGE("native mbedTLS not available (install libmbedtls-dev)");
#else
    uint8_t ek[16], ak[16];
    memset(ek, 0x05, sizeof(ek));
    for(uint8_t i = 0; i < 16; i++) ak[i] = 0xA0 + i;

    uint8_t telegram[512];
    uint16_t length = buildTelegram(telegram, ek, ak);
    uint16_t blockStart = sizeof(IDENTIFICATION) - 1 + 4;
    uint16_t blockEnd = length - (sizeof(TRAILER) - 1);
    TEST_ASSERT_TRUE_MESSAGE(hasFalseEndMarker(telegram + blockStart, blockEnd - blockStart),
        "the ciphertext must contain '!' followed by a LF for this test to mean anything");

    MeterConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    AmsData* d = harness_decode(telegram, length, &cfg, ek, ak);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, "telegram was cut at the '!' and LF inside the ciphertext");
    TEST_ASSERT_FLOAT_WITHIN(0.001, 1234.567, (float) d->getActiveImportCounter());
    TEST_ASSERT_EQUAL(1234, d->getActiveImportPower());
    TEST_ASSERT_FLOAT_WITHIN(0.01, 231.0, d->getL1Voltage());
    delete d;
#endif
}
