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
        @file           ov_sdp_attribute.h
        @author         Markus Töpfer

        @date           2019-12-07

        @ingroup        ov_sdp_attribute

        @brief          Definition of some SDP attribute access functions

        ------------------------------------------------------------------------
*/
#ifndef ov_sdp_attribute_h
#define ov_sdp_attribute_h

#include <ov_base/ov_utils.h>
#include <ov_value/ov_value.h>
#include "ov_sdp.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
        Check if some SDP attribute with name is set

        @param attributes       head pointer of the attribute list
        @param name             name of the attribute
*/
bool ov_sdp_attribute_is_set(const ov_sdp_list *attributes, const char *name);

/*----------------------------------------------------------------------------*/

/**
        Delete some SDP attribute with name is set

        @param attributes       head pointer of the attribute list
        @param name             name of the attribute
*/
bool ov_sdp_attribute_del(ov_sdp_list **attributes, const char *name);

/*----------------------------------------------------------------------------*/

/**
        Get some attribute key (will deliver the first found)

        @param attributes       head pointer of the attribute list
        @param name             name of the attribute

        @returns                value of the attribute
*/
const char *ov_sdp_attribute_get(const ov_sdp_list *attributes,
                                 const char *name);

/*----------------------------------------------------------------------------*/

/**
        Get all attributes with key (will deliver all found)

        usage:

        const char *value = NULL;
        ov_sdp_list *attributes = session->attributes;
        OR
        ov_sdp_list *attributes = session->description->attributes;

        while (ov_sdp_attributes_iterate(&attributes, "candidate", &value)) {

                // do something with value, NULL for a flag
        }

        @param attributes       head pointer of the attribute list
        @param name             name of the attribute
        @param out              output pointer set to the matched attribute value

        @returns                true as long as attribute name is found

        @note You MUST use a dedicated pointer to the attributes,
        as the iteration moves the external provided pointer to save
        position state during iteration.

        NEVER EVER use like this:
        while (ov_sdp_attributes_iterate(&session->attributes, "x", &value))
*/
bool ov_sdp_attributes_iterate(ov_sdp_list **attributes, const char *name,
                               const char **out);

/*----------------------------------------------------------------------------*/

/**
        Add some attribute to the SDP instance.

        @note this function will validate the input as valid SDP key or
        valid SDP key:value pair.

        @note this will add the pointers to key and value, so do not
        free key and value, before unusing the ov_sdp_session.

        @note this function is intendet to be used in volatite session
        parameter processing e.g. answer creation.

        EXAMPLE

        char *create_answer(const char *in, size_t len) {

                const char *ssrc  = "ssrc";
                const char *value = "3835337359";

                ov_sdp_session *session = ov_sdp_parse(in, len);

                < do something with session and create answer >

                < finaly add own ssrc >
                if (!ov_sdp_attribute_add(&session->description->attributes,
                        ssrc, value)) goto error;

                < create answer string >

                char *answer = ov_sdp_stringify(session, false);

                < remove volatile session >
                session = ov_sdp_session_free(session);

                return answer;

        }

        @param attributes       pointer to head pointer of the attribute list
        @param key              key to add
        @param value            (optional) value to add

        @note NEVER EVER leave function context, without taking care of the
        memory areas of added key value pairs with this function. A save way
        to protect memory areas is to stringify the SDP session and reparse
        on reusage. ov_sdp_session is intendet to be used with the
        stringify/parse approach.
*/
bool ov_sdp_attribute_add(ov_sdp_list **attributes, const char *key,
                          const char *value);

/*
 *      ------------------------------------------------------------------------
 *
 *      SPECIAL ACCESS FUNCTIONS (RFC 4566 attributes)
 *
 *      ------------------------------------------------------------------------
 */

/** Return true if the media description has the "recvonly" attribute set. */
bool ov_sdp_is_recvonly(const ov_sdp_description *description);
/** Return true if the media description has the "sendrecv" attribute set. */
bool ov_sdp_is_sendrecv(const ov_sdp_description *description);
/** Return true if the media description has the "sendonly" attribute set. */
bool ov_sdp_is_sendonly(const ov_sdp_description *description);
/** Return true if the media description has the "inactive" attribute set. */
bool ov_sdp_is_inactive(const ov_sdp_description *description);

/*----------------------------------------------------------------------------*/

/** Return the value of the "orientation" attribute, or NULL if unset. */
const char *ov_sdp_get_orientation(const ov_sdp_description *description);

