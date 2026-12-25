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
        @file           ov_vocs_permission.h
        @author         Markus Töpfer

        @date           2022-07-26


        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_permission_h
#define ov_vocs_permission_h

#include <ov_value/ov_value.h>
#include <stdbool.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Audio loop access permission level. */
typedef enum ov_vocs_permission {

    OV_VOCS_NONE = 0, /**< No access to the loop */
    OV_VOCS_RECV = 1, /**< Receive (listen) permission on the loop */
    OV_VOCS_SEND = 2  /**< Send (talk) and receive permission on the loop */

} ov_vocs_permission;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Return the standard string representation ("none", "recv", or "send") for self. */
const char *ov_vocs_permission_to_string(ov_vocs_permission self);

/*----------------------------------------------------------------------------*/

/** Parse a standard permission string ("none", "recv", or "send") into ov_vocs_permission. */
ov_vocs_permission ov_vocs_permission_from_string(const char *str);

/*----------------------------------------------------------------------------*/

/** Return true if permission level check is allowed by reference. */
bool ov_vocs_permission_granted(ov_vocs_permission reference,
                                ov_vocs_permission check);

/*----------------------------------------------------------------------------*/

/** Parse an ov_vocs_permission from a string ov_value (returns OV_VOCS_NONE otherwise). */
ov_vocs_permission ov_vocs_permission_from_value(const ov_value *val);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_vocs_permission_h */
