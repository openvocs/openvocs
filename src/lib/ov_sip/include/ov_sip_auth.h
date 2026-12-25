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
        @file           ov_sip_auth.h
        @author         Markus Töpfer

        @date           2026-12-10

        HTTP Digest authentication as used by SIP (RFC 3261 section 22,
        with the digest of RFC 7616 and its use within SIP of RFC 8760):

        the challenge of a server (WWW-Authenticate, Proxy-Authenticate),
        the credentials of a client (Authorization, Proxy-Authorization),
        the computation and the verification of the response, and nonces
        which are checked without state at the server.

        Algorithms: MD5, MD5-sess, SHA-256, SHA-256-sess, SHA-512-256,
        SHA-512-256-sess. Quality of protection: none (RFC 2069
        compatibility, MD5 only), auth and auth-int.

        Everything parsed is a view into the bytes parsed, nothing is
        copied: a parsed item is valid as long as the header value it was
        parsed from.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_auth_h
#define ov_sip_auth_h

#include <stdbool.h>
#include <stdint.h>

#include "ov_sip_header.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Digest authentication hash algorithms (RFC 3261, RFC 7616, RFC 8760). */
typedef enum {

    OV_SIP_AUTH_ALGORITHM_UNKNOWN = 0, /**< Unknown or unsupported algorithm */
    OV_SIP_AUTH_MD5,                   /**< MD5 */
    OV_SIP_AUTH_MD5_SESS,              /**< MD5-sess */
    OV_SIP_AUTH_SHA256,                /**< SHA-256 */
    OV_SIP_AUTH_SHA256_SESS,           /**< SHA-256-sess */
    OV_SIP_AUTH_SHA512_256,            /**< SHA-512-256 */
    OV_SIP_AUTH_SHA512_256_SESS        /**< SHA-512-256-sess */

} ov_sip_auth_algorithm;

/*----------------------------------------------------------------------------*/

/** Digest authentication quality of protection (qop). */
typedef enum {

    OV_SIP_AUTH_QOP_NONE = 0, /**< No qop directive (RFC 2069) */
    OV_SIP_AUTH_QOP_AUTH,     /**< qop=auth */
    OV_SIP_AUTH_QOP_AUTH_INT  /**< qop=auth-int */

} ov_sip_auth_qop;

/*----------------------------------------------------------------------------*/

/** Max size of a response (hex digest of SHA-256) with terminator */
#define OV_SIP_AUTH_RESPONSE_SIZE 65

/** Size of the buffer for a nonce of ov_sip_auth_nonce_create */
#define OV_SIP_AUTH_NONCE_SIZE 96

/*----------------------------------------------------------------------------*/

/** The name of the algorithm as used in the header ("SHA-256-sess") */
const char *ov_sip_auth_algorithm_to_string(ov_sip_auth_algorithm algorithm);

/** Parse the algorithm (case-insensitive) */
ov_sip_auth_algorithm ov_sip_auth_algorithm_from_string(const uint8_t *string,
                                                        size_t length);

/*
 *      ------------------------------------------------------------------------
 *
 *      CHALLENGE (WWW-Authenticate, Proxy-Authenticate)
 *
 *      ------------------------------------------------------------------------
 */

/** Parsed Digest challenge from WWW-Authenticate or Proxy-Authenticate. The
 * layout is frozen. */
typedef struct {

    ov_memory_pointer realm;  /**< Realm value without quotes */
    ov_memory_pointer nonce;  /**< Nonce value without quotes */
    ov_memory_pointer opaque; /**< Optional opaque value (.start NULL if absent) */
    ov_memory_pointer domain; /**< Optional domain value (.start NULL if absent) */

    /** Algorithm (defaults to MD5 if absent; UNKNOWN if unsupported). */
    ov_sip_auth_algorithm algorithm;

    bool qop_auth;     /**< Server offers qop=auth */
    bool qop_auth_int; /**< Server offers qop=auth-int */

    bool stale;    /**< Server indicated stale=true */
    bool userhash; /**< Server indicated userhash=true */

} ov_sip_auth_challenge;

