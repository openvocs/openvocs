/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_sdes_srtp_test.c
        @author         Markus Töpfer
        @date           2026-12-16

        ------------------------------------------------------------------------
*/
#include "ov_sdes_srtp.c"
#include <ov_test/testrun.h>

/* The example of RFC 4568, 6.1 */
#define KEY_80                                                                 \
    "1 AES_CM_128_HMAC_SHA1_80 "                                               \
    "inline:WVNfX19zZW1jdGwgKCkgewkyMjA7fQp9CnVubGVz"

/* RTP with 4 bytes of audio */
static size_t packet(uint8_t *out, uint8_t sequence) {

    static const uint8_t data[16] = {0x80, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 7,
                                     'a',  'b', 'c', 'd'};
    memcpy(out, data, sizeof(data));
    out[3] = sequence;
    return sizeof(data);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sdes_crypto(void) {

    ov_sdes_crypto crypto = {0};
    char line[OV_SDES_CRYPTO_MAX] = {0};

    testrun(ov_sdes_crypto_parse(KEY_80, &crypto));
    testrun(1 == crypto.tag);
    testrun(OV_SDES_SUITE_80 == crypto.suite);
    testrun(0 == memcmp("YS___semctl () {", crypto.key, 16));
    testrun(ov_sdes_crypto_print(&crypto, line));
    testrun(0 == strcmp(KEY_80, line));

    testrun(ov_sdes_crypto_parse(KEY_80 "|2^20", &crypto));
    testrun(ov_sdes_crypto_parse(KEY_80 "|100000", &crypto));
    testrun(ov_sdes_crypto_parse(KEY_80 " ", &crypto));

    // malformed RFC 4568 lifetime syntax rejected
    testrun(!ov_sdes_crypto_parse(KEY_80 "|", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "|2^", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "|2^abc", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "|3^20", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "|abc", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "|2^20|extra", &crypto));

    // a MKI, two keys, parameters of the session
    testrun(!ov_sdes_crypto_parse(KEY_80 "|2^20|1:4", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "|1:4", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 ";inline:abc", &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 " UNENCRYPTED_SRTP", &crypto));

    // keys which are too short, too long or no base64
    strcpy(line, KEY_80);
    line[strlen(line) - 1] = 0;
    testrun(!ov_sdes_crypto_parse(line, &crypto));
    strcat(line, "=");
    testrun(!ov_sdes_crypto_parse(line, &crypto));
    line[strlen(line) - 1] = '!';
    testrun(!ov_sdes_crypto_parse(line, &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80 "ab", &crypto));

    testrun(!ov_sdes_crypto_parse("", &crypto));
    testrun(!ov_sdes_crypto_parse("1", &crypto));
    testrun(!ov_sdes_crypto_parse("1 AES_CM_128_HMAC_SHA1_80", &crypto));
    testrun(!ov_sdes_crypto_parse("a" KEY_80, &crypto));
    testrun(!ov_sdes_crypto_parse("1234567890 " KEY_80, &crypto));
    testrun(!ov_sdes_crypto_parse("1 F8_128_HMAC_SHA1_80 inline:a", &crypto));
    testrun(!ov_sdes_crypto_parse(NULL, &crypto));
    testrun(!ov_sdes_crypto_parse(KEY_80, NULL));

    // new ones are others each time
    ov_sdes_crypto one = {0};
    ov_sdes_crypto two = {0};
    testrun(ov_sdes_crypto_create(&one, 7, OV_SDES_SUITE_32));
    testrun(ov_sdes_crypto_create(&two, 7, OV_SDES_SUITE_32));
    testrun(!ov_sdes_crypto_equals(&one, &two));
    testrun(ov_sdes_crypto_print(&one, line));
    testrun(0 == strncmp("7 AES_CM_128_HMAC_SHA1_32 inline:", line, 33));
    testrun(ov_sdes_crypto_parse(line, &two));
    testrun(ov_sdes_crypto_equals(&one, &two));
    two.suite = OV_SDES_SUITE_80;
    testrun(!ov_sdes_crypto_equals(&one, &two));

    testrun(!ov_sdes_crypto_create(&one, 1, OV_SDES_SUITE_NONE));
    testrun(!ov_sdes_crypto_create(&one, 1000000000U, OV_SDES_SUITE_80));
    testrun(ov_sdes_crypto_create(&one, 999999999U, OV_SDES_SUITE_80));
    testrun(!ov_sdes_crypto_create(NULL, 1, OV_SDES_SUITE_80));
    testrun(!ov_sdes_crypto_print(&(ov_sdes_crypto){0}, line));
    testrun(!ov_sdes_crypto_print(NULL, line));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sdes_srtp(void) {

    // idempotent process-global libsrtp initializer
    testrun(ov_sdes_srtp_init());
    testrun(ov_sdes_srtp_init());

    static const size_t tag[] = {[OV_SDES_SUITE_80] = 10,
                                 [OV_SDES_SUITE_32] = 4};

    for (size_t suite = OV_SDES_SUITE_80; suite <= OV_SDES_SUITE_32; suite++) {

        _Alignas(8) uint8_t data[16 + OV_SDES_SRTP_TRAILER] = {0};
        uint8_t copy[sizeof(data)] = {0};
        uint8_t plain[16] = {0};

        ov_sdes_crypto key = {0};
        ov_sdes_crypto other = {0};
        testrun(ov_sdes_crypto_create(&key, 1, (ov_sdes_suite)suite));
        testrun(ov_sdes_crypto_create(&other, 1, (ov_sdes_suite)suite));

        ov_sdes_srtp *out = ov_sdes_srtp_create(&key, true);
        ov_sdes_srtp *in = ov_sdes_srtp_create(&key, false);
        ov_sdes_srtp *wrong = ov_sdes_srtp_create(&other, false);
        testrun(out && in && wrong);

        size_t bytes = packet(data, 1);
        packet(plain, 1);
        testrun(ov_sdes_srtp_protect(out, false, data, &bytes, sizeof(data)));
        testrun(16 + tag[suite] == bytes);
        testrun(0 != memcmp("abcd", data + 12, 4));

        size_t length = bytes;
        memcpy(copy, data, sizeof(data));

        // of somebody else, changed, and sent again
        testrun(!ov_sdes_srtp_unprotect(wrong, false, data, &bytes));
        memcpy(data, copy, sizeof(data));
        data[13] ^= 1;
        bytes = length;
        testrun(!ov_sdes_srtp_unprotect(in, false, data, &bytes));
        memcpy(data, copy, sizeof(data));
        bytes = length;
        testrun(ov_sdes_srtp_unprotect(in, false, data, &bytes));
        testrun((16 == bytes) && (0 == memcmp(data, plain, 16)));
        memcpy(data, copy, sizeof(data));
        bytes = length;
        testrun(!ov_sdes_srtp_unprotect(in, false, data, &bytes));

        // not encrypted at all
        bytes = packet(data, 2);
        testrun(!ov_sdes_srtp_unprotect(in, false, data, &bytes));

        // RTCP: an empty report
        static const uint8_t report[8] = {0x80, 201, 0, 1, 0, 0, 0, 7};
        memcpy(data, report, sizeof(report));
        bytes = sizeof(report);
        testrun(ov_sdes_srtp_protect(out, true, data, &bytes, sizeof(data)));
        testrun(sizeof(report) + 4 + 10 == bytes);
        testrun(ov_sdes_srtp_unprotect(in, true, data, &bytes));
        testrun((8 == bytes) && (0 == memcmp(data, report, 8)));

        // no space
        bytes = packet(data, 3);
        testrun(
            !ov_sdes_srtp_protect(out, false, data, &bytes, sizeof(data) - 1));
        testrun(!ov_sdes_srtp_protect(NULL, false, data, &bytes, sizeof(data)));
        testrun(!ov_sdes_srtp_unprotect(NULL, false, data, &bytes));

        testrun(NULL == ov_sdes_srtp_free(out));
        testrun(NULL == ov_sdes_srtp_free(in));
        testrun(NULL == ov_sdes_srtp_free(wrong));
    }

    testrun(NULL == ov_sdes_srtp_free(NULL));
    testrun(!ov_sdes_srtp_create(NULL, true));
    testrun(!ov_sdes_srtp_create(&(ov_sdes_crypto){0}, true));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An authentic packet of ssrc through out and in */
static bool through(ov_sdes_srtp *out, ov_sdes_srtp *in, uint8_t ssrc,
                    uint8_t sequence) {

    _Alignas(8) uint8_t data[16 + OV_SDES_SRTP_TRAILER] = {0};
    size_t bytes = packet(data, sequence);
    data[11] = ssrc;

    return ov_sdes_srtp_protect(out, false, data, &bytes, sizeof(data)) &&
           ov_sdes_srtp_unprotect(in, false, data, &bytes);
}

int test_ov_sdes_srtp_ssrcs(void) {

    ov_sdes_crypto key = {0};
    testrun(ov_sdes_crypto_create(&key, 1, OV_SDES_SUITE_80));

    ov_sdes_srtp *out = ov_sdes_srtp_create(&key, true);
    ov_sdes_srtp *in = ov_sdes_srtp_create(&key, false);
    testrun(out && in);

    // the SSRCs of the first authentic packets are taken
    for (uint8_t ssrc = 1; ssrc <= OV_SDES_SRTP_SSRCS_MAX; ssrc++)
        testrun(through(out, in, ssrc, 1));

    // one more is not, even if authentic
    testrun(!through(out, in, OV_SDES_SRTP_SSRCS_MAX + 1, 1));
    testrun(!through(out, in, OV_SDES_SRTP_SSRCS_MAX + 2, 1));

    // the ones taken are, RTCP of them too
    testrun(through(out, in, 1, 2));
    testrun(through(out, in, OV_SDES_SRTP_SSRCS_MAX, 2));

    _Alignas(8) uint8_t data[16 + OV_SDES_SRTP_TRAILER] = {0};
    static const uint8_t report[8] = {0x80, 201, 0, 1, 0, 0, 0, 3};
    memcpy(data, report, sizeof(report));
    size_t bytes = sizeof(report);
    testrun(ov_sdes_srtp_protect(out, true, data, &bytes, sizeof(data)));
    testrun(ov_sdes_srtp_unprotect(in, true, data, &bytes));

    memcpy(data, report, sizeof(report));
    data[7] = 200;
    bytes = sizeof(report);
    testrun(ov_sdes_srtp_protect(out, true, data, &bytes, sizeof(data)));
    testrun(!ov_sdes_srtp_unprotect(in, true, data, &bytes));

    // too short to name a sender
    bytes = 7;
    testrun(!ov_sdes_srtp_unprotect(in, false, data, &bytes));
    bytes = 3;
    testrun(!ov_sdes_srtp_unprotect(in, true, data, &bytes));

    // a state to protect sends as many as it is given
    ov_sdes_srtp *in2 = ov_sdes_srtp_create(&key, false);
    testrun(in2);
    for (uint8_t ssrc = 1; ssrc <= OV_SDES_SRTP_SSRCS_MAX; ssrc++)
        testrun(through(out, in2, (uint8_t)(100 + ssrc), 1));

    testrun(NULL == ov_sdes_srtp_free(in2));
    testrun(NULL == ov_sdes_srtp_free(out));
    testrun(NULL == ov_sdes_srtp_free(in));
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_sdes_crypto);
    testrun_test(test_ov_sdes_srtp);
    testrun_test(test_ov_sdes_srtp_ssrcs);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
