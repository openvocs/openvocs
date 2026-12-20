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
        @file           ov_log_format.c
        @author         Markus Töpfer

        @date           2026-12-10

        @brief          Zero-allocation-fast-path formatting, UTF-8 validation,
                        and log-injection sanitization for ov_log.

        ------------------------------------------------------------------------
*/
#include "ov_log_format.h"
#include "log_assert.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*----------------------------------------------------------------------------*/

void ov_log_buf_init(ov_log_buf *buf) {

    if (!buf)
        return;

    buf->data = buf->stack;
    buf->len = 0;
    buf->cap = sizeof(buf->stack);
    buf->heap = false;
    buf->stack[0] = '\0';
}

/*----------------------------------------------------------------------------*/

void ov_log_buf_clear(ov_log_buf *buf) {

    if (!buf)
        return;

    if (buf->heap) {
        free(buf->data);
    }

    buf->data = buf->stack;
    buf->len = 0;
    buf->cap = sizeof(buf->stack);
    buf->heap = false;
    buf->stack[0] = '\0';
}

/*----------------------------------------------------------------------------*/

void ov_log_buf_reset(ov_log_buf *buf) {

    if (!buf)
        return;

    buf->len = 0;
    if (buf->data && buf->cap > 0) {
        buf->data[0] = '\0';
    }
}

/*----------------------------------------------------------------------------*/