/*----------------------------------------------------------------------------*/

/**
        Parse the value of ONE WWW-Authenticate or Proxy-Authenticate
        header ("Digest realm=..., nonce=...").

        @return true for a Digest challenge with realm and nonce.
        Any other scheme, a challenge without realm or nonce, a directive
        which is there twice or malformed syntax is false.
*/
bool ov_sip_auth_challenge_parse(ov_memory_pointer value,
                                 ov_sip_auth_challenge *out);

/**
        Create the value of a WWW-Authenticate / Proxy-Authenticate
        header.

        @param realm        mandatory
        @param nonce        mandatory
        @param opaque       optional
        @param algorithm    MUST be a known one
        @param qop_auth     offer qop auth
        @param qop_auth_int offer qop auth-int
        @param stale        add stale=true

        @return the value (to be freed), NULL on error. The strings MUST
        NOT contain a quote, backslash or control character.
*/
char *ov_sip_auth_challenge_create(const char *realm, const char *nonce,
                                   const char *opaque,
                                   ov_sip_auth_algorithm algorithm,
                                   bool qop_auth, bool qop_auth_int,
                                   bool stale);

/*
 *      ------------------------------------------------------------------------
 *
 *      CREDENTIALS (Authorization, Proxy-Authorization)
 *
 *      ------------------------------------------------------------------------
 */

/** Parsed Digest credentials from Authorization or Proxy-Authorization. The
 * layout is frozen. */
typedef struct {

    ov_memory_pointer username; /**< Username without quotes */
    ov_memory_pointer realm;    /**< Realm without quotes */
    ov_memory_pointer nonce;    /**< Nonce without quotes */
    ov_memory_pointer uri;      /**< Digest URI without quotes */
    ov_memory_pointer response; /**< Hex digest response without quotes */
    ov_memory_pointer cnonce;   /**< Client nonce (.start NULL if absent) */
    ov_memory_pointer opaque;   /**< Opaque string (.start NULL if absent) */

    ov_memory_pointer nc; /**< Nonce count as sent (8 hex digits) */
    uint32_t nonce_count; /**< Parsed numeric nonce count */

    ov_sip_auth_algorithm algorithm; /**< Selected digest algorithm */
    ov_sip_auth_qop qop;             /**< Selected quality of protection */

    bool userhash; /**< Whether username is a RFC 7616 userhash */

} ov_sip_auth_credentials;

/*----------------------------------------------------------------------------*/

/**
        Parse the value of ONE Authorization or Proxy-Authorization
        header.

        @return true for Digest credentials with username, realm, nonce,
        uri and response, and with cnonce and nc if (and only if) there
        is a qop. A qop other than auth and auth-int is false.
*/
bool ov_sip_auth_credentials_parse(ov_memory_pointer value,
                                   ov_sip_auth_credentials *out);

/*
 *      ------------------------------------------------------------------------
 *
 *      RESPONSE
 *
 *      ------------------------------------------------------------------------
 */

