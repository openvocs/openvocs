/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sip_pointer_internal.h
        @author         Markus Töpfer

        @date           2022-03-04

        Private internal declarations shared across the ov_sip_pointer
        implementation modules (ov_sip_grammar.c, ov_sip_parse.c,
        ov_sip_message.c, ov_sip_builder.c). Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_sip_pointer_internal_h
#define ov_sip_pointer_internal_h

#include "../include/ov_sip_pointer.h"

#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include <ov_base/ov_imf.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_uri.h>
#include <ov_base/ov_utils.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define IMPL_DEFAULT_HEADER_CAPACITY 100
#define IMPL_DEFAULT_BUFFER_SIZE 4096
#define IMPL_DEFAULT_MAX_METHOD_NAME 20
/* Max bytes of a line: credentials with a long nonce or the Identity of a call
 * (RFC 8224) have more than 1000 */
#define IMPL_DEFAULT_MAX_HEADER_LINE 8192
#define IMPL_DEFAULT_MAX_MESSAGE_SIZE (1024 * 1024) // max bytes of a message

#define OV_SIP_MESSAGE_MAGIC_BYTE 0x56e3

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_sip_grammar.c                                */
/*----------------------------------------------------------------------------*/

bool ov_sip_i_is_whitespace(uint8_t item);
const uint8_t *ov_sip_i_skip_whitespace(const uint8_t *ptr, size_t *size);
bool ov_sip_i_is_token_string(const uint8_t *start, size_t length);
bool ov_sip_i_is_reason_phrase(const uint8_t *start, size_t length);
bool ov_sip_i_is_field_content(const uint8_t *start, size_t length);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_sip_parse.c                                  */
/*----------------------------------------------------------------------------*/

ov_sip_parser_state ov_sip_i_parse_status_line(const uint8_t *buffer,
                                               size_t length,
                                               ov_sip_status *status,
                                               ov_sip_version *version,
                                               uint8_t **next);
ov_sip_parser_state ov_sip_i_parse_request_line(
    const uint8_t *buffer, size_t length, ov_sip_request *request,
    ov_sip_version *version, uint32_t max_method_name, uint8_t **next);

/* As ov_sip_parse_message_buffer_config. In addition, on PROGRESS with a
 * complete header which announces a body: *need is set to the bytes the
 * whole message has (from start), 0 otherwise. Who buffers a stream waits
 * for that many bytes instead of parsing again for each segment. */
ov_sip_parser_state ov_sip_i_parse_message_buffer(
    const uint8_t *start, size_t len, ov_sip_message_config config,
    uint8_t **next, ov_sip_message **out, size_t *need);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sip_pointer_internal_h */