static bool buf_reserve(ov_log_buf *buf, size_t extra) {

    if (!buf || !buf->data)
        return false;

    /* Reserve 1 byte for trailing NUL */
    if (extra >= SIZE_MAX - buf->len)
        return false;

    size_t needed = buf->len + extra + 1;
    if (needed <= buf->cap)
        return true;

    size_t new_cap = buf->cap ? buf->cap : OV_LOG_LINE_STACK_SIZE;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }

    char *next = NULL;
    if (buf->heap) {
        next = realloc(buf->data, new_cap);
        if (!next)
            return false;
    } else {
        next = malloc(new_cap);
        if (!next)
            return false;
        memcpy(next, buf->stack, buf->len + 1);
    }

    buf->data = next;
    buf->cap = new_cap;
    buf->heap = true;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_log_buf_append(ov_log_buf *buf, const char *data, size_t len) {

    if (!buf || (!data && len > 0))
        return false;

    if (0 == len)
        return true;

    if (!buf_reserve(buf, len))
        return false;

    memcpy(buf->data + buf->len, data, len);
    buf->len += len;
    buf->data[buf->len] = '\0';
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_log_buf_append_str(ov_log_buf *buf, const char *str) {

    if (!str)
        return false;

    return ov_log_buf_append(buf, str, strlen(str));
}

/*----------------------------------------------------------------------------*/

bool ov_log_buf_append_char(ov_log_buf *buf, char c) {

    if (!buf_reserve(buf, 1))
        return false;

    buf->data[buf->len++] = c;
    buf->data[buf->len] = '\0';
    return true;
}

/*----------------------------------------------------------------------------*/

static bool buf_append_printf(ov_log_buf *buf, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static bool buf_append_printf(ov_log_buf *buf, const char *fmt, ...) {

    char tmp[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);

    if ((n < 0) || ((size_t)n >= sizeof(tmp)))
        return false;

    return ov_log_buf_append(buf, tmp, (size_t)n);
}

/*----------------------------------------------------------------------------*/

void ov_log_text_buf_clear(ov_log_text_buf *tb) {

    if (!tb)
        return;

    if (tb->heap) {
        free(tb->data);
    }

    tb->data = NULL;
    tb->len = 0;
    tb->heap = false;
}

/*----------------------------------------------------------------------------*/

static size_t truncate_utf8_safe(const char *text, size_t length) {

    size_t start = length;

    while ((0 < start) && (0x80 == (0xc0 & (unsigned char)text[start - 1]))) {
        start--;
    }

    if (0 < start) {

        unsigned char lead = (unsigned char)text[start - 1];

        size_t expected = (lead >= 0xf0)   ? 4
                          : (lead >= 0xe0) ? 3
                          : (lead >= 0xc0) ? 2
                                           : 1;

        if (length - (start - 1) < expected) {
            return start - 1;
        }
    }

    return length;
}

/*----------------------------------------------------------------------------*/

bool ov_log_format_vtext(ov_log_text_buf *tb, char const *format, va_list ap) {

    if (!tb || !format)
        return false;

    tb->data = tb->stack;
    tb->len = 0;
    tb->heap = false;
    tb->stack[0] = '\0';

    va_list ap_copy;
    va_copy(ap_copy, ap);

    int needed = vsnprintf(tb->stack, sizeof(tb->stack), format, ap);

    if (needed < 0) {
        va_end(ap_copy);
        tb->data = NULL;
        return false;
    }

    char *text = tb->stack;
    size_t length = (size_t)needed;

    if ((size_t)needed >= sizeof(tb->stack)) {

        /* Spill to heap buffer large enough for max chars + truncated mark */
        size_t alloc_size =
            OV_LOG_MESSAGE_MAX_CHARS + sizeof(OV_LOG_TRUNCATED_MARK);
        text = malloc(alloc_size);
        if (!text) {
            va_end(ap_copy);
            tb->data = NULL;
            return false;
        }

        int written =
            vsnprintf(text, OV_LOG_MESSAGE_MAX_CHARS + 1, format, ap_copy);
        va_end(ap_copy);

        if (written < 0) {
            free(text);
            tb->data = NULL;
            return false;
        }

        tb->data = text;
        tb->heap = true;
        length = (size_t)written;

        if (length > OV_LOG_MESSAGE_MAX_CHARS) {

            length = truncate_utf8_safe(text, OV_LOG_MESSAGE_MAX_CHARS);
            memcpy(text + length, OV_LOG_TRUNCATED_MARK,
                   sizeof(OV_LOG_TRUNCATED_MARK));
            tb->len = length + sizeof(OV_LOG_TRUNCATED_MARK) - 1;
            return true;
        }

    } else {
        va_end(ap_copy);
    }

    /* Strip trailing CR/LF from non-truncated messages */
    while ((0 < length) &&
           (('\n' == text[length - 1]) || ('\r' == text[length - 1]))) {
        text[--length] = '\0';
    }

    tb->len = length;
    return true;
}

/*----------------------------------------------------------------------------*/

size_t ov_log_utf8_sequence_length(const unsigned char *str) {

    if (!str)
        return 0;

    unsigned char c = str[0];

    if (c < 0x80)
        return 1;

    size_t length = 0;
    uint32_t min = 0;
    uint32_t value = 0;

    if ((c & 0xe0) == 0xc0) {
        length = 2;
        min = 0x80;
        value = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
        length = 3;
        min = 0x800;
        value = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
        length = 4;
        min = 0x10000;
        value = c & 0x07;
    } else {
        return 0;
    }

    for (size_t i = 1; i < length; i++) {

        /* Stops on terminating NUL as well */
        if ((str[i] & 0xc0) != 0x80)
            return 0;

        value = (value << 6) | (str[i] & 0x3f);
    }

    /* Reject overlong encodings, UTF-16 surrogates, and > U+10FFFF */
    if ((value < min) || (value > 0x10ffff) ||
        ((value >= 0xd800) && (value <= 0xdfff)))
        return 0;

    return length;
}

/*----------------------------------------------------------------------------*/

static bool append_timestamp(ov_log_buf *buf) {

    struct timespec ts = {0};

    if (!timespec_get(&ts, TIME_UTC))
        return false;

    struct tm broken_down_time = {0};

    if (0 == gmtime_r(&ts.tv_sec, &broken_down_time))
        return false;

    char time_str[25] = {0};

    if (!strftime(time_str, sizeof(time_str), "%FT%T", &broken_down_time))
        return false;

    return buf_append_printf(buf, "%s.%09ldZ", time_str, (long)ts.tv_nsec);
}

/*----------------------------------------------------------------------------*/

static bool append_json_string_content(ov_log_buf *buf, char const *str) {

    static const char hex[] = "0123456789abcdef";

    const unsigned char *c = (const unsigned char *)str;
    const unsigned char *run = c;

    while (0 != *c) {

        const char *esc = NULL;
        size_t esc_len = 0;
        char ubuf[6];

        switch (*c) {
        case '"':
            esc = "\\\"";
            esc_len = 2;
            break;
        case '\\':
            esc = "\\\\";
            esc_len = 2;
            break;
        case '\n':
            esc = "\\n";
            esc_len = 2;
            break;
        case '\r':
            esc = "\\r";
            esc_len = 2;
            break;
        case '\t':
            esc = "\\t";
            esc_len = 2;
            break;
        default:
            if ((*c < 0x20) || (0x7f == *c)) {
                ubuf[0] = '\\';
                ubuf[1] = 'u';
                ubuf[2] = '0';
                ubuf[3] = '0';
                ubuf[4] = hex[(*c >> 4) & 0x0f];
                ubuf[5] = hex[*c & 0x0f];
                esc = ubuf;
                esc_len = 6;
            } else if (*c >= 0x80) {
                size_t seq = ov_log_utf8_sequence_length(c);
                if (0 == seq) {
                    esc = "\\ufffd";
                    esc_len = 6;
                } else {
                    c += seq;
                    continue;
                }
            } else {
                c++;
                continue;
            }
            break;
        }

        if (c > run) {
            if (!ov_log_buf_append(buf, (const char *)run, (size_t)(c - run)))
                return false;
        }

        if (!ov_log_buf_append(buf, esc, esc_len))
            return false;

        c++;
        run = c;
    }

    if (c > run) {
        if (!ov_log_buf_append(buf, (const char *)run, (size_t)(c - run)))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/*
 * Escape log-injection and terminal control sequences in plain text:
 *  - '\n' becomes "\n\t" so continuation lines cannot spoof a new log entry
 *  - '\t' is preserved
 *  - C0 controls (< 0x20) and DEL (0x7F) become "\xNN"
 *  - UTF-8 C1 controls (U+0080..U+009F = 0xC2 0x80..0x9F, e.g. 8-bit CSI)
 *    become "\xC2\xNN" so terminal escape sequences cannot be injected
 *  - bytes which are no UTF-8 become "\xNN": a single 0x9B is the CSI of a
 *    terminal which is not set to UTF-8
 */
static bool append_text_content(ov_log_buf *buf, char const *str) {

    static const char hex[] = "0123456789ABCDEF";

    const unsigned char *c = (const unsigned char *)str;
    const unsigned char *run = c;

    while (0 != *c) {

        char esc[8];
        size_t esc_len = 0;
        size_t advance = 1;

        if ('\n' == *c) {
            esc[0] = '\n';
            esc[1] = '\t';
            esc_len = 2;
        } else if ('\t' == *c) {
            c++;
            continue;
        } else if ((*c < 0x20) || (0x7f == *c) ||
                   ((*c >= 0x80) && (0 == ov_log_utf8_sequence_length(c)))) {
            esc[0] = '\\';
            esc[1] = 'x';
            esc[2] = hex[(*c >> 4) & 0x0f];
            esc[3] = hex[*c & 0x0f];
            esc_len = 4;
        } else if ((0xc2 == c[0]) && (c[1] >= 0x80) && (c[1] <= 0x9f)) {
            esc[0] = '\\';
            esc[1] = 'x';
            esc[2] = 'C';
            esc[3] = '2';
            esc[4] = '\\';
            esc[5] = 'x';
            esc[6] = hex[(c[1] >> 4) & 0x0f];
            esc[7] = hex[c[1] & 0x0f];
            esc_len = 8;
            advance = 2;
        } else {
            c += (*c < 0x80) ? 1 : ov_log_utf8_sequence_length(c);
            continue;
        }

        if (c > run) {
            if (!ov_log_buf_append(buf, (const char *)run, (size_t)(c - run)))
                return false;
        }

        if (!ov_log_buf_append(buf, esc, esc_len))
            return false;

        c += advance;
        run = c;
    }

    if (c > run) {
        if (!ov_log_buf_append(buf, (const char *)run, (size_t)(c - run)))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_log_format_json(ov_log_buf *buf, ov_log_level level, char const *file,
                        char const *function, size_t line, char const *text) {

    if (!buf || !file || !function || !text)
        return false;

    ov_log_buf_reset(buf);

    bool ok = buf_append_printf(buf, "\n{\n \"PRIO\" : %d,\n \"TIME\" : \"",
                                (int)level) &&
              append_timestamp(buf) &&
              ov_log_buf_append_str(buf, "\",\n \"FILE\" : \"") &&
              append_json_string_content(buf, file) &&
              ov_log_buf_append_str(buf, "\",\n \"FUNC\" : \"") &&
              append_json_string_content(buf, function) &&
              buf_append_printf(buf, "\",\n \"LINE\" : %zu,\n \"INFO\" : \"",
                                line) &&
              append_json_string_content(buf, text) &&
              ov_log_buf_append_str(buf, "\"\n}\n");

    if (!ok)
        ov_log_buf_clear(buf);

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_log_format_plain_text(ov_log_buf *buf, ov_log_level level,
                              char const *file, char const *function,
                              size_t line, char const *text) {

    if (!buf || !file || !function || !text)
        return false;

    ov_log_buf_reset(buf);

    char const *level_string = ov_log_level_to_string(level);
    if (0 == level_string) {
        level_string = "invalid";
    }

    bool ok = append_timestamp(buf) &&
              buf_append_printf(buf, " [%s] - ", level_string) &&
              append_text_content(buf, file) &&
              buf_append_printf(buf, ":%zu (", line) &&
              append_text_content(buf, function) &&
              ov_log_buf_append_str(buf, "): ") &&
              append_text_content(buf, text) &&
              ov_log_buf_append_char(buf, '\n');

    if (!ok)
        ov_log_buf_clear(buf);

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_log_format_entry(ov_log_buf *buf, ov_log_format fmt, ov_log_level level,
                         char const *file, char const *function, size_t line,
                         char const *text) {

    if (OV_LOG_JSON == fmt)
        return ov_log_format_json(buf, level, file, function, line, text);

    return ov_log_format_plain_text(buf, level, file, function, line, text);
}
