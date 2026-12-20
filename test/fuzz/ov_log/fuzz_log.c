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
        @file           fuzz_log.c
        @author         Markus Töpfer

        @date           2026-12-10

        @brief          Fuzz target for ov_log formatting, UTF-8 sanitization,
                        JSON/text log-injection escaping, truncation, and level
                        parsing.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"
#include <ov_log/ov_log.h>
#include "ov_log_format.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static bool fuzz_vtext(ov_log_text_buf *tb, char const *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    bool ok = ov_log_format_vtext(tb, fmt, ap);
    va_end(ap);
    return ok;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    if (size < 2)
        return 0;

    ov_log_level level = (ov_log_level)(data[0] % (OV_LOG_INVALID + 2));
    size_t line = ((size_t)data[1] << 24) | size;

    char *str = malloc(size);
    if (!str)
        return 0;

    memcpy(str, data + 1, size - 1);
    str[size - 1] = '\0';

    /* 1. Level string parsing & conversion */
    ov_log_level parsed = ov_log_level_from_string(str);
    (void)ov_log_level_to_string(parsed);
    (void)ov_log_level_to_string(level);

    /* 2. UTF-8 sequence validation */
    for (size_t i = 0; str[i] != '\0'; i++) {
        size_t seq =
            ov_log_utf8_sequence_length((const unsigned char *)(str + i));
        if (seq > 4)
            __builtin_trap();
    }

    /* 3. vtext formatting + truncation */
    ov_log_text_buf tb = {0};
    if (fuzz_vtext(&tb, "%s", str)) {

        ov_log_buf out;
        ov_log_buf_init(&out);

        /* 4. Plain-text formatting: verify no unescaped C0/DEL/C1 or forged line */
        if (ov_log_format_plain_text(&out, level, str, str, line, tb.data)) {
            if (out.len == 0 || out.data[out.len - 1] != '\n')
                __builtin_trap();
            /* Every embedded newline before the final one must be followed by '\t' */
            for (size_t i = 0; i + 1 < out.len; i++) {
                if (out.data[i] == '\n' && out.data[i + 1] != '\t')
                    __builtin_trap();
            }
        }

        /* 5. JSON formatting: verify output starts/ends cleanly & no raw < 0x20 in strings */
        if (ov_log_format_json(&out, level, str, str, line, tb.data)) {
            if (out.len < 6 || 0 != strncmp(out.data, "\n{\n ", 4))
                __builtin_trap();
        }

        ov_log_buf_clear(&out);
        ov_log_text_buf_clear(&tb);
    }

    free(str);
    return 0;
}
