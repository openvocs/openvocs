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
        @file           ov_sdes_srtp.c
        @author         Markus Töpfer
        @date           2026-12-16

        @ingroup        ov_encryption

        Implementation of ov_sdes_srtp.h

        ------------------------------------------------------------------------
*/
#include "../include/ov_sdes_srtp.h"

#include <ov_log/ov_log.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <srtp2/srtp.h>

#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 30 bytes as base64, there is no padding */
#define KEY_TEXT 40

/* Packets which are late are dropped by the decoder much earlier */
#define WINDOW 128

/* The tag has up to 9 digits (RFC 4568, 9.1) */
#define TAG_DIGITS 9
#define TAG_MAX 999999999U

static const char *const SUITE[] = {
    [OV_SDES_SUITE_80] = "AES_CM_128_HMAC_SHA1_80",
    [OV_SDES_SUITE_32] = "AES_CM_128_HMAC_SHA1_32"};

#define SUITES (sizeof(SUITE) / sizeof(SUITE[0]))

struct ov_sdes_srtp {

    srtp_t session;

    /* SSRCs a session to unprotect took keys for: libsrtp makes a stream of
     * its own (memory, a key derivation) of each new SSRC of a packet which
     * is authentic, so whoever has the key had them grow without end with
     * a new SSRC in each packet */
    bool inbound;
    size_t ssrcs;
    uint32_t ssrc[OV_SDES_SRTP_SSRCS_MAX];
};

_Static_assert(OV_SDES_SRTP_TRAILER >= SRTP_MAX_TRAILER_LEN + 4,
               "space for SRTP and SRTCP");

/*
 *      ------------------------------------------------------------------------
 *
 *      KEYS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_sdes_crypto_create(ov_sdes_crypto *out, uint32_t tag,
                           ov_sdes_suite suite) {

    if (!out || (TAG_MAX < tag) || (OV_SDES_SUITE_NONE == suite) ||
        (SUITES <= (size_t)suite))
        return false;

    *out = (ov_sdes_crypto){.tag = tag, .suite = suite};
    if (1 == RAND_bytes(out->key, sizeof(out->key))) return true;

    *out = (ov_sdes_crypto){0};
    ov_log_error("SDES: no random key for SRTP");
    return false;
}

/*----------------------------------------------------------------------------*/

/* A word which is followed by a space, or by the end
 * @returns length of it, the start of the next one is set */
static size_t next_word(const char **text, const char **word) {

    *word = *text + strspn(*text, " ");
    size_t length = strcspn(*word, " ");
    *text = *word + length;
    return length;
}

/*----------------------------------------------------------------------------*/

static bool lifetime_valid(const char *s, size_t len) {

    if (!s || (0 == len))
        return false;

    size_t i = 0;
    if ((len >= 2) && ('2' == s[0]) && ('^' == s[1])) {
        i = 2;
        if (i >= len)
            return false;
    }

    for (; i < len; i++) {
        if ((s[i] < '0') || (s[i] > '9'))
            return false;
    }

    return true;
}

/* "inline:<key>|2^31", the lifetime is optional: we never send that much
 * @returns false if it has a MKI, or several keys */
