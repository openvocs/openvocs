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
        @file           ov_sip_ua.h
        @author         Markus Töpfer

        @date           2026-12-10

        A SIP user agent (RFC 3261): client and server side of

            REGISTER    section 10: registration with refresh, 423,
                        removal of the binding
            INVITE      section 13 and 14: calls in both directions,
                        re-INVITE, ACK, the retransmission of 2xx
            CANCEL      section 9
            BYE         section 15
            OPTIONS     section 11

        and, with callbacks.request, requests of extensions (RFC 6086
        INFO, RFC 6665 NOTIFY, RFC 3515 REFER, RFC 3428 MESSAGE): sent
        within the dialog of a call with ov_sip_ua_call_request, and
        received within the dialog of a call, or outside of any dialog
        (e.g. message waiting, RFC 3842). Their bodies and headers are
        up to the application as well: the user agent neither keeps a
        subscription nor looks into Refer-To or Replaces.

        with digest authentication of its own requests (section 22,
        RFC 7616, RFC 8760), on top of the transactions (section 17,
        RFC 6026) and the transport (section 18, RFC 3581).

        Digest authentication: a 401 / 407 is answered with the
        credentials of auth only if the request went to a host which may
        ask for them (a challenger):

            - the domain of the own address (config.domain)
            - the host of a registrar (ov_sip_ua_register)
            - a host of config.auth.challengers ("*" for any)
            - an address one of these names was resolved to before (a
              request within a dialog goes to the Contact of the other
              side, which is an address mostly)

        The host a request went to is the one of its first Route, of its
        request URI if it has none. An outgoing call to some other host
        which asks for a password fails with its 401 / 407. The realm of
        a challenge is chosen by whoever sends it: config.auth.realm is
        no protection on its own.

        Incoming calls: an INVITE MUST be authenticated (or its source
        known, e.g. a trunk at a fixed address over TLS) by the application
        before it is answered. The source address of a request over UDP
        is whatever the sender wrote, and its Contact and Record-Route
        name any host: a 2xx is sent again to that source until its ACK,
        and requests of the dialog (BYE, re-INVITE) go to that remote
        target. The user agent limits what an INVITE of anybody gets: a
        2xx over UDP is sent again a few times only while nothing of the
        dialog came back (an ACK, a request with the tag of this side,
        which is within the 2xx only), and a call ended without ACK is
        ended with BYE only if something came back; else it is ended
        locally (callbacks.terminated with 408).

        Bodies are opaque: the offer / answer of a session (SDP) is up
        to the application, it gets and sets the bodies of INVITE, 2xx
        and re-INVITE.

        What is NOT done here:

            - NAPTR and SRV (RFC 3263): a host is resolved with its
              address records only
            - redirection: a 3xx ends the call with its code
            - forking: the first 2xx is the call, any other 2xx is
              acknowledged and ended with BYE (13.2.2.4)
            - the roles of proxy, registrar and redirect server
            - authentication of requests received (the tools for it are
              within ov_sip_auth.h, see ov_sip_auth_verify_request)
            - extensions: no option tag is supported, a request which
              requires one is answered with 420
            - session timers (RFC 4028): a Session-Expires is ignored,
              nobody refreshes a call or ends it when it expires
            - keepalives of the way through a NAT (RFC 5626): nothing is
              sent over UDP between two requests
            - the end of a call whose other side is gone without a BYE (it
              crashed, its network is down): without a request within the
              dialog nobody notices, the call stays for ever

        So the application (e.g. a PBX) has to

            - ask each long call now and then, e.g. each few minutes, with
              ov_sip_ua_call_request (INFO without body) or
              ov_sip_ua_call_reinvite: any response shows that the other
              side is there. Without one (408), or with a 481, the call
              ends with callbacks.terminated
            - end a call by itself (ov_sip_ua_call_hangup) when its media
              stays away longer than it accepts
            - behind a NAT, over UDP: register with an expiry shorter than
              the binding of the NAT is kept (often 30 to 60 seconds, the
              refresh is sent some time before the expiry), or send
              ov_sip_ua_options that often. Or use TCP or TLS.

        Headers of the application (e.g. Priority, Subject, or those of
        an extension like WG67-Version of ED-137) are added to an INVITE,
        its 2xx and other final responses with the functions *_headers.
        Those which the user agent sets itself cannot be given
        (ov_sip_ua_headers_ok).

        All functions are to be called by the thread of the event loop.
        A callback may call any function of the user agent, but
        ov_sip_ua_free.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_ua_h
