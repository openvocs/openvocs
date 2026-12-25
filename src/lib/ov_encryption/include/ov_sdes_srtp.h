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
        @file           ov_sdes_srtp.h
        @author         Markus Töpfer
        @date           2026-12-16

        @ingroup        ov_encryption

        Encrypted audio (SRTP, RFC 3711) with keys exchanged within SDP (SDES,
        RFC 4568):

            a=crypto:1 AES_CM_128_HMAC_SHA1_80 inline:<key and salt>

        Each side advertises the key of what it sends. Whoever reads the SDP
        can decrypt the audio, so signaling must also be encrypted (TLS).

        NOT supported are keys with MKI, session parameters, and DTLS-SRTP.

        ------------------------------------------------------------------------
*/
#ifndef ov_sdes_srtp_h
#define ov_sdes_srtp_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Master key and salt of AES_CM_128. */
#define OV_SDES_SRTP_KEY 30

/** Space needed for ov_sdes_crypto_print. */
#define OV_SDES_CRYPTO_MAX 128

/** A packet may grow by this number of bytes. */
#define OV_SDES_SRTP_TRAILER 160

/** Crypto suites of RFC 4568. */
typedef enum ov_sdes_suite {

    OV_SDES_SUITE_NONE = 0, /**< Not encrypted. */
    OV_SDES_SUITE_80,       /**< AES_CM_128_HMAC_SHA1_80 */
    OV_SDES_SUITE_32        /**< AES_CM_128_HMAC_SHA1_32 */

} ov_sdes_suite;

/**
 * A key, as advertised with a=crypto.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct ov_sdes_crypto {

    uint32_t tag;                   /**< Number of the line. */
    ov_sdes_suite suite;            /**< NONE: there is no key. */
    uint8_t key[OV_SDES_SRTP_KEY];  /**< Master key and salt. */

} ov_sdes_crypto;

/**
 * Opaque state of one direction.
 *
 * NOT thread-safe: an ov_sdes_srtp (its libsrtp session, the packets it
 * protects or unprotects, its free) MUST be used by one thread at a time,
 * usually the one of the event loop of the call. Different ones may be used
 * by different threads (after ov_sdes_srtp_init()).
 */
typedef struct ov_sdes_srtp ov_sdes_srtp;

/**
 * Initialize libsrtp once for the entire process.
 *
 * libsrtp's srtp_init() fails if invoked more than once; all subsystems
 * (SDES-SRTP, ICE, interconnect) must share this single initializer.
 *
 * @returns true if libsrtp initialized successfully, false otherwise
 */
bool ov_sdes_srtp_init(void);

/** Generate a new random key. @returns false on error */
bool ov_sdes_crypto_create(ov_sdes_crypto *out, uint32_t tag,
                           ov_sdes_suite suite);

/** Parse the value of a=crypto. @returns false if it is not supported */
bool ov_sdes_crypto_parse(const char *value, ov_sdes_crypto *out);

/** Format the value of a=crypto. @returns false if there is no key */
bool ov_sdes_crypto_print(const ov_sdes_crypto *self,
                          char out[OV_SDES_CRYPTO_MAX]);

/** @returns true if both have the same key and suite, whatever the tag is */
bool ov_sdes_crypto_equals(const ov_sdes_crypto *a, const ov_sdes_crypto *b);

/**
 * Create the SRTP state for one direction. Keep as long as its key is used.
 *
 * @param crypto the key of whoever sends
 * @param send   true: to protect, false: to unprotect
 * @returns NULL on error
 */
ov_sdes_srtp *ov_sdes_srtp_create(const ov_sdes_crypto *crypto, bool send);

/** @returns NULL */
ov_sdes_srtp *ov_sdes_srtp_free(ov_sdes_srtp *self);

/**
 * Encrypt an RTP or RTCP packet in place.
 *
 * @param self  state to send
 * @param rtcp  true: RTCP packet, false: RTP packet
 * @param data  packet buffer, aligned to 4 bytes
 * @param bytes length of packet, updated on success
 * @param size  total buffer capacity: at least OV_SDES_SRTP_TRAILER more than
 *              *bytes
 * @returns false on error; the packet must not be used then
 */
bool ov_sdes_srtp_protect(ov_sdes_srtp *self, bool rtcp, uint8_t *data,
                          size_t *bytes, size_t size);

/** SSRCs (senders) a state to unprotect takes packets of at most */
#define OV_SDES_SRTP_SSRCS_MAX 16

/**
 * Authenticate and decrypt an SRTP or SRTCP packet in place.
 *
 * The packets of OV_SDES_SRTP_SSRCS_MAX SSRCs are taken, the ones of their
 * first authentic packets: libsrtp keeps a stream of each one, others are
 * refused (a peer with the key had them grow with a new SSRC in each packet).
 *
 * @returns false if authentication fails, the packet is a replay, or of one
 *          SSRC more
 */
bool ov_sdes_srtp_unprotect(ov_sdes_srtp *self, bool rtcp, uint8_t *data,
                            size_t *bytes);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sdes_srtp_h */
