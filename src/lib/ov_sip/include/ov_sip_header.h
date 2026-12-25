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
        @file           ov_sip_header.h
        @author         Markus Töpfer

        @date           2026-12-10

        Syntax of what is inside of a SIP message (RFC 3261 section 19, 20
        and 25): SIP and SIPS URIs, the values of the header fields the
        layers above work with (Via, From, To, Contact, Route,
        Record-Route, CSeq, Call-ID, ...), parameters, lists of values and
        the compact forms of the header names.

        Everything parsed is a view into the bytes parsed (ov_memory_pointer),
        nothing is copied or allocated: a parsed item is valid as long as
        the message (or string) it was parsed from.

        Composing of messages is found here too: responses built from a
        request (8.2.6) and the completion of a message with Content-Length
        and body.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_header_h
#define ov_sip_header_h

#include <stdbool.h>
#include <stdint.h>

#include "ov_sip_pointer.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** SIP protocol version 2.0. */
#define OV_SIP_VERSION ((ov_sip_version){.major = 2, .minor = 0})

#define OV_SIP_METHOD_INVITE "INVITE"     /**< SIP INVITE method */
#define OV_SIP_METHOD_ACK "ACK"           /**< SIP ACK method */
#define OV_SIP_METHOD_BYE "BYE"           /**< SIP BYE method */
#define OV_SIP_METHOD_CANCEL "CANCEL"     /**< SIP CANCEL method */
#define OV_SIP_METHOD_REGISTER "REGISTER" /**< SIP REGISTER method */
#define OV_SIP_METHOD_OPTIONS "OPTIONS"   /**< SIP OPTIONS method */

#define OV_SIP_VIA "Via"                                   /**< Via header */
#define OV_SIP_FROM "From"                                 /**< From header */
#define OV_SIP_TO "To"                                     /**< To header */
#define OV_SIP_CALL_ID "Call-ID"                           /**< Call-ID header */
#define OV_SIP_CSEQ "CSeq"                                 /**< CSeq header */
#define OV_SIP_CONTACT "Contact"                           /**< Contact header */
#define OV_SIP_MAX_FORWARDS "Max-Forwards"                 /**< Max-Forwards header */
#define OV_SIP_ROUTE "Route"                               /**< Route header */
#define OV_SIP_RECORD_ROUTE "Record-Route"                 /**< Record-Route header */
#define OV_SIP_EXPIRES "Expires"                           /**< Expires header */
#define OV_SIP_MIN_EXPIRES "Min-Expires"                   /**< Min-Expires header */
#define OV_SIP_ALLOW "Allow"                               /**< Allow header */
#define OV_SIP_SUPPORTED "Supported"                       /**< Supported header */
#define OV_SIP_REQUIRE "Require"                           /**< Require header */
#define OV_SIP_PROXY_REQUIRE "Proxy-Require"               /**< Proxy-Require header */
#define OV_SIP_UNSUPPORTED "Unsupported"                   /**< Unsupported header */
#define OV_SIP_USER_AGENT "User-Agent"                     /**< User-Agent header */
#define OV_SIP_SERVER "Server"                             /**< Server header */
#define OV_SIP_ACCEPT "Accept"                             /**< Accept header */
#define OV_SIP_TIMESTAMP "Timestamp"                       /**< Timestamp header */
#define OV_SIP_RETRY_AFTER "Retry-After"                   /**< Retry-After header */
#define OV_SIP_WWW_AUTHENTICATE "WWW-Authenticate"         /**< WWW-Authenticate header */
#define OV_SIP_PROXY_AUTHENTICATE "Proxy-Authenticate"     /**< Proxy-Authenticate header */
#define OV_SIP_AUTHORIZATION "Authorization"               /**< Authorization header */
#define OV_SIP_PROXY_AUTHORIZATION "Proxy-Authorization"   /**< Proxy-Authorization header */

/** The magic cookie a branch of RFC 3261 starts with (8.1.1.7) */
#define OV_SIP_BRANCH_COOKIE "z9hG4bK"

/** Max of parameters of one URI or header value, more are an error */
#define OV_SIP_PARAMS_MAX 16

/*
 *      ------------------------------------------------------------------------
 *
 *      MEMORY POINTER HELPER
 *
 *      ------------------------------------------------------------------------
 */

/** @return true if the bytes at ptr are exactly string (case-sensitive) */
bool ov_sip_pointer_equals(ov_memory_pointer ptr, const char *string);

/** @return true if the bytes at ptr are string, ignoring the case */
bool ov_sip_pointer_equals_nocase(ov_memory_pointer ptr, const char *string);

/** @return true if both point to the same bytes (case-sensitive) */
bool ov_sip_pointer_match(ov_memory_pointer a, ov_memory_pointer b);