#define ov_sip_ua_h

#include "ov_sip_dialog.h"
#include "ov_sip_transaction.h"
#include "ov_sip_transport.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Maximum length of user, display, auth, and user-agent strings. */
#define OV_SIP_UA_NAME_MAX 128

/** Default Allow header value advertised by the user agent. */
#define OV_SIP_UA_ALLOW "INVITE, ACK, BYE, CANCEL, OPTIONS"

/** Allow header value advertised with callbacks.request. */
#define OV_SIP_UA_ALLOW_REQUESTS                                               \
    "INVITE, ACK, BYE, CANCEL, OPTIONS, INFO, NOTIFY, REFER, MESSAGE"

/** Methods of ov_sip_ua_call_request and callbacks.request. */
#define OV_SIP_METHOD_INFO "INFO"       /**< RFC 6086 */
#define OV_SIP_METHOD_NOTIFY "NOTIFY"   /**< RFC 6665 */
#define OV_SIP_METHOD_REFER "REFER"     /**< RFC 3515 */
#define OV_SIP_METHOD_MESSAGE "MESSAGE" /**< RFC 3428 */

/** Requests larger than this switch from UDP to TCP if TCP is configured (18.1.1). */
#define OV_SIP_UA_UDP_MAX 1300

/** Hosts of ov_sip_ua_config.auth.challengers at most. */
#define OV_SIP_UA_CHALLENGERS_MAX 8

/** Headers of the application of one message at most. */
#define OV_SIP_UA_HEADERS_MAX 8

/** Length of the value of a header of the application at most. */
#define OV_SIP_UA_HEADER_VALUE_MAX 512

/*----------------------------------------------------------------------------*/

/** A header of the application. The layout is frozen. */
typedef struct {

    const char *name;  /**< a token, not one the user agent sets */
    const char *value; /**< printable, no CR, LF */

} ov_sip_ua_header;

/** Headers of the application, NULL or count 0 for none. The layout is
 * frozen. */
typedef struct {

    size_t count;                  /**< up to OV_SIP_UA_HEADERS_MAX */
    const ov_sip_ua_header *header; /**< count of them */

} ov_sip_ua_headers;

/*----------------------------------------------------------------------------*/

