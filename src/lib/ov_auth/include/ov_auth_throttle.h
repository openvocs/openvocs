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
        @file           ov_auth_throttle.h
        @author         Markus Töpfer

        @ingroup        ov_auth

        @brief          Unified authentication throttling (exponential backoff
                        with partitioned user, IP, and connection buckets) and
                        request secret sanitization shared across ov_app,
                        ov_mfa, and ov_interconnect.

        ------------------------------------------------------------------------
*/
#ifndef ov_auth_throttle_h
#define ov_auth_throttle_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ov_net/ov_socket.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Default consecutive failures allowed before backoff starts. */
#define OV_AUTH_THROTTLE_DEFAULT_FREE_FAILURES 5
/** Default initial lockout delay in microseconds (1 second). */
#define OV_AUTH_THROTTLE_DEFAULT_FIRST_DELAY_USEC (1ULL * 1000 * 1000)
/** Default maximum exponential backoff delay in microseconds (30 seconds). */
#define OV_AUTH_THROTTLE_DEFAULT_MAX_DELAY_USEC (30ULL * 1000 * 1000)
/** Default inactivity window before failure state is forgotten (15 minutes). */
#define OV_AUTH_THROTTLE_DEFAULT_FORGET_USEC (15ULL * 60 * 1000 * 1000)
/** Default maximum entries per partitioned user/IP table. */
#define OV_AUTH_THROTTLE_DEFAULT_MAX_ENTRIES 4096

/** A network (IPv4 /24, IPv6 /48) has this many times the free failures
 * of one IP */
#define OV_AUTH_THROTTLE_NET_FREE_FACTOR 16

/*----------------------------------------------------------------------------*/

/** Opaque authentication throttle state handle. */
typedef struct ov_auth_throttle ov_auth_throttle;