/** @return true if both point to the same bytes, ignoring the case */
bool ov_sip_pointer_match_nocase(ov_memory_pointer a, ov_memory_pointer b);

/**
        Copy the bytes at ptr to a new zero terminated string.
        @return the string (to be freed), NULL without bytes or on error
*/
char *ov_sip_pointer_dup(ov_memory_pointer ptr);

/** View of a zero terminated string (without the terminator) */
ov_memory_pointer ov_sip_pointer_from_string(const char *string);

/*
 *      ------------------------------------------------------------------------
 *
 *      PARAMETER
 *
 *      ------------------------------------------------------------------------
 */

/** Single SIP URI or header parameter (name[=value]).
 *
 * The layout of the types of this header is frozen: they are values, views
 * of what was parsed. */
typedef struct {

    ov_memory_pointer name; /**< Parameter name */

    /** Parameter value without quotes (.start is NULL for flag params). */
    ov_memory_pointer value;

} ov_sip_param;

/*----------------------------------------------------------------------------*/

/** Fixed-capacity list of parsed SIP parameters. */
typedef struct {

    size_t count;                        /**< Number of valid parameters */
    ov_sip_param item[OV_SIP_PARAMS_MAX]; /**< Parameter entries */

} ov_sip_params;

/*----------------------------------------------------------------------------*/

/**
        @return the first parameter of that name (case-insensitive),
        NULL if there is none
*/
const ov_sip_param *ov_sip_params_get(const ov_sip_params *params,
                                      const char *name);

/*
 *      ------------------------------------------------------------------------
 *
 *      URI (RFC 3261 19.1)
 *
 *      ------------------------------------------------------------------------
 */

/** Parsed SIP/SIPS (or generic) URI view (RFC 3261 19.1). */
typedef struct {

    ov_memory_pointer scheme; /**< URI scheme (e.g. "sip", "sips") */

    bool sip;    /**< True for sip or sips schemes */
    bool secure; /**< True for sips scheme only */

    ov_memory_pointer user;     /**< Optional user part */
    ov_memory_pointer password; /**< Optional password part */

    ov_memory_pointer host; /**< Hostname or IPv4/IPv6 literal (no brackets) */
    bool ipv6;              /**< True if host was an IPv6 reference */

    uint16_t port; /**< Explicit URI port, or 0 if omitted */

    ov_sip_params params; /**< Parsed URI parameters */

    ov_memory_pointer headers; /**< URI headers after '?' without '?' */

} ov_sip_uri;

/*----------------------------------------------------------------------------*/

/**
        Parse a URI. All of in MUST be the URI, no whitespace around it.

        @return true if in is a valid URI: a valid SIP or SIPS URI, or
        a URI of another scheme (out->sip is false then).
*/
bool ov_sip_uri_parse(ov_memory_pointer in, ov_sip_uri *out);

/** Same for a zero terminated string */
bool ov_sip_uri_parse_string(const char *in, ov_sip_uri *out);

/**
        Whether two SIP or SIPS URIs are equivalent (RFC 3261 19.1.4).

        Both MUST be parsed SIP or SIPS URIs, false otherwise.
*/
bool ov_sip_uri_equal(const ov_sip_uri *a, const ov_sip_uri *b);

/**
        The default port of the URI: its port, 5061 for sips or
        transport=tls, 5060 otherwise.
*/
uint16_t ov_sip_uri_port(const ov_sip_uri *uri);

/*
 *      ------------------------------------------------------------------------
 *
 *      HEADER VALUES
 *
 *      ------------------------------------------------------------------------
 */

/**
        name-addr or addr-spec with parameters, the value of From, To,
        Contact, Route, Record-Route and Reply-To.
*/
typedef struct {

    ov_memory_pointer display; /**< Optional display name without quotes */
    ov_memory_pointer uri;     /**< URI without angle brackets */
    ov_sip_params params;      /**< Header parameters (e.g. tag, expires) */
    bool wildcard;             /**< True for "Contact: *" */

} ov_sip_address;

/*----------------------------------------------------------------------------*/

/** Parsed SIP Via header value. */
typedef struct {

    ov_memory_pointer transport; /**< Sent transport token ("UDP", "TCP", "TLS") */
    ov_memory_pointer host;      /**< sent-by host (without IPv6 brackets) */
    bool ipv6;                   /**< True if sent-by host is an IPv6 reference */
    uint16_t port;               /**< sent-by port, or 0 if omitted */
    ov_sip_params params;        /**< Via parameters (branch, received, rport...) */

} ov_sip_via;

/*----------------------------------------------------------------------------*/