static bool get_key(const char *word, size_t length,
                    uint8_t out[OV_SDES_SRTP_KEY]) {

    static const char method[] = "inline:";
    const size_t start = sizeof(method) - 1;

    unsigned char text[KEY_TEXT + 1] = {0};

    if ((length < start + KEY_TEXT) ||
        (0 != strncmp(word, method, start)) ||
        memchr(word + start, ':', length - start) || // MKI
        memchr(word, ';', length))                   // another key
        return false;

    if (length > start + KEY_TEXT) {
        if ('|' != word[start + KEY_TEXT])
            return false;
        const char *lt = word + start + KEY_TEXT + 1;
        size_t lt_len = length - (start + KEY_TEXT + 1);
        if (!lifetime_valid(lt, lt_len))
            return false;
    }

    memcpy(text, word + start, KEY_TEXT);

    // padding would be a shorter key
    bool ok = !memchr(text, '=', KEY_TEXT) &&
              (OV_SDES_SRTP_KEY == EVP_DecodeBlock(out, text, KEY_TEXT));

    OPENSSL_cleanse(text, sizeof(text));
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_sdes_crypto_parse(const char *value, ov_sdes_crypto *out) {

    if (!value || !out) return false;

    ov_sdes_crypto crypto = {0};
    const char *word = NULL;

    size_t length = next_word(&value, &word);
    if ((0 == length) || (TAG_DIGITS < length) ||
        (length != strspn(word, "0123456789")))
        return false;

    crypto.tag = (uint32_t)strtoul(word, NULL, 10);

    length = next_word(&value, &word);
    for (size_t i = 1; i < SUITES; i++) {
        if ((length == strlen(SUITE[i])) &&
            (0 == strncmp(word, SUITE[i], length)))
            crypto.suite = (ov_sdes_suite)i;
    }

    if (OV_SDES_SUITE_NONE == crypto.suite) return false;

    length = next_word(&value, &word);
    bool ok = get_key(word, length, crypto.key);

    // e.g. UNENCRYPTED_SRTP: one which is not followed must not be accepted
    ok = ok && (0 == next_word(&value, &word));

    if (ok) *out = crypto;
    OPENSSL_cleanse(&crypto, sizeof(crypto));
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_sdes_crypto_print(const ov_sdes_crypto *self,
                          char out[OV_SDES_CRYPTO_MAX]) {

    if (!self || !out || (OV_SDES_SUITE_NONE == self->suite) ||
        (SUITES <= (size_t)self->suite))
        return false;

    unsigned char text[KEY_TEXT + 1] = {0};
    if (KEY_TEXT != EVP_EncodeBlock(text, self->key, sizeof(self->key)))
        return false;

    int bytes = snprintf(out, OV_SDES_CRYPTO_MAX, "%u %s inline:%s",
                         self->tag, SUITE[self->suite], (const char *)text);

    OPENSSL_cleanse(text, sizeof(text));
    return (0 < bytes) && (OV_SDES_CRYPTO_MAX > bytes);
}

/*----------------------------------------------------------------------------*/

bool ov_sdes_crypto_equals(const ov_sdes_crypto *a, const ov_sdes_crypto *b) {

    return a && b && (a->suite == b->suite) &&
           (0 == CRYPTO_memcmp(a->key, b->key, sizeof(a->key)));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      PACKETS
 *
 *      ------------------------------------------------------------------------
 */

static pthread_once_t init_once_control = PTHREAD_ONCE_INIT;
static srtp_err_status_t init_status = srtp_err_status_fail;

static void init_once(void) { init_status = srtp_init(); }

/*----------------------------------------------------------------------------*/

bool ov_sdes_srtp_init(void) {

    if (0 != pthread_once(&init_once_control, init_once)) return false;

    return (srtp_err_status_ok == init_status);
}

/*----------------------------------------------------------------------------*/

ov_sdes_srtp *ov_sdes_srtp_create(const ov_sdes_crypto *crypto, bool send) {

    if (!crypto || (OV_SDES_SUITE_NONE == crypto->suite) ||
        (SUITES <= (size_t)crypto->suite))
        return NULL;

    if (!ov_sdes_srtp_init()) {
        ov_log_error("SDES: libsrtp cannot be used");
        return NULL;
    }

    ov_sdes_srtp *self = calloc(1, sizeof(ov_sdes_srtp));
    if (!self) return NULL;

    ov_sdes_crypto copy = *crypto;

    srtp_policy_t policy = {0};
    policy.ssrc.type = send ? ssrc_any_outbound : ssrc_any_inbound;
    self->inbound = !send;
    policy.key = copy.key;
    policy.window_size = WINDOW;

    // SRTCP always has 80 bits (RFC 4568, 6.2.2)
    if (OV_SDES_SUITE_32 == crypto->suite)
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_32(&policy.rtp);
    else
        srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtp);
    srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtcp);

    srtp_err_status_t status = srtp_create(&self->session, &policy);
    OPENSSL_cleanse(&copy, sizeof(copy));

    if (srtp_err_status_ok == status) return self;

    ov_log_error("SDES: failed to create SRTP: %i", (int)status);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sdes_srtp *ov_sdes_srtp_free(ov_sdes_srtp *self) {

    if (!self) return NULL;

    srtp_dealloc(self->session);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_sdes_srtp_protect(ov_sdes_srtp *self, bool rtcp, uint8_t *data,
                          size_t *bytes, size_t size) {

    if (!self || !data || !bytes || (size < OV_SDES_SRTP_TRAILER) ||
        (*bytes > size - OV_SDES_SRTP_TRAILER) || (*bytes > INT_MAX / 2))
        return false;

    int length = (int)*bytes;

    srtp_err_status_t status =
        rtcp ? srtp_protect_rtcp(self->session, data, &length)
             : srtp_protect(self->session, data, &length);

    if ((srtp_err_status_ok != status) || (0 > length)) return false;

    *bytes = (size_t)length;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sdes_srtp_unprotect(ov_sdes_srtp *self, bool rtcp, uint8_t *data,
                            size_t *bytes) {

    if (!self || !data || !bytes || (*bytes > INT_MAX / 2)) return false;

    int length = (int)*bytes;

    // the SSRC of the sender: RTP at 8, RTCP at 4
    const size_t at = rtcp ? 4 : 8;
    if (*bytes < at + 4) return false;

    uint32_t ssrc = 0;
    memcpy(&ssrc, data + at, sizeof(ssrc));

    bool known = false;
    for (size_t i = 0; !known && (i < self->ssrcs); i++)
        known = (self->ssrc[i] == ssrc);

    if (!known && self->inbound && (self->ssrcs >= OV_SDES_SRTP_SSRCS_MAX))
        return false;

    srtp_err_status_t status =
        rtcp ? srtp_unprotect_rtcp(self->session, data, &length)
             : srtp_unprotect(self->session, data, &length);

    if ((srtp_err_status_ok != status) || (0 > length)) return false;

    // authentic: libsrtp keeps a stream for it now
    if (!known && self->inbound) self->ssrc[self->ssrcs++] = ssrc;

    *bytes = (size_t)length;
    return true;
}
