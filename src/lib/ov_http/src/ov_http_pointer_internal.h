/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_http_pointer_internal.h
        @author         Markus Töpfer

        @date           2020-12-10

        Private internal declarations shared across the ov_http_pointer
        implementation modules (ov_http_grammar.c, ov_http_header.c,
        ov_http_body.c, ov_http_message.c, ov_http_builder.c).
        Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_http_pointer_internal_h
#define ov_http_pointer_internal_h

#include "../include/ov_http_pointer.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <strings.h>

#include <ov_base/ov_constants.h>
#include <ov_base/ov_imf.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_stun_grammar.h>
#include <ov_base/ov_uri.h>
#include <ov_base/ov_utils.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define IMPL_DEFAULT_HEADER_CAPACITY 100
#define IMPL_DEFAULT_BUFFER_SIZE 4096
#define IMPL_DEFAULT_MAX_BUFFER_RECACHE (IMPL_DEFAULT_BUFFER_SIZE * 10)
#define IMPL_DEFAULT_MAX_TRANSFER 10
#define IMPL_MAX_TRANSFER_LIMIT 100    // max of the array on the stack
#define IMPL_DEFAULT_MAX_METHOD_NAME 7 // max of HTTP 1.1 methods
#define IMPL_DEFAULT_MAX_HEADER_LINE 8192 // max bytes of a line, as most servers

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_http_grammar.c                               */
/*----------------------------------------------------------------------------*/

bool ov_http_i_is_whitespace(uint8_t item);
bool ov_http_i_is_token_string(const uint8_t *start, size_t length);
bool ov_http_i_is_reason_phrase(const uint8_t *start, size_t length);
bool ov_http_i_is_quoted_string(const uint8_t *start, size_t length);
bool ov_http_i_is_field_content(const uint8_t *start, size_t length);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_http_pointer_internal_h */
