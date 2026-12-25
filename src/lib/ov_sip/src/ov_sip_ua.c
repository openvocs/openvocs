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
        @file           ov_sip_ua.c
        @author         Markus Töpfer

        @date           2026-12-10

        ------------------------------------------------------------------------
*/
#include "../include/ov_sip_ua.h"
#include "../include/ov_sip_auth.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <openssl/crypto.h>

#include <ov_base/ov_utils.h>

#include "ov_sip_timer_internal.h"

#define OV_SIP_UA_MAGIC_BYTE 0x7a12

#define IMPL_MAX_CALLS_DEFAULT 1024
#define IMPL_REGISTER_EXPIRES_DEFAULT 3600
#define IMPL_REGISTER_RETRY_DEFAULT 30
/* Time a peer without TCP is not tried over TCP again */
#define IMPL_NO_TCP_USEC (600ULL * 1000 * 1000)
#define IMPL_CONNECT_TIMEOUT_MAX_USEC (10ULL * 1000 * 1000)

#define IMPL_NO_TCP_PEERS 8

#define IMPL_AUTH_ATTEMPTS_MAX 2

/* Addresses names of challengers were resolved to, see challenger_note */
#define IMPL_CHALLENGER_ADDRESSES 16
#define IMPL_TOKEN_SIZE 32

/* The lookups of names, to be replaced by a test: for names of the
 * application, and for names a peer chose (Contact, Record-Route) */
#ifndef IMPL_RESOLVE_ASYNC
#define IMPL_RESOLVE_ASYNC ov_sip_transport_resolve_async
#endif

#ifndef IMPL_RESOLVE_ASYNC_PEER
#define IMPL_RESOLVE_ASYNC_PEER ov_sip_transport_resolve_async_peer
#endif

/* Requests (and ACKs) handed to the transport, to be replaced by a test */
#ifndef IMPL_TRANSPORT_SEND
#define IMPL_TRANSPORT_SEND ov_sip_transport_send
#endif

/* Code told to the application for a request which could not be sent
 * at all, e.g. as the name of the next hop could not be resolved: a
 * transport error is treated as 503 (RFC 3261 8.1.3.1) */
#define IMPL_CODE_UNREACHABLE 503

/* Lookups for 2xx which are no call at the same time. The other side
 * chooses the names, and how many 2xx it sends: the lookups of the transport
 * are not to be used up by them. */
#define IMPL_UNWANTED_MAX 8

/* Dialogs of unwanted 2xx which were ended lately (64 * T1, as long as a 2xx is
 * sent again): each cost a BYE transaction, for any number of tags the other
 * side made up, and then there was none left for calls and registrations. At
 * most IMPL_UNWANTED_MAX for one INVITE. */
#define IMPL_ENDED_MAX 64
#define IMPL_ENDED_USEC (32ULL * 1000 * 1000)

/* ACKs for one of them: a 2xx is sent 11 times at most (13.3.1.4) */
#define IMPL_ENDED_ACKS_MAX 16

/* Code an INVITE is answered with (and the application is told) if the
 * application did not answer it in time */
#define IMPL_CODE_NOT_ANSWERED 480

/* Retransmissions of a 2xx over UDP while nothing of the dialog came back
 * (no ACK, no request with the tag of this side): the INVITE may have had
 * the address of somebody else as its source, who would get the 2xx for
 * 32 s (13.3.1.4). T1 to T2 doubling, then T2: about 15 s with the
 * defaults. */
#define IMPL_OK_UNANSWERED_MAX 6

/*----------------------------------------------------------------------------*/

typedef enum {

    PENDING_REGISTER = 1,
    PENDING_INVITE,
    PENDING_REINVITE,
    PENDING_BYE,
    PENDING_CANCEL,
    PENDING_OPTIONS,
    PENDING_REQUEST

} PendingKind;

/* A request of this side which waits for its final response */
typedef struct Pending {

    struct Pending *next;

    uint64_t id;
    PendingKind kind;

    /* id of the registration, call or query, 0 for none */
    uint64_t owner;

    /* PENDING_REQUEST: the id the application knows it by, the same if the
     * request is sent again */
    uint64_t request;

    unsigned auth_attempts;

    /* Sent over TCP as it is too big for UDP, NULL if not: the request, and
     * the peer it is sent to again if there is no TCP (18.1.1) */
    ov_sip_message *big;
    ov_sip_peer udp;

    // its TCP connection was open: the peer has TCP, and may have the request
    bool delivered;

} Pending;

/*----------------------------------------------------------------------------*/

typedef struct Registration {

    struct Registration *next;

    ov_sip_ua *ua;

    uint64_t id;

    char *registrar;
    char call_id[IMPL_TOKEN_SIZE + OV_HOST_NAME_MAX];
    char tag[IMPL_TOKEN_SIZE];

    uint32_t cseq;
    uint32_t expires;

    /* One REGISTER at a time (10.2): a REGISTER, or the lookup for it,
     * is under way */
    bool busy;

    /* The binding is to be removed; the REGISTER which removes it is (or
     * was) under way */
    bool removing;
    bool removal;

    bool brief;

    uint32_t timer;

    /* When it is refreshed (or tried again), 0: not at all. There may be no
     * timer for it, see timers_missing. */
    uint64_t due_usec;

    /* The end of the binding the application was told, 0: none */
    uint64_t bound_until_usec;

} Registration;

/*----------------------------------------------------------------------------*/

typedef enum {

    CALL_CALLING = 1, // INVITE sent
    CALL_EARLY,       // ... and a provisional response received
    CALL_INCOMING,    // INVITE received
    CALL_ANSWERED,    // ... and answered with 2xx, no ACK yet
    CALL_ESTABLISHED,
    CALL_TERMINATING // BYE sent

} CallState;

typedef struct AsyncDialogSend AsyncDialogSend;

typedef struct Call {

    struct Call *next;

    ov_sip_ua *ua;

    uint64_t id;
    CallState state;

    /* Ended by the application: no callback, the id is gone for it */
    bool silent;

    ov_sip_dialog *dialog;

    /* The INVITE which started the call, and its transaction */
    ov_sip_message *invite;
    uint64_t invite_txn;
    ov_sip_peer peer;

    char local_tag[IMPL_TOKEN_SIZE];
    uint32_t cseq;

    /* From of an outgoing call, empty: the one of the configuration */
    char from_user[OV_SIP_UA_NAME_MAX];
    char from_display[OV_SIP_UA_NAME_MAX];

    /* A call of this side is to be cancelled, CANCEL was sent */
    bool cancel;
    bool cancel_sent;

    /* The call is to be ended as soon as the ACK is there */
    bool bye_pending;

    /* A 2xx of this side which waits for its ACK */
    ov_sip_message *ok;
    uint64_t ok_txn;
    uint32_t ok_cseq;
    uint32_t ok_timer;
    uint64_t ok_due; // see Registration.due_usec
    uint64_t ok_interval;
    uint64_t ok_deadline;
    size_t ok_failed; // times it could not be sent, one after the other
    size_t ok_sent;   // times it was sent again

    /* Something of the dialog came from the other side: an ACK or a request
     * with the tag of this side, which is within the 2xx only. Without, the
     * remote target (Contact, Record-Route) is the one of whoever sent the
     * INVITE, which may have been sent with the address of somebody else:
     * no BYE is sent there. */
    bool heard;

    /* The last ACK of this side, for the retransmissions of its 2xx */
    ov_sip_message *ack;
    ov_sip_peer ack_peer;
    uint32_t ack_cseq;

    /* The same for UDP, if it was sent over TCP as it is too big: nobody tells
     * that an ACK got lost but the 2xx, which is sent again */
    ov_sip_message *ack_udp;
    ov_sip_peer ack_udp_peer;

    /* re-INVITE: of this side (a pending request), of the other side
     * (a server transaction) */
    uint64_t reinvite_out;
    uint64_t reinvite_in;

    /* The name of the next hop of a re-INVITE of this side is looked up:
     * as if it was sent already */
    bool reinvite_lookup;

    /* Lookups for the ACK of a 2xx which are under way. No BYE is sent before
     * they are done: it goes to the target the ACK went to, or to the one
     * before if there is nothing at the new one. */
    size_t ack_lookups;
    bool bye_waits;

    /* Requests of the application which are ready while such an ACK waits, in
     * their order: they would get there before the ACK of the 2xx which
     * made the call (or changed it). */
    AsyncDialogSend *deferred;

    /* While the ACK waits for its lookup: the remote target before the 2xx
     * (of the first INVITE: its Request-URI), and the 2xx of the re-INVITE,
     * whose outcome is told once the ACK is sent */
    char *former_target;
    ov_sip_message *reinvite_ok;

} Call;

/*----------------------------------------------------------------------------*/

/* A 2xx for an INVITE which is no call (any more), see ack_and_bye: it is
 * acknowledged and ended when the name of the next hop is looked up. It has
 * all which is needed for it. The lookup owns it and frees it. */
typedef struct Unwanted {

    struct Unwanted *next;

    ov_sip_ua *ua; // NULL: the user agent is gone

    ov_sip_dialog *dialog;
    ov_sip_message *invite;

    bool ack_only; // its BYE was sent before
    uint64_t ended; // see Ended.dialog

} Unwanted;

/*----------------------------------------------------------------------------*/

/* See IMPL_ENDED_MAX, hashes of the Call-ID and of it with the tag of the other
 * side */
typedef struct {

    uint64_t call;
    uint64_t dialog;
    uint64_t until_usec;

    // else the next 2xx tries it again: the other side has a call with nobody
    bool bye_sent;

    size_t acks; // see IMPL_ENDED_ACKS_MAX

} Ended;

/*----------------------------------------------------------------------------*/

struct ov_sip_ua {

    uint16_t magic_byte;
    ov_sip_ua_config config;

    ov_sip_transport *transport;
    ov_sip_transactions *transactions;

    uint64_t next_id;

    Pending *pending;

    /* Peers without TCP (a proxy, the Contact of a call): not tried again until
     * then, as each time takes the time a connection has to be opened */
    struct {

        char host[OV_HOST_NAME_MAX];
        uint16_t port;
        uint64_t until_usec;

    } no_tcp[IMPL_NO_TCP_PEERS];

    /* Host of the own address, without brackets */
    char domain_host[OV_HOST_NAME_MAX];

    /* Addresses requests to challengers went to: a request within a dialog
     * goes to such an address, not to a name (oldest replaced first) */
    char challenger_address[IMPL_CHALLENGER_ADDRESSES][OV_HOST_NAME_MAX];
    size_t challenger_next;

    Registration *registrations;
    Call *calls;
    size_t call_count;
    Unwanted *unwanted;
    Ended ended[IMPL_ENDED_MAX];

    /* Source of the request given to callbacks.request, while it runs */
    const ov_sip_peer *request_source;

    /* A timer was not to be had for a registration or a 2xx */
    ov_sip_timer timer;
    bool timer_missing;

    size_t depth;
    bool freed;
};

static void ua_release(ov_sip_ua *self);
static bool reply(ov_sip_ua *self, uint64_t transaction,
                  const ov_sip_message *request, uint16_t code,
                  const char *to_tag, const char *name, const char *value);
static bool name_is_safe(const char *name);

/* Value of Allow: with the requests of extensions if they are answered */
static const char *allow(const ov_sip_ua *self) {
    return self->config.callbacks.request ? OV_SIP_UA_ALLOW_REQUESTS
                                          : OV_SIP_UA_ALLOW;
}

static void ua_enter(ov_sip_ua *self) { self->depth++; }

static void timers_missing(ov_sip_ua *self);

static void ua_leave(ov_sip_ua *self) {

    // (whatever is done now may call back, as anything within an event)
    if ((1 == self->depth) && !self->freed)
        timers_missing(self);

    if ((0 == --self->depth) && self->freed)
        ua_release(self);
}

/*----------------------------------------------------------------------------*/

/* All a request is composed of */
typedef struct {

    const char *method;
    const char *uri;

    /* within a dialog (cseq: 0 for the next one) ... */
    ov_sip_dialog *dialog;
    uint32_t cseq;

    /* ... or without */
    const char *from;
    const char *to;
    const char *call_id;

    bool contact;
    bool secure;
    bool allow;

    bool has_expires;
    uint32_t expires;

    /* The credentials of this request are sent again (ACK, 22.1) */
    const ov_sip_message *credentials;

    const char *content_type;
    ov_memory_pointer body;

    /* of the application, NULL for none */
    const ov_sip_ua_headers *headers;

} Spec;

/*----------------------------------------------------------------------------*/

static uint64_t now_usec(void) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

/*----------------------------------------------------------------------------*/

