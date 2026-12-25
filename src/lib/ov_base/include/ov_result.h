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
        @file           ov_result.h
        @author         Michael J. Beer

        @date           2019-10-29

        ------------------------------------------------------------------------
*/
#ifndef OV_RESULT_H
#define OV_RESULT_H

#include "ov_error_codes.h"
#include "ov_utils.h"
#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Operation result containing an error code and optional diagnostic message. */
typedef struct ov_result {

    uint64_t error_code; /**< Error code (see ov_error_codes.h; OV_ERROR_NOERROR on success). */
    char *message;       /**< Optional heap-allocated error message (NULL if error_code == OV_ERROR_NOERROR). */

} ov_result;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/** Set error_code and copy message into result. An error needs a message, and
 * OV_ERROR_NOERROR has none (NULL).
 * @returns false otherwise, and without memory: result is as it was */
bool ov_result_set(ov_result *result, int error_code, char const *message);

/*----------------------------------------------------------------------------*/

/** Return the error message string for result, or "" if unset. */
char const *ov_result_get_message(ov_result const result);

/*----------------------------------------------------------------------------*/

/** Free any stored message and reset result to OV_ERROR_NOERROR. */
bool ov_result_clear(ov_result *result);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
