/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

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
        @file           fuzz_sdes_srtp.c

        Stateful fuzzer for SDES-SRTP (RFC 4568 / RFC 3711):
        - ov_sdes_crypto_parse / ov_sdes_crypto_print / ov_sdes_crypto_equals
          roundtrip invariants on arbitrary a=crypto attribute strings
        - ov_sdes_srtp_create / ov_sdes_srtp_protect / ov_sdes_srtp_unprotect
          roundtrip, tamper detection, replay rejection, and malformed packet
          resilience for both RTP and RTCP across AES_CM_128_HMAC_SHA1_80 and
          AES_CM_128_HMAC_SHA1_32

        ------------------------------------------------------------------------
*/
#include "fuzz.h"
#include <ov_encryption/ov_sdes_srtp.h>
#include <string.h>

static void exercise_srtp_pair(const ov_sdes_crypto *crypto,
                               const uint8_t *payload, size_t payload_len) {

    ov_sdes_srtp *sender = ov_sdes_srtp_create(crypto, true);
    ov_sdes_srtp *receiver = ov_sdes_srtp_create(crypto, false);
    FUZZ_CHECK(NULL != sender);
    FUZZ_CHECK(NULL != receiver);

    /* 1. Valid RTP packet protect -> unprotect -> replay -> tamper */
    size_t body_len = payload_len > 256 ? 256 : payload_len;
    _Alignas(8) uint8_t buf[12 + 256 + OV_SDES_SRTP_TRAILER] = {0};
    uint8_t plain[12 + 256] = {0};
    uint8_t saved[sizeof(buf)] = {0};

    buf[0] = 0x80; // V=2
    buf[1] = 0x08; // PT=8
    buf[2] = 0x00;
    buf[3] = 0x01; // seq=1
    buf[11] = 0x07; // SSRC=7
    if (body_len > 0)
        memcpy(buf + 12, payload, body_len);

    size_t rtp_len = 12 + body_len;
    memcpy(plain, buf, rtp_len);

    size_t len = rtp_len;
    FUZZ_CHECK(ov_sdes_srtp_protect(sender, false, buf, &len, sizeof(buf)));
    FUZZ_CHECK(len > rtp_len);
    memcpy(saved, buf, len);

    /* Tampered packet must fail authentication */
    size_t tamper_len = len;
    buf[len - 1] ^= 0x01;
    FUZZ_CHECK(!ov_sdes_srtp_unprotect(receiver, false, buf, &tamper_len));

    /* Genuine packet must decrypt to exact plaintext */
    memcpy(buf, saved, len);
    size_t dec_len = len;
    FUZZ_CHECK(ov_sdes_srtp_unprotect(receiver, false, buf, &dec_len));
    FUZZ_CHECK(dec_len == rtp_len);
    FUZZ_CHECK(0 == memcmp(buf, plain, rtp_len));

    /* Replay of same packet must be rejected */
    memcpy(buf, saved, len);
    size_t replay_len = len;
    FUZZ_CHECK(!ov_sdes_srtp_unprotect(receiver, false, buf, &replay_len));

    /* 2. Valid RTCP packet protect -> unprotect */
    size_t rtcp_body = (body_len / 4) * 4;
    if (rtcp_body > 64)
        rtcp_body = 64;
    size_t rtcp_len = 8 + rtcp_body;
    memset(buf, 0, sizeof(buf));
    buf[0] = 0x80; // V=2
    buf[1] = 201;  // RR
    uint16_t words = (uint16_t)((rtcp_len / 4) - 1);
    buf[2] = (uint8_t)(words >> 8);
    buf[3] = (uint8_t)(words & 0xff);
    buf[7] = 0x07; // SSRC=7
    if (rtcp_body > 0)
        memcpy(buf + 8, payload, rtcp_body);
    memcpy(plain, buf, rtcp_len);

    len = rtcp_len;
    FUZZ_CHECK(ov_sdes_srtp_protect(sender, true, buf, &len, sizeof(buf)));
    FUZZ_CHECK(len > rtcp_len);
    FUZZ_CHECK(ov_sdes_srtp_unprotect(receiver, true, buf, &len));
    FUZZ_CHECK(len == rtcp_len);
    FUZZ_CHECK(0 == memcmp(buf, plain, rtcp_len));

    /* 3. Arbitrary fuzzed packets directly into unprotect (RTP & RTCP) */
    size_t raw_len = payload_len > 256 ? 256 : payload_len;
    if (raw_len > 0) {
        memcpy(buf, payload, raw_len);
        size_t ulen = raw_len;
        (void)ov_sdes_srtp_unprotect(receiver, false, buf, &ulen);

        memcpy(buf, payload, raw_len);
        ulen = raw_len;
        (void)ov_sdes_srtp_unprotect(receiver, true, buf, &ulen);

        /* Also exercise protect with insufficient buffer size */
        memcpy(buf, payload, raw_len);
        ulen = raw_len;
        (void)ov_sdes_srtp_protect(sender, false, buf, &ulen, raw_len);
    }

    sender = ov_sdes_srtp_free(sender);
    receiver = ov_sdes_srtp_free(receiver);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    if (size == 0 || size > 4096)
        return 0;

    FUZZ_CHECK(ov_sdes_srtp_init());

    /* 1. Parse arbitrary a=crypto attribute string and verify print/parse roundtrip */
    char *str = fuzz_copy_string(data, size);
    if (str) {
        ov_sdes_crypto parsed = {0};
        if (ov_sdes_crypto_parse(str, &parsed)) {
            char printed[OV_SDES_CRYPTO_MAX] = {0};
            FUZZ_CHECK(ov_sdes_crypto_print(&parsed, printed));

            ov_sdes_crypto reparsed = {0};
            FUZZ_CHECK(ov_sdes_crypto_parse(printed, &reparsed));
            FUZZ_CHECK(parsed.tag == reparsed.tag);
            FUZZ_CHECK(ov_sdes_crypto_equals(&parsed, &reparsed));

            exercise_srtp_pair(&parsed, data, size);
        }
        free(str);
    }

    /* 2. Construct structured ov_sdes_crypto from raw bytes so print/parse and
     *    SRTP protect/unprotect are always exercised regardless of text syntax */
    if (size >= 1 + OV_SDES_SRTP_KEY) {
        ov_sdes_crypto crypto = {
            .tag = (uint32_t)(data[0] & 0x7f),
            .suite = (data[0] & 0x80) ? OV_SDES_SUITE_32 : OV_SDES_SUITE_80,
        };
        memcpy(crypto.key, data + 1, OV_SDES_SRTP_KEY);

        char printed[OV_SDES_CRYPTO_MAX] = {0};
        FUZZ_CHECK(ov_sdes_crypto_print(&crypto, printed));

        ov_sdes_crypto reparsed = {0};
        FUZZ_CHECK(ov_sdes_crypto_parse(printed, &reparsed));
        FUZZ_CHECK(crypto.tag == reparsed.tag);
        FUZZ_CHECK(ov_sdes_crypto_equals(&crypto, &reparsed));

        exercise_srtp_pair(&crypto, data + 1 + OV_SDES_SRTP_KEY,
                           size - (1 + OV_SDES_SRTP_KEY));
    }

    return 0;
}
