/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_dtls.h
        @author         Markus

        @date           2023-12-13


        ------------------------------------------------------------------------
*/
#ifndef ov_dtls_h
#define ov_dtls_h

#include "ov_hash.h"
#include <limits.h>
#include <openssl/ssl.h>
#include <ov_net/ov_event_loop.h>
#include <ov_value/ov_value.h>
#include <ov_net/ov_socket.h>
#include <pthread.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * Default DTLS-SRTP protection profile list.
 *
 * The AEAD profiles (RFC 7714) are preferred; the profiles of RFC 5764 are
 * offered for peers without them. Whoever uses these profiles needs SRTP
 * policies for each of them.
 *
 * SRTP_AES128_CM_SHA1_32 is not offered by default: its 32 bit tag gives a
 * forgery chance of 2^-32 per packet. It is still accepted if configured.
 */
#define OV_DTLS_SRTP_PROFILES                                                  \
    "SRTP_AEAD_AES_256_GCM:"                                                   \
    "SRTP_AEAD_AES_128_GCM:"                                                   \
    "SRTP_AES128_CM_SHA1_80"

/** Maximum byte length of an SRTP profile list string. */
#define OV_DTLS_PROFILE_MAX 1024

/** Maximum SRTP master key length in bytes (min 32-byte key + 14-byte salt). */
#define OV_DTLS_KEY_MAX 48
/** Maximum SRTP master salt length in bytes (112-bit salt). */
#define OV_DTLS_SALT_MAX 14

/** Maximum SSL/DTLS datagram buffer size in bytes. */
#define OV_DTLS_SSL_BUFFER_SIZE 16000
/** Buffer size in bytes for formatted OpenSSL error strings. */
#define OV_DTLS_SSL_ERROR_STRING_SIZE 200

/** Maximum buffer size in bytes for a formatted RFC 8122 certificate fingerprint. */
#define OV_DTLS_FINGERPRINT_MAX (3 * OV_SHA512_SIZE + 10)

/*----------------------------------------------------------------------------*/

/** Opaque DTLS context and cookie key manager instance. */
typedef struct ov_dtls ov_dtls;

/*----------------------------------------------------------------------------*/

/** DTLS handshake role (SDP setup attribute). */
typedef enum {

    OV_DTLS_ACTIVE = 1,  /**< Active (client) DTLS role. */
    OV_DTLS_PASSIVE = 2  /**< Passive (server) DTLS role. */

} ov_dtls_type;

/*----------------------------------------------------------------------------*/

