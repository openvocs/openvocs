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
        @file           fuzz_uri.c

        URI parser: ov_uri_from_string and ov_uri_string_is_valid.

        Both must agree on what an URI is, and an URI which was parsed must
        be written and parsed again.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <limits.h>

#include <ov_base/ov_uri.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    char *input = (char *)fuzz_copy(data, size);

    bool valid = ov_uri_string_is_valid(input, size);
    ov_uri *uri = ov_uri_from_string(input, size);

    FUZZ_CHECK(valid == (0 != uri));

    if (0 != uri) {

        char *string = ov_uri_to_string(uri);
        FUZZ_CHECK(0 != string);

        /* An empty authority is not kept: "//" is written as "", which is
         * no URI for the parser. */

        if (0 != string[0]) {

            ov_uri *again = ov_uri_from_string(string, strlen(string));
            FUZZ_CHECK(0 != again);

            char *second = ov_uri_to_string(again);
            FUZZ_CHECK(0 != second);
            FUZZ_CHECK(0 == strcmp(string, second));

            free(second);
            ov_uri_free(again);
        }

        free(string);
        ov_uri_free(uri);
    }

    free(input);

    /* Dot segments: the input is a string shorter than PATH_MAX, the
     * output a buffer of PATH_MAX */

    if (size < PATH_MAX) {

        char *path = fuzz_copy_string(data, size);
        char *out = calloc(1, PATH_MAX);
        FUZZ_CHECK(0 != out);

        if (ov_uri_path_remove_dot_segments(path, out)) {
            FUZZ_CHECK(0 != memchr(out, 0, PATH_MAX));
            FUZZ_CHECK(strlen(out) <= strlen(path) + 1);
        }

        free(out);
        free(path);
    }

    return 0;
}