/** Parsed SIP CSeq header value. */
typedef struct {

    uint32_t number;          /**< Sequence number (< 2^31) */
    ov_memory_pointer method; /**< Method name */

} ov_sip_cseq;

/*----------------------------------------------------------------------------*/

/**
        Next item of a comma separated list of values ("Route: <a>, <b>").
        Commas within quoted strings and angle brackets are no separators.

        @param value    value of a header line
        @param offset   position within value, 0 to start, set behind the
                        item returned
        @param item     the item without whitespace around it

        @return true with an item, false if there is none left (or the
        value is malformed: quotes or brackets which do not end). Malformed
        leaves offset before the value's end, none left behind it.
*/
bool ov_sip_value_next(ov_memory_pointer value, size_t *offset,
                       ov_memory_pointer *item);

/**
        Parse ONE name-addr or addr-spec with its parameters.
*/
bool ov_sip_address_parse(ov_memory_pointer value, ov_sip_address *out);

/**
        Parse ONE Via value.
        Only "SIP/2.0/<transport>" is a valid protocol.
*/
bool ov_sip_via_parse(ov_memory_pointer value, ov_sip_via *out);

/**
        Parse a CSeq value. The number MUST be less than 2**31 (8.1.1.5).
*/
bool ov_sip_cseq_parse(ov_memory_pointer value, ov_sip_cseq *out);

/**
        Parse a value which is a number of seconds or hops only
        (Max-Forwards, Expires, Min-Expires, Content-Length): 1*DIGIT.

        Numbers of more than 2**32-1 are an error.
*/
bool ov_sip_number_parse(ov_memory_pointer value, uint32_t *out);

/*
 *      ------------------------------------------------------------------------
 *
 *      HEADER OF A MESSAGE
 *
 *      All names are matched without case and with the compact form of the
 *      name ("Via" finds "v", "Call-ID" finds "i" ...).
 *
 *      ------------------------------------------------------------------------
 */

/**
        @return true if header is the header name, in its long or
        compact form.
*/
bool ov_sip_header_is(const ov_sip_header *header, const char *name);

/**
        Next header line of that name within msg.

        @param msg      parsed SIP message
        @param name     header name (long or compact, case-insensitive)
        @param index    0 to start, set behind the line returned
*/
const ov_sip_header *ov_sip_message_header_next(const ov_sip_message *msg,
                                                const char *name,
                                                size_t *index);

/** First header line of that name within msg */
const ov_sip_header *ov_sip_message_header(const ov_sip_message *msg,
                                           const char *name);

/** Number of header lines of that name within msg */
size_t ov_sip_message_header_count(const ov_sip_message *msg,
                                   const char *name);

/*----------------------------------------------------------------------------*/

/** Cursor state for iterating multi-value SIP headers. */
typedef struct {

    size_t line;   /**< Current header line index */
    size_t offset; /**< Byte offset within current header value */

} ov_sip_value_iterator;

/**
        Next value of a header which may have several values, in several
        lines and / or as comma separated list (Via, Route, Record-Route,
        Contact, Allow, Supported, Require ...), in the order of the
        message.

        A line whose value is malformed (brackets or quotes which do not
        end) ends the iteration there: false, with the lines behind it not
        read, and ov_sip_value_iterator_malformed true. Before, the line
        was skipped silently: a malformed top Via was passed over for the
        one behind it.

        @param msg      parsed SIP message
        @param name     header name (long or compact, case-insensitive)
        @param iter     zero initialized to start
        @param item     output view of the next header item
*/
bool ov_sip_message_value_next(const ov_sip_message *msg, const char *name,
                               ov_sip_value_iterator *iter,
                               ov_memory_pointer *item);

/**
        @return true if the iteration of ov_sip_message_value_next ended at
        a malformed value, false if at the end of the values (or still
        going on).
*/
bool ov_sip_value_iterator_malformed(const ov_sip_value_iterator *iter);

/**
        @return true if no value of the header lines of that name is
        malformed (also if there is none), see ov_sip_message_value_next
*/
bool ov_sip_message_values_valid(const ov_sip_message *msg, const char *name);

/*----------------------------------------------------------------------------*/

/** @return true if msg is a response */
bool ov_sip_message_is_response(const ov_sip_message *msg);

/**
        The method of the request, or of the request a response belongs to
        (taken from CSeq).
*/
bool ov_sip_message_method(const ov_sip_message *msg,
                           ov_memory_pointer *method);

/** Whether the method of the message (see above) is method */
bool ov_sip_message_method_is(const ov_sip_message *msg, const char *method);

/** The topmost Via of msg */
bool ov_sip_message_get_via(const ov_sip_message *msg, ov_sip_via *out);