/** Configuration parameters for an ov_auth_throttle instance. */
typedef struct ov_auth_throttle_config {

    /** Number of consecutive failures before backoff starts (inclusive:
     * failure #free_failures triggers first_delay_usec). */
    uint32_t free_failures;

    /** Initial lockout duration at failure #free_failures. */
    uint64_t first_delay_usec;

    /** Upper bound for exponential backoff duration. */
    uint64_t max_delay_usec;

    /** Inactivity duration after which failure state is forgotten. */
    uint64_t forget_usec;

    /** Maximum entries kept in each partitioned table (users and IPs
     * are bounded independently so username spraying cannot evict IP locks).
     * Only entries within their free failures are evicted. Failures are
     * counted for the user, the IP (IPv6: its /64) and the network of it
     * (IPv4 /24, IPv6 /48, OV_AUTH_THROTTLE_NET_FREE_FACTOR times the free
     * failures). A user table full of entries in backoff refuses names it
     * does not hold from peers which failed before (or without a peer
     * IP); a peer the full IP table holds no entry for is tracked by its
     * network. A network in backoff blocks requests without a name and
     * peers of it which failed before, not a peer without failures which
     * logs in with a name. A request counted nowhere (IP and network tables
     * full, and the name not held by a full user table, or no name) is
     * refused. Entries are forgotten after forget_usec. */
    size_t max_entries_per_bucket;

    /** Optional hard failure cap per connection socket (0 = use exponential
     * backoff on the socket as well; >0 = block connection permanently after
     * connection_failures_max failures until disconnect). */
    uint32_t connection_failures_max;

    /** Checks one IP (IPv6: its /64) may have in work at once while it has
     * no failures, for several users behind one address (NAT). Each failure
     * of the IP lowers it in proportion to the free failures left (to the
     * share of one free failure when none is left, one at least); one only
     * while the network of the IP is in backoff. 0 = 4 times the free
     * failures. */
    uint32_t ip_pending_max;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_auth_throttle_config;

/*----------------------------------------------------------------------------*/

/** Return default authentication throttle configuration. */
ov_auth_throttle_config ov_auth_throttle_config_default(void);

/** Create a new authentication throttle instance. */
ov_auth_throttle *ov_auth_throttle_create(ov_auth_throttle_config config);
/** Free an authentication throttle instance and return NULL. */
ov_auth_throttle *ov_auth_throttle_free(ov_auth_throttle *self);

/*----------------------------------------------------------------------------*/

/**
        Monotonic timestamp in microseconds (CLOCK_MONOTONIC).
*/
uint64_t ov_auth_throttle_now_usec(void);

/**
        Compute exponential backoff delay for a given failure count.
*/
uint64_t ov_auth_throttle_delay_usec(const ov_auth_throttle_config *config,
                                     uint32_t failures);

/*----------------------------------------------------------------------------*/

/**
        Check whether any of socket, peer_ip, or user is currently blocked.
        (A name which is blocked may have a reserved check left, see
        ov_auth_throttle_begin.)
        All arguments except self are optional (pass -1 for no socket, NULL for
        no IP/user).
*/
bool ov_auth_throttle_is_blocked(ov_auth_throttle *self, int socket,
                                 const char *peer_ip, const char *user);

/**
        Begin a check (of a password) which takes a while, to be ended with
        ov_auth_throttle_end, before its result is recorded.

        Failures are counted when a check is done: without this, any number
        of checks for one name, begun at once over as many connections, got
        through before the first failure was counted. A name has as many
        checks in work at once as it has free failures left (one at least),
        an IP four times as many (several users behind one address) - but
        one only while the network of the IP is in backoff, or for a name
        the full user table cannot take: there a peer is let through only
        as long as it did not fail, and a check in work is no failure yet.

        A name in backoff (or with all its checks in work) is not refused to
        everybody, as anybody can cause it: one reserved check within
        max_delay_usec, over all peers together, is begun for a peer without
        failures, neither of its connection nor its IP nor its network (and
        without a check in work at its IP), and another one for a peer whose
        network failed, but it did not itself: one host does not lock the
        other ones of its network out. ov_auth_throttle_is_blocked is
        true for such a name nevertheless, so a caller asks
        ov_auth_throttle_is_peer_blocked before, and leaves the name to this
        function.

        Bound of the guesses at one name, whatever the number of addresses:
        within max_delay_usec one check of the backoff and two reserved, in
        addition to the free failures and the shorter delays after them (these
        again after a success which resets the name). An address which failed
        gets no reserved check until its failures are forgotten (forget_usec,
        which is to be longer than max_delay_usec).

        @param self     throttle (NULL: true)
        @param socket   socket of the peer, -1 for none
        @param peer_ip  IP of the peer, NULL for none
        @param user     name the check is for, NULL for none
        @returns false if blocked (see ov_auth_throttle_is_blocked) or if
        too many checks of the name or the IP are in work - no check is to
        be done then, and nothing to be ended
*/
bool ov_auth_throttle_begin(ov_auth_throttle *self, int socket,
                            const char *peer_ip, const char *user);

/** Why a check is begun, or is not */
typedef enum ov_auth_throttle_answer {

    OV_AUTH_THROTTLE_BEGUN = 0, /**< Begun, to be ended. */
    OV_AUTH_THROTTLE_BLOCKED,   /**< In backoff, because of failures. */
    OV_AUTH_THROTTLE_BUSY       /**< Nothing but too many checks in work: it may
                                     be tried again as soon as one is done. */

} ov_auth_throttle_answer;

/**
        ov_auth_throttle_begin which tells why a check is not begun: services
        which start at the same time, with the same user, did not fail.
*/
ov_auth_throttle_answer ov_auth_throttle_request(ov_auth_throttle *self,
                                                 int socket,
                                                 const char *peer_ip,
                                                 const char *user);

/**
        ov_auth_throttle_begin at now_usec.

        @param self     throttle
        @param socket   socket of the peer, -1 for none
        @param peer_ip  IP of the peer, NULL for none
        @param user     name the check is for, NULL for none
        @param now_usec time of ov_auth_throttle_now_usec
        @returns see ov_auth_throttle_begin
*/
bool ov_auth_throttle_begin_at(ov_auth_throttle *self, int socket,
                               const char *peer_ip, const char *user,
                               uint64_t now_usec);

/**
        End a check begun with ov_auth_throttle_begin, with the same IP and
        name. A check never ended is forgotten after 2 minutes.

        @param self     throttle
        @param peer_ip  IP the check was begun with
        @param user     name the check was begun with
*/
void ov_auth_throttle_end(ov_auth_throttle *self, const char *peer_ip,
                          const char *user);

/**
        Check whether any of socket, peer_ip, or user is blocked at now_usec.
*/
bool ov_auth_throttle_is_blocked_at(ov_auth_throttle *self, int socket,
                                    const char *peer_ip, const char *user,
                                    uint64_t now_usec);

/**
        Check whether the peer itself is blocked: its connection, its IP, or
        its network if the peer failed before (or is tracked by its network
        only). For what proves a name some other way than by a guessable
        secret, e.g. the relogin with a session.

        ov_auth_throttle_is_blocked without a name is stricter: a network in
        backoff blocks each peer of it, those which never failed too, so one
        host locks the sessions of its /24 (/48) out.

        @param self     throttle (NULL: false)
        @param socket   socket of the peer, -1 for none
        @param peer_ip  IP of the peer, NULL for none
*/
bool ov_auth_throttle_is_peer_blocked(ov_auth_throttle *self, int socket,
                                      const char *peer_ip);

/**
        ov_auth_throttle_is_peer_blocked at now_usec.
*/
bool ov_auth_throttle_is_peer_blocked_at(ov_auth_throttle *self, int socket,
                                         const char *peer_ip,
                                         uint64_t now_usec);

/**
        Whether the peer itself failed before (and its failures are not
        forgotten yet): its connection or its IP (IPv6: its /64) has
        failures. A peer which cannot be told (no IP, or a full IP table
        without an entry for it and its network failed or untracked) is
        taken as one which failed. Failures of other peers of its network
        do not count.

        @param self     throttle (NULL: false)
        @param socket   socket of the peer, -1 for none
        @param peer_ip  IP of the peer, NULL for none
        @param now_usec time of ov_auth_throttle_now_usec
*/
bool ov_auth_throttle_peer_failed_at(ov_auth_throttle *self, int socket,
                                     const char *peer_ip, uint64_t now_usec);

/** Size of the buffer of ov_auth_throttle_network */
#define OV_AUTH_THROTTLE_NETWORK_MAX 64

/**
        The network the throttle counts an IP to: IPv4 (mapped too) its /24,
        IPv6 its /48, e.g. "192.0.2.0/24".

        @param ip       IP address
        @param out      buffer of the network
        @returns out, NULL if ip is no IP address
*/
const char *ov_auth_throttle_network(const char *ip,
                                     char out[OV_AUTH_THROTTLE_NETWORK_MAX]);

/*----------------------------------------------------------------------------*/

/**
        Record a failed authentication attempt for any provided socket,
        peer_ip, and user.
*/
void ov_auth_throttle_record_failure(ov_auth_throttle *self, int socket,
                                     const char *peer_ip, const char *user);

/**
        Record a failed authentication attempt at an explicit timestamp.
*/
void ov_auth_throttle_record_failure_at(ov_auth_throttle *self, int socket,
                                        const char *peer_ip, const char *user,
                                        uint64_t now_usec);

/*----------------------------------------------------------------------------*/

/**
        Record a successful authentication attempt. When reset_user is true
        (full authentication complete), resets per-socket and per-user failure
        state. When reset_user is false (partial multi-factor step), preserves
        socket and user counters so repeated first-factor logins cannot reset
        second-factor brute-force lockout. The failures of a name which had
        a reserved check (ov_auth_throttle_begin) are not reset by any
        success, they are forgotten after forget_usec: others are guessing
        the name, and would get its free failures back with each login.
        Shared peer_ip counters are never cleared on single-user success and
        decay via forget_usec.

        User names are keys, in each function of this throttle, by tables
        of its own, independent of the locale: default ignorable code points
        (zero width characters, soft hyphen, bidi controls, variation
        selectors, BOM) and controls are dropped, combining marks are
        dropped, letters of Latin, Greek and Cyrillic and fullwidth ASCII
        are taken without regard to case and accents (full case folding,
        final sigma is sigma, "é" and "e" + U+0301 are "e"), leading and
        trailing white space is dropped and inner runs of it are one space.
        The key is coarser than RFC 4518: spellings a directory might take
        as one name share a bucket, and so might some it takes as two.
*/
void ov_auth_throttle_record_success(ov_auth_throttle *self, int socket,
                                     const char *peer_ip, const char *user,
                                     bool reset_user);

/**
        Record a successful authentication attempt at an explicit timestamp.
*/
void ov_auth_throttle_record_success_at(ov_auth_throttle *self, int socket,
                                        const char *peer_ip, const char *user,
                                        bool reset_user, uint64_t now_usec);

/*----------------------------------------------------------------------------*/

/**
        Remove per-socket failure tracking when a connection closes.
*/
void ov_auth_throttle_connection_closed(ov_auth_throttle *self, int socket);

/**
        Purge forgotten user/IP entries older than forget_usec.
*/
void ov_auth_throttle_cleanup(ov_auth_throttle *self);
/**
        Purge forgotten user/IP entries older than forget_usec at now_usec.
*/
void ov_auth_throttle_cleanup_at(ov_auth_throttle *self, uint64_t now_usec);

/*----------------------------------------------------------------------------*/

/**
        Return the number of currently tracked user entries.
*/
size_t ov_auth_throttle_user_count(ov_auth_throttle *self);
/**
        Return whether a failure entry currently exists for user.
*/
bool ov_auth_throttle_has_user(ov_auth_throttle *self, const char *user);
/**
        Return the last-seen timestamp in microseconds for user, or 0.
*/
uint64_t ov_auth_throttle_user_last_seen(ov_auth_throttle *self,
                                         const char *user);

/*----------------------------------------------------------------------------*/

/**
        Resolve the peer IP string for a connected socket.
*/
bool ov_auth_peer_ip(int socket, char out[OV_HOST_NAME_MAX]);

/**
        Clone an incoming event request and securely erase + remove secret
        fields (/parameter/password, /parameter/current_password and
        /parameter/session) so responses never echo credentials back.
*/
ov_value *ov_auth_sanitize_request(const ov_value *msg);

/**
        Securely erase and remove the secret fields /parameter/password,
        /parameter/current_password and /parameter/session from msg in-place.
*/
void ov_auth_cleanse_request_secrets(ov_value *msg);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_auth_throttle_h */
