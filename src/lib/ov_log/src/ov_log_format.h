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
        @file           ov_log_format.h
        @author         Markus Töpfer

        @date           2026-12-10

        @brief          Internal zero-allocation-fast-path formatting and
                        sanitization helpers for ov_log.

        ------------------------------------------------------------------------
*/
#ifndef ov_log_format_h
#define ov_log_format_h

#include "../include/ov_log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/* Longest formatted user message before truncation */
#define OV_LOG_MESSAGE_MAX_CHARS 10000
#define OV_LOG_TRUNCATED_MARK " ...[truncated]"

/* Stack buffer sizes for allocation-free fast path */
#define OV_LOG_TEXT_STACK_SIZE 512
#define OV_LOG_LINE_STACK_SIZE 1024

/*----------------------------------------------------------------------------*/

/**
 * Stack-backed growable byte buffer used to format a complete log line
 * without heap allocations on the common fast path.
 */
typedef struct {

    char *data;
    size_t len;
    size_t cap;
    bool heap;
    char stack[OV_LOG_LINE_STACK_SIZE];

} ov_log_buf;

/**
 * Stack-backed buffer holding the vsnprintf-formatted user message text.
 */
typedef struct {

    char *data;
    size_t len;
    bool heap;
    char stack[OV_LOG_TEXT_STACK_SIZE];

} ov_log_text_buf;

/*----------------------------------------------------------------------------*/

void ov_log_buf_init(ov_log_buf *buf);
void ov_log_buf_clear(ov_log_buf *buf);
void ov_log_buf_reset(ov_log_buf *buf);
bool ov_log_buf_append(ov_log_buf *buf, const char *data, size_t len);
bool ov_log_buf_append_str(ov_log_buf *buf, const char *str);
bool ov_log_buf_append_char(ov_log_buf *buf, char c);

/*----------------------------------------------------------------------------*/

void ov_log_text_buf_clear(ov_log_text_buf *tb);

/**
 * Format user message text with vsnprintf into tb (stack fast-path, heap
 * fallback up to OV_LOG_MESSAGE_MAX_CHARS with UTF-8-safe truncation and
 * trailing CR/LF removal).
 */
bool ov_log_format_vtext(ov_log_text_buf *tb, char const *format, va_list ap)
    __attribute__((format(printf, 2, 0)));

/*----------------------------------------------------------------------------*/

/** Number of bytes of the valid UTF-8 sequence starting at str, or 0. */
size_t ov_log_utf8_sequence_length(const unsigned char *str);

/** Format a complete plain-text log entry into buf. */
bool ov_log_format_plain_text(ov_log_buf *buf, ov_log_level level,
                              char const *file, char const *function,
                              size_t line, char const *text);

/** Format a complete JSON log entry into buf. */
bool ov_log_format_json(ov_log_buf *buf, ov_log_level level, char const *file,
                        char const *function, size_t line, char const *text);

/** Dispatch formatting according to fmt (defaults to plain text). */
bool ov_log_format_entry(ov_log_buf *buf, ov_log_format fmt, ov_log_level level,
                         char const *file, char const *function, size_t line,
                         char const *text);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_log_format_h */
