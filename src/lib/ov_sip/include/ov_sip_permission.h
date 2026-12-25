/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_sip_permission.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_SIP_PERMISSION_H
#define OV_SIP_PERMISSION_H
/*----------------------------------------------------------------------------*/

#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** SIP call permission rule mapping caller/callee to a loop and time window. */
typedef struct {

    char const *caller;    /**< Permitted caller identifier (NULL if wildcard). */
    char const *callee;    /**< Permitted callee identifier (NULL if wildcard). */
    char const *loop;      /**< Target intercom loop identifier. */
    uint64_t from_epoch;   /**< Validity start UNIX epoch in seconds (0 for no limit). */
    uint64_t until_epoch;  /**< Validity end UNIX epoch in seconds (0 for no limit). */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_sip_permission;

/*----------------------------------------------------------------------------*/

/** Serialize a SIP permission rule to an ov_value object. */
ov_value *ov_sip_permission_to_value(ov_sip_permission self);

/*----------------------------------------------------------------------------*/

/**
    Read a permission out of some JSON object.

    caller / callee     at least one of them MUST be a string;
                        absent or null means any, any other non-string
                        value fails the parse
    loop                MUST be a string
    valid_from          optional number (epoch) or timestamp string
    valid_until         optional number (epoch) or timestamp string

    valid_from / valid_until absent, null, "" or 0 means no limit (0).
    If present, they MUST be either a number within [0 ... UINT64_MAX]
    (fractions are cut), or a timestamp string 2017-11-20T14:57:01Z
    (after 1970), which is converted to its epoch.
    Anything else (other string, bool, array, object, negative or out of
    range number) sets *ok to false and returns a permission of zeros:
    a limit which cannot be read is never treated as "no limit".

    @note caller, callee and loop of the returned permission point INTO
    jval, they are no copies. The permission MUST NOT be used after jval
    was freed or changed.
*/
ov_sip_permission ov_sip_permission_from_value(ov_value const *jval,
                                              bool *ok);

/*----------------------------------------------------------------------------*/

/** Compare two SIP permission rules for equality, dates (0: none) included. */
bool ov_sip_permission_equals(const ov_sip_permission p1,
                              const ov_sip_permission p2);

/*----------------------------------------------------------------------------*/

/**
    Data functions for ov_sip_permission (e.g. for lists).
    copy is a flat copy: the strings of the copy are the pointers of the
    source, free does not free them.
*/
ov_data_function ov_sip_permission_data_functions(void);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
