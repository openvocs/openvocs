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
        @file           ov_sip_transaction.h
        @author         Markus Töpfer

        @date           2026-12-10

        Transaction layer of SIP (RFC 3261 section 17, with the corrections
        of RFC 6026 for the INVITE transactions):

            INVITE client transaction           17.1.1
            non-INVITE client transaction       17.1.2
            INVITE server transaction           17.2.1
            non-INVITE server transaction       17.2.2

        with retransmissions over unreliable transports, the timers A to M,
        the matching of messages to transactions (17.1.3, 17.2.3, with the
        rules for requests of RFC 2543 elements, which have no branch with
        the magic cookie) and the ACK for a final response which is no 2xx.

        The layer is between a transport, which it sends messages with
        (config.transport.send) and which hands over each message received
        (ov_sip_transactions_receive), and the transaction user (TU) above,
        which starts client transactions, answers server transactions and
        is called back (config.tu).

        NOT done by a transaction, but by the TU (RFC 3261 13, 6026):
        the ACK for a 2xx and the retransmission of a 2xx to an INVITE.

        Transactions are identified by an id, which is never used again.
        All functions are to be called by the thread of the event loop.
        The callbacks MAY call any function of the layer, but
        ov_sip_transactions_free.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_transaction_h
#define ov_sip_transaction_h

#include <ov_net/ov_event_loop.h>

#include "ov_sip_header.h"
#include "ov_sip_transport.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

#define OV_SIP_TIMER_T1_USEC (500 * 1000)      /**< RFC 3261 Timer T1 (500 ms) */
#define OV_SIP_TIMER_T2_USEC (4 * 1000 * 1000) /**< RFC 3261 Timer T2 (4 s) */
#define OV_SIP_TIMER_T4_USEC (5 * 1000 * 1000) /**< RFC 3261 Timer T4 (5 s) */
#define OV_SIP_TIMER_D_USEC (32 * 1000 * 1000) /**< RFC 3261 Timer D (32 s) */

/** Default maximum number of concurrent transactions. */
#define OV_SIP_TRANSACTIONS_MAX_DEFAULT 4096

/*----------------------------------------------------------------------------*/

/** Opaque SIP transaction layer handle. */
typedef struct ov_sip_transactions ov_sip_transactions;

/*----------------------------------------------------------------------------*/

/** State of a SIP client or server transaction (RFC 3261 / RFC 6026). */
typedef enum {

    OV_SIP_TRANSACTION_NONE = 0,   /**< No such transaction */
    OV_SIP_TRANSACTION_CALLING,    /**< INVITE client calling */
    OV_SIP_TRANSACTION_TRYING,     /**< Non-INVITE client/server trying */
    OV_SIP_TRANSACTION_PROCEEDING, /**< Proceeding (provisional received/sent) */
    OV_SIP_TRANSACTION_ACCEPTED,   /**< INVITE client/server accepted (RFC 6026) */
    OV_SIP_TRANSACTION_COMPLETED,  /**< Final response received/sent */
    OV_SIP_TRANSACTION_CONFIRMED   /**< INVITE server confirmed (ACK received) */

} ov_sip_transaction_state;

/*----------------------------------------------------------------------------*/

/** Failure cause reported for a SIP transaction. */
typedef enum {

    /** No response in time (Timer B/F) or no ACK for non-2xx (Timer H). */
    OV_SIP_TRANSACTION_TIMEOUT = 1,

    /** Transport failed to send the message or connection closed. */
    OV_SIP_TRANSACTION_TRANSPORT_ERROR,

    /** The time for the final response of an INVITE which was answered
        provisionally ran out: 360*T1 (180 s) after the last provisional
        response (Timer C). The transaction STILL EXISTS.

        Client: the TU is to send a CANCEL (RFC 3261 9.1). Any final
        response is passed on for another 64*T1, then the transaction is
        gone with OV_SIP_TRANSACTION_TIMEOUT.

        Server: the TU is to answer with a final response (e.g. 480)
        within the callback. The transaction is dropped without a response
        otherwise. */
    OV_SIP_TRANSACTION_EXPIRED

} ov_sip_transaction_error;

