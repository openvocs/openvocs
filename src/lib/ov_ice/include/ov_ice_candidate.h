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
        @file           ov_ice_candidate.h
        @author         Markus Töpfer

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_candidate_h
#define ov_ice_candidate_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Forward declaration of an ICE transport candidate. */
typedef struct ov_ice_candidate ov_ice_candidate;

#include "ov_ice_base.h"
#include "ov_ice_server.h"
#include "ov_ice_stream.h"

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_node.h>

/*----------------------------------------------------------------------------*/

/** Type of an ICE candidate (RFC 8445). */
typedef enum {

    OV_ICE_INVALID = 0,          /**< Invalid or unset candidate type. */
    OV_ICE_HOST = 1,             /**< Host candidate on a local interface. */
    OV_ICE_SERVER_REFLEXIVE = 2, /**< Server-reflexive candidate obtained via STUN. */
    OV_ICE_PEER_REFLEXIVE = 3,   /**< Peer-reflexive candidate discovered during checks. */
    OV_ICE_RELAYED = 4           /**< Relayed candidate allocated on a TURN server. */

} ov_ice_candidate_type;

/*----------------------------------------------------------------------------*/

/** Gathering status of a local ICE candidate. */
typedef enum {

    OV_ICE_GATHERING_FAILED = 0,  /**< Candidate gathering failed. */
    OV_ICE_GATHERING = 1,         /**< Candidate gathering is in progress. */
    OV_ICE_GATHERING_SUCCESS = 2  /**< Candidate gathering succeeded. */

} ov_ice_candidate_gathering;

/*----------------------------------------------------------------------------*/

/**
 * Key-value SDP candidate extension attribute (RFC 5245 / RFC 8839).
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_node node;   /**< Intrusive list node for linking extensions. */
    ov_buffer *key; /**< Extension attribute name. */
    ov_buffer *val; /**< Extension attribute value. */

} ov_ice_candidate_extension;

/*----------------------------------------------------------------------------*/

/** ICE transport candidate and its gathering/TURN allocation state. */
struct ov_ice_candidate {

    ov_node node; /**< Intrusive list node for linking candidates in a stream. */

    ov_ice_base *base;     /**< Local base socket used to gather or send via this candidate. */
    ov_ice_stream *stream; /**< Owning ICE stream. */

    uint8_t transaction_id[13]; /**< Pending STUN/TURN gathering transaction ID (NUL-terminated). */
    bool trickled;              /**< Whether this candidate has already been trickled to the peer. */

    ov_ice_candidate_gathering gathering; /**< Current gathering status of this candidate. */

    ov_ice_candidate_type type;    /**< Candidate type (host, srflx, prflx, relay). */
    ov_socket_transport transport; /**< Transport protocol (e.g. UDP). */

    uint8_t foundation[33]; /**< Candidate foundation string (1-32 chars, NUL-terminated). */
    uint16_t component_id;  /**< ICE component ID (1 for RTP). */

    uint32_t priority;       /**< Candidate priority value. */
    uint32_t priority_prflx; /**< Priority used if discovered as peer-reflexive. */

    char addr[OV_HOST_NAME_MAX]; /**< Candidate connection address. */
    uint16_t port;               /**< Candidate port number. */

    char raddr[OV_HOST_NAME_MAX]; /**< Related address for non-host candidates. */
    uint16_t rport;               /**< Related port for non-host candidates. */

    ov_ice_candidate_extension *ext; /**< Linked list of SDP candidate extensions. */

    char *string; /**< Cached serialized SDP candidate string. */

    ov_ice_server server; /**< Associated STUN/TURN server configuration. */

    struct {

        uint32_t timer;         /**< Event loop timer ID of the next retransmission. */
        uint64_t started_usecs; /**< Start of the gathering of this candidate. */
        uint64_t rto_usecs;     /**< Time until the next retransmission (RFC 8489 6.2.1). */
        uint8_t requests;       /**< Requests sent of the current transaction, 0 while the server name is resolved. */

    } gather; /**< Retransmission state while gathering is in progress. */

    struct {

        char *realm; /**< TURN authentication realm from server challenge. */
        char *nonce; /**< TURN authentication nonce from server challenge. */

