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
        @file           ov_pqc.h
        @author         Markus Töpfer

        @date           2026-12-08

        Portable post-quantum cryptography (hybrid PQC KEM + 256-bit
        ciphersuite) configuration helpers for TLS 1.3 and DTLS 1.2/1.3
        OpenSSL contexts.

        Prefers hybrid NIST ML-KEM groups (X25519MLKEM768, SecP256r1MLKEM768,
        SecP384r1MLKEM1024) with classical ECDHE fallback (X25519, P-256, P-384)
        for browser/WebRTC compatibility and OpenSSL 3.0-3.4 portability.

        ------------------------------------------------------------------------
*/
#ifndef ov_pqc_h
#define ov_pqc_h

#include <openssl/ssl.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Hybrid PQC KEM groups preferred, followed by classical ECDHE fallback. */
#define OV_PQC_HYBRID_GROUPS                                                   \
    "X25519MLKEM768:SecP256r1MLKEM768:SecP384r1MLKEM1024:X25519:P-256:P-384"

/** Strict PQC-only hybrid KEM groups (no classical-only fallback). */
#define OV_PQC_STRICT_GROUPS                                                   \
    "X25519MLKEM768:SecP256r1MLKEM768:SecP384r1MLKEM1024"

/** Classical fallback groups for OpenSSL versions without native ML-KEM. */
#define OV_PQC_CLASSICAL_GROUPS "X25519:P-256:P-384"

/** 256-bit TLS 1.3 / DTLS 1.3 ciphersuites preferred (128-bit PQ security). */
#define OV_PQC_TLS13_CIPHERSUITES                                              \
    "TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256:"                     \
    "TLS_AES_128_GCM_SHA256"

/** Strong 256-bit preferred TLS 1.2 / DTLS 1.2 fallback ciphers. */
#define OV_PQC_TLS12_CIPHERS                                                   \
    "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-RSA-AES256-GCM-SHA384:"               \
    "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:"               \
    "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256"

/*----------------------------------------------------------------------------*/

/** Post-quantum cryptography key-exchange enforcement policy. */
typedef enum {

    OV_PQC_POLICY_HYBRID = 0,   /**< Prefer hybrid ML-KEM, allow ECDHE fallback. */
    OV_PQC_POLICY_STRICT = 1,   /**< Require hybrid ML-KEM + TLS/DTLS 1.3 only. */
    OV_PQC_POLICY_CLASSICAL = 2 /**< Classical ECDHE groups only. */

} ov_pqc_policy;

/*----------------------------------------------------------------------------*/

/**
 * Parses a PQC policy string ("hybrid", "strict", "classical", case-insensitive).
 * Returns false if str is unrecognized; NULL or empty defaults to HYBRID.
 */
bool ov_pqc_policy_from_string(const char *str, ov_pqc_policy *out);

/*----------------------------------------------------------------------------*/

/**
 * Returns the canonical lowercase name of a PQC policy.
 */
const char *ov_pqc_policy_to_string(ov_pqc_policy policy);

/*----------------------------------------------------------------------------*/

/**
 * Returns true if the linked OpenSSL runtime supports hybrid PQC KEM groups
 * (e.g. X25519MLKEM768) with the library context of the default (its
 * providers). Cached after first check. The configuration functions below
 * check the groups with the context given, whatever this returns.
 */
bool ov_pqc_is_supported(void);

/*----------------------------------------------------------------------------*/

/**
 * Configures a TLS SSL_CTX with hybrid PQC key exchange groups (with
 * runtime fallback to classical groups on older OpenSSL) and 256-bit
 * preferred TLS 1.3 / TLS 1.2 ciphersuites.
 */
bool ov_pqc_configure_tls_ctx(SSL_CTX *ctx);

/*----------------------------------------------------------------------------*/

/**
 * Configures a TLS SSL_CTX according to the given PQC policy.
 * OV_PQC_POLICY_STRICT enforces TLS 1.3 minimum and hybrid PQC groups only,
 * failing closed if the OpenSSL runtime lacks ML-KEM support.
 */
bool ov_pqc_configure_tls_ctx_with_policy(SSL_CTX *ctx, ov_pqc_policy policy);

/*----------------------------------------------------------------------------*/

/**
 * Applies the given PQC policy to one connection, as
 * ov_pqc_configure_tls_ctx_with_policy does for a context. To be called by a
 * ClientHello callback which changes the context (SSL_set_SSL_CTX, SNI): that
 * changes the certificate only, the groups stay the ones of the former context.
 * ssl may be partly configured on failure: the handshake is to be refused.
 */
bool ov_pqc_configure_tls_ssl_with_policy(SSL *ssl, ov_pqc_policy policy);

/*----------------------------------------------------------------------------*/

/**
 * Configures a DTLS SSL_CTX for DTLS 1.2..1.3 (when DTLS 1.3 is supported
 * by OpenSSL, else DTLS 1.2), hybrid PQC key exchange groups (with classical
 * fallback), and 256-bit preferred ciphersuites.
 */
bool ov_pqc_configure_dtls_ctx(SSL_CTX *ctx);

/*----------------------------------------------------------------------------*/

/**
 * Configures a DTLS SSL_CTX according to the given PQC policy.
 * OV_PQC_POLICY_STRICT enforces DTLS 1.3 minimum and hybrid PQC groups only,
 * failing closed if the OpenSSL runtime lacks DTLS 1.3 or ML-KEM support.
 */
bool ov_pqc_configure_dtls_ctx_with_policy(SSL_CTX *ctx, ov_pqc_policy policy);

/*----------------------------------------------------------------------------*/

/**
 * Returns the negotiated TLS/DTLS key-exchange group name (e.g.
 * "X25519MLKEM768"), or NULL if unavailable.
 */
const char *ov_pqc_get_negotiated_group_name(const SSL *ssl);

/*----------------------------------------------------------------------------*/

/**
 * Returns true if the given group name indicates a post-quantum or hybrid
 * post-quantum KEM group (e.g. contains "MLKEM").
 */
bool ov_pqc_is_group_pqc(const char *group_name);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_pqc_h */