/*----------------------------------------------------------------------------*/

/** A message which is sent again and again (until it is answered) fails with
    this number of times it could not be sent, one after the other. */
#define OV_SIP_SEND_FAILURES_MAX 3

/** Configuration for creating an ov_sip_transactions layer. */
typedef struct {

    ov_event_loop *loop; /**< Event loop driving transaction timers */

    /** Custom RFC 3261 timer values (0 selects RFC defaults). */
    struct {

        uint64_t t1_usec; /**< Base RTT estimate T1 in microseconds */
        uint64_t t2_usec; /**< Maximum retransmit interval T2 in microseconds */
        uint64_t t4_usec; /**< Maximum network message lifetime T4 in usec */
        uint64_t d_usec;  /**< INVITE client completed wait Timer D in usec */

    } timer; /**< Custom RFC 3261 timer values */

    /** Maximum concurrent transactions (0 for OV_SIP_TRANSACTIONS_MAX_DEFAULT).
        1/8 of them is for client transactions only. */
    size_t max;

    /** Maximum concurrent server transactions of one source address (IP,
        any port): 0 (the default) or max or more for no limit of its own.
        A request beyond it is answered with 503 without a transaction, as
        one beyond max. Set (e.g. max / 8), it keeps a flood of requests of
        one address (each transaction lives up to 32 s) from taking every
        slot; requests with spoofed source addresses of many addresses
        (UDP) are not stopped by it. Not set by default: behind a proxy
        all requests come from one address. */
    size_t max_per_source;

    /** Lower-layer transport send callback. */
    struct {

        void *userdata; /**< Opaque userdata for transport.send */

        /** Send a SIP request or response to peer (mandatory). */
        bool (*send)(void *userdata, const ov_sip_message *msg,
                     ov_sip_peer *peer);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } transport; /**< Lower-layer transport send callback */

    /** Upper-layer transaction user (TU) callbacks. */
    struct {

        void *userdata; /**< Opaque userdata for TU callbacks */

        /** New request (or 2xx ACK with transaction 0) received (mandatory). */
        void (*request)(void *userdata, uint64_t transaction,
                        const ov_sip_message *request,
                        const ov_sip_peer *source);

        /** Response received for a client transaction (mandatory). */
        void (*response)(void *userdata, uint64_t transaction, void *context,
                         const ov_sip_message *response,
                         const ov_sip_peer *source);

        /** Transaction failed due to timeout or transport error (mandatory).
            Called for client transactions and for server transactions of an
            INVITE. The transaction is gone already, but for
            OV_SIP_TRANSACTION_EXPIRED. */
        void (*error)(void *userdata, uint64_t transaction, void *context,
                      bool client, ov_sip_transaction_error error);

        /** For later versions, MUST be 0. */
        void (*reserved[4])(void);

    } tu; /**< Upper-layer transaction user callbacks */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_transactions_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a SIP transaction layer instance. */
ov_sip_transactions *
ov_sip_transactions_create(ov_sip_transactions_config config);

/**
        Free the layer with all of its transactions, without any callback.
*/
ov_sip_transactions *ov_sip_transactions_free(ov_sip_transactions *self);

/** Safely cast an opaque pointer to ov_sip_transactions. */
ov_sip_transactions *ov_sip_transactions_cast(const void *self);

/** Number of transactions which exist */
size_t ov_sip_transactions_count(const ov_sip_transactions *self);

/*
 *      ------------------------------------------------------------------------
 *
 *      CLIENT
 *
 *      ------------------------------------------------------------------------
 */

/**
        Start a client transaction: send a request and wait for its
        responses.

        @param self     transaction layer instance
        @param request  a complete (parsed) request which is no ACK, its
                        topmost Via MUST have a branch which starts with
                        the magic cookie and is unique. It is copied.
        @param peer     where to send the request to
        @param context  handed over with each callback for the
                        transaction

        @return the id of the transaction, 0 on error (nothing was sent,
        no callback will be called)
*/
uint64_t ov_sip_transactions_request(ov_sip_transactions *self,
                                     const ov_sip_message *request,
                                     const ov_sip_peer *peer, void *context);

/*
 *      ------------------------------------------------------------------------
 *
 *      SERVER
 *
 *      ------------------------------------------------------------------------
 */

/**
        Hand over a message received by the transport.

        A response is passed to its client transaction (and from there to
        the TU), one without transaction is dropped. A request is passed
        to its server transaction if it is a retransmission, a new one
        creates a server transaction and is passed to the TU.

        @param self     transaction layer instance
        @param msg      a valid message (ov_sip_message_validate), it is
                        not kept
        @param source   where it was received from

        @return false if the message was not consumed: invalid, or a
        response without transaction
*/
bool ov_sip_transactions_receive(ov_sip_transactions *self,
                                 const ov_sip_message *msg,
                                 const ov_sip_peer *source);

/**
        Answer the request of a server transaction.

        The response is retransmitted by the transaction as RFC 3261
        requires. A 2xx to an INVITE is sent once with each call, within
        64*T1 after the first one: its retransmission until the ACK is
        up to the TU.

        An INVITE is to be answered finally within 360*T1 (180 s). Each
        provisional response starts this time anew, up to 4*360*T1
        (12 minutes) after the INVITE was received. The TU is told with
        OV_SIP_TRANSACTION_EXPIRED when it ran out.

        @param self             transaction layer instance
        @param transaction      id of the server transaction
        @param response         a complete (parsed) response for the
                                request of the transaction, it is copied

        @return false without such a transaction, if the transaction was
        answered finally already, or if the response could not be sent. An
        INVITE is still there then and may be answered again. A final
        response to it over UDP is sent again, as one which is lost: true.
*/
bool ov_sip_transactions_respond(ov_sip_transactions *self,
                                 uint64_t transaction,
                                 const ov_sip_message *response);

/**
        The server transaction of the INVITE (or other request) a CANCEL
        is for (RFC 3261 9.2): the one with the Request-URI, Call-ID, To,
        From, CSeq number and topmost Via of the CANCEL.

        @return its id, 0 if there is none
*/
uint64_t ov_sip_transactions_find_cancelled(const ov_sip_transactions *self,
                                            const ov_sip_message *cancel);

/*
 *      ------------------------------------------------------------------------
 *
 *      BOTH
 *
 *      ------------------------------------------------------------------------
 */

/** State of a transaction, OV_SIP_TRANSACTION_NONE if there is none */
ov_sip_transaction_state
ov_sip_transactions_state(const ov_sip_transactions *self,
                          uint64_t transaction);

/**
        The request of a transaction (the one sent by a client
        transaction, the one received by a server transaction), valid
        until the transaction is gone: copy what is to be kept.
*/
const ov_sip_message *
ov_sip_transactions_get_request(const ov_sip_transactions *self,
                                uint64_t transaction);

/**
        Where the request of a transaction was sent to / received from.
*/
bool ov_sip_transactions_get_peer(const ov_sip_transactions *self,
                                  uint64_t transaction, ov_sip_peer *out);

/**
        Whether a server transaction was answered with a provisional
        response by the TU only (or not at all): it can be cancelled.
*/
bool ov_sip_transactions_is_pending(const ov_sip_transactions *self,
                                    uint64_t transaction);

/**
        The INVITE of a client transaction was cancelled (CANCEL was sent): it
        waits for its final response for 64*T1 from now on (RFC 3261 9.1),
        whatever provisional responses there are, and fails with
        OV_SIP_TRANSACTION_TIMEOUT then.

        @return false if there is no such transaction in Calling or Proceeding
*/
bool ov_sip_transactions_cancelled(ov_sip_transactions *self,
                                   uint64_t transaction);

/**
        Drop a transaction without any callback: nothing is sent or
        received for it any more.
*/
bool ov_sip_transactions_drop(ov_sip_transactions *self, uint64_t transaction);

/**
        The connection to a peer was lost: each client transaction which
        waits for a response over it fails with
        OV_SIP_TRANSACTION_TRANSPORT_ERROR (RFC 3261 8.1.3.1).
*/
void ov_sip_transactions_peer_closed(ov_sip_transactions *self,
                                     const ov_sip_peer *peer);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_transaction_h */
