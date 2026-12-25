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
        @file           ov_ice_proxy_generic_dtls_config.h
        @author         Markus Toepfer

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_generic_dtls_config_h
#define ov_ice_proxy_generic_dtls_config_h

#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_ICE_PROXY_SSL_KEY "ssl" /**< JSON config key for SSL/TLS settings. */
#define OV_ICE_PROXY_SSL_KEY_CERTIFICATE_FILE "certificate" /**< JSON config key for certificate file path. */
#define OV_ICE_PROXY_SSL_KEY_CERTIFICATE_KEY "key" /**< JSON config key for private key file path. */
#define OV_ICE_PROXY_SSL_KEY_CA_FILE "CA file" /**< JSON config key for CA verification file path. */
#define OV_ICE_PROXY_SSL_KEY_CA_PATH "CA path" /**< JSON config key for CA verification directory path. */
#define OV_ICE_PROXY_SSL_KEY_DTLS_STRP "srtp" /**< JSON config key for SRTP settings. */
#define OV_ICE_PROXY_SSL_KEY_DTLS "dtls" /**< JSON config key for DTLS settings. */
#define OV_ICE_PROXY_SSL_KEY_DTLS_KEY_QUANTITY "quantity" /**< JSON config key for number of DTLS cookie keys. */
#define OV_ICE_PROXY_SSL_KEY_DTLS_KEY_LENGTH "length" /**< JSON config key for DTLS cookie key length. */
#define OV_ICE_PROXY_SSL_KEY_DTLS_KEY_LIFETIME_USEC "lifetime usec" /**< JSON config key for DTLS cookie key lifetime in microseconds. */

/*----------------------------------------------------------------------------*/

/** Default colon-separated list of supported DTLS-SRTP protection profiles. */
#define ov_ice_proxy_generic_dtls_SRTP_PROFILES                                \
    "SRTP_AEAD_AES_256_GCM:"                                                   \
    "SRTP_AEAD_AES_128_GCM:"                                                   \
    "SRTP_AES128_CM_SHA1_80"

#define OV_ICE_PROXY_SRTP_PROFILE_MAX 1024 /**< Maximum byte length of the SRTP profile string. */

#define OV_ICE_PROXY_SRTP_KEY_MAX 48  /**< Maximum SRTP master key buffer size (min 32 key + 14 salt). */
#define OV_ICE_PROXY_SRTP_SALT_MAX 14 /**< Maximum SRTP master salt size in bytes (112-bit salt). */

#define OV_ICE_PROXY_SSL_BUFFER_SIZE 16000 /**< Maximum SSL I/O buffer size in bytes. */

/** Maximum byte length of a formatted DTLS certificate fingerprint string. */
#define ov_ice_proxy_generic_dtls_FINGERPRINT_MAX                              \
    3 * OV_SHA512_SIZE + 10 // SPname/0 HEX

/*----------------------------------------------------------------------------*/

/** DTLS handshake role (active client vs. passive server). */
typedef enum {

    OV_ICE_PROXY_GENERIC_DTLS_ACTIVE = 1, /**< Active DTLS role (initiates handshake). */
    OV_ICE_PROXY_GENERIC_DTLS_PASSIVE = 2 /**< Passive DTLS role (waits for ClientHello). */

} ov_ice_proxy_generic_dtls_type;

/*----------------------------------------------------------------------------*/

/** DTLS and SRTP configuration for a generic ICE proxy. */
typedef struct ov_ice_proxy_generic_dtls_config {

    /*
     *      Certificate configuration for SSL,
     *      including pathes to certificate, key and verification chains.
     */

    char cert[PATH_MAX]; /**< Path to the PEM certificate file. */
    char key[PATH_MAX];  /**< Path to the PEM private key file. */

    /** Certificate authority verification paths. */
    struct {

        char file[PATH_MAX]; /**< Path to CA verification file. */
        char path[PATH_MAX]; /**< Path to CA verification directory. */

    } ca; /**< Certificate authority verification paths. */

    /*
     *      SRTP specific configuration
     */

    /** SRTP specific configuration. */
    struct {

        char profile[OV_ICE_PROXY_SRTP_PROFILE_MAX]; /**< Colon-separated SRTP protection profiles. */

    } srtp; /**< SRTP specific configuration. */

    /*
     *      DTLS specific configuration
     */

    /** DTLS specific configuration. */
    struct {

        /** DTLS stateless cookie key rotation parameters. */
        struct {

            size_t quantity; /**< Number of DTLS keys used for cookies. */
            size_t length;   /**< Minimum length of DTLS cookie keys in bytes. */

            uint64_t lifetime_usec; /**< Lifetime of DTLS cookie keys in microseconds. */

        } keys; /**< DTLS stateless cookie key rotation parameters. */

    } dtls; /**< DTLS specific configuration. */

    uint64_t reconnect_interval_usec; /**< DTLS handshake retry interval in microseconds. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_generic_dtls_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Parse an ov_ice_proxy_generic_dtls_config from a configuration ov_value object. */
ov_ice_proxy_generic_dtls_config
ov_ice_proxy_generic_dtls_config_from_value(const ov_value *v);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_generic_dtls_config_h */