/** Configuration parameters for creating an ov_dtls context. */
typedef struct {

    ov_event_loop *loop; /**< Event loop used for cookie key rotation timers. */

    /*
     *      Certificate configuration for SSL,
     *      including pathes to certificate, key and verification chains.
     */

    char cert[PATH_MAX]; /**< Path to the PEM certificate chain file. */
    char key[PATH_MAX];  /**< Path to the PEM private key file. */

    struct {

        char file[PATH_MAX]; /**< Path to CA verification file. */
        char path[PATH_MAX]; /**< Path to directory of trusted CA certificates. */

    } ca; /**< CA verification settings. */

    /*
     *      SRTP specific configuration
     */

    struct {

        char profile[OV_DTLS_PROFILE_MAX]; /**< Colon-separated SRTP protection profiles. */

    } srtp; /**< SRTP-specific configuration. */

    /*
     *      DTLS specific configuration
     */

    struct {

        struct {

            /* Keys of the DTLS cookies. 0 is the default, values out of
             * range are set to the nearest limit.
             *
             * Each instance has its own keys. After lifetime_usec new
             * keys are generated; cookies of the keys before are accepted
             * for one more lifetime. */

            size_t quantity; /**< Number of DTLS cookie keys (1..1000, default 10). */
            size_t length;   /**< Length of each cookie key in bytes (16..255, default 20). */

            uint64_t lifetime_usec; /**< Cookie key lifetime in microseconds (>= 1s, default 300s). */

        } keys; /**< DTLS stateless cookie key rotation settings. */

    } dtls; /**< DTLS-specific configuration. */

    uint64_t reconnect_interval_usec; /**< Handshake retransmission/reconnect interval in microseconds. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_dtls_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Parse a DTLS/SSL configuration JSON object into `out`.
 *
 * Validates that `certificate` and `key` exist and are readable files,
 * validates optional `CA file` (readable file) and `CA path` (directory),
 * parses optional `srtp` (falling back to `default_srtp` when non-NULL),
 * and reads cookie key settings from `keys_subkey` (supporting both
 * `"lifetime usec"` / `"lifetime"` and the legacy `"quantiy"` key).
 *
 * When `apply_key_limits` is true, out-of-range key settings are clamped and
 * missing or invalid values receive `ov_dtls` defaults; when false, missing
 * or out-of-range key numbers are left as `0` for caller-specific defaults.
 *
 * @param conf             JSON object containing certificate and key fields
 * @param keys_subkey      sub-object name for cookie keys (e.g. `"keys"` or `"dtls"`)
 * @param default_srtp     default SRTP profile list if `"srtp"` is absent (may be NULL)
 * @param apply_key_limits whether to clamp and fill `ov_dtls` default key limits
 * @param out              output configuration struct (zeroed on failure)
 * @returns true on success, false on missing/unreadable files or overflow.
 */
bool ov_dtls_config_parse_object(const ov_value *conf, const char *keys_subkey,
                                 const char *default_srtp,
                                 bool apply_key_limits, ov_dtls_config *out);

/**
 * Parse an ov_dtls_config from a JSON value (either at
 * `/interconnect/tls/dtls` or directly from the root object).
 *
 * @param input JSON configuration value
 * @returns parsed configuration (zeroed on error or invalid input)
 */
ov_dtls_config ov_dtls_config_from_value(const ov_value *input);

/**
 * Create and initialize a new ov_dtls instance with an OpenSSL DTLS SSL_CTX
 * and rotating DTLS cookie keys.
 *
 * @param config DTLS configuration (must specify loop, cert, and key)
 * @returns newly allocated ov_dtls instance, or NULL on failure
 */
ov_dtls *ov_dtls_create(ov_dtls_config config);

/**
 * Streams (SSL) created from the context of self MAY outlive self, but
 * neither generate nor accept cookies any more.
 */
ov_dtls *ov_dtls_free(ov_dtls *self);

/*----------------------------------------------------------------------------*/

/**
 * Return the RFC 8122 certificate fingerprint string of this DTLS instance,
 * or NULL if self is NULL.
 */
const char *ov_dtls_get_fingerprint(const ov_dtls *self);

/*----------------------------------------------------------------------------*/

/**
 * Convert an ov_dtls_type role enum to its string representation
 * ("active", "passive", or "unset").
 */
const char *ov_dtls_type_to_string(ov_dtls_type type);

/*----------------------------------------------------------------------------*/

/**
 * Return the underlying OpenSSL SSL_CTX of this DTLS instance, or NULL.
 *
 * To be called in the thread of the loop of the config, for each new
 * handshake: if the timer which rotates the cookie keys could not be set
 * again (nor its retry after 1 s), the keys are renewed and the timer is
 * set here.
 */
SSL_CTX *ov_dtls_get_ctx(ov_dtls *self);

/*----------------------------------------------------------------------------*/

/**
 * Return the configured SRTP protection profile list string, or NULL.
 */
const char *ov_dtls_get_srtp_profile(ov_dtls *self);

/*----------------------------------------------------------------------------*/

/**
 * Return the configured CA verification file path, or NULL.
 */
const char *ov_dtls_get_verify_file(ov_dtls *self);

/*----------------------------------------------------------------------------*/

/**
 * Return the configured CA verification directory path, or NULL.
 */
const char *ov_dtls_get_verify_path(ov_dtls *self);

/*----------------------------------------------------------------------------*/

/**
 * Tell the address of the peer of a DTLS stream created from the context of
 * an ov_dtls (@see ov_dtls_get_ctx).
 *
 * The DTLS cookies depend on the address of the peer, and the streams are
 * not connected to sockets. A server (SSL_OP_COOKIE_EXCHANGE) MUST set the
 * peer before data of the peer is handed to the SSL, otherwise no cookie is
 * generated or accepted and the handshake fails.
 *
 * MAY be called again, e.g. for each datagram received. A cookie is only
 * valid for the host and port it was generated for.
 *
 * @param ssl   SSL created from ov_dtls_get_ctx
 * @param peer  address the datagrams of the peer are received from
 */
bool ov_dtls_set_peer(SSL *ssl, const ov_socket_data *peer);

/*----------------------------------------------------------------------------*/

/**
 * Format an X.509 certificate fingerprint per RFC 8122 ("<hash> XX:XX:...").
 */
bool ov_dtls_x509_fingerprint(const X509 *cert, ov_hash_function hash,
                              char *out, size_t size);

/**
 * Load a PEM X.509 certificate from path and write its RFC 8122 fingerprint
 * ("<hash> XX:XX:...") to out.
 */
bool ov_dtls_cert_file_fingerprint(const char *path, ov_hash_function hash,
                                   char *out, size_t size);

/**
 * Verify a peer certificate against an SDP/RFC 8122 fingerprint string
 * ("<hash> XX:XX:..."). Only SHA-256/384/512 are accepted (MD5/SHA-1/SHA-224
 * are rejected). Comparison is case-insensitive and constant-time.
 */
bool ov_dtls_verify_peer_fingerprint(const X509 *cert,
                                     const char *expected_fingerprint);

/*----------------------------------------------------------------------------*/

/**
 * Writer callback invoked by an OpenSSL DTLS BIO created with
 * ov_dtls_bio_method_create().
 */
typedef int (*ov_dtls_bio_write_fn)(BIO *bio, const char *in, int size);

/**
 * Create a canonical OpenSSL DTLS writer BIO_METHOD with shared ctrl/create/
 * destroy handlers. BIO_get_data(bio) remains owned/managed by the caller.
 */
BIO_METHOD *ov_dtls_bio_method_create(const char *name,
                                      ov_dtls_bio_write_fn write_fn);

/**
 * DISCOURAGED: use ov_dtls_bio_write_result_error() in new code; this one is
 * kept for the writers which still use it.
 *
 * Normalize a non-blocking send result for a DTLS writer BIO, setting
 * BIO_set_retry_write on EAGAIN/EWOULDBLOCK/EINTR.
 *
 * REQUIREMENT: the decision is taken of the errno of the calling thread. It
 * is the errno of the send only if the send was a system call which failed
 * and nothing was called in between. A writer which may fail without a
 * system call (no socket, no address) MUST set errno to 0 before it sends,
 * else the errno left by whatever ran before (e.g. EAGAIN of the last read
 * of the event loop) turns a failure into a write to be repeated. Prefer
 * ov_dtls_bio_write_result_error(), which takes the error as argument.
 */
int ov_dtls_bio_write_result(BIO *bio, int result);

/**
 * As ov_dtls_bio_write_result(), with the error of the send given by the
 * caller instead of the errno found: BIO_set_retry_write is set if result is
 * negative and error is EAGAIN, EWOULDBLOCK or EINTR. error is ignored for a
 * result >= 0; pass 0 for a failure without a system call.
 *
 * @returns result, -1 if bio is NULL
 */
int ov_dtls_bio_write_result_error(BIO *bio, int result, int error);

/**
 * Reference-counted, mutex-guarded holder for a shared custom OpenSSL DTLS
 * writer BIO_METHOD. Initialize statically with OV_DTLS_BIO_FILTER_INIT().
 */
typedef struct ov_dtls_bio_filter {

    pthread_mutex_t lock;          /**< Synchronizes method lifecycle & BIO creation. */
    BIO_METHOD *method;            /**< Lazily created OpenSSL BIO_METHOD. */
    size_t users;                  /**< Active user reference count. */
    size_t active_bios;            /**< Live BIO instances still referencing method. */
    const char *name;              /**< Human-readable OpenSSL BIO_METHOD name. */
    ov_dtls_bio_write_fn write_fn; /**< Underlying datagram write callback. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_dtls_bio_filter;

/** Static initializer for an ov_dtls_bio_filter instance. */
#define OV_DTLS_BIO_FILTER_INIT(filter_name, filter_write_fn)                  \
    {                                                                          \
        .lock = PTHREAD_MUTEX_INITIALIZER,                                     \
        .method = NULL,                                                        \
        .users = 0,                                                            \
        .active_bios = 0,                                                      \
        .name = (filter_name),                                                 \
        .write_fn = (filter_write_fn),                                         \
    }

/**
 * Increment the user refcount of a DTLS BIO filter, lazily creating its
 * OpenSSL BIO_METHOD on the first user.
 */
bool ov_dtls_bio_filter_init(ov_dtls_bio_filter *filter);

/**
 * Decrement the user refcount of a DTLS BIO filter, freeing its OpenSSL
 * BIO_METHOD once the last user releases it.
 */
void ov_dtls_bio_filter_deinit(ov_dtls_bio_filter *filter);

/**
 * Allocate a new OpenSSL BIO backed by the filter's BIO_METHOD and bind
 * user_data to it via BIO_set_data().
 */
BIO *ov_dtls_bio_filter_create_bio(ov_dtls_bio_filter *filter, void *user_data);

/**
 * Open a private key file to be read, the check of the keys of ov_dtls and
 * ov_io: a regular file (a link to one is followed) which others may not
 * access in any way and its group may not write to (`st_mode & 0027`:
 * refused, logged, errno EPERM; root:openvocs 0640 is accepted), and which
 * is of root or of the effective user of the process (else refused, logged,
 * errno EPERM). So is one with an ACL by which others may read or change it:
 * a user other than root, the owner and the effective one, or a group, but
 * for a group of the process which may read, on Linux
 * (ov_config_fd_acl_is_private). One which is executable by its group, or
 * readable by the group of a file which is not of root, is warned of.
 *
 * @return the descriptor (blocking, close-on-exec), -1 on error (errno
 *         EINVAL for no path or no regular file, EPERM for the mode, the
 *         owner or the ACL, else that of open)
 */
int ov_dtls_private_key_open(const char *path);

/**
 * Use the PEM private key of @p path (checked by ov_dtls_private_key_open)
 * in @p ctx. The key is read from the descriptor checked, not by its path
 * again. The password callback of @p ctx, if any, is used.
 *
 * @return false on error (errno set; a key OpenSSL refused leaves its
 *         errors queued)
 */
bool ov_dtls_ctx_use_private_key_file(SSL_CTX *ctx, const char *path);

/**
 * Load PEM certificate chain and matching private key into an OpenSSL SSL_CTX.
 * The key is checked and read as by ov_dtls_ctx_use_private_key_file: one
 * others may access, or its group may write to, is refused.
 */
bool ov_dtls_ctx_load_certificates(SSL_CTX *ctx, const char *cert,
                                   const char *key, const char *label);

/** Days left of a certificate below which a warning is logged */
#define OV_DTLS_CERTIFICATE_WARNING_DAYS 30

/**
 * The days a certificate of @p ctx is still valid: the first one of its chain
 * (own certificate and intermediates) to expire counts.
 *
 * @param ctx the context, with its certificate loaded
 * @param days set to the full days left, negative if expired
 * @return false if there is no certificate, or its time cannot be read
 */
bool ov_dtls_ctx_certificate_days(SSL_CTX *ctx, int *days);

/**
 * Log how long the certificate of @p ctx is still valid: an error if it is
 * expired, a warning below OV_DTLS_CERTIFICATE_WARNING_DAYS, else an info.
 * An intermediate of its chain which is expired, or below these days, is a
 * warning of its own: only peers which need it refuse the certificate.
 * A certificate is read when a context is made: a renewed file is used once
 * the service is restarted, and says so.
 *
 * @param ctx the context, with its certificate loaded
 * @param name whose certificate it is, e.g. its path
 * @return false if there is no certificate
 */
bool ov_dtls_ctx_log_expiry(SSL_CTX *ctx, const char *name);

/**
 * As ov_dtls_ctx_log_expiry, once a day only: to be called from time to time.
 *
 * @param ctx the context, with its certificate loaded
 * @param name whose certificate it is, e.g. its path
 * @param last_usec when it was logged last, 0 to log it now; kept by the
 *                  caller
 * @return true if it was logged now
 */
bool ov_dtls_ctx_log_expiry_daily(SSL_CTX *ctx, const char *name,
                                  uint64_t *last_usec);

/**
 * Export DTLS-SRTP keying material (RFC 5764 §4.2 / RFC 7714) from a completed
 * handshake and return the selected SRTP protection profile name, or NULL.
 */
const char *ov_dtls_export_srtp_keys(SSL *ssl, uint32_t *key_len,
                                     uint32_t *salt_len, uint8_t *server_key,
                                     uint8_t *server_salt, uint8_t *client_key,
                                     uint8_t *client_salt);

/**
 * Inspect an incoming DTLS record and return true if it contains a well-formed
 * DTLS ClientHello advertising DTLS 1.3 (0xfefc) in its supported_versions
 * extension (RFC 9147).
 *
 * Passive DTLS servers on OpenSSL 3.5+ use this to route DTLS 1.2 ClientHellos
 * and malformed/truncated packets through DTLSv1_listen() (preserving stateless
 * cookie exchange), while allowing genuine DTLS 1.3 ClientHellos to negotiate
 * DTLS 1.3 + hybrid PQC via SSL_do_handshake().
 *
 * The answer is exact for a ClientHello within one record, and for a first
 * fragment which holds supported_versions. It is a GUESS for a fragmented
 * ClientHello (e.g. with a PQC key share) whose first fragment ends before
 * supported_versions: the order of the extensions is up to the client, and
 * the next fragments cannot be awaited without keeping state. Such a first
 * fragment is taken for DTLS 1.3 if it is of 512 bytes at least, the message
 * is of 16384 bytes at most, a TLS 1.3 cipher suite is offered, and
 * everything the fragment shows is well-formed. So true may be returned for a
 * ClientHello which does not offer DTLS 1.3 in the end: callers which leave
 * the stateless path on true MUST bound the state they keep for it (e.g. with
 * a deadline for the handshake).
 *
 * @param buffer incoming UDP datagram
 * @param size   byte length of buffer
 * @returns true if a well-formed DTLS ClientHello offers DTLS 1.3, or is a
 *          fragmented one which may do so; false otherwise
 */
bool ov_dtls_client_hello_offers_dtls13(const uint8_t *buffer, size_t size);

/**
 * Check whether a UDP datagram starts with a DTLS ClientHello of epoch 0:
 * the only datagram which may start a DTLS association. Only the record and
 * handshake type are looked at, the ClientHello itself is not parsed.
 *
 * @param buffer incoming UDP datagram
 * @param size   byte length of buffer
 * @returns true if the first record is a handshake record of epoch 0 whose
 *          first message is a ClientHello
 */
bool ov_dtls_is_client_hello(const uint8_t *buffer, size_t size);

/** Length of the random of a ClientHello */
#define OV_DTLS_CLIENT_RANDOM_SIZE 32

/**
 * The random of the ClientHello a UDP datagram starts with. A client sends
 * the same random again with each ClientHello of one handshake (after a
 * HelloVerifyRequest, a HelloRetryRequest, and when it sends its flight
 * again), so it tells the ClientHello of a handshake which is under way from
 * the one of a new handshake: compare with SSL_get_client_random().
 *
 * @param buffer incoming UDP datagram
 * @param size   byte length of buffer
 * @returns pointer to the OV_DTLS_CLIENT_RANDOM_SIZE bytes within buffer, or
 *          NULL if the datagram is no ClientHello (ov_dtls_is_client_hello),
 *          is not the first fragment of one, is not complete, or if record or
 *          fragment end before the random
 */
const uint8_t *ov_dtls_client_hello_random(const uint8_t *buffer, size_t size);

/**
 * The cookie of the ClientHello a UDP datagram starts with (the cookie field
 * of RFC 6347 4.2.1, legacy_cookie of RFC 9147 5.3), and its message_seq.
 *
 * message_seq is 0 for the first ClientHello of a handshake, and 1 for the
 * one which answers a HelloVerifyRequest (DTLS 1.2) or a HelloRetryRequest
 * (DTLS 1.3): a ClientHello of message_seq 0 starts a handshake of the
 * sender, one of a higher message_seq continues one. A DTLS 1.2 client
 * returns its cookie in the cookie field; the cookie field of DTLS 1.3 is
 * empty, its cookie is in an extension, which is not looked at here.
 *
 * @param buffer      incoming UDP datagram
 * @param size        byte length of buffer
 * @param message_seq set to the message_seq of the ClientHello (may be NULL)
 * @param cookie      set to the cookie within buffer, NULL if it is empty
 *                    (may be NULL)
 * @param length      set to the length of the cookie (may be NULL)
 * @returns true if the datagram starts with a ClientHello record, received
 *          in full, whose first fragment holds the cookie field; false
 *          otherwise (nothing is set then)
 */
bool ov_dtls_client_hello_cookie(const uint8_t *buffer, size_t size,
                                 uint16_t *message_seq, const uint8_t **cookie,
                                 size_t *length);

/**
 * Does a datagram start another handshake than the one a server is in, whose
 * peer did not return a cookie so far (ov_dtls_cookie_is_returned)?
 *
 * Anybody can send the first ClientHello of DTLS 1.3 with the address of the
 * peer: the association it starts MUST NOT keep the peer out, whose datagrams
 * are nothing to it. If this returns true, drop the association, and start a
 * new one with the datagram. A ClientHello which is sent again has the random
 * of the handshake, and changes nothing.
 *
 * @param ssl    association of a server
 * @param buffer incoming UDP datagram from the address of the association
 * @param size   byte length of buffer
 * @returns true if the handshake of ssl is not done, no cookie was returned,
 *          and the datagram holds the first ClientHello (message_seq 0, first
 *          fragment) with a random which is not the one of ssl
 */
bool ov_dtls_starts_other_handshake(const SSL *ssl, const uint8_t *buffer,
                                    size_t size);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_dtls_h */
