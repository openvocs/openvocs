/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_sdp.h
        @author         Markus Töpfer

        @date           2019-12-08

        @ingroup        ov_sdp

        @brief          Definition of SDP functions.

                        @note this implementation will use some internal buffer
                        to store the SDP data within a memory block and uses
                        masking and pointers to the internal buffer.

                        If a session is manipulated over a function volatile
                        data may be set, and the session MUST be persisted
                        before leaving functional scope, to carry that data.

                        e.g.

                        bool manipulate(ov_sdp_session *session) {

                            session->name = "test"
                            session->origin.name = "some origin"

                            if (!ov_sdp_session_persist(session))
                                return false;

                            return true;

                        }

                        For attribute manipulation @see ov_sdp_attribute
                        For general grammar @see ov_sdp_grammar.h

        ------------------------------------------------------------------------
*/
#ifndef ov_sdp_h
#define ov_sdp_h

#include <stdbool.h>
#include <stdlib.h>

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_value/ov_value.h>
#include <ov_base/ov_node.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Magic byte identifying an ov_sdp_session structure. */
#define OV_SDP_SESSION_MAGIC_BYTE 0x5E50

// node types
/** Node type identifier for ov_sdp_list. */
#define OV_SDP_LIST_TYPE 0x5D01
/** Node type identifier for ov_sdp_time. */
#define OV_SDP_TIME_TYPE 0x5D02
/** Node type identifier for ov_sdp_connection. */
#define OV_SDP_CONNECTION_TYPE 0x5D03
/** Node type identifier for ov_sdp_description. */
#define OV_SDP_DESCRIPTION_TYPE 0x5D04

/*
 *      ------------------------------------------------------------------------
 *
 *      STRUCTURES
 *
 *      ------------------------------------------------------------------------
 */

typedef struct ov_sdp_session ov_sdp_session;
typedef struct ov_sdp_description ov_sdp_description;

/*----------------------------------------------------------------------------*/

/**
 * Linked-list node storing SDP string items or key/value attributes.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_node node;      /**< Intrusive linked-list node header. */
    const char *value; /**< Standard value string pointer. */
    const char *key;   /**< Attribute key string pointer (used for attributes). */

} ov_sdp_list;

/*----------------------------------------------------------------------------*/

/**
 * SDP timing description ("t=", optional "r=" and "z=" fields).
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_node node; /**< Intrusive linked-list node header. */

    uint64_t start; /**< Session start time (NTP timestamp, 0 = permanent). */
    uint64_t stop;  /**< Session stop time (NTP timestamp, 0 = unbounded). */

    ov_sdp_list *repeat; /**< Optional list of repeat time ("r=") values. */
    ov_sdp_list *zone;   /**< Optional list of time zone adjustment ("z=") values. */

} ov_sdp_time;

/*----------------------------------------------------------------------------*/

/**
 * SDP connection data ("c=" field or origin address).
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_node node; /**< Intrusive linked-list node header. */

    const char *nettype;  /**< Network type (e.g. "IN"). */
    const char *addrtype; /**< Address type (e.g. "IP4" or "IP6"). */
    const char *address;  /**< Connection address string. */

} ov_sdp_connection;

/*----------------------------------------------------------------------------*/

/**
 * Parsed or constructed SDP session description (RFC 4566).
 */
struct ov_sdp_session {

    /*
     *      Implementation switches
     */

    uint16_t magic_byte; /**< Magic identifier (OV_SDP_SESSION_MAGIC_BYTE). */
    uint16_t type;       /**< Implementation subtype identifier. */

    /*
     *      Mandatory elements
     */

    uint8_t version;  /**< SDP protocol version ("v=", typically 0). */
    const char *name; /**< Session name ("s="). */

    struct {

        const char *name;             /**< Originator username. */
        uint64_t id;                  /**< Numeric session identifier. */
        uint64_t version;             /**< Session announcement version number. */
        ov_sdp_connection connection; /**< Originator network, address type, and unicast address. */

    } origin; /**< Session originator and identifier ("o="). */

    ov_sdp_time *time; /**< Linked list of session active times ("t="). */

    /*
     *      Optional elements
     */

    const char *info; /**< Optional session information ("i="). */
    const char *uri;  /**< Optional URI of description ("u="). */
    const char *key;  /**< Optional encryption key ("k="). */

    ov_sdp_connection *connection; /**< Optional session-level connection data ("c="). */

    ov_sdp_list *email; /**< Optional list of email addresses ("e="). */
    ov_sdp_list *phone; /**< Optional list of phone numbers ("p="). */

    ov_dict *bandwidth; /**< Optional session-level bandwidth map ("b=", char* to intptr_t). */

    ov_sdp_list *attributes;         /**< Optional session-level attributes ("a="). */
    ov_sdp_description *description; /**< Linked list of media descriptions ("m="). */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
};