/** Parse the unique From header of msg. */
bool ov_sip_message_get_from(const ov_sip_message *msg, ov_sip_address *out);
/** Parse the unique To header of msg. */
bool ov_sip_message_get_to(const ov_sip_message *msg, ov_sip_address *out);
/** Parse the unique CSeq header of msg. */
bool ov_sip_message_get_cseq(const ov_sip_message *msg, ov_sip_cseq *out);
/** Get the unique Call-ID header value of msg. */
bool ov_sip_message_get_call_id(const ov_sip_message *msg,
                                ov_memory_pointer *out);

/** The first Contact of msg */
bool ov_sip_message_get_contact(const ov_sip_message *msg,
                                ov_sip_address *out);

/**
        The value of a header which is a number (Max-Forwards, Expires,
        Min-Expires). The header MUST be there once only.
*/
bool ov_sip_message_get_number(const ov_sip_message *msg, const char *name,
                               uint32_t *out);

/**
        Whether a list header of msg (Supported, Require, Allow ...)
        contains token (case-insensitive).
*/
bool ov_sip_message_has_token(const ov_sip_message *msg, const char *name,
                              const char *token);

/**
        Check a parsed message for what each message MUST have
        (RFC 3261 8.1.1, 8.2.2, 20):

        SIP/2.0, To, From, CSeq, Call-ID and Via exactly as required and
        parseable, a CSeq method which is the method of a request, a tag
        in the From of a response. A request without From tag (RFC 2543
        element) is valid, a tag without value never.

        @param msg      a parsed message
        @param code     (optional) the status to reject a request with:
                        400 or 505

        @return true if msg is valid
*/
bool ov_sip_message_validate(const ov_sip_message *msg, uint16_t *code);

/*
 *      ------------------------------------------------------------------------
 *
 *      PARSING OF DATAGRAMS
 *
 *      ------------------------------------------------------------------------
 */

/**
        Parse ONE message out of a datagram (RFC 3261 18.3).

        Other than within a stream the message ends with the datagram:
        without Content-Length the rest of the datagram is the body, bytes
        behind Content-Length are ignored, a datagram shorter than
        Content-Length says is an error. Empty lines in front of the
        message are ignored (7.5).

        @return the message (a copy), NULL if the datagram is no SIP
        message
*/
ov_sip_message *ov_sip_parse_datagram(const uint8_t *start, size_t length,
                                      ov_sip_message_config config);

/*
 *      ------------------------------------------------------------------------
 *
 *      COMPOSING OF MESSAGES
 *
 *      A message is composed with ov_sip_create_request /
 *      ov_sip_message_create_response, the header added with
 *      ov_sip_message_add_header / ov_sip_message_add_header_format and is
 *      completed with ov_sip_message_finish: only then it is parsed and
 *      its header and body can be read.
 *
 *      ------------------------------------------------------------------------
 */

/** The default reason phrase of a status code (RFC 3261 21) */
const char *ov_sip_reason_phrase(uint16_t code);

/** Add a header with a formatted value */
bool ov_sip_message_add_header_format(ov_sip_message *msg, const char *name,
                                      const char *format, ...)
    __attribute__((format(printf, 3, 4)));

/**
        Start a response to a request (RFC 3261 8.2.6.2):

        Via (all of them, in order), From, To, Call-ID and CSeq are those
        of the request, the Timestamp too for a 100. A To without tag
        gets to_tag, if one is given and the code is not 100.

        The header is still open, complete the message with
        ov_sip_message_finish.

        @param request  parsed request (with a method; NULL is returned
                        for a response or a message without method)
        @param code     status 100 .. 699
        @param phrase   (optional) reason phrase, the default one of the
                        code otherwise
        @param to_tag   (optional) tag for a To which has none
*/
ov_sip_message *ov_sip_message_create_response(const ov_sip_message *request,
                                               uint16_t code,
                                               const char *phrase,
                                               const char *to_tag);

/**
        Complete a message: Content-Type (with a body), Content-Length,
        the empty line and the body are added and the message is parsed.

        @param msg              message with all other header added
        @param content_type     type of the body, mandatory with a body
        @param body             (optional) body, .start NULL for none

        @return msg, or NULL on error (msg is freed then)
*/
ov_sip_message *ov_sip_message_finish(ov_sip_message *msg,
                                      const char *content_type,
                                      ov_memory_pointer body);

/**
        Create a random token of length characters (a-z, 0-9), for tags,
        Call-IDs and branches.

        @return false if size is less than length + 1
*/
bool ov_sip_random_token(char *out, size_t size, size_t length);

/**
        Create a new branch for a Via: the magic cookie of RFC 3261
        followed by a random token (unique over space and time, 8.1.1.7).
*/
bool ov_sip_branch_create(char *out, size_t size);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_header_h */
