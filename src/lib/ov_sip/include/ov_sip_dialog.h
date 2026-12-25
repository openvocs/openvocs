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
        @file           ov_sip_dialog.h
        @author         Markus Töpfer

        @date           2026-12-10

        The state of a dialog (RFC 3261 section 12): what is needed to
        create the requests within it, and to find the dialog of a
        message.

        A dialog is plain data here. Who creates it when, and what
        ends it, is up to the user agent (ov_sip_ua).

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_dialog_h
#define ov_sip_dialog_h

#include "ov_sip_header.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** State of a SIP dialog (RFC 3261 section 12). */
typedef struct {

    char *call_id;         /**< Dialog Call-ID */
    char *local_tag;       /**< Local tag (empty string for RFC 2543 peers) */
    char *remote_tag;      /**< Remote tag (empty string for RFC 2543 peers) */

    /** Value of From for local requests, including local tag. */
    char *local;
    /** Value of To for local requests, including remote tag. */
    char *remote;

    /** URI of the remote Contact target. */
    char *remote_target;

    /** Route set in transmission order (each entry is a Route header value). */
    char **route;
    /** Number of entries in route. */
    size_t routes;

    /** Local CSeq number (0 if not used yet). */
    uint32_t local_cseq;

    /** Last remote CSeq number received. */
    uint32_t remote_cseq;
    /** Whether remote_cseq has been initialized. */
    bool remote_cseq_set;

    /** Whether the dialog-creating request used a sips URI. */
    bool secure;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_dialog;

/*----------------------------------------------------------------------------*/

/**
        The dialog of the side which sent the request (12.1.2).

        @param request  the request sent (INVITE)
        @param response a response to it with a Contact: a 2xx, or a
                        provisional one with a To tag
*/
ov_sip_dialog *ov_sip_dialog_create_uac(const ov_sip_message *request,
                                        const ov_sip_message *response);

/**
        The dialog of the side which received the request (12.1.1).

        @param request      the request received (INVITE), with a Contact
        @param local_tag    the tag of To within the responses
*/
ov_sip_dialog *ov_sip_dialog_create_uas(const ov_sip_message *request,
                                        const char *local_tag);

/** Free a dialog and all its owned strings. */
ov_sip_dialog *ov_sip_dialog_free(ov_sip_dialog *self);

/*----------------------------------------------------------------------------*/

/**
        Whether a message is one of the dialog: the Call-ID, and the tags
        of From and To (12.2.2, 12.2.1.2). A request is one received from
        the other side, a response is one for a request of this side.
*/
bool ov_sip_dialog_matches(const ov_sip_dialog *self,
                           const ov_sip_message *msg);

/**
        Check a request received within the dialog (12.2.2) without
        changing the dialog: whether its CSeq is in order.

        A CSeq lower than (or, but for ACK and CANCEL, equal to) the one
        of the last request accepted is an error (500).

        Nothing is taken from the request: once it is accepted (it was
        answered, or authenticated, or is otherwise known to come from the
        other side) its CSeq is taken with ov_sip_dialog_accept_request,
        the remote target of a re-INVITE with ov_sip_dialog_update_target
        once it is answered with 2xx. A request of anybody else (who knows
        the Call-ID and the tags) cannot move the CSeq to its end (2^31-1:
        each request of the other side gets 500 from then on), and a
        re-INVITE which is rejected does not move the remote target.

        @param self     dialog to check against
        @param request  in-dialog request received
        @param code     (optional) the status to answer with, 0 if the
                        request is fine
*/
bool ov_sip_dialog_verify_request(const ov_sip_dialog *self,
                                  const ov_sip_message *request,
                                  uint16_t *code);

/**
        Take the CSeq of a request which was accepted as the remote
        sequence number, if it is higher than the one there (12.2.2).
        See ov_sip_dialog_verify_request.

        @return false on invalid input
*/
bool ov_sip_dialog_accept_request(ov_sip_dialog *self,
                                  const ov_sip_message *request);

/**
        Check a request received within the dialog (12.2.2) and take it
        at once: ov_sip_dialog_verify_request, and if the request is fine
        ov_sip_dialog_accept_request and, for an INVITE,
        ov_sip_dialog_update_target.

        Prefer ov_sip_dialog_verify_request: this one takes the CSeq and
        the target of a request before it is known whether it is accepted.

        ACK and CANCEL are not to be checked here: they have the CSeq of
        their INVITE.

        @param self     dialog to check against
        @param request  in-dialog request received
        @param code     (optional) the status to answer with, 0 if the
                        request is fine
*/
bool ov_sip_dialog_check_request(ov_sip_dialog *self,
                                 const ov_sip_message *request,
                                 uint16_t *code);

/**
        Set the remote target to the Contact of a message: of the 2xx of
        a target refresh request (re-INVITE). A message without Contact
        changes nothing.
*/
bool ov_sip_dialog_update_target(ov_sip_dialog *self,
                                 const ov_sip_message *msg);

/*----------------------------------------------------------------------------*/

/**
        The Request-URI of a request within the dialog (12.2.1.1): the
        remote target, or the first URI of the route set if that one is
        a strict router.

        @return the URI, to be freed
*/
char *ov_sip_dialog_request_uri(const ov_sip_dialog *self);

/**
        The URI a request within the dialog is to be sent to: the first
        one of the route set, the remote target without route set.

        @return the URI, to be freed
*/
char *ov_sip_dialog_next_hop(const ov_sip_dialog *self);

/**
        Add Route, From, To, Call-ID and CSeq of a request within the
        dialog to a message.

        @param self     dialog providing headers and route set
        @param msg      outgoing request message being composed
        @param method   method of the request
        @param cseq     in: the sequence number to use (ACK and CANCEL:
                        the one of their INVITE), 0 for the next one of
                        the dialog. out: the one used.
*/
bool ov_sip_dialog_add_header(ov_sip_dialog *self, ov_sip_message *msg,
                              const char *method, uint32_t *cseq);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_dialog_h */