        /** Long-term credential key: MD5(user:realm:pass), RFC 5389 15.4. */
        uint8_t key[16];
        bool key_valid; /**< Whether key holds a valid derived credential. */

        /** Number of Allocate requests answered with a challenge. */
        uint8_t attempts;
        uint8_t refresh_attempts; /**< Consecutive 438 retries for TURN Refresh. */
        uint32_t refresh_unanswered; /**< TURN Refresh sent since the last answer. */

        /** Allocation lifetime in seconds, as reported by the TURN server. */
        uint32_t lifetime;
        uint32_t timer_refresh; /**< Event loop timer ID for TURN allocation refresh. */

    } turn; /**< TURN allocation and authentication state. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*----------------------------------------------------------------------------*/

/** SDP trickle-ICE candidate metadata (candidate line, m-line index, mid, ufrag). */
typedef struct {

    const char *candidate;  /**< SDP candidate attribute string. */
    uint64_t SDPMlineIndex; /**< Zero-based SDP media description index. */
    uint64_t SDPMid;        /**< Numeric SDP media identification tag. */
    const char *ufrag;      /**< ICE username fragment associated with the candidate. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_candidate_info;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate and initialize a new ov_ice_candidate belonging to stream. */
ov_ice_candidate *ov_ice_candidate_create(ov_ice_stream *stream);
/** Cast a generic pointer to ov_ice_candidate after verifying magic bytes. */
ov_ice_candidate *ov_ice_candidate_cast(const void *data);
/** Free an ov_ice_candidate and its extensions and buffers. */
void *ov_ice_candidate_free(void *self);

/**
        A copy of what describes the candidate, including its extensions.
        The copy is of `stream` (which MAY be NULL), is in no list and has
        no base: the source MAY be freed.
*/
ov_ice_candidate *ov_ice_candidate_copy(const ov_ice_candidate *source,
                                        ov_ice_stream *stream);

/** Parse an ov_ice_candidate_type from a candidate type token string. */
ov_ice_candidate_type ov_ice_candidate_type_from_string(const char *string,
                                                        size_t length);
/** Convert an ov_ice_candidate_type to its SDP type string (e.g. "host"). */
const char *ov_ice_candidate_type_to_string(ov_ice_candidate_type type);

/*----------------------------------------------------------------------------*/

/**
        Parse some candidate from string.

        Expects some candidate string of form:

            "x 1 udp 2122260223 1.2.3.4 37842 typ host"

        @note "candidate:x 1 udp 2122260223 1.2.3.4 37842 typ host" will fail

        @param start    of type: |foundation SP id SP transport SP ...|
        @param length   length of the string

        @note           will parse all extensions
*/
ov_ice_candidate *ov_ice_candidate_from_string(const char *start,
                                               size_t length);

/*----------------------------------------------------------------------------*/

/**
        Create a candidate string.

        e.g. "x 1 udp 2122260223 1.2.3.4 37842 typ host"

        @returns        allocated string, MUST be freed
        @note           will encode all extensions
*/
char *ov_ice_candidate_to_string(const ov_ice_candidate *candidate);

/*----------------------------------------------------------------------------*/

/**
        Parse the candidate from string with length.

        Expects some candidate string of form:

            "x 1 udp 2122260223 1.2.3.4 37842 typ host"

        @note "candidate:x 1 udp 2122260223 1.2.3.4 37842 typ host" will fail

        @param candidate        candidate to fill
        @param string   of type: |foundation SP id SP transport SP ...|
        @param length   length of the string
*/
bool ov_ice_candidate_parse(ov_ice_candidate *candidate, const char *string,
                            size_t length);

/*----------------------------------------------------------------------------*/

/**
        Parse some candidate from string.

        Expects some candidate string of form:

            "candidate:x 1 udp 2122260223 1.2.3.4 37842 typ host"

        @param string   of type: |foundation SP id SP transport SP ...|
        @param length   length of the string

        @note           will parse all extensions
*/
ov_ice_candidate *ov_ice_candidate_from_string_candidate(const char *string,
                                                         size_t length);

/** Serialize an ov_ice_candidate to an ov_value object. */
ov_value *ov_ice_candidate_to_value(const ov_ice_candidate *candidate);
/** Deserialize an ov_ice_candidate from an ov_value object. */
ov_ice_candidate ov_ice_candidate_from_value(const ov_value *candidate);

/*----------------------------------------------------------------------------*/

/**
    Expects some JSON based candidate of form:

    {
        "candidate" : "candidate:x 1 udp 2122260223 1.2.3.4 37842 typ host"
    }

    OR the ov_value_string data only

        "candidate:x 1 udp 2122260223 1.2.3.4 37842 typ host"

    @param input   object with key candidate or ov_value_string candidate
*/
ov_ice_candidate *ov_ice_candidate_from_value_string(const ov_value *input);

/*----------------------------------------------------------------------------*/

/**
    This function will parse some JSON value for the
    keys of the candidate info and point to the source
    within the JSON value. (pointer based parsing)
*/
ov_ice_candidate_info
ov_ice_candidate_info_from_value(const ov_value *input);

/*----------------------------------------------------------------------------*/

/** Serialize an ov_ice_candidate_info structure to an ov_value object. */
ov_value *ov_ice_candidate_info_to_value(ov_ice_candidate_info info);

/*----------------------------------------------------------------------------*/

/**
        Note the ICE username fragment a candidate was trickled with (the
        extension "ufrag" of its candidate line, RFC 8839 5.1), unless the
        candidate names one already.

        @returns false without ufrag, for one with spaces, or without memory
*/
bool ov_ice_candidate_set_ufrag(ov_ice_candidate *candidate,
                                const char *ufrag);

/*----------------------------------------------------------------------------*/

/**
        Whether a candidate belongs to the ICE session of ufrag, the username
        fragment of the peer: one of another generation (before or after a
        restart) is not to be used (RFC 8838 11).

        @returns true as well if the candidate names no username fragment, or
                 if ufrag is not known yet (NULL, empty)
*/
bool ov_ice_candidate_is_of_ufrag(const ov_ice_candidate *candidate,
                                  const char *ufrag);

/*----------------------------------------------------------------------------*/

/**
        AF_INET or AF_INET6 if the connection address of the candidate is an
        IP address, AF_UNSPEC if it is something else (e.g. a name).
        Nothing is resolved.
*/
int ov_ice_candidate_address_family(const ov_ice_candidate *candidate);

/**
        The connection address of a candidate, spelled as the source address
        of a packet is (inet_ntop): the addresses are compared as text, and
        an IPv6 address has many spellings ("0:0:0:0:0:0:0:1", "::0001",
        upper case). To be used once when a candidate of a peer is taken.

        The address itself is never another one: an IPv4-mapped one stays
        IPv6 ("::ffff:192.0.2.1", as a socket for both has its peers). What
        is no plain IP address (a name, an address with a scope "%eth0", any
        other text) is copied as it is.

        @param addr     address to read
        @param out      buffer to write to (may be addr)
        @param size     size of out, OV_HOST_NAME_MAX is enough for any
                        address

        @returns false (out unchanged) without addr or out, or if it does
                 not fit
*/
bool ov_ice_candidate_address_canonical(const char *addr, char *out,
                                        size_t size);

/**
        Return true if addr is a syntactically valid unicast IPv4 or IPv6
        address acceptable as an ICE remote candidate target.
        Unspecified (0.0.0.0/8, ::/128), multicast (224.0.0.0/4, ff00::/8) and
        reserved/broadcast (240.0.0.0/4) addresses are always rejected.
        When deny_private is true, loopback, RFC 1918, link-local / cloud
        metadata (169.254.0.0/16, fe80::/10), CGNAT (100.64.0.0/10), ULA
        (fc00::/7), site-local, documentation/benchmark and IPv4-mapped IPv6
        equivalents are rejected as well.
*/
bool ov_ice_candidate_ip_is_allowed(const char *addr, bool deny_private);

/** Calculate and store the ICE priority and peer-reflexive priority for cand. */
bool ov_ice_candidate_calculate_priority(ov_ice_candidate *cand,
                                         uint32_t interfaces);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_candidate_h */
