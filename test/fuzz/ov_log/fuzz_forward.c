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
        @file           fuzz_forward.c
        @author         Markus Töpfer

        @date           2026-12-24

        @brief          Fuzz target for ov_log_forward_add: ov_cc queues the log
                        messages which other processes and clients send. Whatever
                        they are, the strings taken are valid UTF-8, and only
                        the text of the message has control characters.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"
#include "ov_log_format.h"
#include <ov_log/ov_log_forward.h>

/*----------------------------------------------------------------------------*/

/* The next string of the input, up to a 0 or its end. NULL for an empty one:
 * the caller has no such field. A copy of its own, a read behind it is found */
static char *next_string(const uint8_t **data, size_t *size) {

    size_t length = 0;
    while ((length < *size) && (0 != (*data)[length])) length++;

    char *out = length ? fuzz_copy_string(*data, length) : NULL;

    const size_t used = (length < *size) ? length + 1 : length;
    *data += used;
    *size -= used;

    return out;
}

/*----------------------------------------------------------------------------*/

/* A field of the header, not terminated if the string is too long */
static void set_field(char *out, size_t size, const char *string) {

    if (string) memcpy(out, string, strnlen(string, size));
}

/*----------------------------------------------------------------------------*/

static void check_string(const char *string, bool control_allowed) {

    FUZZ_CHECK(NULL != string);

    while (0 != *string) {

        const unsigned char *s = (const unsigned char *)string;
        const size_t length = ov_log_utf8_sequence_length(s);

        FUZZ_CHECK(0 != length);

        if (!control_allowed) {
            FUZZ_CHECK((0x20 <= s[0]) && (0x7f != s[0]));
            FUZZ_CHECK((2 != length) || (0xc2 != s[0]) || (0x9f < s[1]));
        }

        string += length;
    }
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size < 2) return 0;

    FUZZ_CHECK(ov_log_forward_start("fuzz"));

    ov_log_entry entry = {.level = (ov_log_level)((int8_t)data[0]),
                          .line = data[1],
                          .pid = (int8_t)data[1]};
    data += 2;
    size -= 2;

    char *part[8] = {0};
    for (size_t i = 0; i < 8; i++) part[i] = next_string(&data, &size);

    set_field(entry.uuid, sizeof(entry.uuid), part[0]);
    set_field(entry.time, sizeof(entry.time), part[1]);
    entry.origin = part[2];
    entry.host = part[3];
    entry.application = part[4];
    entry.file = part[5];
    entry.function = part[6];
    entry.message = part[7];

    const bool added = ov_log_forward_add(&entry);

    // nothing of the caller is kept
    for (size_t i = 0; i < 8; i++) free(part[i]);

    FUZZ_CHECK((added ? 1 : 0) == ov_log_forward_waiting());

    ov_log_entry *taken = ov_log_forward_take(10, SIZE_MAX);
    FUZZ_CHECK(added == (NULL != taken));

    if (taken) {

        FUZZ_CHECK(NULL == taken->next);
        FUZZ_CHECK((0 <= (int)taken->level) &&
                   (OV_LOG_INVALID > taken->level));
        FUZZ_CHECK(0 != taken->uuid[0]);
        FUZZ_CHECK(0 != taken->time[0]);
        FUZZ_CHECK(taken->origin && (0 != taken->origin[0]));

        check_string(taken->uuid, false);
        check_string(taken->time, false);
        check_string(taken->origin, false);
        check_string(taken->host, false);
        check_string(taken->application, false);
        check_string(taken->file, false);
        check_string(taken->function, false);
        check_string(taken->message, true);
    }

    ov_log_entry_free(taken);
    ov_log_forward_stop();
    return 0;
}