static char *format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static char *format(const char *fmt, ...) {

    char *out = NULL;

    va_list args;
    va_list copy;

    va_start(args, fmt);
    va_copy(copy, args);

    int bytes = vsnprintf(NULL, 0, fmt, args);

    if (bytes >= 0) {

        out = calloc(1, (size_t)bytes + 1);

        if (out)
            vsnprintf(out, (size_t)bytes + 1, fmt, copy);
    }

    va_end(copy);
    va_end(args);

    return out;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LISTS
 *
 *      ------------------------------------------------------------------------
 */

static uint64_t new_id(ov_sip_ua *self) {

    self->next_id++;
    return self->next_id;
}

/*----------------------------------------------------------------------------*/

static Pending *pending_find(ov_sip_ua *self, uint64_t id) {

    for (Pending *p = self->pending; p && id; p = p->next) {

        if (p->id == id)
            return p;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static void pending_remove(ov_sip_ua *self, uint64_t id) {

    for (Pending **slot = &self->pending; *slot; slot = &(*slot)->next) {

        if ((*slot)->id == id) {

            Pending *p = *slot;
            *slot = p->next;
            ov_sip_message_free(p->big);
            free(p);
            return;
        }
    }
}

/*----------------------------------------------------------------------------*/

static Registration *registration_find(ov_sip_ua *self, uint64_t id) {

    for (Registration *r = self->registrations; r && id; r = r->next) {

        if (r->id == id)
            return r;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static void registration_free(ov_sip_ua *self, Registration *reg) {

    for (Registration **slot = &self->registrations; *slot;
         slot = &(*slot)->next) {

        if (*slot == reg) {
            *slot = reg->next;
            break;
        }
    }

    if (OV_TIMER_INVALID != reg->timer)
        ov_event_loop_timer_unset(self->config.loop, reg->timer, NULL);

    free(reg->registrar);
    free(reg);
}

/*----------------------------------------------------------------------------*/

static Call *call_find(ov_sip_ua *self, uint64_t id) {

    if (!self)
        return NULL;

    for (Call *call = self->calls; call && id; call = call->next) {

        if (call->id == id)
            return call;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The call the application knows */
static Call *call_of_application(ov_sip_ua *self, uint64_t id) {

    Call *call = call_find(ov_sip_ua_cast(self), id);

    if (!call || call->silent)
        return NULL;

    return call;
}

/*----------------------------------------------------------------------------*/

static Call *call_of_dialog(ov_sip_ua *self, const ov_sip_message *msg) {

    for (Call *call = self->calls; call; call = call->next) {

        if (call->dialog && ov_sip_dialog_matches(call->dialog, msg))
            return call;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The call of a request received within its dialog: the other side has the
 * tag of this side, it got a response of this side */
static Call *call_of_dialog_request(ov_sip_ua *self,
                                    const ov_sip_message *request) {

    Call *call = call_of_dialog(self, request);

    if (call)
        call->heard = true;

    return call;
}

/*----------------------------------------------------------------------------*/

static void ok_stop(Call *call) {

    if (OV_TIMER_INVALID != call->ok_timer)
        ov_event_loop_timer_unset(call->ua->config.loop, call->ok_timer, NULL);

    call->ok_timer = OV_TIMER_INVALID;
    call->ok_due = 0;
    call->ok = ov_sip_message_free(call->ok);
    call->ok_txn = 0;
}

/*----------------------------------------------------------------------------*/

/* The call is over for this side: an INVITE or re-INVITE of the other side
 * which is not answered yet is (487), else it waits until its transaction gives
 * up (15.1.2). To be called wherever a call ends. */
static void open_invite_end(ov_sip_ua *self, Call *call) {

    const uint64_t open[] = {
        call->reinvite_in,
        (CALL_INCOMING == call->state) ? call->invite_txn : 0};

    // (nothing is sent any more, a BYE neither)
    if (self->freed)
        return;

    // an error of the response is none of the call
    call->reinvite_in = 0;

    for (size_t i = 0; i < sizeof(open) / sizeof(open[0]); i++) {

        // (one which is rejected has its answer)
        if ((0 == open[i]) ||
            !ov_sip_transactions_is_pending(self->transactions, open[i]))
            continue;

        const ov_sip_message *request =
            ov_sip_transactions_get_request(self->transactions, open[i]);

        if (request)
            reply(self, open[i], request, 487, call->local_tag, NULL, NULL);
    }
}

/*----------------------------------------------------------------------------*/

static void deferred_free(Call *call);

static void call_free(ov_sip_ua *self, Call *call) {

    for (Call **slot = &self->calls; *slot; slot = &(*slot)->next) {

        if (*slot == call) {
            *slot = call->next;
            self->call_count--;
            break;
        }
    }

    ok_stop(call);
    open_invite_end(self, call);

    deferred_free(call);
    free(call->former_target);
    call->reinvite_ok = ov_sip_message_free(call->reinvite_ok);
    call->dialog = ov_sip_dialog_free(call->dialog);
    call->invite = ov_sip_message_free(call->invite);
    call->ack = ov_sip_message_free(call->ack);
    call->ack_udp = ov_sip_message_free(call->ack_udp);

    free(call);
}

/*----------------------------------------------------------------------------*/

/* The call is gone, the application is told if it still knows it */
static void call_end(ov_sip_ua *self, Call *call, uint16_t code) {

    uint64_t id = call->id;
    bool silent = call->silent;

    call_free(self, call);

    if (!silent && self->config.callbacks.terminated)
        self->config.callbacks.terminated(self->config.callbacks.userdata, id,
                                          code);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      COMPOSING OF REQUESTS
 *
 *      ------------------------------------------------------------------------
 */

static bool parse_uri_numeric(ov_sip_ua *self, const char *uri,
                              ov_sip_uri *parsed, ov_sip_peer *peer,
                              bool *secure, bool *is_numeric) {

    if (!ov_sip_uri_parse_string(uri, parsed) || !parsed->sip)
        return false;

    if (secure)
        *secure = parsed->secure;

    *is_numeric =
        ov_sip_transport_resolve_numeric(self->transport, parsed, peer);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The URI this side is reached at over a transport */
static char *contact_uri(const ov_sip_ua *self, ov_sip_transport_type type,
                         bool secure) {

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    if (!ov_sip_transport_sent_by(self->transport, type, host, sizeof(host),
                                  &port))
        return NULL;

    switch (type) {

    case OV_SIP_TRANSPORT_TLS:

        if (secure)
            return format("sips:%s@%s:%u", self->config.user, host, port);

        return format("sip:%s@%s:%u;transport=tls", self->config.user, host,
                      port);

    case OV_SIP_TRANSPORT_TCP:
        return format("sip:%s@%s:%u;transport=tcp", self->config.user, host,
                      port);

    default:
        return format("sip:%s@%s:%u", self->config.user, host, port);
    }
}

/*----------------------------------------------------------------------------*/

static bool add_contact(const ov_sip_ua *self, ov_sip_message *msg,
                        ov_sip_transport_type type, bool secure) {

    char *uri = contact_uri(self, type, secure);

    bool result = uri && ov_sip_message_add_header_format(msg, OV_SIP_CONTACT,
                                                          "<%s>", uri);

    free(uri);
    return result;
}

/*----------------------------------------------------------------------------*/

/* A request with a new Via (a new branch) and Max-Forwards */
/* Headers the user agent sets itself, or which change how it works: not
 * to be given by the application */
static const char *HEADERS_RESERVED[] = {
    OV_SIP_VIA,          OV_SIP_MAX_FORWARDS, OV_SIP_FROM,
    OV_SIP_TO,           OV_SIP_CALL_ID,      OV_SIP_CSEQ,
    OV_SIP_CONTACT,      OV_SIP_ROUTE,        OV_SIP_RECORD_ROUTE,
    OV_SIP_EXPIRES,      OV_SIP_ALLOW,        OV_SIP_USER_AGENT,
    OV_SIP_SERVER,       OV_SIP_AUTHORIZATION, OV_SIP_PROXY_AUTHORIZATION,
    "WWW-Authenticate",  "Proxy-Authenticate", "Authentication-Info",
    "Require",           "Proxy-Require",     "Supported",
    "Unsupported",       "Min-Expires",       "Retry-After",
    "Accept",            "Accept-Encoding",   "MIME-Version"};

static bool header_name_ok(const char *name) {

    size_t length = name ? strnlen(name, 65) : 0;

    // (2 at least: no compact form of a header of the user agent)
    if ((length < 2) || (length > 64))
        return false;

    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!isalnum(c) && !strchr("-.!%*_+`'~", c))
            return false;
    }

    if (0 == strncasecmp(name, "Content-", 8))
        return false;

    for (size_t i = 0; i < sizeof(HEADERS_RESERVED) / sizeof(char *); i++) {
        if (0 == strcasecmp(name, HEADERS_RESERVED[i]))
            return false;
    }

    return true;
}

static bool header_value_ok(const char *value) {

    if (!value)
        return false;

    size_t length = strnlen(value, OV_SIP_UA_HEADER_VALUE_MAX + 1);
    if (length > OV_SIP_UA_HEADER_VALUE_MAX)
        return false;

    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)value[i];
        if (((c < 0x20) && ('\t' != c)) || (0x7F == c))
            return false;
    }

    return true;
}

bool ov_sip_ua_headers_ok(const ov_sip_ua_headers *headers) {

    if (!headers || (0 == headers->count))
        return true;

    if ((headers->count > OV_SIP_UA_HEADERS_MAX) || !headers->header)
        return false;

    for (size_t i = 0; i < headers->count; i++) {
        if (!header_name_ok(headers->header[i].name) ||
            !header_value_ok(headers->header[i].value))
            return false;
    }

    return true;
}

static bool add_headers(ov_sip_message *msg,
                        const ov_sip_ua_headers *headers) {

    if (!headers)
        return true;

    for (size_t i = 0; i < headers->count; i++) {
        if (!ov_sip_message_add_header(msg, headers->header[i].name,
                                       headers->header[i].value))
            return false;
    }

    return true;
}

/* A copy of headers of the application, in one block */
typedef struct {

    ov_sip_ua_headers view;
    ov_sip_ua_header header[OV_SIP_UA_HEADERS_MAX];

} HeadersCopy;

static HeadersCopy *headers_copy(const ov_sip_ua_headers *headers) {

    if (!headers || (0 == headers->count))
        return NULL;

    size_t bytes = sizeof(HeadersCopy);
    for (size_t i = 0; i < headers->count; i++)
        bytes += strlen(headers->header[i].name) +
                 strlen(headers->header[i].value) + 2;

    HeadersCopy *copy = calloc(1, bytes);
    if (!copy)
        return NULL;

    char *at = (char *)(copy + 1);

    for (size_t i = 0; i < headers->count; i++) {

        size_t length = strlen(headers->header[i].name) + 1;
        memcpy(at, headers->header[i].name, length);
        copy->header[i].name = at;
        at += length;

        length = strlen(headers->header[i].value) + 1;
        memcpy(at, headers->header[i].value, length);
        copy->header[i].value = at;
        at += length;
    }

    copy->view.count = headers->count;
    copy->view.header = copy->header;
    return copy;
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *request_create(const ov_sip_ua *self,
                                      const char *method, const char *uri,
                                      const ov_sip_peer *peer) {

    char host[OV_HOST_NAME_MAX] = {0};
    char branch[64] = {0};
    uint16_t port = 0;

    if (!ov_sip_transport_sent_by(self->transport, peer->transport, host,
                                  sizeof(host), &port) ||
        !ov_sip_branch_create(branch, sizeof(branch)))
        return NULL;

    ov_sip_message *msg = ov_sip_create_request(self->config.transport.message,
                                                OV_SIP_VERSION, method, uri);

    if (!msg)
        return NULL;

    /* rport: the response is to be sent to where the request came
     * from (RFC 3581) */

    if (!ov_sip_message_add_header_format(
            msg, OV_SIP_VIA, "SIP/2.0/%s %s:%u;branch=%s;rport",
            ov_sip_transport_type_to_string(peer->transport), host, port,
            branch) ||
        !ov_sip_message_add_header(msg, OV_SIP_MAX_FORWARDS, "70"))
        return ov_sip_message_free(msg);

    return msg;
}

/*----------------------------------------------------------------------------*/

static bool copy_headers(ov_sip_message *msg, const ov_sip_message *from,
                         const char *name) {

    size_t index = 0;
    const ov_sip_header *header = NULL;

    while ((header = ov_sip_message_header_next(from, name, &index))) {

        if (!ov_sip_message_add_header_copy(msg, header))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool challenger_ok(const ov_sip_ua *self, const ov_sip_message *request,
                          const ov_sip_peer *peer);

/* Compose a request for a peer, of any size: see request_for_tcp */
static ov_sip_message *compose(ov_sip_ua *self, Spec *spec,
                               const ov_sip_peer *peer) {

    ov_sip_message *msg = request_create(self, spec->method, spec->uri, peer);

    if (!msg)
        return NULL;

    if (spec->dialog) {

        /* Composed a second time, the sequence number is the same */

        if (!ov_sip_dialog_add_header(spec->dialog, msg, spec->method,
                                      &spec->cseq))
            goto error;

    } else if (!ov_sip_message_add_header(msg, OV_SIP_FROM, spec->from) ||
               !ov_sip_message_add_header(msg, OV_SIP_TO, spec->to) ||
               !ov_sip_message_add_header(msg, OV_SIP_CALL_ID,
                                          spec->call_id) ||
               !ov_sip_message_add_header_format(msg, OV_SIP_CSEQ, "%u %s",
                                                 spec->cseq, spec->method)) {
        goto error;
    }

    if (spec->contact &&
        !add_contact(self, msg, peer->transport, spec->secure))
        goto error;

    if (spec->has_expires &&
        !ov_sip_message_add_header_format(msg, OV_SIP_EXPIRES, "%u",
                                          spec->expires))
        goto error;

    if (spec->allow &&
        !ov_sip_message_add_header(msg, OV_SIP_ALLOW, allow(self)))
        goto error;

    /* Not for any host the other side named in its Contact: it could try
     * passwords for them for as long as it wants */
    if (spec->credentials && challenger_ok(self, msg, peer) &&
        (!copy_headers(msg, spec->credentials, OV_SIP_AUTHORIZATION) ||
         !copy_headers(msg, spec->credentials, OV_SIP_PROXY_AUTHORIZATION)))
        goto error;

    if ((0 != self->config.user_agent[0]) &&
        !ov_sip_message_add_header(msg, OV_SIP_USER_AGENT,
                                   self->config.user_agent))
        goto error;

    if (!add_headers(msg, spec->headers))
        goto error;

    return ov_sip_message_finish(msg, spec->content_type, spec->body);

error:
    return ov_sip_message_free(msg);
}

/*----------------------------------------------------------------------------*/

static bool no_tcp_at(const ov_sip_ua *self, const ov_sip_peer *peer) {

    const uint64_t now = now_usec();

    for (size_t i = 0; i < IMPL_NO_TCP_PEERS; i++) {

        if ((self->no_tcp[i].until_usec > now) &&
            (self->no_tcp[i].port == peer->port) &&
            (0 == strcasecmp(self->no_tcp[i].host, peer->host)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static void no_tcp_note(ov_sip_ua *self, const ov_sip_peer *peer) {

    // the one which is over first is replaced
    size_t use = 0;

    for (size_t i = 0; i < IMPL_NO_TCP_PEERS; i++) {

        if ((self->no_tcp[i].port == peer->port) &&
            (0 == strcasecmp(self->no_tcp[i].host, peer->host))) {
            use = i;
            break;
        }

        if (self->no_tcp[i].until_usec < self->no_tcp[use].until_usec)
            use = i;
    }

    snprintf(self->no_tcp[use].host, sizeof(self->no_tcp[use].host), "%s",
             peer->host);
    self->no_tcp[use].port = peer->port;
    self->no_tcp[use].until_usec = now_usec() + IMPL_NO_TCP_USEC;
}

/*----------------------------------------------------------------------------*/

/* Whether a request of size bytes for peer is to be sent over TCP, as it is too
 * big for UDP (18.1.1) */
static bool too_big(const ov_sip_ua *self, const ov_sip_peer *peer,
                    size_t size) {

    return (OV_SIP_TRANSPORT_UDP == peer->transport) &&
           (size > OV_SIP_UA_UDP_MAX) &&
           ov_sip_transport_has(self->transport, OV_SIP_TRANSPORT_TCP) &&
           !no_tcp_at(self, peer);
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *compose_retry(const ov_sip_ua *self,
                                     const ov_sip_message *request,
                                     const char *method, const char *uri,
                                     const ov_sip_peer *peer, uint32_t number,
                                     const char *credentials_name,
                                     const char *credentials,
                                     bool other_transport);

/* The transport of a request is chosen here, and here only: transact and
 * ack_send ask for it.
 *
 * @param tcp   out: the peer, over TCP
 * @return a request for peer again, as one for TCP, if it is too big for UDP.
 * NULL if it is to be sent as it is. */
static ov_sip_message *request_for_tcp(const ov_sip_ua *self,
                                       const ov_sip_message *msg,
                                       const ov_sip_peer *peer,
                                       ov_sip_peer *tcp) {

    ov_sip_cseq cseq = {0};

    if (!msg->buffer || !too_big(self, peer, msg->buffer->length) ||
        !ov_sip_message_get_cseq(msg, &cseq))
        return NULL;

    *tcp = *peer;
    tcp->transport = OV_SIP_TRANSPORT_TCP;
    tcp->socket = 0;
    tcp->connection = 0;

    ov_sip_message *big = NULL;
    char *method = ov_sip_pointer_dup(msg->request.method);
    char *uri = ov_sip_pointer_dup(msg->request.uri);

    if (method && uri)
        big = compose_retry(self, msg, method, uri, tcp, cseq.number, NULL,
                            NULL, true);

    free(method);
    free(uri);
    return big;
}

/*----------------------------------------------------------------------------*/

/* A numeric multicast address, with or without brackets */
static bool host_is_multicast(ov_memory_pointer host) {

    char name[OV_HOST_NAME_MAX] = {0};
    struct in_addr v4 = {0};
    struct in6_addr v6 = {0};

    if ((host.length > 2) && ('[' == host.start[0]) &&
        (']' == host.start[host.length - 1])) {
        host.start++;
        host.length -= 2;
    }

    if (!host.start || (0 == host.length) || (host.length >= sizeof(name)))
        return false;

    memcpy(name, host.start, host.length);

    if (1 == inet_pton(AF_INET, name, &v4))
        return IN_MULTICAST(ntohl(v4.s_addr));

    if (1 == inet_pton(AF_INET6, name, &v6)) {

        // ::ffff:a.b.c.d is sent to as the IPv4 address
        if (!IN6_IS_ADDR_V4MAPPED(&v6))
            return IN6_IS_ADDR_MULTICAST(&v6);

        memcpy(&v4, &v6.s6_addr[12], sizeof(v4));
        return IN_MULTICAST(ntohl(v4.s_addr));
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The host of a URI a request is sent to: its maddr if that is a numeric
 * multicast address, as ov_sip_transport resolves it */
static bool uri_destination(const ov_sip_uri *uri, ov_memory_pointer *host) {

    const ov_sip_param *maddr = ov_sip_params_get(&uri->params, "maddr");

    if (maddr && host_is_multicast(maddr->value)) {
        *host = maddr->value;
    } else {
        *host = uri->host;
    }

    return (NULL != host->start) && (0 < host->length);
}

/*----------------------------------------------------------------------------*/

/* The host a request goes to: of its first Route if that is a loose router,
 * of the request URI otherwise (a strict router is the request URI) */
static bool next_hop_host(const ov_sip_message *request,
                          ov_memory_pointer *host) {

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};
    ov_sip_address route = {0};
    ov_sip_uri uri = {0};

    if (ov_sip_message_value_next(request, OV_SIP_ROUTE, &iter, &item) &&
        ov_sip_address_parse(item, &route) &&
        ov_sip_uri_parse(route.uri, &uri) && uri.sip &&
        ov_sip_params_get(&uri.params, "lr")) {

        return uri_destination(&uri, host);
    }

    uri = (ov_sip_uri){0};

    if (!ov_sip_uri_parse(request->request.uri, &uri) || !uri.sip)
        return false;

    return uri_destination(&uri, host);
}

/*----------------------------------------------------------------------------*/

/* A host of the configuration, an IPv6 address with or without brackets */
static bool host_is(ov_memory_pointer host, const char *name) {

    ov_memory_pointer other = ov_sip_pointer_from_string(name);

    if ((other.length > 2) && ('[' == other.start[0]) &&
        (']' == other.start[other.length - 1])) {
        other.start++;
        other.length -= 2;
    }

    return (0 < other.length) && ov_sip_pointer_match_nocase(host, other);
}

/*----------------------------------------------------------------------------*/

/* Whether a host (a name or an address) may ask for the credentials: the
 * domain, a registrar, one of auth.challengers, or an address one of them
 * was resolved to. A multicast group never is, not even with "*": whoever
 * joined it answers (a peer can set maddr in its Contact). */
static bool is_challenger(const ov_sip_ua *self, ov_memory_pointer host) {

    if (!host.start || (0 == host.length) || host_is_multicast(host))
        return false;

    if (host_is(host, self->domain_host))
        return true;

    for (size_t i = 0; i < OV_SIP_UA_CHALLENGERS_MAX; i++) {

        const char *name = self->config.auth.challengers[i];

        if ((0 == strcmp(name, "*")) || host_is(host, name))
            return true;
    }

    for (const Registration *reg = self->registrations; reg; reg = reg->next) {

        ov_sip_uri uri = {0};

        if (ov_sip_uri_parse_string(reg->registrar, &uri) &&
            ov_sip_pointer_match_nocase(host, uri.host))
            return true;
    }

    for (size_t i = 0; i < IMPL_CHALLENGER_ADDRESSES; i++) {

        if (host_is(host, self->challenger_address[i]))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* A request to a challenger is sent to peer: its address is one of a
 * challenger as well */
static void challenger_note(ov_sip_ua *self, const ov_sip_message *msg,
                            const ov_sip_peer *peer) {

    ov_memory_pointer host = {0};

    ov_memory_pointer address = ov_sip_pointer_from_string(peer->host);

    if ((0 == self->config.auth.user[0]) || (0 == peer->host[0]) ||
        host_is_multicast(address) || !next_hop_host(msg, &host) ||
        !is_challenger(self, host) || is_challenger(self, address))
        return;

    size_t i = self->challenger_next % IMPL_CHALLENGER_ADDRESSES;
    snprintf(self->challenger_address[i], OV_HOST_NAME_MAX, "%s", peer->host);
    self->challenger_next = i + 1;
}

/*----------------------------------------------------------------------------*/

/* Whether the 401 / 407 for a request sent to peer may be answered */
static bool challenger_ok(const ov_sip_ua *self,
                          const ov_sip_message *request,
                          const ov_sip_peer *peer) {

    ov_memory_pointer host = {0};

    if (next_hop_host(request, &host) && is_challenger(self, host))
        return true;

    return is_challenger(self, ov_sip_pointer_from_string(peer->host));
}

/*----------------------------------------------------------------------------*/

/* Start the client transaction of a request. One which is too big for UDP is
 * sent over TCP (18.1.1): msg and peer are the ones of TCP then.
 *
 * udp_only     not over TCP, whatever its size is
 * transaction  (optional) out: id of the transaction
 *
 * @return id of the pending request, 0 on error */
static uint64_t transact_over(ov_sip_ua *self, ov_sip_message **msg,
                              ov_sip_peer *peer, PendingKind kind,
                              uint64_t owner, unsigned auth_attempts,
                              uint64_t *transaction, bool udp_only) {

    Pending *p = calloc(1, sizeof(Pending));

    if (!p)
        return 0;

    p->id = new_id(self);
    p->kind = kind;
    p->owner = owner;
    p->auth_attempts = auth_attempts;

    challenger_note(self, *msg, peer);

    ov_sip_peer tcp = {0};
    ov_sip_message *big =
        udp_only ? NULL : request_for_tcp(self, *msg, peer, &tcp);

    if (big) {
        p->big = ov_sip_message_copy(big);
        p->udp = *peer;
    }

    p->next = self->pending;
    self->pending = p;

    uint64_t id = p->id;
    uint64_t txn = 0;

    if (big) {

        txn = ov_sip_transactions_request(self->transactions, big, &tcp,
                                          (void *)(uintptr_t)id);

        if (0 != txn) {

            ov_sip_message_free(*msg);
            *msg = big;
            *peer = tcp;

        } else {

            // no connection can be opened at all
            ov_sip_message_free(big);

            p = pending_find(self, id);
            if (p)
                p->big = ov_sip_message_free(p->big);
        }
    }

    if (0 == txn)
        txn = ov_sip_transactions_request(self->transactions, *msg, peer,
                                          (void *)(uintptr_t)id);

    if (0 == txn) {
        pending_remove(self, id);
        return 0;
    }

    if (transaction)
        *transaction = txn;

    return id;
}

/*----------------------------------------------------------------------------*/

static uint64_t transact(ov_sip_ua *self, ov_sip_message **msg,
                         ov_sip_peer *peer, PendingKind kind, uint64_t owner,
                         unsigned auth_attempts, uint64_t *transaction) {

    return transact_over(self, msg, peer, kind, owner, auth_attempts,
                         transaction, false);
}

/*----------------------------------------------------------------------------*/

/* The values of From and To for a request outside of a dialog. user and
 * display: of From, NULL or empty for those of the configuration. */
static bool identity(const ov_sip_ua *self, bool secure, const char *tag,
                     const char *user, const char *display, char **from,
                     char **to) {

    const char *scheme = secure ? "sips" : "sip";

    if (!user || (0 == user[0]))
        user = self->config.user;

    if (!display || (0 == display[0]))
        display = self->config.display;

    if (0 != display[0]) {

        *from = format("\"%s\" <%s:%s@%s>;tag=%s", display, scheme, user,
                       self->config.domain, tag);
    } else {

        *from = format("<%s:%s@%s>;tag=%s", scheme, user, self->config.domain,
                       tag);
    }

    if (to)
        *to = format("<%s:%s@%s>", scheme, self->config.user,
                     self->config.domain);

    return (NULL != *from) && (!to || (NULL != *to));
}

/*----------------------------------------------------------------------------*/

static bool call_id_create(const ov_sip_ua *self, char *out, size_t size) {

    char token[IMPL_TOKEN_SIZE] = {0};

    if (!ov_sip_random_token(token, sizeof(token), 24))
        return false;

    int bytes = snprintf(out, size, "%s@%s", token, self->config.domain);

    return (bytes > 0) && ((size_t)bytes < size);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REQUESTS WITHIN A DIALOG
 *
 *      ------------------------------------------------------------------------
 */

/* Compose a request within a dialog for an already-resolved peer */
static ov_sip_message *dialog_request_for_peer(ov_sip_ua *self,
                                               ov_sip_dialog *dialog,
                                               Spec *spec,
                                               const ov_sip_peer *peer) {

    ov_sip_message *msg = NULL;

    char *uri = ov_sip_dialog_request_uri(dialog);
    if (uri) {
        spec->uri = uri;
        spec->dialog = dialog;
        spec->secure = dialog->secure;
        msg = compose(self, spec, peer);
    }

    free(uri);
    return msg;
}

/*----------------------------------------------------------------------------*/

typedef enum {
    ASYNC_DIALOG_ACK = 0,
    ASYNC_DIALOG_BYE,
    ASYNC_DIALOG_REINVITE,
    ASYNC_DIALOG_REQUEST
} AsyncDialogKind;

struct AsyncDialogSend {
    ov_sip_ua *ua;
    uint64_t call_id;
    uint32_t cseq;
    AsyncDialogKind kind;
    /* Call.deferred: the next one, and the outcome of its lookup */
    AsyncDialogSend *next;
    bool ok;
    ov_sip_peer peer;
    /* ASYNC_DIALOG_ACK: the INVITE or re-INVITE the 2xx is for,
     * whose credentials are sent again (22.1). A copy: the transaction of the
     * request may be gone once the name is resolved. */
    ov_sip_message *acked;
    char *content_type;
    ov_buffer *body;
    /* ASYNC_DIALOG_REQUEST: its method, headers and id */
    const char *method;
    HeadersCopy *headers;
    uint64_t request;
};

static void async_dialog_send_free(AsyncDialogSend *ctx) {
    if (!ctx)
        return;
    free(ctx->headers);
    free(ctx->content_type);
    ov_sip_message_free(ctx->acked);
    ov_buffer_free(ctx->body);
    free(ctx);
}

static void async_dialog_send_cancel(void *userdata) {
    async_dialog_send_free(userdata);
}

static void deferred_free(Call *call) {

    while (call->deferred) {

        AsyncDialogSend *ctx = call->deferred;
        call->deferred = ctx->next;
        async_dialog_send_free(ctx);
    }
}

/* Keep a request until no ACK waits for its lookup any more */
static void deferred_add(Call *call, AsyncDialogSend *ctx, bool ok,
                         const ov_sip_peer *peer) {

    AsyncDialogSend **slot = &call->deferred;

    while (*slot)
        slot = &(*slot)->next;

    ctx->ok = ok && peer;
    if (ctx->ok)
        ctx->peer = *peer;

    ctx->next = NULL;
    *slot = ctx;
}

static void call_bye(ov_sip_ua *self, Call *call);

static bool request_send(ov_sip_ua *self, Call *call, const char *method,
                         const ov_sip_ua_headers *headers,
                         const char *content_type, ov_memory_pointer body,
                         uint64_t request, const ov_sip_peer *peer);

static void request_failed(ov_sip_ua *self, uint64_t owner, uint64_t request,
                           uint16_t code);

/*----------------------------------------------------------------------------*/

/* Send the ACK of a 2xx, and keep it for the retransmissions of the 2xx */
static bool ack_send(ov_sip_ua *self, Call *call, ov_sip_message *ack,
                     const ov_sip_peer *peer, uint32_t cseq) {

    ov_sip_peer tcp = {0};
    ov_sip_message *big = request_for_tcp(self, ack, peer, &tcp);

    if (big && !IMPL_TRANSPORT_SEND(self->transport, big, &tcp))
        big = ov_sip_message_free(big);

    ov_sip_peer udp = *peer;
    bool sent = big || IMPL_TRANSPORT_SEND(self->transport, ack, &udp);

    ov_sip_message_free(call->ack);
    ov_sip_message_free(call->ack_udp);

    call->ack = big ? big : ack;
    call->ack_peer = big ? tcp : udp;
    call->ack_udp = big ? ack : NULL;
    call->ack_udp_peer = udp;
    call->ack_cseq = cseq;

    return sent;
}

/*----------------------------------------------------------------------------*/

/* The ACK of a 2xx was looked up, and is sent */
static void ack_done(ov_sip_ua *self, Call *call, uint32_t number) {

    // (there may be another one, whose target is not known to work yet)
    if (0 == call->ack_lookups) {

        free(call->former_target);
        call->former_target = NULL;

        if (call->bye_waits) {
            call_bye(self, call);
            return;
        }
    }

    ov_sip_message *response = call->reinvite_ok;
    ov_sip_cseq cseq = {0};

    if (!response || !ov_sip_message_get_cseq(response, &cseq) ||
        (number != cseq.number))
        return;

    call->reinvite_ok = NULL;

    if (!call->silent && self->config.callbacks.reinvite_result)
        self->config.callbacks.reinvite_result(
            self->config.callbacks.userdata, call->id,
            (uint16_t)response->status.code, response);

    // (call may be gone)
    ov_sip_message_free(response);
}

/*----------------------------------------------------------------------------*/

/* The 2xx cannot be acknowledged: the other side sends it again until it gives
 * up. The call was told as established, it is ended here.
 *
 * peer     the one the ACK could not be sent to, NULL if there is none: one
 *          whose ACK failed for a passing reason (no buffer, a queue full) gets
 *          the BYE. Else the BYE goes to the target talked to until now. */
static void ack_lookup_failed(ov_sip_ua *self, Call *call,
                              const ov_sip_peer *peer) {

    uint64_t id = call->id;
    bool silent = call->silent;
    bool sent = false;

    call->silent = true;

    if (peer) {

        ov_sip_peer to = *peer;
        Spec spec = {.method = OV_SIP_METHOD_BYE};
        ov_sip_message *bye =
            dialog_request_for_peer(self, call->dialog, &spec, &to);

        sent = bye &&
               (0 != transact(self, &bye, &to, PENDING_BYE, id, 0, NULL));
        ov_sip_message_free(bye);
    }

    if (sent) {

        ok_stop(call);
        open_invite_end(self, call);
        call->state = CALL_TERMINATING;
        call->bye_pending = false;
        call->bye_waits = false;

    } else if (call->former_target || call->bye_waits) {

        if (call->former_target) {
            free(call->dialog->remote_target);
            call->dialog->remote_target = call->former_target;
            call->former_target = NULL;
        }

        call_bye(self, call);

    } else {

        call_free(self, call);
    }

    if (!silent && self->config.callbacks.terminated)
        self->config.callbacks.terminated(self->config.callbacks.userdata, id,
                                          IMPL_CODE_UNREACHABLE);
}

/*----------------------------------------------------------------------------*/

/* The lookup of a request of a dialog is done. ctx is freed. */
static void dialog_send(ov_sip_ua *self, AsyncDialogSend *ctx, bool ok,
                        const ov_sip_peer *peer) {

    Call *call = call_find(self, ctx->call_id);

    if (call && (ASYNC_DIALOG_REINVITE == ctx->kind))
        call->reinvite_lookup = false;

    if (call && (ASYNC_DIALOG_ACK == ctx->kind) && (0 < call->ack_lookups))
        call->ack_lookups--;

    if (call && call->dialog) {

        /* The request is sent below: false if it cannot be */
        bool sent = false;

        ov_sip_peer p = {0};
        if (ok && peer)
            p = *peer;

        if (!ok || !peer) {

            /* nothing to send to */

        } else if (ASYNC_DIALOG_ACK == ctx->kind) {

            Spec spec = {.method = OV_SIP_METHOD_ACK,
                         .cseq = ctx->cseq,
                         .credentials = ctx->acked};
            ov_sip_message *ack =
                dialog_request_for_peer(self, call->dialog, &spec, &p);
            if (ack)
                sent = ack_send(self, call, ack, &p, ctx->cseq);

            if (sent)
                ack_done(self, call, ctx->cseq);

        } else if (ASYNC_DIALOG_BYE == ctx->kind) {

            Spec spec = {.method = OV_SIP_METHOD_BYE};
            ov_sip_message *bye =
                dialog_request_for_peer(self, call->dialog, &spec, &p);
            sent = bye && (0 != transact(self, &bye, &p, PENDING_BYE, call->id,
                                         0, NULL));
            ov_sip_message_free(bye);

        } else if (ASYNC_DIALOG_REQUEST == ctx->kind) {

            sent = !call->silent && (CALL_ESTABLISHED == call->state) &&
                   request_send(self, call, ctx->method,
                                ctx->headers ? &ctx->headers->view : NULL,
                                ctx->content_type,
                                ctx->body ? (ov_memory_pointer){
                                                .start = ctx->body->start,
                                                .length = ctx->body->length}
                                          : (ov_memory_pointer){0},
                                ctx->request, &p);

        } else if ((ASYNC_DIALOG_REINVITE == ctx->kind) && !call->silent &&
                   (CALL_ESTABLISHED == call->state)) {

            Spec spec = {
                .method = OV_SIP_METHOD_INVITE,
                .contact = true,
                .allow = true,
                .content_type = ctx->content_type,
                .body = ctx->body
                            ? (ov_memory_pointer){.start = ctx->body->start,
                                                  .length = ctx->body->length}
                            : (ov_memory_pointer){0},
            };
            ov_sip_message *msg =
                dialog_request_for_peer(self, call->dialog, &spec, &p);
            if (msg) {
                call->reinvite_out = transact(self, &msg, &p, PENDING_REINVITE,
                                              call->id, 0, NULL);
                sent = (0 != call->reinvite_out);
                ov_sip_message_free(msg);
            }
        }

        if (!sent) {

            switch (ctx->kind) {

            case ASYNC_DIALOG_ACK:

                ack_lookup_failed(self, call, (ok && peer) ? peer : NULL);
                break;

            case ASYNC_DIALOG_BYE:

                // ended by this side, nobody waits for it
                call_free(self, call);
                break;

            case ASYNC_DIALOG_REINVITE:

                /* As for a re-INVITE whose transaction failed (see
                 * PENDING_REINVITE of tu_error_inner): the dialog is
                 * ended. The application waited for the outcome, which
                 * is never told otherwise. */

                if (!call->silent && (CALL_ESTABLISHED == call->state)) {

                    uint64_t id = call->id;

                    call->silent = true;
                    call_bye(self, call);

                    if (self->config.callbacks.terminated)
                        self->config.callbacks.terminated(
                            self->config.callbacks.userdata, id,
                            IMPL_CODE_UNREACHABLE);
                }
                break;

            case ASYNC_DIALOG_REQUEST:

                // the application waits for its outcome
                if (!call->silent)
                    request_failed(self, call->id, ctx->request,
                                   IMPL_CODE_UNREACHABLE);
                break;
            }
        }
    }

    async_dialog_send_free(ctx);
}

/*----------------------------------------------------------------------------*/

static void async_dialog_send_done(void *userdata, bool ok,
                                   const ov_sip_peer *peer) {

    AsyncDialogSend *ctx = userdata;
    if (!ctx)
        return;

    ov_sip_ua *self = ctx->ua;
    if (!ov_sip_ua_cast(self) || self->freed) {
        async_dialog_send_free(ctx);
        return;
    }

    ua_enter(self);

    const uint64_t id = ctx->call_id;
    Call *call = call_find(self, id);

    /* The ACK is sent first, whichever lookup is done first */

    if (call && (0 != call->ack_lookups) &&
        ((ASYNC_DIALOG_REINVITE == ctx->kind) ||
         (ASYNC_DIALOG_REQUEST == ctx->kind))) {

        deferred_add(call, ctx, ok, peer);
        ua_leave(self);
        return;
    }

    dialog_send(self, ctx, ok, peer);

    /* (each one may end the call, or start another lookup) */

    while (!self->freed && (call = call_find(self, id)) &&
           (0 == call->ack_lookups) && call->deferred) {

        ctx = call->deferred;
        call->deferred = ctx->next;

        ov_sip_peer to = ctx->peer;
        dialog_send(self, ctx, ctx->ok, &to);
    }

    ua_leave(self);
}

/*----------------------------------------------------------------------------*/

/* ACK for a 2xx: a request of its own, sent without transaction
 * (13.2.2.4). It is kept for the retransmissions of the 2xx.
 *
 * call         NULL for a dialog which is no call
 * request      the INVITE the 2xx is for */
static bool send_ack(ov_sip_ua *self, Call *call, ov_sip_dialog *dialog,
                     const ov_sip_message *request) {

    ov_sip_cseq cseq = {0};
    ov_sip_peer peer = {0};

    if (!ov_sip_message_get_cseq(request, &cseq))
        return false;

    char *hop = ov_sip_dialog_next_hop(dialog);
    if (!hop)
        return false;

    ov_sip_uri parsed_hop = {0};
    if (!ov_sip_uri_parse_string(hop, &parsed_hop) || !parsed_hop.sip) {
        free(hop);
        return false;
    }

    /* Fast-path numeric peer addresses without DNS; offload peer-supplied
     * Contact/Record-Route hostnames asynchronously so untrusted peers cannot
     * block the event-loop thread on DNS resolution. */
    if (!ov_sip_transport_resolve_numeric(self->transport, &parsed_hop,
                                          &peer)) {
        if (!call) {
            free(hop);
            return false;
        }
        AsyncDialogSend *ctx = calloc(1, sizeof(AsyncDialogSend));
        if (!ctx) {
            free(hop);
            return false;
        }
        ctx->ua = self;
        ctx->call_id = call->id;
        ctx->cseq = cseq.number;
        ctx->kind = ASYNC_DIALOG_ACK;
        ctx->acked = ov_sip_message_copy(request);
        bool queued = ctx->acked &&
                      IMPL_RESOLVE_ASYNC_PEER(self->transport, &parsed_hop, ctx,
                                              async_dialog_send_done,
                                              async_dialog_send_cancel);
        free(hop);
        if (!queued)
            async_dialog_send_free(ctx);
        else
            call->ack_lookups++;
        return queued;
    }

    free(hop);

    Spec spec = {.method = OV_SIP_METHOD_ACK,
                 .cseq = cseq.number,
                 .credentials = request};

    ov_sip_message *ack = dialog_request_for_peer(self, dialog, &spec, &peer);

    if (!ack)
        return false;

    if (call)
        return ack_send(self, call, ack, &peer, cseq.number);

    // (over UDP whatever its size is: sent once, nobody would send it again)
    bool sent = IMPL_TRANSPORT_SEND(self->transport, ack, &peer);
    ov_sip_message_free(ack);
    return sent;
}

/*----------------------------------------------------------------------------*/

/* BYE within a dialog.
 *
 * owner        id of the call which waits for the answer, 0 for none */
static bool send_bye(ov_sip_ua *self, ov_sip_dialog *dialog, uint64_t owner) {

    ov_sip_peer peer = {0};

    char *hop = ov_sip_dialog_next_hop(dialog);
    if (!hop)
        return false;

    ov_sip_uri parsed_hop = {0};
    if (!ov_sip_uri_parse_string(hop, &parsed_hop) || !parsed_hop.sip) {
        free(hop);
        return false;
    }

    if (!ov_sip_transport_resolve_numeric(self->transport, &parsed_hop,
                                          &peer)) {
        if (0 == owner) {
            free(hop);
            return false;
        }
        AsyncDialogSend *ctx = calloc(1, sizeof(AsyncDialogSend));
        if (!ctx) {
            free(hop);
            return false;
        }
        ctx->ua = self;
        ctx->call_id = owner;
        ctx->kind = ASYNC_DIALOG_BYE;
        bool queued = IMPL_RESOLVE_ASYNC_PEER(
            self->transport, &parsed_hop, ctx, async_dialog_send_done,
            async_dialog_send_cancel);
        free(hop);
        if (!queued)
            async_dialog_send_free(ctx);
        return queued;
    }

    free(hop);

    Spec spec = {.method = OV_SIP_METHOD_BYE};

    ov_sip_message *bye = dialog_request_for_peer(self, dialog, &spec, &peer);

    if (!bye)
        return false;

    uint64_t id = transact(self, &bye, &peer, PENDING_BYE, owner, 0, NULL);

    ov_sip_message_free(bye);

    return (0 != id);
}

/*----------------------------------------------------------------------------*/

/* End an established call of this side with BYE: the call is gone with
 * the answer for the BYE, or now if no BYE can be sent. While the ACK of a 2xx
 * waits for its lookup the BYE waits as well. */
static void call_bye(ov_sip_ua *self, Call *call) {

    ok_stop(call);
    open_invite_end(self, call);

    call->state = CALL_TERMINATING;
    call->bye_pending = false;
    call->bye_waits = (0 != call->ack_lookups);

    if (call->bye_waits)
        return;

    if (!call->dialog || !send_bye(self, call->dialog, call->id))
        call_free(self, call);
}

/*----------------------------------------------------------------------------*/

/* The dialog of a 2xx without a Contact which can be used (none, no URI,
 * not a SIP one). There MUST be one (12.1.1), but the 2xx is to be
 * acknowledged nevertheless (13.2.2.4): the other side sends it again
 * until then and keeps the call. The remote target is unknown, so the
 * Request-URI of the INVITE stands in for it, that is where the INVITE
 * went. The route set is the one of the 2xx.
 *
 * Such a dialog is good for the ACK and the BYE only. */
static ov_sip_dialog *dialog_without_contact(ov_sip_ua *self,
                                             const ov_sip_message *request,
                                             const ov_sip_message *response) {

    if (!request || !response || !request->request.uri.start)
        return NULL;

    /* The 2xx once more, with the Contact it should have had */

    ov_sip_message *copy = ov_sip_create_status(
        self->config.transport.message, OV_SIP_VERSION, 200, "OK");

    if (!copy)
        return NULL;

    if (!copy_headers(copy, response, OV_SIP_VIA) ||
        !copy_headers(copy, response, OV_SIP_FROM) ||
        !copy_headers(copy, response, OV_SIP_TO) ||
        !copy_headers(copy, response, OV_SIP_CALL_ID) ||
        !copy_headers(copy, response, OV_SIP_CSEQ) ||
        !copy_headers(copy, response, OV_SIP_RECORD_ROUTE) ||
        !ov_sip_message_add_header_format(
            copy, OV_SIP_CONTACT, "<%.*s>", (int)request->request.uri.length,
            (const char *)request->request.uri.start)) {

        ov_sip_message_free(copy);
        return NULL;
    }

    copy = ov_sip_message_finish(copy, NULL, (ov_memory_pointer){0});

    ov_sip_dialog *dialog = ov_sip_dialog_create_uac(request, copy);

    ov_sip_message_free(copy);
    return dialog;
}

/*----------------------------------------------------------------------------*/

static void unwanted_free(Unwanted *unwanted) {

    if (!unwanted)
        return;

    if (unwanted->ua) {

        for (Unwanted **slot = &unwanted->ua->unwanted; *slot;
             slot = &(*slot)->next) {

            if (*slot == unwanted) {
                *slot = unwanted->next;
                break;
            }
        }
    }

    ov_sip_dialog_free(unwanted->dialog);
    ov_sip_message_free(unwanted->invite);
    free(unwanted);
}

/*----------------------------------------------------------------------------*/

static void unwanted_cancel(void *userdata) { unwanted_free(userdata); }

/*----------------------------------------------------------------------------*/

/* The BYE of the dialog is on its way: no second one for a repeated 2xx */
static void ended_bye_sent(ov_sip_ua *self, uint64_t dialog) {

    for (size_t i = 0; i < IMPL_ENDED_MAX; i++)
        if (dialog == self->ended[i].dialog)
            self->ended[i].bye_sent = true;
}

/*----------------------------------------------------------------------------*/

static void unwanted_done(void *userdata, bool ok, const ov_sip_peer *peer) {

    Unwanted *unwanted = userdata;
    ov_sip_ua *self = unwanted->ua;

    if (!self || self->freed || !ok || !peer) {
        unwanted_free(unwanted);
        return;
    }

    ua_enter(self);

    ov_sip_peer to = *peer;
    ov_sip_cseq cseq = {0};

    if (ov_sip_message_get_cseq(unwanted->invite, &cseq)) {

        Spec spec = {.method = OV_SIP_METHOD_ACK,
                     .cseq = cseq.number,
                     .credentials = unwanted->invite};

        ov_sip_message *ack =
            dialog_request_for_peer(self, unwanted->dialog, &spec, &to);

        if (ack)
            IMPL_TRANSPORT_SEND(self->transport, ack, &to);

        ov_sip_message_free(ack);
    }

    to = *peer;

    Spec spec = {.method = OV_SIP_METHOD_BYE};

    ov_sip_message *bye =
        unwanted->ack_only
            ? NULL
            : dialog_request_for_peer(self, unwanted->dialog, &spec, &to);

    if (bye && (0 != transact(self, &bye, &to, PENDING_BYE, 0, 0, NULL)))
        ended_bye_sent(self, unwanted->ended);

    ov_sip_message_free(bye);

    unwanted_free(unwanted);
    ua_leave(self);
}

/*----------------------------------------------------------------------------*/

static uint64_t hash_more(uint64_t hash, ov_memory_pointer text) {

    // FNV-1a. Who finds a collision only spares himself a BYE
    for (size_t i = 0; text.start && (i < text.length); i++) {
        hash ^= text.start[i];
        hash *= UINT64_C(1099511628211);
    }

    return hash;
}

/*----------------------------------------------------------------------------*/

typedef enum { ENDED_NEW, ENDED_BEFORE, ENDED_TOO_MANY } EndedState;

/* Whether the dialog of an unwanted 2xx was ended already, it is counted if
 * not. One whose BYE could not be sent is new again, but counted once.
 *
 * id   set to Ended.dialog */
static EndedState ended_state(ov_sip_ua *self, const ov_sip_message *response,
                              uint64_t *id) {

    ov_memory_pointer call_id = {0};
    ov_sip_address to = {0};

    if (!ov_sip_message_get_call_id(response, &call_id) ||
        !ov_sip_message_get_to(response, &to))
        return ENDED_TOO_MANY;

    const uint64_t call = hash_more(UINT64_C(14695981039346656037), call_id);
    uint64_t dialog = call;

    const ov_sip_param *tag = ov_sip_params_get(&to.params, "tag");
    if (tag)
        dialog = hash_more(dialog, tag->value);

    *id = dialog;

    const uint64_t now = now_usec();
    Ended *oldest = &self->ended[0];
    size_t of_call = 0;

    for (size_t i = 0; i < IMPL_ENDED_MAX; i++) {

        Ended *e = &self->ended[i];

        if (e->until_usec < oldest->until_usec)
            oldest = e;

        if (e->until_usec <= now)
            continue;

        if (dialog == e->dialog) {

            if (e->acks >= IMPL_ENDED_ACKS_MAX)
                return ENDED_TOO_MANY;

            e->acks++;
            return e->bye_sent ? ENDED_BEFORE : ENDED_NEW;
        }

        if (call == e->call)
            of_call++;
    }

    if (of_call >= IMPL_UNWANTED_MAX)
        return ENDED_TOO_MANY;

    *oldest = (Ended){
        .call = call, .dialog = dialog, .until_usec = now + IMPL_ENDED_USEC,
        .acks = 1};

    return ENDED_NEW;
}

/*----------------------------------------------------------------------------*/

/* A 2xx for an INVITE nobody wants (any more): its dialog is to be
 * acknowledged and ended (13.2.2.4, 9.1) */
static void ack_and_bye(ov_sip_ua *self, const ov_sip_message *request,
                        const ov_sip_message *response) {

    /* The 2xx again, while the next hop of its dialog is looked up */

    size_t lookups = 0;

    for (Unwanted *u = self->unwanted; u; u = u->next) {

        if (ov_sip_dialog_matches(u->dialog, response))
            return;

        lookups++;
    }

    /* Too many: the other side ends its dialog without an ACK itself
     * (13.3.1.4) */

    if (lookups >= IMPL_UNWANTED_MAX)
        return;

    uint64_t ended_id = 0;
    const EndedState ended = ended_state(self, response, &ended_id);

    if (ENDED_TOO_MANY == ended)
        return;

    char *hop = NULL;
    Unwanted *unwanted = NULL;

    ov_sip_uri uri = {0};
    ov_sip_peer peer = {0};

    ov_sip_dialog *dialog = ov_sip_dialog_create_uac(request, response);

    if (!dialog)
        dialog = dialog_without_contact(self, request, response);

    if (!dialog)
        goto done;

    hop = ov_sip_dialog_next_hop(dialog);

    if (!hop || !ov_sip_uri_parse_string(hop, &uri) || !uri.sip)
        goto done;

    if (ov_sip_transport_resolve_numeric(self->transport, &uri, &peer)) {

        // sent again: the ACK was lost
        send_ack(self, NULL, dialog, request);

        if ((ENDED_NEW == ended) && send_bye(self, dialog, 0))
            ended_bye_sent(self, ended_id);

        goto done;
    }

    unwanted = calloc(1, sizeof(Unwanted));
    if (!unwanted)
        goto done;

    unwanted->ack_only = (ENDED_BEFORE == ended);
    unwanted->ended = ended_id;
    unwanted->dialog = dialog;
    unwanted->invite = ov_sip_message_copy(request);
    dialog = NULL;

    if (!unwanted->invite ||
        !IMPL_RESOLVE_ASYNC_PEER(self->transport, &uri, unwanted, unwanted_done,
                                 unwanted_cancel))
        goto done;

    unwanted->ua = self;
    unwanted->next = self->unwanted;
    self->unwanted = unwanted;
    unwanted = NULL;

done:
    free(hop);
    unwanted_free(unwanted);
    ov_sip_dialog_free(dialog);
}

/*----------------------------------------------------------------------------*/

/* CANCEL for the INVITE of a call (9.1): the Request-URI, Call-ID, To,
 * From, the number of CSeq, the topmost Via and the Route of the INVITE */
static bool send_cancel(ov_sip_ua *self, Call *call) {

    ov_sip_message *cancel = NULL;
    char *uri = NULL;
    bool result = false;

    const ov_sip_message *invite = call->invite;

    ov_sip_cseq cseq = {0};
    ov_sip_value_iterator iter = {0};
    ov_memory_pointer via = {0};
    ov_sip_peer peer = call->peer;

    if (call->cancel_sent)
        return true;

    if (!invite || !ov_sip_message_get_cseq(invite, &cseq) ||
        !ov_sip_message_value_next(invite, OV_SIP_VIA, &iter, &via))
        goto done;

    /* The connection the INVITE was sent over */

    ov_sip_transactions_get_peer(self->transactions, call->invite_txn, &peer);

    uri = ov_sip_pointer_dup(invite->request.uri);
    if (!uri)
        goto done;

    cancel = ov_sip_create_request(self->config.transport.message,
                                   OV_SIP_VERSION, OV_SIP_METHOD_CANCEL, uri);

    if (!cancel || !ov_sip_message_add_ptr_header(cancel, OV_SIP_VIA, &via) ||
        !ov_sip_message_add_header(cancel, OV_SIP_MAX_FORWARDS, "70") ||
        !copy_headers(cancel, invite, OV_SIP_ROUTE) ||
        !copy_headers(cancel, invite, OV_SIP_FROM) ||
        !copy_headers(cancel, invite, OV_SIP_TO) ||
        !copy_headers(cancel, invite, OV_SIP_CALL_ID) ||
        !ov_sip_message_add_header_format(cancel, OV_SIP_CSEQ, "%u %s",
                                          cseq.number, OV_SIP_METHOD_CANCEL)) {
        cancel = ov_sip_message_free(cancel);
        goto done;
    }

    cancel = ov_sip_message_finish(cancel, NULL, (ov_memory_pointer){0});
    if (!cancel)
        goto done;

    /* The transport of the INVITE, whatever the size is: with another one it is
     * a CANCEL with another Via, i.e. of another transaction */

    result = (0 != transact_over(self, &cancel, &peer, PENDING_CANCEL, call->id,
                                 0, NULL, true));

    if (result) {

        call->cancel_sent = true;

        /* The peer may answer the CANCEL, but not the INVITE: the call was
         * kept for 180 s, and for ever with a provisional response from time
         * to time */
        ov_sip_transactions_cancelled(self->transactions, call->invite_txn);
    }

done:
    free(uri);
    ov_sip_message_free(cancel);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      AUTHENTICATION
 *
 *      ------------------------------------------------------------------------
 */

static int algorithm_rank(ov_sip_auth_algorithm algorithm) {

    switch (algorithm) {

    case OV_SIP_AUTH_SHA512_256:
    case OV_SIP_AUTH_SHA512_256_SESS:
        return 3;

    case OV_SIP_AUTH_SHA256:
    case OV_SIP_AUTH_SHA256_SESS:
        return 2;

    case OV_SIP_AUTH_MD5:
    case OV_SIP_AUTH_MD5_SESS:
        return 1;

    default:
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

/* The request again, for peer, with its next number, and with credentials (if
 * there are new ones). Of another transport: with the Contact of it. */
static ov_sip_message *compose_retry(const ov_sip_ua *self,
                                     const ov_sip_message *request,
                                     const char *method, const char *uri,
                                     const ov_sip_peer *peer, uint32_t number,
                                     const char *credentials_name,
                                     const char *credentials,
                                     bool other_transport) {

    char *content_type = NULL;

    ov_sip_message *msg = request_create(self, method, uri, peer);
    if (!msg)
        return NULL;

    for (size_t i = 0; i < request->config.header.capacity; i++) {

        const ov_sip_header *h = &request->header[i];

        if (!h->name.start)
            continue;

        if (ov_sip_header_is(h, OV_SIP_VIA) ||
            ov_sip_header_is(h, OV_SIP_MAX_FORWARDS) ||
            ov_sip_header_is(h, OV_SIP_CSEQ) ||
            (credentials && ov_sip_header_is(h, credentials_name)) ||
            ov_sip_header_is(h, "Content-Length"))
            continue;

        // (TCP is used instead of UDP only, nothing of it is secure)
        if (other_transport && ov_sip_header_is(h, OV_SIP_CONTACT)) {

            if (!add_contact(self, msg, peer->transport, false))
                goto error;

            continue;
        }

        if (ov_sip_header_is(h, "Content-Type")) {

            free(content_type);
            content_type = ov_sip_pointer_dup(h->value);
            continue;
        }

        if (!ov_sip_message_add_header_copy(msg, h))
            goto error;
    }

    if (!ov_sip_message_add_header_format(msg, OV_SIP_CSEQ, "%u %s", number,
                                          method) ||
        (credentials &&
         !ov_sip_message_add_header(msg, credentials_name, credentials)))
        goto error;

    ov_memory_pointer body = request->body;

    if (0 == body.length)
        body = (ov_memory_pointer){0};

    msg = ov_sip_message_finish(msg, body.start ? content_type : NULL, body);

    free(content_type);
    return msg;

error:
    free(content_type);
    return ov_sip_message_free(msg);
}

/*----------------------------------------------------------------------------*/

/* Send the request of a pending one again: with the next number of whoever owns
 * it, with credentials (if given), to peer.
 *
 * udp_again: it was sent over TCP, as it is too big for UDP, in vain.
 *
 * @return true if sent: pending is gone then, the request is another one */
static bool request_again(ov_sip_ua *self, uint64_t pending,
                          const ov_sip_message *request,
                          const ov_sip_peer *to, unsigned attempts,
                          const char *credentials_name,
                          const char *credentials, bool udp_again) {

    bool result = false;
    ov_sip_message *msg = NULL;
    ov_sip_peer peer = *to;

    Pending *p = pending_find(self, pending);
    if (!p)
        return false;

    PendingKind kind = p->kind;
    uint64_t owner = p->owner;
    uint64_t app_request = p->request;

    char *method = ov_sip_pointer_dup(request->request.method);
    char *uri = ov_sip_pointer_dup(request->request.uri);

    if (!method || !uri)
        goto done;

    /* The next sequence number of whoever owns the request */

    ov_sip_cseq cseq = {0};

    if (!ov_sip_message_get_cseq(request, &cseq))
        goto done;

    uint32_t number = cseq.number + 1;

    Call *call = call_find(self, owner);
    Registration *reg = registration_find(self, owner);

    switch (kind) {

    case PENDING_REGISTER:

        if (!reg)
            goto done;

        reg->cseq++;
        number = reg->cseq;
        break;

    case PENDING_INVITE:

        if (!call || call->cancel)
            goto done;

        call->cseq++;
        number = call->cseq;
        break;

    case PENDING_REINVITE:
    case PENDING_REQUEST:

        /* Of a call which is ended, its BYE is (or was) sent: nothing of it is
         * sent any more, an INVITE after the BYE least of all (15) */
        if (!call || call->silent || (CALL_TERMINATING == call->state))
            goto done;

        // fall through

    case PENDING_BYE:

        if (call && call->dialog) {

            /* less than 2**31 (8.1.1.5), as in ov_sip_dialog.c: the response
             * is the final one then */
            if (call->dialog->local_cseq >= 0x7fffffff)
                goto done;

            call->dialog->local_cseq++;
            number = call->dialog->local_cseq;
        }

        break;

    case PENDING_OPTIONS:
        break;

    default:
        goto done;
    }

    msg = compose_retry(self, request, method, uri, &peer, number,
                        credentials_name, credentials, udp_again);

    if (!msg)
        goto done;

    uint64_t txn = 0;
    uint64_t next = transact_over(self, &msg, &peer, kind, owner, attempts,
                                  &txn, udp_again);

    if (0 == next)
        goto done;

    /* p is gone from here: the request is another one */

    pending_remove(self, pending);

    if (call && (PENDING_INVITE == kind)) {

        call->invite = ov_sip_message_free(call->invite);
        call->invite = msg;
        msg = NULL;
        call->state = CALL_CALLING;
        call->cancel_sent = false;
        call->peer = peer;
        call->invite_txn = txn;
    }

    if (call && (PENDING_REINVITE == kind))
        call->reinvite_out = next;

    Pending *again = pending_find(self, next);
    if (again)
        again->request = app_request;

    result = true;

done:
    free(method);
    free(uri);
    ov_sip_message_free(msg);
    return result;
}

/*----------------------------------------------------------------------------*/

/* Whether the request has an answer for the same realm and algorithm */
static bool has_credentials(const ov_sip_message *request, const char *name,
                            const ov_sip_auth_challenge *challenge) {

    size_t index = 0;
    const ov_sip_header *header = NULL;

    while ((header = ov_sip_message_header_next(request, name, &index))) {

        ov_sip_auth_credentials given = {0};

        if (ov_sip_auth_credentials_parse(header->value, &given) &&
            (given.algorithm == challenge->algorithm) &&
            (given.realm.length == challenge->realm.length) &&
            (0 == memcmp(given.realm.start, challenge->realm.start,
                         given.realm.length)))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Answer the challenge of a 401 / 407: the request of the transaction
 * again, with credentials, a new branch and the next CSeq (22.2, 22.3).
 * Of several challenges the one with the strongest algorithm is
 * answered (RFC 8760).
 *
 * @return false if there is nothing to answer with: the response is the
 * final one then */
static bool retry_with_auth(ov_sip_ua *self, uint64_t pending,
                            uint64_t transaction,
                            const ov_sip_message *response) {

    bool result = false;

    char *method = NULL;
    char *uri = NULL;
    char *credentials = NULL;

    Pending *p = pending_find(self, pending);

    const ov_sip_message *request =
        ov_sip_transactions_get_request(self->transactions, transaction);

    ov_sip_peer peer = {0};

    if (!p || !request || (p->auth_attempts >= IMPL_AUTH_ATTEMPTS_MAX) ||
        (0 == self->config.auth.user[0]))
        goto done;

    if (!ov_sip_transactions_get_peer(self->transactions, transaction, &peer))
        goto done;

    /* The realm is chosen by whoever asks: a host which is called could
     * have the credentials hashed for a nonce of its own. Only the hosts
     * this side logs in at get them. */

    if (!challenger_ok(self, request, &peer)) {

        ov_log_warning("SIP: %u of %s not answered, it is no host to log in "
                       "at (see auth.challengers)",
                       (unsigned)response->status.code, peer.host);
        goto done;
    }

    unsigned attempts = p->auth_attempts + 1;

    bool proxy = (407 == response->status.code);

    const char *challenge_name =
        proxy ? OV_SIP_PROXY_AUTHENTICATE : OV_SIP_WWW_AUTHENTICATE;
    const char *credentials_name =
        proxy ? OV_SIP_PROXY_AUTHORIZATION : OV_SIP_AUTHORIZATION;

    ov_sip_auth_challenge challenge = {0};
    int rank = 0;

    size_t index = 0;
    const ov_sip_header *header = NULL;

    while ((header =
                ov_sip_message_header_next(response, challenge_name, &index))) {

        ov_sip_auth_challenge candidate = {0};

        if (!ov_sip_auth_challenge_parse(header->value, &candidate))
            continue;

        /* Enforce configured realm if specified */
        if (self->config.auth.realm[0] &&
            ((candidate.realm.length != strlen(self->config.auth.realm)) ||
             (0 != memcmp(candidate.realm.start, self->config.auth.realm,
                          candidate.realm.length))))
            continue;

        /* Refuse legacy MD5/MD5-sess downgrade unless explicitly permitted */
        if (((OV_SIP_AUTH_MD5 == candidate.algorithm) ||
             (OV_SIP_AUTH_MD5_SESS == candidate.algorithm)) &&
            !self->config.auth.allow_md5)
            continue;

        if (algorithm_rank(candidate.algorithm) > rank) {
            rank = algorithm_rank(candidate.algorithm);
            challenge = candidate;
        }
    }

    if (0 == rank)
        goto done;

    /* The same question again, for the answer just given: the password is
     * wrong. Sent once more it counted twice for an account which is locked
     * after some of them (22.2). */

    if ((0 < p->auth_attempts) && !challenge.stale &&
        has_credentials(request, credentials_name, &challenge))
        goto done;

    method = ov_sip_pointer_dup(request->request.method);
    uri = ov_sip_pointer_dup(request->request.uri);

    if (!method || !uri)
        goto done;

    credentials = ov_sip_auth_credentials_create(
        &challenge, self->config.auth.user, self->config.auth.password, method,
        uri, request->body, 1);

    if (!credentials)
        goto done;

    result = request_again(self, pending, request, &peer, attempts,
                           credentials_name, credentials, false);

done:
    free(method);
    free(uri);
    free(credentials);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REGISTER
 *
 *      ------------------------------------------------------------------------
 */

static bool registration_timer(uint32_t id, void *data);

/*----------------------------------------------------------------------------*/

/* Set the timer for reg->due_usec */
static void registration_arm(ov_sip_ua *self, Registration *reg) {

    const uint64_t now = now_usec();

    reg->timer = ov_sip_timer_set(
        &self->timer, (reg->due_usec > now) ? reg->due_usec - now : 1, reg,
        registration_timer);

    if (OV_TIMER_INVALID == reg->timer)
        self->timer_missing = true;
}

/*----------------------------------------------------------------------------*/

static void registration_schedule(ov_sip_ua *self, Registration *reg,
                                  uint64_t seconds) {

    if (OV_TIMER_INVALID != reg->timer)
        ov_event_loop_timer_unset(self->config.loop, reg->timer, NULL);

    if (0 == seconds)
        seconds = 1;

    reg->due_usec = now_usec() + seconds * 1000 * 1000;
    registration_arm(self, reg);

    if (OV_TIMER_INVALID == reg->timer)
        ov_log_error("SIP: no timer, registration at %s is refreshed with the "
                     "next event of the user agent",
                     reg->registrar);
}

/*----------------------------------------------------------------------------*/

static bool send_register_for_peer(ov_sip_ua *self, Registration *reg,
                                   uint32_t expires, bool secure,
                                   ov_sip_peer *peer) {

    bool result = false;
    char *from = NULL;
    char *to = NULL;
    ov_sip_message *msg = NULL;

    if (!identity(self, secure, reg->tag, NULL, NULL, &from, &to))
        goto done;

    reg->cseq++;

    Spec spec = {.method = OV_SIP_METHOD_REGISTER,
                 .uri = reg->registrar,
                 .from = from,
                 .to = to,
                 .call_id = reg->call_id,
                 .cseq = reg->cseq,
                 .contact = true,
                 .secure = secure,
                 .has_expires = true,
                 .expires = expires};

    msg = compose(self, &spec, peer);
    if (!msg)
        goto done;

    result =
        (0 != transact(self, &msg, peer, PENDING_REGISTER, reg->id, 0, NULL));

done:
    free(from);
    free(to);
    ov_sip_message_free(msg);
    return result;
}

typedef struct {
    ov_sip_ua *ua;
    uint64_t reg_id;
    uint32_t expires;
    bool secure;
} AsyncRegisterReq;

static void registration_failed(ov_sip_ua *self, Registration *reg,
                                uint16_t code);

static void async_register_cancel(void *userdata) { free(userdata); }

static void async_register_done(void *userdata, bool ok,
                                const ov_sip_peer *peer) {

    AsyncRegisterReq *req = userdata;
    if (!req)
        return;

    ov_sip_ua *self = req->ua;
    if (!ov_sip_ua_cast(self) || self->freed) {
        free(req);
        return;
    }

    ua_enter(self);

    Registration *reg = registration_find(self, req->reg_id);
    if (reg) {
        ov_sip_peer p = {0};

        if (reg->removing) {

            /* (to be removed since the lookup was started, too) */

            reg->removal = true;
            req->expires = 0;
        }

        if (ok && peer) {
            p = *peer;
            if (!send_register_for_peer(self, reg, req->expires, req->secure,
                                        &p))
                registration_failed(self, reg, IMPL_CODE_UNREACHABLE);
        } else {
            registration_failed(self, reg, IMPL_CODE_UNREACHABLE);
        }
    }

    free(req);
    ua_leave(self);
}

static bool send_register(ov_sip_ua *self, Registration *reg,
                          uint32_t expires) {

    bool secure = false;
    bool is_numeric = false;
    ov_sip_uri parsed = {0};
    ov_sip_peer peer = {0};

    if (!parse_uri_numeric(self, reg->registrar, &parsed, &peer, &secure,
                           &is_numeric))
        return false;

    if (is_numeric) {
        reg->busy = send_register_for_peer(self, reg, expires, secure, &peer);
        return reg->busy;
    }

    AsyncRegisterReq *req = calloc(1, sizeof(AsyncRegisterReq));
    if (!req)
        return false;

    req->ua = self;
    req->reg_id = reg->id;
    req->expires = expires;
    req->secure = secure;

    if (!IMPL_RESOLVE_ASYNC(self->transport, &parsed, req,
                            async_register_done, async_register_cancel)) {
        free(req);
        return false;
    }

    reg->busy = true;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The registration failed: it is gone if it was to be removed, tried
 * again later otherwise */
static void registration_failed(ov_sip_ua *self, Registration *reg,
                                uint16_t code) {

    uint64_t id = reg->id;

    reg->busy = false;
    reg->bound_until_usec = 0;

    if (reg->removing) {
        registration_free(self, reg);
    } else {
        registration_schedule(self, reg, self->config.register_retry_sec);
    }

    if (self->config.callbacks.registration)
        self->config.callbacks.registration(self->config.callbacks.userdata,
                                            id, code, 0);
}

/*----------------------------------------------------------------------------*/

/* The REGISTER under way got its outcome.
 *
 * @return true if the binding was to be removed meanwhile: the removal is
 * sent now, and the outcome of the REGISTER before it is none for the
 * application */
static bool registration_remove(ov_sip_ua *self, Registration *reg) {

    reg->busy = false;

    if (!reg->removing || reg->removal)
        return false;

    reg->removal = true;

    if (!send_register(self, reg, 0))
        registration_failed(self, reg, IMPL_CODE_UNREACHABLE);

    return true;
}

/*----------------------------------------------------------------------------*/

/* It is time to refresh the binding, or to try it again */
static void registration_refresh(ov_sip_ua *self, Registration *reg) {

    const uint64_t id = reg->id;

    reg->due_usec = 0;

    if ((0 != reg->bound_until_usec) && (now_usec() >= reg->bound_until_usec)) {

        /* Too late (there was no timer): the registrar dropped it */

        reg->bound_until_usec = 0;

        ov_log_error("SIP: registration at %s expired before it was refreshed",
                     reg->registrar);

        if (self->config.callbacks.registration)
            self->config.callbacks.registration(self->config.callbacks.userdata,
                                                id, IMPL_CODE_UNREACHABLE, 0);

        // (the application may have removed it)
        reg = registration_find(self, id);
        if (self->freed || !reg || reg->removing)
            return;
    }

    if (!send_register(self, reg, reg->expires))
        registration_failed(self, reg, IMPL_CODE_UNREACHABLE);
}

/*----------------------------------------------------------------------------*/

static bool registration_timer(uint32_t id, void *data) {

    UNUSED(id);

    Registration *reg = data;
    ov_sip_ua *self = reg->ua;

    reg->timer = OV_TIMER_INVALID;

    if (!ov_sip_ua_cast(self))
        return true;

    ua_enter(self);
    registration_refresh(self, reg);
    ua_leave(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The time the registrar granted the binding of this side (10.2.4): the
 * expires of its Contact, the Expires of the response without, what was
 * asked for without both */
static uint32_t granted_expires(ov_sip_ua *self, const Registration *reg,
                                uint64_t transaction,
                                const ov_sip_message *response) {

    uint32_t expires = reg->expires;
    uint32_t number = 0;

    if (ov_sip_message_get_number(response, OV_SIP_EXPIRES, &number))
        expires = number;

    ov_sip_peer peer = {0};
    bool secure = false;
    ov_sip_uri own = {0};

    char *uri = NULL;

    if (ov_sip_transactions_get_peer(self->transactions, transaction, &peer)) {
        ov_sip_uri parsed = {0};
        if (ov_sip_uri_parse_string(reg->registrar, &parsed))
            secure = parsed.secure;
        uri = contact_uri(self, peer.transport, secure);
    }

    if (!uri || !ov_sip_uri_parse_string(uri, &own)) {
        free(uri);
        return expires;
    }

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    while (ov_sip_message_value_next(response, OV_SIP_CONTACT, &iter, &item)) {

        ov_sip_address address = {0};
        ov_sip_uri other = {0};

        if (!ov_sip_address_parse(item, &address) || address.wildcard ||
            !ov_sip_uri_parse(address.uri, &other) ||
            !ov_sip_uri_equal(&own, &other))
            continue;

        const ov_sip_param *param =
            ov_sip_params_get(&address.params, "expires");

        if (param && ov_sip_number_parse(param->value, &number))
            expires = number;

        break;
    }

    free(uri);
    return expires;
}

/*----------------------------------------------------------------------------*/

static void register_response(ov_sip_ua *self, uint64_t owner,
                              uint64_t transaction,
                              const ov_sip_message *response) {

    Registration *reg = registration_find(self, owner);
    if (!reg || registration_remove(self, reg))
        return;

    uint16_t code = (uint16_t)response->status.code;
    uint64_t id = reg->id;

    if ((code >= 200) && (code < 300)) {

        reg->brief = false;

        if (reg->removing) {

            registration_free(self, reg);

            if (self->config.callbacks.registration)
                self->config.callbacks.registration(
                    self->config.callbacks.userdata, id, code, 0);

            return;
        }

        uint32_t expires = granted_expires(self, reg, transaction, response);

        if (0 == expires) {
            registration_failed(self, reg, code);
            return;
        }

        reg->bound_until_usec = now_usec() + (uint64_t)expires * 1000 * 1000;

        /* Refresh some time before the binding expires */

        uint32_t margin = expires / 10;

        if (margin < 5)
            margin = 5;

        registration_schedule(self, reg,
                              (expires > 2 * margin) ? (expires - margin)
                                                     : (expires / 2));

        if (self->config.callbacks.registration)
            self->config.callbacks.registration(self->config.callbacks.userdata,
                                                id, code, expires);

        return;
    }

    /* 423 Interval Too Brief: once more with the time of the registrar
     * (10.2.8) */

    uint32_t min = 0;

    if ((423 == code) && !reg->removing && !reg->brief &&
        ov_sip_message_get_number(response, OV_SIP_MIN_EXPIRES, &min) &&
        (min > reg->expires)) {

        reg->brief = true;
        reg->expires = min;

        if (send_register(self, reg, reg->expires))
            return;
    }

    registration_failed(self, reg, code);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_sip_ua_register(ov_sip_ua *self, const char *registrar,
                            uint32_t expires_sec) {

    ov_sip_uri uri = {0};

    if (!ov_sip_ua_cast(self) || !registrar)
        return 0;

    if (!ov_sip_uri_parse_string(registrar, &uri) || !uri.sip)
        return 0;

    Registration *reg = calloc(1, sizeof(Registration));
    if (!reg)
        return 0;

    reg->ua = self;
    reg->timer = OV_TIMER_INVALID;
    reg->expires = expires_sec ? expires_sec : IMPL_REGISTER_EXPIRES_DEFAULT;
    reg->registrar = strdup(registrar);

    if (!reg->registrar ||
        !ov_sip_random_token(reg->tag, sizeof(reg->tag), 16) ||
        !call_id_create(self, reg->call_id, sizeof(reg->call_id))) {

        free(reg->registrar);
        free(reg);
        return 0;
    }

    reg->id = new_id(self);
    reg->next = self->registrations;
    self->registrations = reg;

    uint64_t id = reg->id;

    if (!send_register(self, reg, reg->expires)) {
        registration_free(self, reg);
        return 0;
    }

    return id;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_unregister(ov_sip_ua *self, uint64_t registration) {

    if (!ov_sip_ua_cast(self))
        return false;

    Registration *reg = registration_find(self, registration);

    if (!reg || reg->removing)
        return false;

    reg->removing = true;

    if (OV_TIMER_INVALID != reg->timer)
        ov_event_loop_timer_unset(self->config.loop, reg->timer, NULL);

    reg->timer = OV_TIMER_INVALID;
    reg->due_usec = 0;

    /* Not before the REGISTER under way has its final response (10.2):
     * see registration_remove */

    if (reg->busy)
        return true;

    reg->removal = true;

    if (!send_register(self, reg, 0))
        registration_free(self, reg);

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      RESPONSES
 *
 *      ------------------------------------------------------------------------
 */

static void invite_response(ov_sip_ua *self, uint64_t owner,
                            uint64_t transaction,
                            const ov_sip_message *response) {

    uint16_t code = (uint16_t)response->status.code;

    Call *call = call_find(self, owner);

    bool ok = (code >= 200) && (code < 300);

    if (!call || (CALL_ESTABLISHED == call->state) ||
        (CALL_TERMINATING == call->state)) {

        /* Nobody waits for it */

        if (ok)
            ack_and_bye(self,
                        ov_sip_transactions_get_request(self->transactions,
                                                        transaction),
                        response);

        return;
    }

    if (!ok) {
        call_end(self, call, code);
        return;
    }

    if (call->cancel) {

        /* Answered before it was cancelled (9.1) */

        ack_and_bye(self, call->invite, response);
        call_end(self, call, 487);
        return;
    }

    call->dialog = ov_sip_dialog_free(call->dialog);
    call->dialog = ov_sip_dialog_create_uac(call->invite, response);

    /* Without (usable) Contact there is nothing to talk to later on: the
     * call fails, but not before the 2xx is acknowledged */

    bool usable = (NULL != call->dialog);

    if (!usable)
        call->dialog = dialog_without_contact(self, call->invite, response);

    if (!call->dialog || !send_ack(self, call, call->dialog, call->invite)) {

        /* A 2xx which cannot be acknowledged */

        if (call->dialog)
            send_bye(self, call->dialog, 0);

        call_end(self, call, 503);
        return;
    }

    /* There may be nothing at the Contact: the BYE goes to where the INVITE went
     * then, as in dialog_without_contact */
    if (0 != call->ack_lookups) {
        free(call->former_target);
        call->former_target = ov_sip_pointer_dup(call->invite->request.uri);
    }

    if (!usable) {

        /* The application is told now. The call itself stays until its
         * BYE is answered or timed out: it has the ACK for the 2xx which
         * are sent again until the other side got it. */

        uint64_t id = call->id;
        bool silent = call->silent;

        call->silent = true;
        call_bye(self, call);

        if (!silent && self->config.callbacks.terminated)
            self->config.callbacks.terminated(self->config.callbacks.userdata,
                                              id, 503);

        return;
    }

    call->state = CALL_ESTABLISHED;

    if (self->config.callbacks.established)
        self->config.callbacks.established(self->config.callbacks.userdata,
                                           call->id, response);
}

/*----------------------------------------------------------------------------*/

static void reinvite_response(ov_sip_ua *self, uint64_t owner,
                              uint64_t transaction,
                              const ov_sip_message *response) {

    uint16_t code = (uint16_t)response->status.code;

    Call *call = call_find(self, owner);

    const ov_sip_message *request =
        ov_sip_transactions_get_request(self->transactions, transaction);

    if (!call || !call->dialog || !request)
        return;

    call->reinvite_out = 0;

    uint64_t id = call->id;
    bool silent = call->silent;

    if ((code >= 200) && (code < 300)) {

        /* A target refresh request (12.2.1.2) */

        const size_t lookups = call->ack_lookups;

        char *former = call->dialog->remote_target
                           ? strdup(call->dialog->remote_target)
                           : NULL;

        ov_sip_dialog_update_target(call->dialog, response);

        if (!send_ack(self, call, call->dialog, request)) {

            /* A 2xx which cannot be acknowledged, as in invite_response: the
             * other side sends it again until it gives up and ends the
             * dialog. It is ended here, the re-INVITE has no other result.
             * (Of a call ended already the BYE is on its way.) */

            if (!silent && (CALL_ESTABLISHED == call->state)) {

                call->silent = true;

                if (send_bye(self, call->dialog, call->id)) {

                    ok_stop(call);
                    call->state = CALL_TERMINATING;
                    call->bye_pending = false;

                } else {

                    /* Nothing can be sent to the new target (a transport
                     * which is not configured, ...): the BYE goes to the one
                     * which was talked to until now */

                    if (former) {
                        free(call->dialog->remote_target);
                        call->dialog->remote_target = former;
                        former = NULL;
                    }

                    call_bye(self, call);
                }

                if (self->config.callbacks.terminated)
                    self->config.callbacks.terminated(
                        self->config.callbacks.userdata, id,
                        IMPL_CODE_UNREACHABLE);
            }

            free(former);
            return;
        }

        if (lookups != call->ack_lookups) {

            /* Not sent yet: there is no result before, and the former target is
             * the one for a BYE if there is nothing at the new one. (Without
             * memory for the 2xx it is told now.) */
            if (!call->former_target) {
                call->former_target = former;
                former = NULL;
            }

            free(former);

            ov_sip_message_free(call->reinvite_ok);
            call->reinvite_ok = ov_sip_message_copy(response);

            if (call->reinvite_ok)
                return;

        } else {

            free(former);
        }

    } else if ((481 == code) || (408 == code)) {

        /* The dialog is gone at the other side (12.2.1.2) */

        if (!silent && (CALL_ESTABLISHED == call->state)) {

            call->silent = true;
            call_bye(self, call);

            if (self->config.callbacks.terminated)
                self->config.callbacks.terminated(
                    self->config.callbacks.userdata, id, code);
        }

        return;
    }

    if (!silent && self->config.callbacks.reinvite_result)
        self->config.callbacks.reinvite_result(self->config.callbacks.userdata,
                                               id, code, response);
}

/*----------------------------------------------------------------------------*/

/* The final result of a request of ov_sip_ua_call_request: the call ends
 * with a 481 or 408 (12.2.1.2) */
static void request_failed(ov_sip_ua *self, uint64_t owner, uint64_t request,
                           uint16_t code) {

    Call *call = call_find(self, owner);

    if (!call || call->silent)
        return;

    if (((481 == code) || (408 == code)) && (CALL_ESTABLISHED == call->state)) {

        uint64_t id = call->id;

        call->silent = true;
        call_bye(self, call);

        if (self->config.callbacks.terminated)
            self->config.callbacks.terminated(self->config.callbacks.userdata,
                                              id, code);
        return;
    }

    if (self->config.callbacks.request_result)
        self->config.callbacks.request_result(self->config.callbacks.userdata,
                                              call->id, request, code, NULL);
}

static void request_response(ov_sip_ua *self, uint64_t owner,
                             uint64_t request, const ov_sip_message *response) {

    uint16_t code = (uint16_t)response->status.code;
    Call *call = call_find(self, owner);

    if (!call || call->silent)
        return;

    if ((481 == code) || (408 == code)) {
        request_failed(self, owner, request, code);
        return;
    }

    if (self->config.callbacks.request_result)
        self->config.callbacks.request_result(self->config.callbacks.userdata,
                                              call->id, request, code,
                                              response);
}

/*----------------------------------------------------------------------------*/

/* A 2xx for an INVITE which is no request waiting any more: a
 * retransmission (the ACK was lost), or the 2xx of another branch of a
 * forked INVITE (13.2.2.4) */
static void stray_ok(ov_sip_ua *self, uint64_t transaction,
                     const ov_sip_message *response) {

    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};

    if (!ov_sip_message_get_cseq(response, &cseq) ||
        !ov_sip_message_get_call_id(response, &call_id))
        return;

    Call *call = call_of_dialog(self, response);

    if (call) {

        if (call->ack && call->ack_udp && (call->ack_cseq == cseq.number)) {

            /* It did not get there over TCP */
            ov_sip_message_free(call->ack);
            call->ack = call->ack_udp;
            call->ack_peer = call->ack_udp_peer;
            call->ack_udp = NULL;
        }

        if (call->ack && (call->ack_cseq == cseq.number))
            IMPL_TRANSPORT_SEND(self->transport, call->ack, &call->ack_peer);

        return;
    }

    for (call = self->calls; call; call = call->next) {

        if (call->invite && call->dialog && (call->cseq == cseq.number) &&
            ov_sip_pointer_equals(call_id, call->dialog->call_id) &&
            (CALL_INCOMING != call->state) && (CALL_ANSWERED != call->state) &&
            (0 != call->cseq)) {

            ack_and_bye(self, call->invite, response);
            return;
        }
    }

    /* The call is over: the other side sent its 2xx again and again, and
     * was connected with nobody until it gave up. The transaction has the
     * INVITE still. Not the one of a re-INVITE (To with a tag): its dialog
     * was ended with the call. */

    ov_sip_address to = {0};
    const ov_sip_message *invite =
        ov_sip_transactions_get_request(self->transactions, transaction);

    if (invite && ov_sip_message_get_to(invite, &to) &&
        !ov_sip_params_get(&to.params, "tag"))
        ack_and_bye(self, invite, response);
}

/*----------------------------------------------------------------------------*/

static void tu_response_inner(ov_sip_ua *self, uint64_t transaction,
                              void *context, const ov_sip_message *response) {

    uint16_t code = (uint16_t)response->status.code;
    uint64_t pending = (uint64_t)(uintptr_t)context;

    Pending *p = pending_find(self, pending);

    if (!p) {

        if ((code >= 200) && (code < 300) &&
            ov_sip_message_method_is(response, OV_SIP_METHOD_INVITE))
            stray_ok(self, transaction, response);

        return;
    }

    PendingKind kind = p->kind;
    uint64_t owner = p->owner;
    uint64_t app_request = p->request;

    if (code < 200) {

        p->delivered = true;

        if (PENDING_INVITE != kind)
            return;

        Call *call = call_find(self, owner);
        if (!call)
            return;

        /* A CANCEL is not sent before a provisional response (9.1) */

        if (CALL_CALLING == call->state)
            call->state = CALL_EARLY;

        if (call->cancel) {
            send_cancel(self, call);
            return;
        }

        if ((code > 100) && self->config.callbacks.progress)
            self->config.callbacks.progress(self->config.callbacks.userdata,
                                            call->id, response);

        return;
    }

    if (((401 == code) || (407 == code)) &&
        retry_with_auth(self, pending, transaction, response))
        return;

    pending_remove(self, pending);

    switch (kind) {

    case PENDING_REGISTER:
        register_response(self, owner, transaction, response);
        break;

    case PENDING_INVITE:
        invite_response(self, owner, transaction, response);
        break;

    case PENDING_REINVITE:
        reinvite_response(self, owner, transaction, response);
        break;

    case PENDING_BYE: {

        /* Whatever the answer is, the call is over (15.1.1) */

        Call *call = call_find(self, owner);

        if (call && (CALL_TERMINATING == call->state))
            call_free(self, call);

    } break;

    case PENDING_OPTIONS:

        if (self->config.callbacks.options)
            self->config.callbacks.options(self->config.callbacks.userdata,
                                           owner, code, response);
        break;

    case PENDING_REQUEST:
        request_response(self, owner, app_request, response);
        break;

    default:
        break;
    }
}

/*----------------------------------------------------------------------------*/

static void tu_response(void *userdata, uint64_t transaction, void *context,
                        const ov_sip_message *response,
                        const ov_sip_peer *source) {

    UNUSED(source);

    ov_sip_ua *self = ov_sip_ua_cast(userdata);
    if (!self)
        return;

    ua_enter(self);
    tu_response_inner(self, transaction, context, response);
    ua_leave(self);
}

/*----------------------------------------------------------------------------*/

/* A call of this side rings for too long: it is over for the application
 * (408) and cancelled. The INVITE still waits for its final response, the
 * call is gone with it: a 2xx which crosses the CANCEL is acknowledged and
 * ended with BYE (9.1). */
static void call_expired(ov_sip_ua *self, Call *call) {

    if (!call)
        return;

    uint64_t id = call->id;
    bool silent = call->silent;

    call->silent = true;
    call->cancel = true;

    send_cancel(self, call);

    if (!silent && self->config.callbacks.terminated)
        self->config.callbacks.terminated(self->config.callbacks.userdata, id,
                                          408);
}

/*----------------------------------------------------------------------------*/

/* A request which is too big for UDP was sent over TCP, and nothing can be sent
 * there: over UDP again, as it is (18.1.1).
 *
 * An INVITE which the peer may have is not sent again: it rang twice. */
static bool udp_instead(ov_sip_ua *self, uint64_t pending) {

    Pending *p = pending_find(self, pending);
    if (!p || !p->big)
        return false;

    if ((PENDING_INVITE == p->kind) || (PENDING_REINVITE == p->kind)) {

        const Call *call = call_find(self, p->owner);

        // (a BYE is sent for a call which is ended, of course)
        if (p->delivered || (call && (call->cancel || call->silent)))
            return false;
    }

    ov_log_info("SIP: no TCP at %s:%u, the request is sent over UDP",
                p->udp.host, p->udp.port);

    if (!p->delivered)
        no_tcp_note(self, &p->udp);

    // (p is gone after it)
    ov_sip_message *big = p->big;
    p->big = NULL;
    const ov_sip_peer udp = p->udp;

    bool ok = request_again(self, pending, big, &udp, p->auth_attempts, NULL,
                            NULL, true);

    ov_sip_message_free(big);
    return ok;
}

/*----------------------------------------------------------------------------*/

static void tu_error_inner(ov_sip_ua *self, void *context,
                           ov_sip_transaction_error error) {

    uint64_t pending = (uint64_t)(uintptr_t)context;

    Pending *p = pending_find(self, pending);
    if (!p)
        return;

    PendingKind kind = p->kind;
    uint64_t owner = p->owner;
    uint64_t app_request = p->request;

    /* (a re-INVITE is no call which rings: the CANCEL was the one of the first
     * INVITE, and nobody ended the call) */

    if ((OV_SIP_TRANSACTION_EXPIRED == error) && (PENDING_REINVITE != kind) &&
        (PENDING_REQUEST != kind)) {

        call_expired(self, call_find(self, owner));
        return;
    }

    if ((OV_SIP_TRANSACTION_TRANSPORT_ERROR == error) &&
        udp_instead(self, pending))
        return;

    pending_remove(self, pending);

    /* No response is a 408, nothing sent a 503 (8.1.3.1) */

    uint16_t code = (OV_SIP_TRANSACTION_TRANSPORT_ERROR == error) ? 503 : 408;

    Call *call = call_find(self, owner);
    Registration *reg = registration_find(self, owner);

    switch (kind) {

    case PENDING_REGISTER:

        if (reg && !registration_remove(self, reg))
            registration_failed(self, reg, code);

        break;

    case PENDING_INVITE:

        if (call && (CALL_ESTABLISHED != call->state) &&
            (CALL_TERMINATING != call->state))
            call_end(self, call, code);

        break;

    case PENDING_REINVITE:

        if (!call)
            break;

        call->reinvite_out = 0;

        /* The dialog is to be ended (12.2.1.2) */

        if (!call->silent && (CALL_ESTABLISHED == call->state)) {

            uint64_t id = call->id;

            call->silent = true;
            call_bye(self, call);

            if (self->config.callbacks.terminated)
                self->config.callbacks.terminated(
                    self->config.callbacks.userdata, id, code);
        }

        break;

    case PENDING_BYE:

        if (call && (CALL_TERMINATING == call->state))
            call_free(self, call);

        break;

    case PENDING_OPTIONS:

        if (self->config.callbacks.options)
            self->config.callbacks.options(self->config.callbacks.userdata,
                                           owner, code, NULL);
        break;

    case PENDING_REQUEST:
        request_failed(self, owner, app_request, code);
        break;

    default:
        break;
    }
}


/*
 *      ------------------------------------------------------------------------
 *
 *      REQUESTS RECEIVED
 *
 *      ------------------------------------------------------------------------
 */

/* Answer a request without body.
 *
 * to_tag       NULL for a random one (8.2.6.2), used if To has none */
static bool reply(ov_sip_ua *self, uint64_t transaction,
                  const ov_sip_message *request, uint16_t code,
                  const char *to_tag, const char *name, const char *value) {

    char tag[IMPL_TOKEN_SIZE] = {0};

    if (!to_tag && ov_sip_random_token(tag, sizeof(tag), 16))
        to_tag = tag;

    ov_sip_message *response =
        ov_sip_message_create_response(request, code, NULL, to_tag);

    if (!response)
        return false;

    if (name && value && !ov_sip_message_add_header(response, name, value)) {
        ov_sip_message_free(response);
        return false;
    }

    if ((0 != self->config.user_agent[0]) &&
        !ov_sip_message_add_header(response, OV_SIP_SERVER,
                                   self->config.user_agent)) {
        ov_sip_message_free(response);
        return false;
    }

    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    if (!response)
        return false;

    bool result =
        ov_sip_transactions_respond(self->transactions, transaction, response);

    ov_sip_message_free(response);
    return result;
}

/*----------------------------------------------------------------------------*/

/* An INVITE or re-INVITE of the other side the application did not answer
 * in time (OV_SIP_TRANSACTION_EXPIRED), or which cannot be answered any
 * more. One which was rejected and never acknowledged has no call any
 * more, or is no open re-INVITE of it. */
static void tu_server_error(ov_sip_ua *self, uint64_t transaction,
                            ov_sip_transaction_error error) {

    Call *call = NULL;

    for (Call *c = self->calls; c; c = c->next) {

        if (((CALL_INCOMING == c->state) && (c->invite_txn == transaction)) ||
            (c->reinvite_in == transaction)) {
            call = c;
            break;
        }
    }

    if (!call)
        return;

    if (OV_SIP_TRANSACTION_EXPIRED == error) {

        /* No 408: the dialog of a re-INVITE would end with it (12.2.1.2) */

        const ov_sip_message *open =
            ov_sip_transactions_get_request(self->transactions, transaction);

        if (open)
            reply(self, transaction, open, IMPL_CODE_NOT_ANSWERED,
                  call->local_tag, NULL, NULL);
    }

    if (call->reinvite_in == transaction) {

        /* The session is as it was */

        call->reinvite_in = 0;
        return;
    }

    call_end(self, call,
             (OV_SIP_TRANSACTION_EXPIRED == error) ? IMPL_CODE_NOT_ANSWERED
                                                   : IMPL_CODE_UNREACHABLE);
}

/*----------------------------------------------------------------------------*/

static void tu_error(void *userdata, uint64_t transaction, void *context,
                     bool client, ov_sip_transaction_error error) {

    ov_sip_ua *self = ov_sip_ua_cast(userdata);

    if (!self || (!client && (0 == transaction)))
        return;

    ua_enter(self);

    if (client) {
        tu_error_inner(self, context, error);
    } else {
        tu_server_error(self, transaction, error);
    }

    ua_leave(self);
}

/*----------------------------------------------------------------------------*/

/* Answer the INVITE of a transaction for a call: with the tag of the
 * call, and with Record-Route and Contact for the responses which
 * create (or refresh) the dialog (12.1.1).
 *
 * @return the response sent, NULL on error */
static ov_sip_message *call_reply(ov_sip_ua *self, Call *call,
                                  uint64_t transaction, uint16_t code,
                                  const ov_sip_ua_headers *headers,
                                  const char *content_type,
                                  ov_memory_pointer body) {

    const ov_sip_message *request =
        ov_sip_transactions_get_request(self->transactions, transaction);

    ov_sip_peer source = {0};

    if (!request ||
        !ov_sip_transactions_get_peer(self->transactions, transaction, &source))
        return NULL;

    ov_sip_message *response =
        ov_sip_message_create_response(request, code, NULL, call->local_tag);

    if (!response)
        return NULL;

    if (code < 300) {

        if (!copy_headers(response, request, OV_SIP_RECORD_ROUTE) ||
            !add_contact(self, response, source.transport,
                         call->dialog && call->dialog->secure))
            return ov_sip_message_free(response);
    }

    if ((code >= 200) && (code < 300) &&
        !ov_sip_message_add_header(response, OV_SIP_ALLOW, allow(self)))
        return ov_sip_message_free(response);

    if ((0 != self->config.user_agent[0]) &&
        !ov_sip_message_add_header(response, OV_SIP_SERVER,
                                   self->config.user_agent))
        return ov_sip_message_free(response);

    if (!add_headers(response, headers))
        return ov_sip_message_free(response);

    if (0 == body.length)
        body = (ov_memory_pointer){0};

    response =
        ov_sip_message_finish(response, body.start ? content_type : NULL, body);

    if (!response)
        return NULL;

    if (!ov_sip_transactions_respond(self->transactions, transaction, response))
        return ov_sip_message_free(response);

    return response;
}

/*----------------------------------------------------------------------------*/

static bool ok_timer(uint32_t id, void *data);

/* Set the timer for the time interval from now on. Without one it is done with
 * the next event of the user agent, see timers_missing. */
static void ok_arm(ov_sip_ua *self, Call *call, uint64_t interval) {

    if (0 != interval)
        call->ok_due = now_usec() + interval;

    const uint64_t now = now_usec();

    call->ok_timer = ov_sip_timer_set(
        &self->timer, (call->ok_due > now) ? call->ok_due - now : 1, call,
        ok_timer);

    if (OV_TIMER_INVALID != call->ok_timer)
        return;

    if (0 != interval)
        ov_log_error("SIP: no timer, a 2xx without ACK is sent again with the "
                     "next event of the user agent");

    self->timer_missing = true;
}

/*----------------------------------------------------------------------------*/

/* The 2xx again, or the end of a call without ACK */
static void ok_again(ov_sip_ua *self, Call *call) {

    uint64_t now = now_usec();

    call->ok_due = 0;

    /* Nothing came back over UDP: whoever has the source address of the
     * INVITE may not have sent it, and is not sent the 2xx for long */
    bool unanswered = !call->heard &&
                      (OV_SIP_TRANSPORT_UDP == call->peer.transport) &&
                      (call->ok_sent >= IMPL_OK_UNANSWERED_MAX);

    if ((now < call->ok_deadline) && !unanswered) {

        if (ov_sip_transactions_respond(self->transactions, call->ok_txn,
                                        call->ok))
            call->ok_failed = 0;
        else
            call->ok_failed++;

        call->ok_sent++;
    }

    if ((now >= call->ok_deadline) || unanswered ||
        (call->ok_failed >= OV_SIP_SEND_FAILURES_MAX)) {

        /* No ACK: the dialog is ended (13.3.1.4, 14.2). With BYE only if
         * the other side is known to be at its remote target: else the
         * BYE (with ;transport=tcp a connection) would go to any host the
         * INVITE named as Contact or Record-Route. */

        uint64_t call_id = call->id;
        bool silent = call->silent;

        call->silent = true;

        if (call->heard)
            call_bye(self, call);
        else
            call_free(self, call);

        if (!silent && self->config.callbacks.terminated)
            self->config.callbacks.terminated(self->config.callbacks.userdata,
                                              call_id, 408);

        return;
    }

    uint64_t t2 = self->config.timer.t2_usec ? self->config.timer.t2_usec
                                             : OV_SIP_TIMER_T2_USEC;

    call->ok_interval *= 2;

    if (call->ok_interval > t2)
        call->ok_interval = t2;

    if (!self->freed)
        ok_arm(self, call, call->ok_interval);
}

/*----------------------------------------------------------------------------*/

static bool ok_timer(uint32_t id, void *data) {

    UNUSED(id);

    Call *call = data;
    ov_sip_ua *self = call->ua;

    call->ok_timer = OV_TIMER_INVALID;

    if (!ov_sip_ua_cast(self))
        return true;

    ua_enter(self);
    ok_again(self, call);
    ua_leave(self);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The 2xx of this side is sent again until its ACK, whatever the
 * transport is (13.3.1.4) */
static void ok_start(ov_sip_ua *self, Call *call, ov_sip_message *ok,
                     uint64_t transaction) {

    ov_sip_cseq cseq = {0};
    ov_sip_message_get_cseq(ok, &cseq);

    ok_stop(call);

    uint64_t t1 = self->config.timer.t1_usec ? self->config.timer.t1_usec
                                             : OV_SIP_TIMER_T1_USEC;

    call->ok = ok;
    call->ok_txn = transaction;
    call->ok_cseq = cseq.number;
    call->ok_interval = t1;
    call->ok_deadline = now_usec() + 64 * t1;
    call->ok_failed = 0;
    call->ok_sent = 0;

    ok_arm(self, call, t1);
}

/*----------------------------------------------------------------------------*/

/* The timers which were not to be had: set now, and what is late already is
 * done. With each event of the user agent (a message, a timer, its spare
 * timer, a lookup which is done). */
static void timers_missing(ov_sip_ua *self) {

    ov_sip_timer_restore(&self->timer);

    if (!self->timer_missing)
        return;

    bool again = true;

    while (again && !self->freed) {

        const uint64_t now = now_usec();

        again = false;
        self->timer_missing = false;

        /* What is done here calls the application back, which may change the
         * lists: from their start again after it. It is not late any more
         * then, it has a new time. */

        for (Registration *reg = self->registrations; reg; reg = reg->next) {

            if ((0 == reg->due_usec) || (OV_TIMER_INVALID != reg->timer))
                continue;

            if (reg->due_usec > now) {
                registration_arm(self, reg);
                continue;
            }

            registration_refresh(self, reg);
            again = true;
            break;
        }

        for (Call *call = again ? NULL : self->calls; call; call = call->next) {

            if ((0 == call->ok_due) || (OV_TIMER_INVALID != call->ok_timer))
                continue;

            if (call->ok_due > now) {
                ok_arm(self, call, 0);
                continue;
            }

            ok_again(self, call);
            again = true;
            break;
        }
    }
}

/*----------------------------------------------------------------------------*/

/* Nothing else happens for a while, or for hours */
static void timer_wake(void *owner) {

    ov_sip_ua *self = ov_sip_ua_cast(owner);
    if (!self)
        return;

    ua_enter(self);
    ua_leave(self);
}

/*----------------------------------------------------------------------------*/

static void ack_received(ov_sip_ua *self, const ov_sip_message *ack) {

    ov_sip_cseq cseq = {0};

    Call *call = call_of_dialog_request(self, ack);

    if (!call || !call->ok || !ov_sip_message_get_cseq(ack, &cseq) ||
        (cseq.number != call->ok_cseq))
        return;

    ok_stop(call);

    /* The ACK of a 2xx for a re-INVITE of the other side: it carries the
     * answer if the 2xx had the offer (an offerless re-INVITE) */

    if (CALL_ESTABLISHED == call->state) {

        if (!call->silent && self->config.callbacks.reinvite_ack)
            self->config.callbacks.reinvite_ack(
                self->config.callbacks.userdata, call->id, ack);

        return;
    }

    if (CALL_ANSWERED != call->state)
        return;

    call->state = CALL_ESTABLISHED;

    if (call->bye_pending) {
        call_bye(self, call);
        return;
    }

    if (self->config.callbacks.established)
        self->config.callbacks.established(self->config.callbacks.userdata,
                                           call->id, ack);
}

/*----------------------------------------------------------------------------*/

static void invite_received(ov_sip_ua *self, uint64_t transaction,
                            const ov_sip_message *request,
                            const ov_sip_peer *source) {

    ov_sip_address from = {0};
    ov_sip_cseq cseq = {0};
    ov_memory_pointer call_id = {0};

    if (!ov_sip_message_get_from(request, &from) ||
        !ov_sip_message_get_cseq(request, &cseq) ||
        !ov_sip_message_get_call_id(request, &call_id)) {
        reply(self, transaction, request, 400, NULL, NULL, NULL);
        return;
    }

    /* The same request over another path (8.2.2.2) */

    for (Call *other = self->calls; other; other = other->next) {

        if ((CALL_INCOMING == other->state) && other->dialog &&
            (other->dialog->remote_cseq == cseq.number) &&
            ov_sip_pointer_equals(call_id, other->dialog->call_id)) {

            const ov_sip_param *tag = ov_sip_params_get(&from.params, "tag");

            /* no tag: a RFC 2543 peer, its tag is the empty one */
            if (tag ? ov_sip_pointer_equals(tag->value,
                                            other->dialog->remote_tag)
                    : (0 == other->dialog->remote_tag[0])) {
                reply(self, transaction, request, 482, NULL, NULL, NULL);
                return;
            }
        }
    }

    if (!self->config.callbacks.incoming) {
        reply(self, transaction, request, 480, NULL, NULL, NULL);
        return;
    }

    if (self->call_count >= self->config.max_calls) {
        reply(self, transaction, request, 486, NULL, NULL, NULL);
        return;
    }

    Call *call = calloc(1, sizeof(Call));
    if (!call) {
        reply(self, transaction, request, 500, NULL, NULL, NULL);
        return;
    }

    call->ua = self;
    call->ok_timer = OV_TIMER_INVALID;
    call->state = CALL_INCOMING;
    call->invite_txn = transaction;
    call->peer = *source;

    if (ov_sip_random_token(call->local_tag, sizeof(call->local_tag), 16)) {
        call->dialog = ov_sip_dialog_create_uas(request, call->local_tag);
        call->invite = ov_sip_message_copy(request);
    }

    if (!call->dialog || !call->invite) {

        /* No (usable) Contact */

        call->dialog = ov_sip_dialog_free(call->dialog);
        call->invite = ov_sip_message_free(call->invite);
        free(call);

        reply(self, transaction, request, 400, NULL, NULL, NULL);
        return;
    }

    call->id = new_id(self);
    call->next = self->calls;
    self->calls = call;
    self->call_count++;

    /* As for callbacks.request: the source holds within the callback */
    const ov_sip_peer *outer = self->request_source;
    self->request_source = source;

    self->config.callbacks.incoming(self->config.callbacks.userdata, call->id,
                                    request);

    self->request_source = outer;
}

/*----------------------------------------------------------------------------*/

static void reinvite_received(ov_sip_ua *self, Call *call,
                              uint64_t transaction,
                              const ov_sip_message *request) {

    /* The INVITE of the call is not answered or acknowledged yet */

    bool open =
        (CALL_INCOMING == call->state) || (CALL_ANSWERED == call->state);

    if ((!open && (CALL_ESTABLISHED != call->state)) || call->silent) {
        reply(self, transaction, request, 481, NULL, NULL, NULL);
        return;
    }

    /* An INVITE of this side is not answered yet (14.2) */

    if ((0 != call->reinvite_out) || call->reinvite_lookup ||
        call->reinvite_ok) {
        reply(self, transaction, request, 491, NULL, NULL, NULL);
        return;
    }

    /* One of the other side is not answered or acknowledged yet (14.2) */

    if (open || (0 != call->reinvite_in) || call->ok) {
        reply(self, transaction, request, 500, NULL, OV_SIP_RETRY_AFTER, "3");
        return;
    }

    if (!self->config.callbacks.reinvite) {
        reply(self, transaction, request, 488, NULL, NULL, NULL);
        return;
    }

    uint16_t code = 0;

    /* CSeq and target are taken with the 2xx only, see
     * ov_sip_ua_call_answer_headers */
    if (!ov_sip_dialog_verify_request(call->dialog, request, &code)) {
        reply(self, transaction, request, code, NULL, NULL, NULL);
        return;
    }

    call->reinvite_in = transaction;

    self->config.callbacks.reinvite(self->config.callbacks.userdata, call->id,
                                    request);
}

/*----------------------------------------------------------------------------*/

static void bye_received(ov_sip_ua *self, Call *call, uint64_t transaction,
                         const ov_sip_message *request) {

    uint16_t code = 0;

    if (!ov_sip_dialog_verify_request(call->dialog, request, &code)) {
        reply(self, transaction, request, code, NULL, NULL, NULL);
        return;
    }

    ov_sip_dialog_accept_request(call->dialog, request);
    reply(self, transaction, request, 200, NULL, NULL, NULL);

    // (whatever is not answered yet is, see open_invite_end)
    call_end(self, call, 0);
}

/*----------------------------------------------------------------------------*/

static void cancel_received(ov_sip_ua *self, uint64_t transaction,
                            const ov_sip_message *request) {

    uint64_t target =
        ov_sip_transactions_find_cancelled(self->transactions, request);

    if (0 == target) {
        reply(self, transaction, request, 481, NULL, NULL, NULL);
        return;
    }

    Call *call = NULL;

    for (Call *c = self->calls; c; c = c->next) {

        if ((c->invite_txn == target) || (c->reinvite_in == target)) {
            call = c;
            break;
        }
    }

    /* The To tag of the answer is the one of the answers for the
     * request which is cancelled (9.2) */

    reply(self, transaction, request, 200, call ? call->local_tag : NULL, NULL,
          NULL);

    /* A request which was answered finally is not changed by CANCEL */

    if (!call ||
        !ov_sip_transactions_is_pending(self->transactions, target))
        return;

    const ov_sip_message *open =
        ov_sip_transactions_get_request(self->transactions, target);

    if (!open)
        return;

    reply(self, target, open, 487, call->local_tag, NULL, NULL);

    if (call->reinvite_in == target) {

        /* The session is as it was */

        call->reinvite_in = 0;
        return;
    }

    if (CALL_INCOMING == call->state)
        call_end(self, call, 487);
}

/*----------------------------------------------------------------------------*/

/* A request of an extension: INFO, NOTIFY, REFER, MESSAGE */
static bool method_of_extension(const ov_sip_message *request) {

    return ov_sip_message_method_is(request, OV_SIP_METHOD_INFO) ||
           ov_sip_message_method_is(request, OV_SIP_METHOD_NOTIFY) ||
           ov_sip_message_method_is(request, OV_SIP_METHOD_REFER) ||
           ov_sip_message_method_is(request, OV_SIP_METHOD_MESSAGE);
}

static bool method_supported(const ov_sip_ua *self,
                             const ov_sip_message *request) {

    if (self->config.callbacks.request && method_of_extension(request))
        return true;

    return ov_sip_message_method_is(request, OV_SIP_METHOD_INVITE) ||
           ov_sip_message_method_is(request, OV_SIP_METHOD_BYE) ||
           ov_sip_message_method_is(request, OV_SIP_METHOD_CANCEL) ||
           ov_sip_message_method_is(request, OV_SIP_METHOD_OPTIONS);
}

/*----------------------------------------------------------------------------*/

/* The bytes of the Unsupported of a 420, the end of the string included.
 * The option tags which are used are a few bytes each. */
#define IMPL_UNSUPPORTED_SIZE 256

/* The option tags a request requires, none of which is supported:
 * the value of Unsupported, to be freed. NULL without any.
 *
 * The request is of somebody who is not known and may require thousands of
 * tags: the list is written once into a buffer of a fixed size and ends
 * with the last tag which fits. One tag which is longer than the buffer
 * is cut, there is an Unsupported whenever something is required. */
static char *required_options(const ov_sip_message *request) {

    char list[IMPL_UNSUPPORTED_SIZE] = {0};
    size_t used = 0;
    bool required = false;

    ov_sip_value_iterator iter = {0};
    ov_memory_pointer item = {0};

    while (ov_sip_message_value_next(request, OV_SIP_REQUIRE, &iter, &item)) {

        if (!item.start || (0 == item.length))
            continue;

        size_t separator = required ? 2 : 0;
        size_t length = item.length;

        if (!required && (length > sizeof(list) - 1))
            length = sizeof(list) - 1;

        // (no subtraction: used + separator may be more than the size)
        if (used + separator + length > sizeof(list) - 1)
            break;

        if (separator) {
            list[used++] = ',';
            list[used++] = ' ';
        }

        memcpy(list + used, item.start, length);
        used += length;
        required = true;
    }

    if (!required)
        return NULL;

    return strdup(list);
}

/*----------------------------------------------------------------------------*/

/* INFO, NOTIFY, REFER or MESSAGE, there is callbacks.request */
static void extension_received(ov_sip_ua *self, uint64_t transaction,
                               const ov_sip_message *request, bool in_dialog,
                               const ov_sip_peer *source) {

    uint64_t id = 0;

    if (in_dialog) {

        Call *call = call_of_dialog_request(self, request);
        uint16_t code = 481;

        if (!call || call->silent ||
            !ov_sip_dialog_verify_request(call->dialog, request, &code)) {
            reply(self, transaction, request, code, NULL, NULL, NULL);
            return;
        }

        id = call->id;
    }

    /* The callback may be nested (it may send, and run the loop): the
     * source of the outer request holds again after it */
    const ov_sip_peer *outer = self->request_source;
    self->request_source = source;

    uint16_t code = self->config.callbacks.request(
        self->config.callbacks.userdata, id, request);

    self->request_source = outer;

    if ((code < 200) || (code > 699))
        code = 500;

    /* Its CSeq counts once the application accepted it (the call may be
     * gone meanwhile) */
    if (in_dialog && (code < 300)) {

        Call *call = call_of_dialog(self, request);

        if (call && (call->id == id))
            ov_sip_dialog_accept_request(call->dialog, request);
    }

    reply(self, transaction, request, code, NULL, NULL, NULL);
}

/*----------------------------------------------------------------------------*/

static void tu_request_inner(ov_sip_ua *self, uint64_t transaction,
                             const ov_sip_message *request,
                             const ov_sip_peer *source) {

    /* An ACK for a 2xx of this side: there is no answer for an ACK */

    if (0 == transaction) {

        if (ov_sip_message_method_is(request, OV_SIP_METHOD_ACK))
            ack_received(self, request);

        return;
    }

    /* The checks of 8.2 */

    if (!method_supported(self, request)) {
        reply(self, transaction, request, 405, NULL, OV_SIP_ALLOW,
              allow(self));
        return;
    }

    ov_sip_uri uri = {0};

    if (!ov_sip_uri_parse(request->request.uri, &uri) || !uri.sip) {
        reply(self, transaction, request, 416, NULL, NULL, NULL);
        return;
    }

    if (ov_sip_message_method_is(request, OV_SIP_METHOD_CANCEL)) {
        cancel_received(self, transaction, request);
        return;
    }

    /* A malformed Require is not ignored (it was skipped: no 420) */
    if (!ov_sip_message_values_valid(request, OV_SIP_REQUIRE)) {
        reply(self, transaction, request, 400, NULL, NULL, NULL);
        return;
    }

    char *unsupported = required_options(request);

    if (unsupported) {

        reply(self, transaction, request, 420, NULL, OV_SIP_UNSUPPORTED,
              unsupported);

        free(unsupported);
        return;
    }

    ov_sip_address to = {0};

    if (!ov_sip_message_get_to(request, &to)) {
        reply(self, transaction, request, 400, NULL, NULL, NULL);
        return;
    }

    bool in_dialog = (NULL != ov_sip_params_get(&to.params, "tag"));

    if (ov_sip_message_method_is(request, OV_SIP_METHOD_OPTIONS)) {

        /* As an INVITE would be answered, without a body (11.2) */

        Call *asked = in_dialog ? call_of_dialog_request(self, request) : NULL;
        uint16_t code = 481;

        /* Its number is checked as the one of any request of the dialog
         * (12.2.2), but not taken: it is answered for anybody */
        if (in_dialog &&
            (!asked ||
             !ov_sip_dialog_verify_request(asked->dialog, request, &code))) {
            reply(self, transaction, request, code, NULL, NULL, NULL);
            return;
        }

        char tag[IMPL_TOKEN_SIZE] = {0};

        if (!ov_sip_random_token(tag, sizeof(tag), 16))
            return;

        ov_sip_message *response =
            ov_sip_message_create_response(request, 200, NULL, tag);

        if (response &&
            ov_sip_message_add_header(response, OV_SIP_ALLOW,
                                      allow(self)) &&
            ov_sip_message_add_header(response, OV_SIP_ACCEPT,
                                      "application/sdp") &&
            ov_sip_message_add_header(response, "Accept-Encoding",
                                      "identity") &&
            ov_sip_message_add_header(response, "Accept-Language", "en") &&
            ov_sip_message_add_header(response, OV_SIP_SUPPORTED, "") &&
            ((0 == self->config.user_agent[0]) ||
             ov_sip_message_add_header(response, OV_SIP_SERVER,
                                       self->config.user_agent))) {

            response =
                ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});

            if (response)
                ov_sip_transactions_respond(self->transactions, transaction,
                                            response);
        }

        ov_sip_message_free(response);
        return;
    }

    if (method_of_extension(request)) {
        extension_received(self, transaction, request, in_dialog, source);
        return;
    }

    if (!in_dialog) {

        if (ov_sip_message_method_is(request, OV_SIP_METHOD_INVITE)) {
            invite_received(self, transaction, request, source);
            return;
        }

        /* BYE without dialog (15.1.2) */

        reply(self, transaction, request, 481, NULL, NULL, NULL);
        return;
    }

    Call *call = call_of_dialog_request(self, request);

    if (!call) {
        reply(self, transaction, request, 481, NULL, NULL, NULL);
        return;
    }

    if (ov_sip_message_method_is(request, OV_SIP_METHOD_INVITE)) {
        reinvite_received(self, call, transaction, request);
        return;
    }

    bye_received(self, call, transaction, request);
}

/*----------------------------------------------------------------------------*/

static void tu_request(void *userdata, uint64_t transaction,
                       const ov_sip_message *request,
                       const ov_sip_peer *source) {

    ov_sip_ua *self = ov_sip_ua_cast(userdata);
    if (!self)
        return;

    ua_enter(self);
    tu_request_inner(self, transaction, request, source);
    ua_leave(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CALLS
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {
    ov_sip_ua *ua;
    uint64_t call_id;
    char *uri;
    char *content_type;
    ov_buffer *body;
    bool secure;
    HeadersCopy *headers;
} AsyncCallReq;

static void async_call_req_free(AsyncCallReq *req) {
    if (!req)
        return;
    free(req->uri);
    free(req->content_type);
    ov_buffer_free(req->body);
    free(req->headers);
    free(req);
}

static void async_call_cancel(void *userdata) { async_call_req_free(userdata); }

static bool call_start_for_peer(ov_sip_ua *self, Call *call, const char *uri,
                                bool secure, const ov_sip_ua_headers *headers,
                                const char *content_type,
                                ov_memory_pointer body, ov_sip_peer *peer) {

    bool ok = false;
    char *from = NULL;
    char *to = NULL;
    char call_id[IMPL_TOKEN_SIZE + OV_HOST_NAME_MAX] = {0};

    if (!call_id_create(self, call_id, sizeof(call_id)) ||
        !identity(self, secure, call->local_tag, call->from_user,
                  call->from_display, &from, NULL))
        goto done;

    to = format("<%s>", uri);
    if (!to)
        goto done;

    Spec spec = {.method = OV_SIP_METHOD_INVITE,
                 .uri = uri,
                 .from = from,
                 .to = to,
                 .call_id = call_id,
                 .cseq = call->cseq,
                 .contact = true,
                 .secure = secure,
                 .allow = true,
                 .content_type = content_type,
                 .body = body,
                 .headers = headers};

    call->invite = compose(self, &spec, peer);
    if (!call->invite)
        goto done;

    call->peer = *peer;

    if (0 != transact(self, &call->invite, peer, PENDING_INVITE, call->id, 0,
                      &call->invite_txn))
        ok = true;

    // (the one of TCP, if it is too big for UDP)
    call->peer = *peer;

done:
    free(from);
    free(to);
    return ok;
}

static void async_call_done(void *userdata, bool ok, const ov_sip_peer *peer) {

    AsyncCallReq *req = userdata;
    if (!req)
        return;

    ov_sip_ua *self = req->ua;
    if (!ov_sip_ua_cast(self) || self->freed) {
        async_call_req_free(req);
        return;
    }

    ua_enter(self);

    Call *call = call_find(self, req->call_id);
    if (call && (CALL_CALLING == call->state)) {
        if (call->cancel) {
            call_free(self, call);
        } else if (ok && peer) {
            ov_sip_peer p = *peer;
            ov_memory_pointer body =
                req->body
                    ? (ov_memory_pointer){.start = req->body->start,
                                          .length = req->body->length}
                    : (ov_memory_pointer){0};
            if (!call_start_for_peer(self, call, req->uri, req->secure,
                                     req->headers ? &req->headers->view
                                                  : NULL,
                                     req->content_type, body, &p)) {
                call_end(self, call, IMPL_CODE_UNREACHABLE);
            }
        } else {
            call_end(self, call, IMPL_CODE_UNREACHABLE);
        }
    }

    async_call_req_free(req);
    ua_leave(self);
}

uint64_t ov_sip_ua_call(ov_sip_ua *self, const char *uri,
                        const char *content_type, ov_memory_pointer body) {

    return ov_sip_ua_call_from(self, uri, NULL, NULL, content_type, body);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_sip_ua_call_headers(ov_sip_ua *self, const char *uri,
                                const ov_sip_ua_headers *headers,
                                const char *content_type,
                                ov_memory_pointer body) {

    return ov_sip_ua_call_from(self, uri, NULL, headers, content_type, body);
}

/*----------------------------------------------------------------------------*/

/* Whether the From of a call is ok: the user within a URI of the domain, the
 * display without what ends a quoted string */
static bool from_ok(const ov_sip_ua *self, const ov_sip_ua_from *from) {

    if (!from)
        return true;

    if (from->display && ((strlen(from->display) >= OV_SIP_UA_NAME_MAX) ||
                          !name_is_safe(from->display)))
        return false;

    if (!from->user || (0 == from->user[0]))
        return true;

    if (strlen(from->user) >= OV_SIP_UA_NAME_MAX)
        return false;

    char *aor = format("sip:%s@%s", from->user, self->config.domain);
    ov_sip_uri uri = {0};

    bool valid = aor && ov_sip_uri_parse_string(aor, &uri) && uri.user.start &&
                 (uri.user.length == strlen(from->user)) && !uri.password.start;

    free(aor);
    return valid;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_sip_ua_call_from(ov_sip_ua *self, const char *uri,
                             const ov_sip_ua_from *from,
                             const ov_sip_ua_headers *headers,
                             const char *content_type,
                             ov_memory_pointer body) {

    uint64_t id = 0;
    bool secure = false;
    bool is_numeric = false;

    Call *call = NULL;
    AsyncCallReq *req = NULL;

    ov_sip_uri parsed = {0};
    ov_sip_peer peer = {0};

    if (!ov_sip_ua_cast(self) || !uri || !ov_sip_ua_headers_ok(headers) ||
        !from_ok(self, from))
        goto done;

    if (0 == body.length)
        body = (ov_memory_pointer){0};

    if (body.start && !content_type)
        goto done;

    if (self->call_count >= self->config.max_calls)
        goto done;

    if (!parse_uri_numeric(self, uri, &parsed, &peer, &secure, &is_numeric))
        goto done;

    call = calloc(1, sizeof(Call));
    if (!call)
        goto done;

    call->ua = self;
    call->ok_timer = OV_TIMER_INVALID;
    call->state = CALL_CALLING;
    call->cseq = 1;

    if (from && from->user)
        snprintf(call->from_user, sizeof(call->from_user), "%s", from->user);

    if (from && from->display)
        snprintf(call->from_display, sizeof(call->from_display), "%s",
                 from->display);

    if (!ov_sip_random_token(call->local_tag, sizeof(call->local_tag), 16))
        goto done;

    call->id = new_id(self);
    call->next = self->calls;
    self->calls = call;
    self->call_count++;

    if (is_numeric) {
        if (!call_start_for_peer(self, call, uri, secure, headers,
                                 content_type, body, &peer)) {
            call_free(self, call);
            call = NULL;
            goto done;
        }
        id = call->id;
        call = NULL;
        goto done;
    }

    req = calloc(1, sizeof(AsyncCallReq));
    if (!req) {
        call_free(self, call);
        call = NULL;
        goto done;
    }

    req->ua = self;
    req->call_id = call->id;
    req->secure = secure;

    if (headers && headers->count) {
        req->headers = headers_copy(headers);
        if (!req->headers) {
            call_free(self, call);
            call = NULL;
            goto done;
        }
    }
    req->uri = strdup(uri);
    if (!req->uri) {
        call_free(self, call);
        call = NULL;
        goto done;
    }
    if (content_type) {
        req->content_type = strdup(content_type);
        if (!req->content_type) {
            call_free(self, call);
            call = NULL;
            goto done;
        }
    }
    if (body.start && (body.length > 0)) {
        req->body = ov_buffer_create(body.length);
        if (!req->body || !ov_buffer_set(req->body, body.start, body.length)) {
            call_free(self, call);
            call = NULL;
            goto done;
        }
    }

    if (!IMPL_RESOLVE_ASYNC(self->transport, &parsed, req, async_call_done,
                            async_call_cancel)) {
        call_free(self, call);
        call = NULL;
        goto done;
    }

    id = call->id;
    req = NULL;
    call = NULL;

done:
    async_call_req_free(req);
    if (call) {
        ov_sip_message_free(call->invite);
        free(call);
    }

    return id;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_ring(ov_sip_ua *self, uint64_t id, uint16_t code) {

    Call *call = call_of_application(self, id);

    if (!call || (CALL_INCOMING != call->state) || (code <= 100) ||
        (code >= 200))
        return false;

    ov_sip_message *response =
        call_reply(self, call, call->invite_txn, code, NULL, NULL,
                   (ov_memory_pointer){0});

    if (!response)
        return false;

    ov_sip_message_free(response);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_answer(ov_sip_ua *self, uint64_t id,
                           const char *content_type, ov_memory_pointer body) {

    return ov_sip_ua_call_answer_headers(self, id, NULL, content_type, body);
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_answer_headers(ov_sip_ua *self, uint64_t id,
                                   const ov_sip_ua_headers *headers,
                                   const char *content_type,
                                   ov_memory_pointer body) {

    Call *call = call_of_application(self, id);

    if (!call || !ov_sip_ua_headers_ok(headers))
        return false;

    if (0 == body.length)
        body = (ov_memory_pointer){0};

    if (body.start && !content_type)
        return false;

    uint64_t transaction = 0;

    if (0 != call->reinvite_in) {

        transaction = call->reinvite_in;

    } else if (CALL_INCOMING == call->state) {

        transaction = call->invite_txn;

    } else {

        return false;
    }

    /* A re-INVITE which is accepted: its CSeq is taken, and its Contact is
     * the remote target from now on (12.2.2), only once the 200 OK succeeds */
    const ov_sip_message *reinvite =
        (0 != call->reinvite_in)
            ? ov_sip_transactions_get_request(self->transactions, transaction)
            : NULL;

    ov_sip_message *ok =
        call_reply(self, call, transaction, 200, headers, content_type, body);

    if (!ok)
        return false;

    if (reinvite) {
        ov_sip_dialog_accept_request(call->dialog, reinvite);
        ov_sip_dialog_update_target(call->dialog, reinvite);
    }

    if (0 != call->reinvite_in) {
        call->reinvite_in = 0;
    } else {
        call->state = CALL_ANSWERED;
    }

    ok_start(self, call, ok, transaction);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_reject(ov_sip_ua *self, uint64_t id, uint16_t code) {

    return ov_sip_ua_call_reject_headers(self, id, code, NULL);
}

/*----------------------------------------------------------------------------*/

/* The final response of a rejected INVITE or re-INVITE. If it cannot be made
 * with the headers of the application (too many next to the ones of the
 * request), it is sent without: the other side is to get its answer.
 *
 * @return false if there is no response at all */
static bool reject_reply(ov_sip_ua *self, Call *call, uint64_t transaction,
                         uint16_t code, const ov_sip_ua_headers *headers) {

    const ov_memory_pointer none = {0};

    ov_sip_message *response =
        call_reply(self, call, transaction, code, headers, NULL, none);

    if (!response && headers && (0 != headers->count)) {

        response = call_reply(self, call, transaction, code, NULL, NULL, none);

        if (response)
            ov_log_warning("%u sent without the headers of the application",
                           (unsigned)code);
    }

    if (!response)
        return false;

    ov_sip_message_free(response);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_reject_headers(ov_sip_ua *self, uint64_t id,
                                   uint16_t code,
                                   const ov_sip_ua_headers *headers) {

    Call *call = call_of_application(self, id);

    if (!call || (code < 300) || (code > 699) ||
        !ov_sip_ua_headers_ok(headers))
        return false;

    if (0 != call->reinvite_in) {

        uint64_t transaction = call->reinvite_in;
        call->reinvite_in = 0;

        return reject_reply(self, call, transaction, code, headers);
    }

    if (CALL_INCOMING != call->state)
        return false;

    bool sent = reject_reply(self, call, call->invite_txn, code, headers);

    call_free(self, call);

    return sent;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_hangup(ov_sip_ua *self, uint64_t id) {

    Call *call = call_of_application(self, id);

    if (!call)
        return false;

    switch (call->state) {

    case CALL_INCOMING:
        return ov_sip_ua_call_reject(self, id, 603);

    case CALL_CALLING:

        /* CANCEL with the first provisional response (9.1) */

        call->silent = true;
        call->cancel = true;
        return true;

    case CALL_EARLY:

        call->silent = true;
        call->cancel = true;
        send_cancel(self, call);
        return true;

    case CALL_ANSWERED:

        /* No BYE before the ACK (15) */

        call->silent = true;
        call->bye_pending = true;
        return true;

    case CALL_ESTABLISHED:

        call->silent = true;

        call_bye(self, call);
        return true;

    default:
        return false;
    }
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_call_reinvite(ov_sip_ua *self, uint64_t id,
                             const char *content_type, ov_memory_pointer body) {

    Call *call = call_of_application(self, id);

    if (!call || (CALL_ESTABLISHED != call->state) || !call->dialog)
        return false;

    if ((0 != call->reinvite_out) || call->reinvite_lookup ||
        call->reinvite_ok || (0 != call->reinvite_in) || call->ok)
        return false;

    if (0 == body.length)
        body = (ov_memory_pointer){0};

    if (body.start && !content_type)
        return false;

    ov_sip_peer peer = {0};

    char *hop = ov_sip_dialog_next_hop(call->dialog);
    if (!hop)
        return false;

    ov_sip_uri parsed_hop = {0};
    if (!ov_sip_uri_parse_string(hop, &parsed_hop) || !parsed_hop.sip) {
        free(hop);
        return false;
    }

    const bool numeric = ov_sip_transport_resolve_numeric(
        self->transport, &parsed_hop, &peer);

    if (!numeric || (0 != call->ack_lookups)) {
        AsyncDialogSend *ctx = calloc(1, sizeof(AsyncDialogSend));
        if (!ctx) {
            free(hop);
            return false;
        }
        ctx->ua = self;
        ctx->call_id = id;
        ctx->kind = ASYNC_DIALOG_REINVITE;
        if (content_type) {
            ctx->content_type = strdup(content_type);
            if (!ctx->content_type) {
                async_dialog_send_free(ctx);
                free(hop);
                return false;
            }
        }
        if (body.start && (body.length > 0)) {
            ctx->body = ov_buffer_create(body.length);
            if (!ctx->body ||
                !ov_buffer_set(ctx->body, body.start, body.length)) {
                async_dialog_send_free(ctx);
                free(hop);
                return false;
            }
        }
        if (numeric) {
            free(hop);
            deferred_add(call, ctx, true, &peer);
            call->reinvite_lookup = true;
            return true;
        }
        bool queued = IMPL_RESOLVE_ASYNC_PEER(
            self->transport, &parsed_hop, ctx, async_dialog_send_done,
            async_dialog_send_cancel);
        free(hop);
        if (!queued)
            async_dialog_send_free(ctx);
        call->reinvite_lookup = queued;
        return queued;
    }

    free(hop);

    Spec spec = {.method = OV_SIP_METHOD_INVITE,
                 .contact = true,
                 .allow = true,
                 .content_type = content_type,
                 .body = body};

    ov_sip_message *msg =
        dialog_request_for_peer(self, call->dialog, &spec, &peer);

    if (!msg)
        return false;

    call->reinvite_out = transact(self, &msg, &peer, PENDING_REINVITE, id, 0, NULL);

    ov_sip_message_free(msg);

    return (0 != call->reinvite_out);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REQUESTS OF EXTENSIONS
 *
 *      ------------------------------------------------------------------------
 */

/* Compose and send a request within the dialog of a call to a peer which is
 * resolved */
static bool request_send(ov_sip_ua *self, Call *call, const char *method,
                         const ov_sip_ua_headers *headers,
                         const char *content_type, ov_memory_pointer body,
                         uint64_t request, const ov_sip_peer *peer) {

    ov_sip_peer p = *peer;

    /* (REFER and NOTIFY establish or refresh a target: a Contact, 6665 4.1.1,
     * 3515 2.4.1) */

    Spec spec = {.method = method,
                 .contact = true,
                 .content_type = content_type,
                 .body = body,
                 .headers = headers};

    ov_sip_message *msg = dialog_request_for_peer(self, call->dialog, &spec, &p);

    if (!msg)
        return false;

    uint64_t pending = transact(self, &msg, &p, PENDING_REQUEST, call->id, 0,
                                NULL);
    ov_sip_message_free(msg);

    Pending *pend = pending_find(self, pending);
    if (pend)
        pend->request = request;

    return (0 != pending);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_sip_ua_call_request(ov_sip_ua *self, uint64_t id,
                                const char *method,
                                const ov_sip_ua_headers *headers,
                                const char *content_type,
                                ov_memory_pointer body) {

    if (!ov_sip_ua_cast(self) || !method)
        return 0;

    const char *methods[] = {OV_SIP_METHOD_INFO, OV_SIP_METHOD_NOTIFY,
                             OV_SIP_METHOD_REFER, OV_SIP_METHOD_MESSAGE};
    const char *known = NULL;

    for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++)
        if (0 == strcmp(method, methods[i]))
            known = methods[i];

    if (!known || !ov_sip_ua_headers_ok(headers))
        return 0;

    Call *call = call_of_application(self, id);

    if (!call || (CALL_ESTABLISHED != call->state) || !call->dialog)
        return 0;

    if (0 == body.length)
        body = (ov_memory_pointer){0};

    if (body.start && !content_type)
        return 0;

    uint64_t request = new_id(self);

    char *hop = ov_sip_dialog_next_hop(call->dialog);
    if (!hop)
        return 0;

    ov_sip_uri parsed_hop = {0};
    ov_sip_peer peer = {0};

    if (!ov_sip_uri_parse_string(hop, &parsed_hop) || !parsed_hop.sip) {
        free(hop);
        return 0;
    }

    const bool numeric = ov_sip_transport_resolve_numeric(
        self->transport, &parsed_hop, &peer);

    if (numeric && (0 == call->ack_lookups)) {

        free(hop);
        return request_send(self, call, known, headers, content_type, body,
                            request, &peer)
                   ? request
                   : 0;
    }

    AsyncDialogSend *ctx = calloc(1, sizeof(AsyncDialogSend));
    if (!ctx)
        goto error;

    ctx->ua = self;
    ctx->call_id = id;
    ctx->kind = ASYNC_DIALOG_REQUEST;
    ctx->method = known;
    ctx->request = request;

    if (headers && (0 < headers->count) &&
        !(ctx->headers = headers_copy(headers)))
        goto error;

    if (content_type && !(ctx->content_type = strdup(content_type)))
        goto error;

    if (body.start) {
        ctx->body = ov_buffer_create(body.length);
        if (!ctx->body || !ov_buffer_set(ctx->body, body.start, body.length))
            goto error;
    }

    if (numeric)
        deferred_add(call, ctx, true, &peer);
    else if (!IMPL_RESOLVE_ASYNC_PEER(self->transport, &parsed_hop, ctx,
                                      async_dialog_send_done,
                                      async_dialog_send_cancel))
        goto error;

    free(hop);
    return request;

error:
    async_dialog_send_free(ctx);
    free(hop);
    return 0;
}

/*----------------------------------------------------------------------------*/

const ov_sip_peer *ov_sip_ua_request_source(const ov_sip_ua *self) {

    if (!ov_sip_ua_cast(self))
        return NULL;

    return self->request_source;
}

/*----------------------------------------------------------------------------*/

const ov_sip_dialog *ov_sip_ua_call_dialog(const ov_sip_ua *self,
                                           uint64_t id) {

    if (!ov_sip_ua_cast(self))
        return NULL;

    for (Call *call = self->calls; call; call = call->next) {

        if ((call->id == id) && !call->silent &&
            (CALL_ESTABLISHED == call->state))
            return call->dialog;
    }

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      OPTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool send_options_for_peer(ov_sip_ua *self, uint64_t id, const char *uri,
                                  bool secure, ov_sip_peer *peer) {

    bool ok = false;
    char *from = NULL;
    char *to = NULL;
    ov_sip_message *msg = NULL;

    char tag[IMPL_TOKEN_SIZE] = {0};
    char call_id[IMPL_TOKEN_SIZE + OV_HOST_NAME_MAX] = {0};

    if (!ov_sip_random_token(tag, sizeof(tag), 16) ||
        !call_id_create(self, call_id, sizeof(call_id)) ||
        !identity(self, secure, tag, NULL, NULL, &from, NULL))
        goto done;

    to = format("<%s>", uri);
    if (!to)
        goto done;

    Spec spec = {.method = OV_SIP_METHOD_OPTIONS,
                 .uri = uri,
                 .from = from,
                 .to = to,
                 .call_id = call_id,
                 .cseq = 1,
                 .contact = true,
                 .secure = secure};

    msg = compose(self, &spec, peer);
    if (!msg)
        goto done;

    ok = (0 != transact(self, &msg, peer, PENDING_OPTIONS, id, 0, NULL));

done:
    free(from);
    free(to);
    ov_sip_message_free(msg);
    return ok;
}

typedef struct {
    ov_sip_ua *ua;
    uint64_t req_id;
    char *uri;
    bool secure;
} AsyncOptionsReq;

static void async_options_free(AsyncOptionsReq *req) {
    if (!req)
        return;
    free(req->uri);
    free(req);
}

static void async_options_cancel(void *userdata) {
    async_options_free(userdata);
}

static void async_options_done(void *userdata, bool ok,
                               const ov_sip_peer *peer) {

    AsyncOptionsReq *req = userdata;
    if (!req)
        return;

    ov_sip_ua *self = req->ua;
    if (!ov_sip_ua_cast(self) || self->freed) {
        async_options_free(req);
        return;
    }

    ua_enter(self);

    bool sent = false;
    if (ok && peer) {
        ov_sip_peer p = *peer;
        sent = send_options_for_peer(self, req->req_id, req->uri, req->secure,
                                     &p);
    }

    if (!sent && self->config.callbacks.options) {
        self->config.callbacks.options(self->config.callbacks.userdata,
                                       req->req_id, IMPL_CODE_UNREACHABLE,
                                       NULL);
    }

    async_options_free(req);
    ua_leave(self);
}

uint64_t ov_sip_ua_options(ov_sip_ua *self, const char *uri) {

    uint64_t id = 0;
    bool secure = false;
    bool is_numeric = false;

    ov_sip_uri parsed = {0};
    ov_sip_peer peer = {0};

    if (!ov_sip_ua_cast(self) || !uri)
        return 0;

    if (!parse_uri_numeric(self, uri, &parsed, &peer, &secure, &is_numeric))
        return 0;

    id = new_id(self);

    if (is_numeric) {
        if (!send_options_for_peer(self, id, uri, secure, &peer))
            return 0;
        return id;
    }

    AsyncOptionsReq *req = calloc(1, sizeof(AsyncOptionsReq));
    if (!req)
        return 0;

    req->ua = self;
    req->req_id = id;
    req->secure = secure;
    req->uri = strdup(uri);
    if (!req->uri ||
        !IMPL_RESOLVE_ASYNC(self->transport, &parsed, req,
                            async_options_done, async_options_cancel)) {
        async_options_free(req);
        return 0;
    }

    return id;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TRANSPORT
 *
 *      ------------------------------------------------------------------------
 */

static void transport_message(void *userdata, ov_sip_message *msg,
                              const ov_sip_peer *source) {

    ov_sip_ua *self = ov_sip_ua_cast(userdata);

    if (self && msg) {

        ua_enter(self);

        /* A response with more than one Via is not for this side
         * (8.1.3.3) */

        bool drop = false;

        if (ov_sip_message_is_response(msg)) {

            ov_sip_value_iterator iter = {0};
            ov_memory_pointer item = {0};

            size_t count = 0;

            while (ov_sip_message_value_next(msg, OV_SIP_VIA, &iter, &item))
                count++;

            drop = (1 != count) || ov_sip_value_iterator_malformed(&iter);
        }

        if (!drop)
            ov_sip_transactions_receive(self->transactions, msg, source);

        ua_leave(self);
    }

    ov_sip_message_free(msg);
}

/*----------------------------------------------------------------------------*/

static void transport_closed(void *userdata, const ov_sip_peer *peer) {

    ov_sip_ua *self = ov_sip_ua_cast(userdata);

    if (self) {
        ua_enter(self);

        /* (without a connection id it was never open) */

        for (Pending *p = self->pending; p && peer && peer->connection;
             p = p->next) {

            if (p->big && (p->udp.port == peer->port) &&
                (OV_SIP_TRANSPORT_TCP == peer->transport) &&
                (0 == strcasecmp(p->udp.host, peer->host)))
                p->delivered = true;
        }

        ov_sip_transactions_peer_closed(self->transactions, peer);
        ua_leave(self);
    }
}

/*----------------------------------------------------------------------------*/

static bool transactions_send(void *userdata, const ov_sip_message *msg,
                              ov_sip_peer *peer) {

    ov_sip_ua *self = ov_sip_ua_cast(userdata);
    if (!self)
        return false;

    if (ov_sip_message_is_response(msg))
        return ov_sip_transport_send_response(self->transport, msg, peer);

    return IMPL_TRANSPORT_SEND(self->transport, msg, peer);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_sip_ua *ov_sip_ua_cast(const void *self) {

    if (!self)
        return NULL;

    if (ov_magic_u16(self) == OV_SIP_UA_MAGIC_BYTE)
        return (ov_sip_ua *)self;

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool name_is_safe(const char *name) {

    for (const unsigned char *c = (const unsigned char *)name; *c; c++) {

        if ((*c < 0x20) || (0x7f == *c) || ('"' == *c) || ('\\' == *c) ||
            ('<' == *c) || ('>' == *c))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_sip_ua *ov_sip_ua_create(ov_sip_ua_config config) {

    ov_sip_ua *self = NULL;

    if (!config.loop || (0 == config.user[0]) || (0 == config.domain[0]))
        goto error;

    config.user[OV_SIP_UA_NAME_MAX - 1] = 0;
    config.domain[OV_HOST_NAME_MAX - 1] = 0;
    config.display[OV_SIP_UA_NAME_MAX - 1] = 0;
    config.user_agent[OV_SIP_UA_NAME_MAX - 1] = 0;
    config.auth.user[OV_SIP_UA_NAME_MAX - 1] = 0;
    config.auth.password[OV_SIP_UA_NAME_MAX - 1] = 0;
    config.auth.realm[OV_SIP_UA_NAME_MAX - 1] = 0;

    for (size_t i = 0; i < OV_SIP_UA_CHALLENGERS_MAX; i++)
        config.auth.challengers[i][OV_HOST_NAME_MAX - 1] = 0;

    /* The address of record is to be a URI, the names are written into
     * the header as they are */

    char *aor = format("sip:%s@%s", config.user, config.domain);
    ov_sip_uri uri = {0};

    bool valid = aor && ov_sip_uri_parse_string(aor, &uri) && uri.user.start &&
                 (uri.host.length < OV_HOST_NAME_MAX);

    char domain_host[OV_HOST_NAME_MAX] = {0};
    if (valid)
        memcpy(domain_host, uri.host.start, uri.host.length);

    free(aor);

    if (!valid || !name_is_safe(config.display) ||
        !name_is_safe(config.user_agent)) {
        ov_log_error("SIP: user, domain, display or user agent are not valid");
        goto error;
    }

    if (0 == config.max_calls)
        config.max_calls = IMPL_MAX_CALLS_DEFAULT;

    if (0 == config.register_retry_sec)
        config.register_retry_sec = IMPL_REGISTER_RETRY_DEFAULT;

    self = calloc(1, sizeof(ov_sip_ua));
    if (!self)
        goto error;

    self->magic_byte = OV_SIP_UA_MAGIC_BYTE;
    memcpy(self->domain_host, domain_host, sizeof(domain_host));

    config.transport.loop = config.loop;
    config.transport.callbacks.userdata = self;
    config.transport.callbacks.message = transport_message;
    config.transport.callbacks.closed = transport_closed;

    /* A request too big for UDP is sent over UDP, if no connection is opened:
     * before its transaction times out (64 * T1), and while there is some time
     * left for the answer */

    if (0 == config.transport.connect_timeout_usec) {

        const uint64_t t1 = config.timer.t1_usec ? config.timer.t1_usec
                                                 : OV_SIP_TIMER_T1_USEC;

        config.transport.connect_timeout_usec =
            (t1 < IMPL_CONNECT_TIMEOUT_MAX_USEC / 32)
                ? 32 * t1
                : IMPL_CONNECT_TIMEOUT_MAX_USEC;
    }

    self->config = config;

    ov_sip_timer_init(&self->timer, config.loop, self, timer_wake);

    self->transport = ov_sip_transport_create(config.transport);
    if (!self->transport)
        goto error;

    self->transactions =
        ov_sip_transactions_create((ov_sip_transactions_config){
            .loop = config.loop,
            .timer = {.t1_usec = config.timer.t1_usec,
                      .t2_usec = config.timer.t2_usec,
                      .t4_usec = config.timer.t4_usec,
                      .d_usec = config.timer.d_usec},
            .max = config.max_transactions,
            .max_per_source = config.max_transactions_per_source,
            .transport = {.userdata = self, .send = transactions_send},
            .tu = {.userdata = self,
                   .request = tu_request,
                   .response = tu_response,
                   .error = tu_error}});

    if (!self->transactions)
        goto error;

    OPENSSL_cleanse(config.auth.password, sizeof(config.auth.password));
    return self;

error:
    OPENSSL_cleanse(config.auth.password, sizeof(config.auth.password));
    ov_sip_ua_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void ua_release(ov_sip_ua *self) {

    ov_sip_timer_clear(&self->timer);

    while (self->calls)
        call_free(self, self->calls);

    while (self->registrations)
        registration_free(self, self->registrations);

    while (self->pending)
        pending_remove(self, self->pending->id);

    /* (the transport frees them with their lookups, maybe later) */

    for (Unwanted *u = self->unwanted; u; u = u->next)
        u->ua = NULL;

    self->transactions = ov_sip_transactions_free(self->transactions);
    self->transport = ov_sip_transport_free(self->transport);

    OPENSSL_cleanse(self->config.auth.password,
                    sizeof(self->config.auth.password));
    self->magic_byte = 0;
    free(self);
}

/*----------------------------------------------------------------------------*/

ov_sip_ua *ov_sip_ua_free(ov_sip_ua *self) {

    if (!ov_sip_ua_cast(self))
        return self;

    self->freed = true;
    self->magic_byte = 0;

    if (self->depth > 0)
        return NULL;

    ua_release(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_sip_ua_local(const ov_sip_ua *self, ov_sip_transport_type type,
                     char *host, size_t size, uint16_t *port) {

    if (!ov_sip_ua_cast(self))
        return false;

    return ov_sip_transport_sent_by(self->transport, type, host, size, port);
}

/*----------------------------------------------------------------------------*/

size_t ov_sip_ua_calls(const ov_sip_ua *self) {

    if (!ov_sip_ua_cast(self))
        return 0;

    return self->call_count;
}