/*----------------------------------------------------------------------------*/

/**
 * SDP media description block ("m=" and its associated fields).
 */
struct ov_sdp_description {

    ov_node node; /**< Intrusive linked-list node header. */

    /*
     *      Mandatory elements
     */

    struct {

        const char *name;     /**< Media type (e.g. "audio", "video"). */
        const char *protocol; /**< Transport protocol (e.g. "RTP/AVP"). */

        uint16_t port;  /**< Primary transport port number. */
        uint16_t port2; /**< Optional number of consecutive ports ("/N"). */

        ov_sdp_list *formats; /**< Linked list of media format descriptions. */

    } media; /**< Media name, transport, and format list ("m="). */

    /*
     *      Optional elements
     */

    const char *info; /**< Optional media title ("i="). */
    const char *key;  /**< Optional media-level encryption key ("k="). */

    ov_sdp_connection *connection; /**< Optional media-level connection data ("c="). */

    ov_dict *bandwidth;      /**< Optional media-level bandwidth map ("b=", char* to intptr_t). */
    ov_sdp_list *attributes; /**< Optional media-level attributes ("a="). */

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
        Validation of a string as a valid SDP message

        This method will check if the content is valid SDP using
        pointer based string matching.

        @param string   string to validate
        @param size     size of the string.
*/
bool ov_sdp_validate(const char *string, size_t size);

/*----------------------------------------------------------------------------*/

/**
        Parse some string as ov_sdp_session.

        This method will generate the session. The session will
        host all information required.

        The string is copied into a buffer of the session: the caller's
        string may be freed after the call. The strings of the session
        (name, origin, attribute keys and values, ...) point INTO that
        buffer, they are not allocated one by one: do not free them, and
        do not keep them beyond ov_sdp_session_free. A string the caller
        sets (session->name = "x", ov_sdp_add_* with memory of the caller)
        is borrowed: call ov_sdp_session_persist before that memory is
        gone, it copies the session into a new buffer (and invalidates the
        pointers into the old one).

        @param string   string to validate
        @param length   length of the string
        @returns        session or NULL; free with ov_sdp_session_free
*/
ov_sdp_session *ov_sdp_parse(const char *string, size_t length);

/*----------------------------------------------------------------------------*/

/**
        Stringify an ov_sdp_session.

        @param session  session to stringify
        @param escaped  if true, escape line endings as literal `\r\n`
        @returns        allocated SDP string of the session

        @note   returned string MUST ne freed.
        @note   stringify performs session validation of
                all items inline during the stringification.

        @note   escaped writes each line end as the 4 characters `\r\n`. Do NOT
                use it for the content of an ov_value_string, which is escaped
                when it is encoded.
*/
char *ov_sdp_stringify(const ov_sdp_session *session, bool escaped);

/*----------------------------------------------------------------------------*/

/**
        Convert a SDP session description to JSON

        This function will create a JSON value of form:

        {
            "version" : 0,
            "name" : "session_name",
            ...
        }

        The a= lines of the session and of each media are grouped by key:
        "attributes" : { "key" : "value" } for one line of a key,
        { "key" : [ "value1", null, "value2" ] } for several, where null
        is a line without value (a=key). A flag given more than once is
        kept once. The order of the lines of one key is kept, the order
        of lines of different keys is not: "a=x:1 a=y a=x:2" comes back
        from ov_sdp_from_value with both a=x next to each other. Use
        ov_sdp_session_to_value where the order of all a= lines matters.

        @param session          session to convert
*/
ov_value *ov_sdp_to_value(const ov_sdp_session *session);

/*----------------------------------------------------------------------------*/

/**
        Convert a JSON session description to SDP

        This function expects some input of form:

        {
            "version" : 0,
            "name" : "session_name",
            ...
        }

        The attributes are grouped by key, see ov_sdp_to_value: the a=
        lines are created key by key, not in the order of some SDP the
        value was made of.

        The session is built with pointers to the strings of the value
        (borrowed), then written and parsed again: the session returned
        holds its own copy (see ov_sdp_parse), the value may be freed
        after the call. Do not change the value from another thread
        during the call.

        @param session          session to convert
*/
ov_sdp_session *ov_sdp_from_value(const ov_value *session);

/*----------------------------------------------------------------------------*/

/**
    This function parses some SDP session from a JSON string.
    The input may be of the following forms:

    { "v=0\\r\\n..." }
    { sdp: "v=0\\r\\n..." }

    Input SDP is not a JSON object, but content of some JSON string.

    Line ends may be CRLF, a bare LF (as ov_sdp_parse takes them) or the
    escaped "\\r\\n". A last line end is added if there is none.

    The session returned holds its own copy of the SDP (see
    ov_sdp_parse), the value may be freed after the call.

*/
ov_sdp_session *ov_sdp_session_from_value(const ov_value *value);

/*----------------------------------------------------------------------------*/

/**
    This function will create an ov_value with some SDP string. The
    content has plain line ends (CRLF), they are escaped once, when the JSON
    value is encoded.

    Output JSON is not an object, but some JSON string.

    @param session  session to stringify
*/
ov_value *ov_sdp_session_to_value(const ov_sdp_session *session);

/*
 *      ------------------------------------------------------------------------
 *
 *      CACHING
 *
 *      ------------------------------------------------------------------------
 */

/**
        Enable a global SDP cache.

        If enable is called, disable MUST be called before leaving the
        program scope to avoid memleaks.
*/
void ov_sdp_enable_caching(size_t capacity);

/*----------------------------------------------------------------------------*/

/**
        Disable the global SDP cache.
*/
void ov_sdp_disable_caching(void);

/*
 *      ------------------------------------------------------------------------
 *
 *      STRUCTURE FUNCTIONS
 *
 *      ... these function will use caching if enabled
 *      ... *_free will free all substructures contained (recache if enabled)
 *
 *      These structure functions SHOULD be used to manipulate / change
 *      some SDP session.
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate (or reuse cached) internal SDP byte buffer. */
ov_buffer *ov_sdp_buffer_create(void);
/** Free (or recache) an SDP byte buffer and return NULL. */
ov_buffer *ov_sdp_buffer_free(ov_buffer *buffer);

/** Allocate (or reuse cached) SDP media description node. */
ov_sdp_description *ov_sdp_description_create(void);
/** Free (or recache) an SDP media description list and its children, returning NULL. */
ov_sdp_description *ov_sdp_description_free(ov_sdp_description *description);

/** Allocate (or reuse cached) SDP bandwidth dictionary. */
ov_dict *ov_sdp_bandwidth_create(void);
/** Free (or recache) an SDP bandwidth dictionary and return NULL. */
ov_dict *ov_sdp_bandwidth_free(ov_dict *dict);

/** Allocate (or reuse cached) SDP list node. */
ov_sdp_list *ov_sdp_list_create(void);
/** Free (or recache) an SDP list and its subsequent nodes, returning NULL. */
ov_sdp_list *ov_sdp_list_free(ov_sdp_list *list);

/** Allocate (or reuse cached) SDP time description node. */
ov_sdp_time *ov_sdp_time_create(void);
/** Free (or recache) an SDP time description list and its children, returning NULL. */
ov_sdp_time *ov_sdp_time_free(ov_sdp_time *time);

/** Allocate (or reuse cached) SDP connection node. */
ov_sdp_connection *ov_sdp_connection_create(void);
/** Free (or recache) an SDP connection list and return NULL. */
ov_sdp_connection *ov_sdp_connection_free(ov_sdp_connection *connection);

/*
 *      ------------------------------------------------------------------------
 *
 *      SESSION
 *
 *      ------------------------------------------------------------------------
 */

/** Allocate (or reuse cached) empty SDP session structure. */
ov_sdp_session *ov_sdp_session_create(void);

/*----------------------------------------------------------------------------*/

/** Cast a generic pointer to ov_sdp_session after verifying its magic byte. */
ov_sdp_session *ov_sdp_session_cast(const void *self);

/*----------------------------------------------------------------------------*/

/**
        Clear a session,

        if some cache is provided, all child structures will be recached.
        if no cache is provided all child structures will be freed

        @param session  session to clear

        @returns        true if the session was cleared.
                        false if the session was unexpected input
*/
bool ov_sdp_session_clear(ov_sdp_session *session);

/*----------------------------------------------------------------------------*/

/**
        Free a session,

        @param session  session to free
        @returns        NULL if the session was freed.
                        session itself if it was unexpected input
*/
void *ov_sdp_session_free(void *session);

/*----------------------------------------------------------------------------*/

/**
        Persist a SDP session with volatile content data.

        This function should be called, whenever leaving scope with volatile
        items.

        On success all content of the session is held by the session
        itself and it is safe to use outside of the function scope.

        On error:

            1) session NULL or not a session of ov_sdp_session_create:
               nothing is changed.
            2) the content cannot be written as SDP (invalid, e.g. a
               required item missing or a version other than 0): the
               session is UNCHANGED, it still references the memory it
               referenced before (that of the caller included).
            3) the written SDP cannot be read back (out of memory, or a
               value which is written but refused by the parser): the
               session is UNCHANGED as in 2).

        In each case of error the session may still reference memory of
        the caller: check the result before the caller's memory is gone.
*/
bool ov_sdp_session_persist(ov_sdp_session *session);

/*----------------------------------------------------------------------------*/

/**
        Copy a SDP session.
*/
ov_sdp_session *ov_sdp_session_copy(const ov_sdp_session *session);

#include "ov_sdp_attribute.h"
#include "ov_sdp_grammar.h"


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sdp_h */