/** Return the value of the "type" attribute, or NULL if unset. */
const char *ov_sdp_get_type(const ov_sdp_description *description);

/** Return the value of the "charset" attribute, or NULL if unset. */
const char *ov_sdp_get_charset(const ov_sdp_description *description);

/** Return the value of the "sdplang" attribute, or NULL if unset. */
const char *ov_sdp_get_sdplang(const ov_sdp_description *description);

/** Return the value of the "lang" attribute, or NULL if unset. */
const char *ov_sdp_get_lang(const ov_sdp_description *description);

/** Return the value of the "framerate" attribute, which may be a decimal
 * number (e.g. 29.97, RFC 8866 6.11), or 0 if unset or no number. */
double ov_sdp_get_framerate(const ov_sdp_description *description);

/** Return the parsed numeric value of the "quality" attribute, or 0 if unset. */
uint64_t ov_sdp_get_quality(const ov_sdp_description *description);

/*----------------------------------------------------------------------------*/

/**
        Searches the format fmt within the attributes
        and returns the value on success.

        e.g.    a=fmtp:100 parameter
                ov_sdp_get_rtpmap(description, "100")
                returns string "parameter\0"

        @param description      description to search
        @param fmt              format to search
*/
const char *ov_sdp_get_fmtp(const ov_sdp_description *description,
                            const char *fmt);

/*----------------------------------------------------------------------------*/

/**
        Delete a format with name.

        DEPRECATED: use ov_sdp_remove_fmtp. CHANGES the attributes of
        description although it is const (the signature is kept for
        compatibility): every a=fmtp of the format is removed and freed.
        The description is modified in place: pointers to the removed
        list items (e.g. from iterating description->attributes) are
        invalid after it. The strings themselves (as ov_sdp_get_fmtp
        returned them) are not freed: they point into the buffer of the
        session (or memory of the caller) and stay valid until the
        session is persisted or freed.

        @param description      description to search
        @param name             name to search
*/
DEPRECATED("use ov_sdp_remove_fmtp")
bool ov_sdp_del_fmtp(const ov_sdp_description *description, const char *name);

/**
        Remove every a=fmtp of the format name (they are freed): as
        ov_sdp_del_fmtp, with a description which is not const.

        @param description      description to change
        @param name             payload type of the format
        @return false on invalid input, true otherwise (also if there was
        none)
*/
bool ov_sdp_remove_fmtp(ov_sdp_description *description, const char *name);

/*----------------------------------------------------------------------------*/

/**
        Searches the rtpmap fmt within the attributes
        and returns the value on success.

        e.g.    a=rtpmap:98 L16/16000/2
                ov_sdp_get_rtpmap(description, "98")
                returns string "L16/16000/2\0"

        @param description      description to search
        @param fmt              format to search
*/
const char *ov_sdp_get_rtpmap(const ov_sdp_description *description,
                              const char *fmt);

/*----------------------------------------------------------------------------*/

/**
        Delete a rtpmap with name.

        DEPRECATED: use ov_sdp_remove_rtpmap. CHANGES the attributes of
        description although it is const (the signature is kept for
        compatibility): every a=rtpmap of the format is removed and freed.
        The description is modified in place: pointers to the removed
        list items (e.g. from iterating description->attributes) are
        invalid after it. The strings themselves (as ov_sdp_get_rtpmap
        returned them) are not freed: they point into the buffer of the
        session (or memory of the caller) and stay valid until the
        session is persisted or freed.

        @param description      description to search
        @param name             name to search
*/
DEPRECATED("use ov_sdp_remove_rtpmap")
bool ov_sdp_del_rtpmap(const ov_sdp_description *description, const char *name);

/**
        Remove every a=rtpmap of the format name (they are freed): as
        ov_sdp_del_rtpmap, with a description which is not const.

        @param description      description to change
        @param name             payload type of the format
        @return false on invalid input, true otherwise (also if there was
        none)
*/
bool ov_sdp_remove_rtpmap(ov_sdp_description *description, const char *name);

/*----------------------------------------------------------------------------*/

/**
        Add some format to the media formats of a SDP description.

        @param description      media description to use
        @param fmt              format string to add
*/
bool ov_sdp_add_fmt(ov_sdp_description *description, const char *fmt);

/*----------------------------------------------------------------------------*/

/**
 * Parse the rtpmap attribute for format fmt into an ov_value object.
 */
ov_value *ov_sdp_rtpmap_to_value(const ov_sdp_description *desc,
                                     const char *fmt);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sdp_attribute_h */