/**
        All a response is computed of.

        Username, realm, nonce, cnonce and uri are the content of the
        quoted-string within the header, as it was sent: a backslash
        escapes the character after it (RFC 7616 3.4, unq).
*/
typedef struct {

    ov_sip_auth_algorithm algorithm; /**< Digest algorithm */
    ov_sip_auth_qop qop;             /**< Quality of protection */

    ov_memory_pointer username; /**< Username */
    ov_memory_pointer realm;    /**< Protection realm */
    ov_memory_pointer password; /**< User password */

    ov_memory_pointer nonce;  /**< Server nonce */
    ov_memory_pointer cnonce; /**< Client nonce (required with qop or -sess) */
    uint32_t nonce_count;     /**< Nonce count (required with qop) */

    ov_memory_pointer method; /**< SIP method name */
    ov_memory_pointer uri;    /**< Digest-URI as sent in credentials */

    /** Request body for auth-int (empty body hash used if absent). */
    ov_memory_pointer body;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_auth_input;

/*----------------------------------------------------------------------------*/

/**
        Compute the response (lowercase hex digits, zero terminated).

        @param input    all of the input
        @param out      buffer for the response
        @param size     size of out, at least
                        OV_SIP_AUTH_RESPONSE_SIZE

        @return false for an unknown algorithm, missing input (e.g. no
        cnonce with a qop) or a buffer which is too small
*/
bool ov_sip_auth_response(const ov_sip_auth_input *input, char *out,
                          size_t size);

/**
        Create the value of an Authorization / Proxy-Authorization header
        which answers a challenge (client).

        The qop used is auth-int if the server offers it and a body is
        given, auth if offered, none otherwise. The cnonce is created
        randomly if needed. A challenge with userhash is answered with
        the hashed username (RFC 7616 3.4.4).

        @param challenge    parsed challenge of the server, the algorithm
                            MUST be known
        @param username     mandatory
        @param password     mandatory
        @param method       method of the request the header is for
        @param uri          Request-URI of that request
        @param body         (optional) body of that request
        @param nonce_count  how often the nonce is used, with this
                            request included (1 for the first)

        @return the value (to be freed), NULL on error
*/
char *ov_sip_auth_credentials_create(const ov_sip_auth_challenge *challenge,
                                     const char *username,
                                     const char *password, const char *method,
                                     const char *uri, ov_memory_pointer body,
                                     uint32_t nonce_count);

/**
        Verify parsed credentials of a request (server).

        The response is computed with the password and compared to the
        one of the credentials in constant time.

        NOT checked here, but to be checked by the caller: that the realm
        is the own one, that the nonce is one created by the server and
        not expired (ov_sip_auth_nonce_check), that the uri is the one of
        the request, the nonce count (ov_sip_auth_replay_check_nonce),
        and the ALGORITHM and the qop: both are the ones the client wrote
        in its credentials (MD5 if it wrote no algorithm), not the ones
        of the challenge. A server that offered SHA-256 and does not
        compare credentials->algorithm with its offer accepts an MD5
        response: use ov_sip_auth_credentials_verify_offered, or compare
        before calling this function.

        @param credentials  parsed credentials
        @param password     password of the user of the credentials
        @param method       method of the request
        @param body         (optional) body of the request, for auth-int

        @return true if the response is the one expected
*/
bool ov_sip_auth_credentials_verify(const ov_sip_auth_credentials *credentials,
                                    const char *password, const char *method,
                                    ov_memory_pointer body);

/**
        Verify parsed credentials of a request for a known user (server),
        with userhash too (RFC 7616 3.4.4).

        Like ov_sip_auth_credentials_verify, but the username is the one
        of the caller: it MUST be the username of the credentials, or with
        userhash the one whose hash is the username of the credentials.
        The response is computed with it.

        The user of credentials with userhash is found by comparing the
        username of the credentials with ov_sip_auth_userhash of each
        user of the realm.

        @param credentials  parsed credentials
        @param username     name of the user (mandatory), the name itself:
                            a backslash is a character of it ("DLR\\alice"
                            within a header is the user DLR\\alice)
        @param password     password of the user
        @param method       SIP method of the request
        @param body         (optional) body of the request, for auth-int

        @return true if the username fits and the response is the one
        expected
*/
bool ov_sip_auth_credentials_verify_user(
    const ov_sip_auth_credentials *credentials, const char *username,
    const char *password, const char *method, ov_memory_pointer body);

/**
        Verify parsed credentials against the algorithm the server
        offered (server): refuses a downgrade.

        Like ov_sip_auth_credentials_verify_user (with a username) or
        ov_sip_auth_credentials_verify (username NULL), but credentials
        whose algorithm has a weaker hash than weakest_offered are
        refused without computing anything. MD5 is weaker than SHA-256
        and SHA-512-256, those two are equal, -sess makes no difference.
        Credentials without algorithm parameter are MD5.

        The qop is still to be checked by the caller.

        @param credentials      parsed credentials
        @param weakest_offered  the weakest algorithm among the
                                challenges the server sent; an unknown
                                one refuses everything
        @param username         (optional) name of the user (the name
                                itself), mandatory for credentials with
                                userhash
        @param password         password of the user
        @param method           SIP method of the request
        @param body             (optional) body of the request

        @return true if the algorithm is strong enough and the response
        is the one expected
*/
bool ov_sip_auth_credentials_verify_offered(
    const ov_sip_auth_credentials *credentials,
    ov_sip_auth_algorithm weakest_offered, const char *username,
    const char *password, const char *method, ov_memory_pointer body);

/**
        The username sent with userhash: H(username ":" realm) as
        lowercase hex digits (RFC 7616 3.4.4).

        @param algorithm    algorithm of the credentials (the hash of a
                            -sess algorithm is the one without -sess)
        @param username     username to hash, the name itself
        @param realm        authentication realm, as within the header
                            (see ov_sip_auth_input)
        @param out          buffer for the hash (zero terminated)
        @param size         size of out, at least
                            OV_SIP_AUTH_RESPONSE_SIZE
*/
bool ov_sip_auth_userhash(ov_sip_auth_algorithm algorithm,
                          const char *username, ov_memory_pointer realm,
                          char *out, size_t size);

/*
 *      ------------------------------------------------------------------------
 *
 *      NONCE
 *
 *      A nonce of this implementation is "<time>.<random>.<mac>": the time
 *      of creation, random bytes (with a number of the nonce) and a
 *      HMAC-SHA-256 over both with a secret of the server. It is verified
 *      without state.
 *
 *      The clock (now_sec of ov_sip_auth_nonce_create, _nonce_check, the
 *      replay tracker and ov_sip_auth_verify_config): seconds of one and the
 *      same clock for all of them. It SHOULD be one which is never set, e.g.
 *      clock_gettime(CLOCK_MONOTONIC), if the secret is one of the process
 *      (chosen at random when it starts). Only a secret which is kept, or
 *      used by several hosts, needs the time of day.
 *
 *      With the time of day, a clock which is set back makes the nonces
 *      issued before invalid (they are of the future), one which is set
 *      forward makes them stale: each client is challenged once more. No
 *      request is accepted twice, see ov_sip_auth_replay_check_nonce.
 *
 *      ------------------------------------------------------------------------
 */

/**
        Create a nonce.

        @param secret       secret of the server (at least 16 bytes)
        @param secret_len   length of the secret
        @param now_sec      current time in seconds (see above)
        @param out          buffer for the nonce (zero terminated)
        @param size         size of out, at least OV_SIP_AUTH_NONCE_SIZE
*/
bool ov_sip_auth_nonce_create(const uint8_t *secret, size_t secret_len,
                              uint64_t now_sec, char *out, size_t size);

/** Result of validating a stateless Digest nonce. */
typedef enum {

    OV_SIP_AUTH_NONCE_INVALID = 0, /**< Not issued by this server or malformed */
    OV_SIP_AUTH_NONCE_STALE,       /**< Issued by this server, but expired */
    OV_SIP_AUTH_NONCE_VALID        /**< Valid and within max_age_sec */

} ov_sip_auth_nonce_state;

/**
        Check a nonce received within credentials.

        @param secret       secret the nonce was created with
        @param secret_len   length of the secret
        @param nonce        nonce received
        @param now_sec      current time in seconds, of the clock the nonce
                            was created with (see above)
        @param max_age_sec  lifetime of a nonce

        A nonce of the future (beyond a small clock skew) is invalid.
*/
ov_sip_auth_nonce_state ov_sip_auth_nonce_check(const uint8_t *secret,
                                                size_t secret_len,
                                                ov_memory_pointer nonce,
                                                uint64_t now_sec,
                                                uint64_t max_age_sec);

/*
 *      ------------------------------------------------------------------------
 *
 *      NONCE-COUNT REPLAY TRACKER (RFC 7616)
 *
 *      Bounded O(1) LRU cache enforcing strictly increasing nonce-counts (`nc`)
 *      per issued nonce on the server side.
 *
 *      ------------------------------------------------------------------------
 */

/** Opaque handle for a server-side Digest nonce-count replay tracker. */
typedef struct ov_sip_auth_replay ov_sip_auth_replay;

/** Configuration for a Digest nonce-count replay tracker. */
typedef struct {

    size_t capacity;      /**< Max tracked nonces (0 -> default 4096). */
    uint64_t max_age_sec; /**< Expiry window in seconds (0 -> default 300). */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_auth_replay_config;

/**
        Create a bounded server-side Digest nonce-count (`nc`) replay tracker.

        @param config  capacity and expiry window (zero fields use defaults)
        @return new replay tracker, or NULL on error
*/
ov_sip_auth_replay *
ov_sip_auth_replay_create(ov_sip_auth_replay_config config);

/**
        Free a Digest nonce-count replay tracker.

        @param self  replay tracker (NULL is ignored)
        @return always NULL
*/
ov_sip_auth_replay *ov_sip_auth_replay_free(ov_sip_auth_replay *self);

/**
        Check and record a `(nonce, nonce_count)` pair against replays.

        Enforces RFC 7616 monotonicity: `nonce_count` must be non-zero and
        strictly greater than the highest `nonce_count` previously accepted for
        `nonce` within `max_age_sec`. Entries older than `max_age_sec` expire
        and may start a fresh count (the caller refuses such a nonce as stale
        with ov_sip_auth_nonce_check, given the same max age); when full, the
        least-recently-used entry is evicted in O(1) so untrusted floods
        cannot exhaust memory.

        The count of an evicted nonce is lost, so an evicted nonce does NOT
        start a fresh count: a nonce that is not tracked and can be one that
        was evicted within its window is refused, see
        ov_sip_auth_replay_check_nonce, which tells that case apart.

        @param self         replay tracker
        @param nonce        validated Digest nonce from client credentials
        @param nonce_count  parsed `nc` value (> 0)
        @param now_sec      current time in seconds, of the clock the nonces
                            were created with (see NONCE above)
        @return true if accepted and recorded, false on replay, on a nonce
        that may have been evicted, or invalid input
*/
bool ov_sip_auth_replay_check(ov_sip_auth_replay *self,
                              ov_memory_pointer nonce, uint32_t nonce_count,
                              uint64_t now_sec);

/** Result of ov_sip_auth_replay_check_nonce */
typedef enum {

    OV_SIP_AUTH_REPLAY_REFUSED = 0, /**< Replay or invalid input: reject */
    OV_SIP_AUTH_REPLAY_STALE,  /**< Count of the nonce may have been evicted:
                                    challenge again with stale=true */
    OV_SIP_AUTH_REPLAY_ACCEPTED /**< Accepted and recorded */

} ov_sip_auth_replay_result;

/**
        Like ov_sip_auth_replay_check, but tells a replay apart from a nonce
        whose count may have been lost by eviction.

        After the eviction of an entry still within `max_age_sec`, a nonce
        that is not tracked is OV_SIP_AUTH_REPLAY_STALE (and not recorded) if
        it can be an evicted one:

        - a nonce of ov_sip_auth_nonce_create, if it was created no later
          than the latest created evicted nonce (the time is read from the
          nonce, so the nonce MUST have passed ov_sip_auth_nonce_check);
          nonces created later are accepted as before;
        - a nonce of any other form, until `max_age_sec` have passed since
          the latest evicted nonce was seen: for such nonces a full table
          means new challenges for everybody during that time.

        The answer to STALE is a new challenge with stale=true: the client
        repeats the request with a new nonce without asking the user. A
        client flooding the table faster than one capacity per second makes
        nonces of that same second stale too.

        A clock which was set back (now_sec more than 10 s before the
        latest one given) starts the table anew. Any nonce created before
        is OV_SIP_AUTH_REPLAY_STALE from then on: its count is not known any
        more. Nonces this process creates afterwards are accepted as before.
        A nonce another process created with the same secret has its time
        only: it is stale until the clock is where it was before.

        @return see ov_sip_auth_replay_result
*/
ov_sip_auth_replay_result
ov_sip_auth_replay_check_nonce(ov_sip_auth_replay *self,
                               ov_memory_pointer nonce, uint32_t nonce_count,
                               uint64_t now_sec);

/*
 *      ------------------------------------------------------------------------
 *
 *      VERIFICATION OF A REQUEST (SERVER)
 *
 *      ------------------------------------------------------------------------
 */

/** What ov_sip_auth_verify_request needs of the server and the request. */
typedef struct {

    const char *realm; /**< Own realm (required): the one of the challenge */

    const uint8_t *secret; /**< Secret of ov_sip_auth_nonce_create */
    size_t secret_len;     /**< Its length (at least 16) */
    uint64_t max_age_sec;  /**< Lifetime of a nonce (required, > 0) */
    /** Current time in seconds, of the clock the nonces are created with. It
     * SHOULD be one which is never set (see NONCE above). */
    uint64_t now_sec;

    /** The weakest algorithm of the challenges sent: a weaker one of the
     * credentials is a downgrade (see ov_sip_auth_credentials_verify_offered)
     */
    ov_sip_auth_algorithm weakest_offered;

    /** Refuse credentials without qop (RFC 2069: no cnonce, no nonce count,
     * a response which may be replayed as long as the nonce lives).
     * Recommended; set it if every challenge offered qop. */
    bool require_qop;

    /** Replay tracker of the nonce counts (required): only credentials
     * which are right are recorded */
    ov_sip_auth_replay *replay;

    const char *method;            /**< Method of the request (required) */
    ov_memory_pointer request_uri; /**< Request-URI as received (required) */
    ov_memory_pointer body;        /**< Body of the request, for auth-int */

    /** Name of the user (the name itself), NULL for the username of the
     * credentials (not possible with userhash) */
    const char *username;
    const char *password; /**< Password of the user (required) */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_auth_verify_config;

/** Result of ov_sip_auth_verify_request */
typedef enum {

    OV_SIP_AUTH_VERIFY_REFUSED = 0, /**< Wrong, replayed or not of this server:
                                         challenge again (or 403) */
    OV_SIP_AUTH_VERIFY_STALE,       /**< Right, but the nonce is expired (or
                                         its count may have been evicted):
                                         challenge again with stale=true */
    OV_SIP_AUTH_VERIFY_ACCEPTED     /**< Authenticated */

} ov_sip_auth_verify_result;

/**
        Verify the credentials of a request (server), all of it, in this
        order:

            - the realm is the own one
            - the uri of the credentials is the Request-URI (byte by byte)
            - the algorithm is not weaker than weakest_offered
            - with require_qop: qop is auth or auth-int
            - the nonce is one of this server (ov_sip_auth_nonce_check),
              not expired
            - the response (ov_sip_auth_credentials_verify_user, or
              ov_sip_auth_credentials_verify without username)
            - with qop: the nonce count is new (replay), recorded only
              now, after the response was found right: credentials which
              are wrong do not take counts of the user

        Use this one rather than the functions it is made of: each of them
        checks a part only.

        @param config       see ov_sip_auth_verify_config
        @param credentials  parsed credentials of the request
        @return see ov_sip_auth_verify_result
*/
ov_sip_auth_verify_result
ov_sip_auth_verify_request(const ov_sip_auth_verify_config *config,
                           const ov_sip_auth_credentials *credentials);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_auth_h */
