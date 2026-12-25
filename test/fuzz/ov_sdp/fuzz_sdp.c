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
*/
#include "fuzz.h"

#include <ov_log/ov_log.h>
#include <ov_sdp/ov_sdp.h>
#include <stdlib.h>
#include <string.h>

/* Differential oracle:
 *
 *  1) ov_sdp_validate and ov_sdp_parse agree: what is valid MUST be parsed,
 *     what is parsed is valid.
 *  2) What ov_sdp_stringify writes of a parsed session is valid, is parsed
 *     again, and is written again as the same string (a fixpoint after one
 *     round).
 *  3) ov_sdp_session_copy writes the same string as the original.
 *
 * The input is used in a buffer of exactly its size (fuzz_copy): a read
 * behind it is reported by ASan. */

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    char *input = (char *)fuzz_copy(data, size);

    bool valid = ov_sdp_validate(input, size);

    ov_sdp_session *sess = ov_sdp_parse(input, size);
    FUZZ_CHECK(valid == (NULL != sess));

    if (sess) {

        char *first = ov_sdp_stringify(sess, false);

        if (first) {

            size_t first_len = strlen(first);
            FUZZ_CHECK(ov_sdp_validate(first, first_len));

            ov_sdp_session *again = ov_sdp_parse(first, first_len);
            FUZZ_CHECK(NULL != again);

            char *second = ov_sdp_stringify(again, false);
            FUZZ_CHECK(NULL != second);
            FUZZ_CHECK(0 == strcmp(first, second));

            free(second);
            ov_sdp_session_free(again);

            ov_sdp_session *copy = ov_sdp_session_copy(sess);
            FUZZ_CHECK(NULL != copy);

            char *third = ov_sdp_stringify(copy, false);
            FUZZ_CHECK(NULL != third);
            FUZZ_CHECK(0 == strcmp(first, third));

            free(third);
            ov_sdp_session_free(copy);
            free(first);
        }

        ov_value *val = ov_sdp_to_value(sess);
        if (val) {
            ov_sdp_session *rt = ov_sdp_from_value(val);
            ov_sdp_session_free(rt);
            ov_value_free(val);
        }

        ov_sdp_session_free(sess);
    }

    free(input);
    return 0;
}
