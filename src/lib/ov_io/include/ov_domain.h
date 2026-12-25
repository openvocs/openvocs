/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_domain.h
        @author         Markus Töpfer

        @date           2020-12-18

        ov_domain is a structure intendet do be used in ov_io as an array
        of domains and to hold all domain specific data.

        ------------------------------------------------------------------------
*/
#ifndef ov_domain_h
#define ov_domain_h

#include <limits.h>
#include <ov_base/ov_dict.h>
#include <ov_value/ov_value.h>

#include <openssl/ssl.h>

#include <ov_encryption/ov_pqc.h>
#include <ov_http/ov_websocket_message.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

typedef struct ov_domain ov_domain;
typedef struct ov_domain_config ov_domain_config;

/** Max origins of csp.origin of a domain */
#define OV_DOMAIN_CSP_ORIGINS_MAX 8

/** Max length of one origin of csp.origin, its terminating 0 included */
#define OV_DOMAIN_CSP_ORIGIN_MAX 256

/** Magic byte identifying an initialized ov_domain instance. */
#define OV_DOMAIN_MAGIC_BYTE 0x0D0C

/*----------------------------------------------------------------------------*/

/**
 * Configuration for a single TLS/HTTPS domain.
 */
struct ov_domain_config {

    /** UTF-8 domain name (supports non-ASCII names). */
    struct {

        uint8_t start[PATH_MAX]; /**< Domain name bytes. */
        size_t length;           /**< Length of the domain name in bytes. */

    } name; /**< UTF-8 domain name. */

    /**
     * Whether this is the default domain.
     * MAY be set on at most one domain in a configuration to allow
     * IP-based HTTPS access without SNI.
     */
    bool is_default;

    /** TLS certificate and CA configuration for the domain. */
    struct {

        char cert[PATH_MAX]; /**< Path to the PEM certificate file. */
        char key[PATH_MAX];  /**< Path to the PEM private key file. */

        /** Certificate authority settings for peer verification. */
        struct {

            char file[PATH_MAX]; /**< Path to the CA verification file. */
            char path[PATH_MAX]; /**< Path to the directory of CA certificates. */

        } ca; /**< Certificate authority verification settings. */

    } certificate; /**< TLS certificate and CA settings. */

    /** Post-quantum cryptography policy (default: OV_PQC_POLICY_HYBRID). */
    ov_pqc_policy pqc;

    /** Document root directory path for static HTTPS content. */
    char path[PATH_MAX];

    /** Other servers the pages of the domain use, e.g. a backup signaling
     *  server: "wss://host[:port]" or "https://host[:port]" (no path, :443
     *  is dropped). Each is part of connect-src and media-src of the CSP;
     *  one of https:// is accepted as Origin of a WebSocket, which is the
     *  one a page of the other server sends. */
    struct {

        /** the origins, unused ones empty */
        char origin[OV_DOMAIN_CSP_ORIGINS_MAX][OV_DOMAIN_CSP_ORIGIN_MAX];

    } csp; /**< Origins of other servers for the CSP and WebSocket Origin. */

    /** Strict-Transport-Security: for the names below the one of the domain
     *  too (includeSubDomains), unless this is set ("hsts": {"subdomains":
     *  false}), e.g. for a domain whose other hosts serve no HTTPS. */
    struct {

        /** no includeSubDomains in Strict-Transport-Security */
        bool no_subdomains;

    } hsts; /**< Strict-Transport-Security of the domain. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*----------------------------------------------------------------------------*/

/**
 * Runtime state and configuration for a configured TLS/HTTPS domain.
 *
 * The layout is frozen within version 4; reserved[] is for later versions
 * (ov_domain_load() returns a contiguous array indexed by callers, and
 * ov_domain_init() initializes caller-provided storage).
 */
struct ov_domain {

    const uint16_t magic_byte; /**< Magic byte identifying ov_domain (OV_DOMAIN_MAGIC_BYTE). */
    ov_domain_config config;   /**< Domain configuration. */

