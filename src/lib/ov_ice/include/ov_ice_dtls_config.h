/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_dtls_config.h
        @author         Markus Töpfer

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_dtls_config_h
#define ov_ice_dtls_config_h

#include <ov_net/ov_socket.h>
#include <ov_encryption/ov_hash.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_ICE_SSL_KEY "ssl" /**< JSON key for SSL section. */
#define OV_ICE_SSL_KEY_CERTIFICATE_FILE "certificate" /**< JSON key for cert file. */
#define OV_ICE_SSL_KEY_CERTIFICATE_KEY "key" /**< JSON key for private key file. */
#define OV_ICE_SSL_KEY_CA_FILE "CA file" /**< JSON key for CA verify file. */
#define OV_ICE_SSL_KEY_CA_PATH "CA path" /**< JSON key for CA directory. */
#define OV_ICE_SSL_KEY_DTLS_STRP "srtp" /**< JSON key for SRTP profile. */
#define OV_ICE_SSL_KEY_DTLS "dtls" /**< JSON key for DTLS section. */
#define OV_ICE_SSL_KEY_DTLS_KEY_QUANTITY "quantity" /**< JSON key for cookie key count. */
#define OV_ICE_SSL_KEY_DTLS_KEY_LENGTH "length" /**< JSON key for cookie key length. */
#define OV_ICE_SSL_KEY_DTLS_KEY_LIFETIME_USEC "lifetime usec" /**< JSON key for cookie key lifetime. */

/*----------------------------------------------------------------------------*/

/** Default DTLS-SRTP profiles (SRTP_AES128_CM_SHA1_32 is not offered, see ov_dtls.h). */
#define OV_ICE_DTLS_SRTP_PROFILES                                              \
    "SRTP_AEAD_AES_256_GCM:"                                                   \
    "SRTP_AEAD_AES_128_GCM:"                                                   \
    "SRTP_AES128_CM_SHA1_80"

#define OV_ICE_SRTP_PROFILE_MAX 1024 /**< Max SRTP profile string length. */

#define OV_ICE_SRTP_KEY_MAX 48  /**< Max SRTP key length (min 32 key + 14 salt). */
#define OV_ICE_SRTP_SALT_MAX 14 /**< SRTP salt length (112 bit). */

#define OV_ICE_SSL_BUFFER_SIZE 16000 /**< Max SSL buffer size. */

/** Default DTLS fingerprint buffer max length (SPname/0 HEX). */
#define OV_ICE_DTLS_FINGERPRINT_MAX 3 * OV_SHA512_SIZE + 10

#define OV_ICE_DTLS_RECONNECT_INTERVAL_USEC 50000 /**< Default DTLS reconnect interval (50ms). */
#define OV_ICE_DTLS_KEY_LIFETIME_USEC 60000000    /**< Default DTLS cookie key lifetime (1min). */
#define OV_ICE_DTLS_KEY_QUANTITY 20               /**< Default DTLS cookie key count. */
#define OV_ICE_DTLS_KEY_LENGTH 20                 /**< Default DTLS cookie key length. */

/*----------------------------------------------------------------------------*/

/** DTLS handshake role (active client or passive server). */
typedef enum {

    OV_ICE_DTLS_ACTIVE = 1,  /**< Active (DTLS client) role. */
    OV_ICE_DTLS_PASSIVE = 2  /**< Passive (DTLS server) role. */

} ov_ice_dtls_type;

/*----------------------------------------------------------------------------*/

/** Configuration for ICE DTLS/SRTP sessions. */
typedef struct ov_ice_dtls_config {

    char cert[PATH_MAX]; /**< Path to PEM certificate file. */
    char key[PATH_MAX];  /**< Path to PEM private key file. */

    struct {

        char file[PATH_MAX]; /**< Path to CA verify file. */
        char path[PATH_MAX]; /**< Path to CAs directory. */

    } ca; /**< Certificate authority verification paths. */

    struct {

        char profile[OV_ICE_SRTP_PROFILE_MAX]; /**< Colon-separated SRTP profiles. */

    } srtp; /**< SRTP specific configuration. */

    struct {

        struct {

            size_t quantity; /**< Amount of DTLS keys used for cookies. */
            size_t length;   /**< Min length of DTLS cookie. */

            uint64_t lifetime_usec; /**< Lifetime of keys in usecs. */

        } keys; /**< DTLS cookie key rotation parameters. */

    } dtls; /**< DTLS specific configuration. */

    uint64_t reconnect_interval_usec; /**< Handshaking interval in usecs. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_dtls_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Parse ov_ice_dtls_config from a JSON value. */
ov_ice_dtls_config ov_ice_dtls_config_from_value(const ov_value *v);

/** Fill missing fields of c with default values. */
bool ov_ice_dtls_config_init(ov_ice_dtls_config *c);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_core_dtls_config_h */