/** Opaque SIP User Agent handle. */
typedef struct ov_sip_ua ov_sip_ua;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_sip_ua instance. */
typedef struct {

    ov_event_loop *loop; /**< Event loop driving transport and timers */

    /** Transport socket configuration (loop and callbacks are filled by UA).
     *
     * NOTE connect_timeout_usec of 0 is 32*T1 here, 10 s at most: a request
     * which is too big for UDP is sent over UDP, if no connection is opened
     * within, before its transaction times out. */
    ov_sip_transport_config transport;

    /** Transaction timer overrides (0 selects RFC 3261 defaults). */
    struct {

        uint64_t t1_usec; /**< Base RTT estimate T1 in microseconds */
        uint64_t t2_usec; /**< Maximum retransmit interval T2 in microseconds */
        uint64_t t4_usec; /**< Maximum network message lifetime T4 in usec */
        uint64_t d_usec;  /**< INVITE client completed wait Timer D in usec */

    } timer; /**< Transaction timer overrides */

    size_t max_transactions; /**< Max concurrent transactions (0 for default) */
    /** Max concurrent transactions of requests of one address (0: no limit of
        its own, to be used behind a proxy), see ov_sip_transaction.h */
    size_t max_transactions_per_source;
    size_t max_calls;        /**< Max concurrent calls (0 for default) */

    char user[OV_SIP_UA_NAME_MAX]; /**< Local AOR user part (mandatory) */
    char domain[OV_HOST_NAME_MAX]; /**< Local AOR domain part (mandatory) */

    char display[OV_SIP_UA_NAME_MAX]; /**< Optional display name (no quotes/backslash) */

    /** Optional Digest credentials used to answer 401/407 challenges of
     * challengers only (see the top of this file). */
    struct {

        char user[OV_SIP_UA_NAME_MAX];     /**< Digest username */
        char password[OV_SIP_UA_NAME_MAX]; /**< Digest password */
        /** Optional expected realm (empty = any). The sender of a
         * challenge chooses its realm: no protection on its own. */
        char realm[OV_SIP_UA_NAME_MAX];
        bool allow_md5;                    /**< Allow legacy MD5 digest (default false) */

        /** Hosts which may ask for the credentials besides the domain and
         * the registrars: names or addresses as within the URI the
         * request goes to, or the address it is sent to. "*" is any host
         * (not recommended: a host which is called gets an answer it may
         * try passwords against). Empty ones are ignored. */
        char challengers[OV_SIP_UA_CHALLENGERS_MAX][OV_HOST_NAME_MAX];

    } auth; /**< Digest authentication credentials */

    char user_agent[OV_SIP_UA_NAME_MAX]; /**< Optional User-Agent / Server header */

    /** Retry delay in seconds after a failed REGISTER (0 for 30 s). */
    uint32_t register_retry_sec;

    /** Optional application callbacks invoked on the event loop thread. */
    struct {

        void *userdata; /**< Opaque userdata passed to all callbacks */

        /** Registration state changed (expires_sec 0 means not bound).
            code: the status of the response of the registrar, 408 if
            none came, 503 if the REGISTER could not be sent at all (the
            name of the registrar not resolved, no transport). */
        void (*registration)(void *userdata, uint64_t registration,
                             uint16_t code, uint32_t expires_sec);

        /** Incoming call offered (answer, ring, or reject; 480 if NULL).
            It is to be answered or rejected within 360*T1 (180 s), see
            ov_sip_ua_call_ring. After this time it is answered with 480
            and terminated is called with 480. The peer it came from:
            ov_sip_ua_request_source. To be authenticated before it is
            answered (e.g. reject with 401 / 407 and a challenge,
            ov_sip_auth_verify_request with the next INVITE). */
        void (*incoming)(void *userdata, uint64_t call,
                         const ov_sip_message *invite);

        /** Provisional response (excluding 100) received for outgoing call. */
        void (*progress)(void *userdata, uint64_t call,
                         const ov_sip_message *response);

        /** Call established (2xx for UAC, ACK of the INVITE for UAS;
            the ACK of a re-INVITE goes to reinvite_ack). */
        void (*established)(void *userdata, uint64_t call,
                            const ov_sip_message *msg);

        /** Call terminated, not by the application: code 0 for a BYE
            of the other side, the status of a final response (e.g. 486,
            487, 408 for no answer or no ACK), 480 for an incoming call
            the application did not answer in time, 503 if this side cannot
            reach the other one: a request (INVITE, the ACK of a 2xx)
            could not be sent at all, e.g. as the name of the next hop
            could not be resolved (a call told as established before is
            ended so if its ACK cannot be sent). The other side gets a BYE
            then, at the target talked to before if there was one; the
            call is counted until the BYE is answered. */
        void (*terminated)(void *userdata, uint64_t call, uint16_t code);

        /** Incoming in-dialog re-INVITE (answer or reject; 488 if NULL).
            One which is not answered within 360*T1 (180 s) is answered
            with 480, one which is cancelled with 487: the call goes on,
            there is no callback, ov_sip_ua_call_answer and
            ov_sip_ua_call_reject are false then.

            A re-INVITE without body asks for an offer: it is to be
            given with ov_sip_ua_call_answer, the answer of the other
            side comes with the ACK, see reinvite_ack. */
        void (*reinvite)(void *userdata, uint64_t call,
                         const ov_sip_message *invite);

        /** Final result of an outgoing ov_sip_ua_call_reinvite. A
            re-INVITE which fails without a response (408, or 503 if it
            could not be sent at all) ends the call instead: terminated
            is called with that code. So does one whose 2xx cannot be
            acknowledged (503): a 2xx is told once its ACK is sent, i.e.
            after the lookup of the name of its Contact. */
        void (*reinvite_result)(void *userdata, uint64_t call, uint16_t code,
                                const ov_sip_message *response);

        /** Final result of an outgoing ov_sip_ua_options query: the
            status of the response, 408 if none came, 503 if the request
            could not be sent at all (name not resolved). */
        void (*options)(void *userdata, uint64_t id, uint16_t code,
                        const ov_sip_message *response);

        /** A request of the other side: INFO, NOTIFY, REFER or MESSAGE.
            Without this callback these are answered with 405, and Allow
            is OV_SIP_UA_ALLOW instead of OV_SIP_UA_ALLOW_REQUESTS.

            call: the call whose dialog it is within, 0 if it is outside
            of any dialog. One within a dialog which is no call (any
            more) is answered with 481, there is no callback then.
            The peer it came from: ov_sip_ua_request_source.

            @returns the code it is answered with (200 to 699, anything
            else is 500), e.g. 200, 202 for a REFER, 400, 481. The
            answer is sent when the callback returned: it may call any
            function but ov_sip_ua_free, ov_sip_ua_call_hangup of the
            call as well. */
        uint16_t (*request)(void *userdata, uint64_t call,
                            const ov_sip_message *request);

        /** Final result of ov_sip_ua_call_request: the status of the
            response, 408 if none came, 503 if it could not be sent at
            all. response is NULL for 408, 481 and 503, else the
            response received.

            A 481 or 408 for an established call ends the call instead
            (RFC 3261 12.2.1.2): terminated is called with that code,
            request_result is not. For a call which is not established
            (any more), a 481 or 408 is told here as any other code.

            There is no request_result at all if the call is gone, or
            ended already (terminated was called or ov_sip_ua_call_hangup
            was used) when the outcome is known. */
        void (*request_result)(void *userdata, uint64_t call,
                               uint64_t request, uint16_t code,
                               const ov_sip_message *response);

        /** The ACK of the 2xx this side sent for a re-INVITE of the
            other side (ov_sip_ua_call_answer within callbacks.reinvite).
            Called for every such ACK, with a body or not: the body is
            the answer to the offer of the 2xx if the re-INVITE had no
            offer (RFC 3261 14.2, 13.2.1), else it is empty mostly.
            Not called once the application ended the call. Without ACK
            the call is ended (terminated with 408).

            The ACK of the 2xx of an incoming call goes to established
            instead. NULL: the ACK of a re-INVITE is not told to the
            application. */
        void (*reinvite_ack)(void *userdata, uint64_t call,
                             const ov_sip_message *ack);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } callbacks; /**< Application callbacks */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_ua_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a SIP User Agent instance. */
ov_sip_ua *ov_sip_ua_create(ov_sip_ua_config config);

/**
        Free the user agent with all it has, without a callback and
        without a message: bindings are not removed, calls not ended.
*/
ov_sip_ua *ov_sip_ua_free(ov_sip_ua *self);

/** Safely cast an opaque pointer to ov_sip_ua. */
ov_sip_ua *ov_sip_ua_cast(const void *self);

/** The address of the local socket of a transport (as within Via) */
bool ov_sip_ua_local(const ov_sip_ua *self, ov_sip_transport_type type,
                     char *host, size_t size, uint16_t *port);

/** Number of calls which exist (those which are about to end included) */
size_t ov_sip_ua_calls(const ov_sip_ua *self);

/**
        Whether headers may be given by the application: each name a
        token of 2 characters at least (no compact form) which is not one
        the user agent sets itself (Via, From, To, Call-ID, CSeq, Contact,
        Max-Forwards, Route, Record-Route, Content-*, Allow, Supported,
        Require, Expires, User-Agent, Server, *-Authenticate,
        *Authorization, ...), each value printable without CR and LF.

        NULL and none are ok.
*/
bool ov_sip_ua_headers_ok(const ov_sip_ua_headers *headers);

/*
 *      ------------------------------------------------------------------------
 *
 *      REGISTER
 *
 *      ------------------------------------------------------------------------
 */

/**
        Register the address of record at a registrar, and keep the
        binding alive until ov_sip_ua_unregister.

        @param self         user agent instance
        @param registrar    URI of the registrar ("sip:example.com")
        @param expires_sec  time asked for, 0 for 3600

        @return id of the registration, 0 on error. The outcome is told
        with callbacks.registration.
*/
uint64_t ov_sip_ua_register(ov_sip_ua *self, const char *registrar,
                            uint32_t expires_sec);

/**
        Remove the binding of a registration.

        The REGISTER for it is sent as soon as one which is under way got
        its final response (or none in time); the outcome of that one is
        not told any more. The outcome of the removal is told with
        callbacks.registration (expires_sec 0), the registration is gone
        then.

        @return false without such a registration, or if it is being
        removed already
*/
bool ov_sip_ua_unregister(ov_sip_ua *self, uint64_t registration);

/*
 *      ------------------------------------------------------------------------
 *
 *      CALLS
 *
 *      ------------------------------------------------------------------------
 */

/**
        Start a call.

        @param self             user agent instance
        @param uri              whom to call ("sip:bob@example.com")
        @param content_type     type of the body, mandatory with a body
        @param body             (optional) the offer

        A call which is not answered within 360*T1 (180 s) after its last
        provisional response is cancelled (CANCEL) and ends with
        callbacks.terminated and 408.

        @return id of the call, 0 on error
*/
uint64_t ov_sip_ua_call(ov_sip_ua *self, const char *uri,
                        const char *content_type, ov_memory_pointer body);

/**
        ov_sip_ua_call with headers of the application within the INVITE
        (and the INVITE sent again with credentials).

        @return 0 if the headers are not ok (ov_sip_ua_headers_ok)
*/
uint64_t ov_sip_ua_call_headers(ov_sip_ua *self, const char *uri,
                                const ov_sip_ua_headers *headers,
                                const char *content_type,
                                ov_memory_pointer body);

/** The From of an outgoing call. */
typedef struct {

    /** User of the address, empty or NULL for config.user. It is to be
     * valid within a URI: characters other than those RFC 3261 allows
     * there as %XX. */
    const char *user;

    /** Display name, empty or NULL for config.display. No quotes,
     * backslash, angle brackets or control characters. */
    const char *display;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_ua_from;

/**
        ov_sip_ua_call_headers with a From of its own: another user (and
        display name) at the domain of the configuration, e.g. the caller
        a gateway calls for. The credentials stay the ones of auth.

        @param self         the user agent
        @param uri          the one to call
        @param from         NULL for ov_sip_ua_call_headers
        @param headers      as for ov_sip_ua_call_headers, may be NULL
        @param content_type of body, e.g. application/sdp
        @param body         the offer
        @return 0 if the headers or from are not ok
*/
uint64_t ov_sip_ua_call_from(ov_sip_ua *self, const char *uri,
                             const ov_sip_ua_from *from,
                             const ov_sip_ua_headers *headers,
                             const char *content_type,
                             ov_memory_pointer body);

/**
        Answer an offered call with a provisional response (180, 183).

        The time to answer the call (360*T1, 180 s) starts anew, up to
        4*360*T1 (12 minutes) after the INVITE was received: a call which
        is to ring for longer than 180 s is to be answered with another
        provisional response in between.
*/
bool ov_sip_ua_call_ring(ov_sip_ua *self, uint64_t call, uint16_t code);

/**
        Accept an offered call, or a re-INVITE of the other side, with
        200.

        The response is sent again until its ACK (over UDP while nothing
        of the dialog came back, a few times only). Without ACK the call
        is ended (callbacks.terminated with 408), with BYE only if the
        other side sent something of the dialog, else without any request.

        Answer only an INVITE which was authenticated, or whose source is
        known otherwise: see "Incoming calls" above. The ACK is told with
        callbacks.established for a call, with callbacks.reinvite_ack
        for a re-INVITE.
*/
bool ov_sip_ua_call_answer(ov_sip_ua *self, uint64_t call,
                           const char *content_type, ov_memory_pointer body);

/** ov_sip_ua_call_answer with headers of the application within the 2xx. */
bool ov_sip_ua_call_answer_headers(ov_sip_ua *self, uint64_t call,
                                   const ov_sip_ua_headers *headers,
                                   const char *content_type,
                                   ov_memory_pointer body);

/**
        Reject an offered call (which is gone then), or a re-INVITE of
        the other side (the call goes on).

        @param self     user agent instance
        @param call     call id to reject
        @param code     300 .. 699, e.g. 486, 603, 488

        @return false if nothing was rejected, or if no response could be
        sent (an offered call is gone nevertheless)
*/
bool ov_sip_ua_call_reject(ov_sip_ua *self, uint64_t call, uint16_t code);

/** ov_sip_ua_call_reject with headers of the application within the
 * response. If the response cannot be made with them it is sent without. */
bool ov_sip_ua_call_reject_headers(ov_sip_ua *self, uint64_t call,
                                   uint16_t code,
                                   const ov_sip_ua_headers *headers);

/**
        End a call in whatever state it is: CANCEL, BYE, or 603. The id
        of the call is gone with this call, there is no callback.
*/
bool ov_sip_ua_call_hangup(ov_sip_ua *self, uint64_t call);

/**
        Change the session of an established call. The outcome is told
        with callbacks.reinvite_result.

        @return false if the call is not established, or a re-INVITE of
        either side is not answered yet (or not sent yet, while the name
        of the next hop is looked up)
*/
bool ov_sip_ua_call_reinvite(ov_sip_ua *self, uint64_t call,
                             const char *content_type, ov_memory_pointer body);

/**
        Send a request within the dialog of an established call: INFO,
        NOTIFY, REFER or MESSAGE. Several may wait for their responses
        at the same time, also during a re-INVITE.

        @param self             user agent instance
        @param call             id of the call
        @param method           OV_SIP_METHOD_INFO, _NOTIFY, _REFER or
                                _MESSAGE
        @param headers          of the application (e.g. Refer-To,
                                Event, Subscription-State), NULL for none
        @param content_type     type of the body, mandatory with a body
        @param body             (optional)
        @return id of the request, 0 on error. The outcome is told with
        callbacks.request_result.
*/
uint64_t ov_sip_ua_call_request(ov_sip_ua *self, uint64_t call,
                                const char *method,
                                const ov_sip_ua_headers *headers,
                                const char *content_type,
                                ov_memory_pointer body);

/**
        The dialog of an established call, e.g. for Replaces (RFC 3891)
        of a REFER within another call: the Call-ID, and from-tag (the
        local tag) and to-tag (the remote tag) as the other side of the
        dialog sees them swapped.

        @return NULL without such a call, or if it is not established.
        It is valid until the next function of the user agent is called,
        or a callback returned.
*/
const ov_sip_dialog *ov_sip_ua_call_dialog(const ov_sip_ua *self,
                                           uint64_t call);

/**
        The peer a request given to callbacks.request or an INVITE given
        to callbacks.incoming came from, e.g. to check the sender of a
        MESSAGE or NOTIFY outside of any dialog (call 0), which no call
        vouches for.

        @return NULL unless called within callbacks.request or
        callbacks.incoming. Valid until the callback returned.
*/
const ov_sip_peer *ov_sip_ua_request_source(const ov_sip_ua *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      OPTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
        Ask for the capabilities of a user agent or server.

        @return id of the query, 0 on error. The outcome is told with
        callbacks.options.
*/
uint64_t ov_sip_ua_options(ov_sip_ua *self, const char *uri);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_ua_h */
