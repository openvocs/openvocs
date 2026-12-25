/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sdp_internal.h
        @author         Markus Töpfer

        @ingroup        ov_sdp

        @brief          Private definitions shared across ov_sdp implementation
                        modules.

        ------------------------------------------------------------------------
*/
#ifndef ov_sdp_internal_h
#define ov_sdp_internal_h

#include "../include/ov_sdp.h"
#include "../include/ov_sdp_grammar.h"

#include <math.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_cache.h>
#include <ov_base/ov_convert.h>
#include <ov_base/ov_utils.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define IMPL_TYPE 0x0001
#define IMPL_DEFAULT_BUFFER_SIZE 1024

// limit of the string written for a session
#define IMPL_MAX_STRING_SIZE (64 * 1024 * 1024)

/*----------------------------------------------------------------------------*/

typedef struct DefaultSession {

    ov_sdp_session public;

    /*
     *      internal message buffer holding the string.
     */
    ov_buffer *buffer;

} DefaultSession;

/*----------------------------------------------------------------------------*/

#define AS_DEFAULT_SESSION(x)                                                  \
    (((ov_sdp_session_cast(x) != 0) &&                                         \
      (IMPL_TYPE == ((ov_sdp_session *)x)->type))                              \
         ? (DefaultSession *)(x)                                               \
         : 0)

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_sdp_validate.c)
 *
 *      ------------------------------------------------------------------------
 */

/* Longest input ov_sdp_parse and ov_sdp_validate read: what is valid MUST
 * be parsed, so both use the same limit */
#define OV_SDP_MAX_INPUT_BYTES (1024 * 1024)

/* Structural caps preventing O(N^2) amplification on crafted large SDPs. */
#define OV_SDP_MAX_MEDIA 1024
#define OV_SDP_MAX_ATTRIBUTES 4096
#define OV_SDP_MAX_TOTAL_ATTRIBUTES 16384
#define OV_SDP_MAX_LIST_ITEMS 1024

static inline void ov_sdp_cleanse_buffer(ov_buffer *buf) {
    if (buf && buf->start && (0 != buf->capacity))
        ov_arch_explicit_bzero(buf->start, buf->capacity);
}

/* The tests define it before they include a source, to check what is
 * freed is 0 (string, size): the default frees it */
#ifndef OV_SDP_STRING_FREE
#define OV_SDP_STRING_FREE(string, size) free(string)
#endif

/* Frees an intermediate SDP string (a stringified session holds ICE
 * credentials and DTLS fingerprints) after it was set to 0: `size` bytes,
 * or the string and its NUL with a size of 0. Returns NULL. */
static inline void *ov_sdp_string_free_wiped(char *string, size_t size) {
    if (!string)
        return NULL;
    if (0 == size)
        size = strlen(string) + 1;
    ov_arch_explicit_bzero(string, size);
    OV_SDP_STRING_FREE(string, size);
    return NULL;
}

bool ov_sdp_parse_number(const char *start, size_t size, uint64_t *number);

bool ov_sdp_parse_media_port(const char *start, size_t length, uint16_t *port,
                             uint16_t *ports);

bool ov_sdp_parse_content_line(const char *start, size_t size,
                               char **content_start, size_t *content_length,
                               char **next, char intro,
                               bool (*match)(const char *, uint64_t));

bool ov_sdp_parse_information(const char *start, size_t size, char **content,
                              size_t *length);

bool ov_sdp_parse_uri(const char *start, size_t size, char **content,
                      size_t *length);

bool ov_sdp_validate_line(const char *start, size_t size, char **next);

/* A copy of an SDP with lines which end with LF only, each of them ending with
 * CRLF. A parser SHOULD accept such lines (RFC 8866 5).
 * @returns NULL if each line ends with CRLF, or without memory */
char *ov_sdp_create_crlf(const char *start, size_t size, size_t *out);

bool ov_sdp_is_adjustment_time(const char *buffer, size_t length);

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNAL HELPERS (ov_sdp_parse.c)
 *
 *      ------------------------------------------------------------------------
 */

bool ov_sdp_parse_session(const char *string, size_t length,
                          ov_sdp_session *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_sdp_internal_h */