    /** TLS context state for this domain. */
    struct {

        SSL_CTX *tls; /**< OpenSSL TLS context configured for this domain. */

    } context; /**< TLS context state. */

    /** WebSocket handling state for this domain. */
    struct {

        ov_websocket_message_config config; /**< WebSocket message parsing configuration. */

        ov_dict *uri; /**< Dictionary mapping URIs to WebSocket callbacks. */

    } websocket; /**< WebSocket handling state. */

    /** Event handler routing state for this domain. */
    struct {

        ov_dict *uri; /**< Dictionary mapping URIs to event handler callbacks. */

    } event_handler; /**< Event handler routing state. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Whether origin is one for csp.origins: "wss://" or "https://", a host
    name, an IPv4 address or an IPv6 address in [], an optional port, nothing
    else.
*/
bool ov_domain_csp_origin_valid(const char *origin);

/**
    This function will set the magic byte,
    and clean all other values of the domain struct.
*/
bool ov_domain_init(ov_domain *domain);

/*----------------------------------------------------------------------------*/

/**
    Verify existence and read access to all required path parameter set in
    the config.
*/
bool ov_domain_config_verify(const ov_domain_config *config);

/*----------------------------------------------------------------------------*/

/**
    This function will read all JSON files at path and create the
    ov_domain array.

    Who may add a file to path may add a domain: the directory is refused
    (false) unless it may be trusted as a config (ov_config_fd_trusted: of
    root or the effective user, not writable by others, by its group only
    as a user private group). So is each file (ignored, logged), checked on
    the descriptor it is read from (a link is followed, what it points to
    is checked). Any regular file whose name does not start with "." is
    read (no ending needed), but for backups of editors and package
    managers: "x~", "#x#", "x.bak", "x.orig", "x.rej", "x.swp", "x.tmp",
    "x.dpkg-*", "x.rpmnew", "x.rpmsave", "x.rpmorig".

    It will initialized the domains TLS context and load the certificates.

    @param path     PATH to read
    @param size     pointer to size of array to be set
    @param array    pointer to array to create *array MUST be NULL!

    @returns true if the array was created and all configs are set in array
    @returns false if ANY TLS context was NOT initialized
*/
bool ov_domain_load(const char *path, size_t *size, ov_domain **array);

/*----------------------------------------------------------------------------*/

/**
    This funcion will walk some array of ov_domain entires and
    clean all data contained, before actually freeing the array.

    It SHOULD be called before the array will run out of scope to free all
    SSL related content.

    @param size     size of the array
    @param array    pointer of the array
*/
bool ov_domain_array_clean(size_t size, ov_domain *array);

/*----------------------------------------------------------------------------*/

/**
    This function will clear all entry of some domain array, and free the
    pointer to the array.

    @param size     size of the array
    @param array    pointer of the array
*/
ov_domain *ov_domain_array_free(size_t size, ov_domain *array);

/*----------------------------------------------------------------------------*/

/**
    This function will unset the TLS context of a domain.
    It MUST be called to free up the SSL context.
*/
void ov_domain_deinit_tls_context(ov_domain *domain);

/*----------------------------------------------------------------------------*/

/**
    Create a config out of some JSON object.

    Will check for KEY OV_KEY_DOMAIN or try to parse the input direct.

    Expected input:

    {
        "name":"<some name>",
        "path":"<path document root>",
        "pqc":"<hybrid | strict | classical>", (optional, default hybrid, any
                                                other value is an error)
        "certificate":
        {
            "authority":
            {
                "file":"<path ca file>",
                "path":"<path ca dir>"
            },
            "file":"<path certificate file>",
            "key":"<path certificate key>"
        }
    }
    @param value    ov_value to parse
*/
ov_domain_config ov_domain_config_from_value(const ov_value *value);

/*----------------------------------------------------------------------------*/

/**
    Create the ov_value config of form @see ov_domain_config_from_value
*/
ov_value *ov_domain_config_to_value(ov_domain_config config);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_domain_h */
