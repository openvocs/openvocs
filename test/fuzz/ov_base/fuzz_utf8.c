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
        @file           fuzz_utf8.c

        UTF-8: validation and decoding of code points.

        The functions must agree: a sequence is valid if and only if it can
        be decoded code point by code point up to its end.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_utf8.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (0 == size)
        return 0;

    uint8_t *input = fuzz_copy(data, size);

    bool valid = ov_utf8_validate_sequence(input, size);

    uint8_t *last = ov_utf8_last_valid(input, size, false);

    if (0 != last) {
        FUZZ_CHECK(last >= input);
        FUZZ_CHECK(last <= input + size);
    }

    if (valid)
        FUZZ_CHECK(last == input + size);

    /* Code point by code point */

    size_t offset = 0;
    bool decoded_all = true;

    while (offset < size) {

        uint64_t bytes = 0;
        ov_utf8_decode_code_point(input + offset, size - offset, &bytes);

        if (0 == bytes) {
            decoded_all = false;
            break;
        }

        FUZZ_CHECK(bytes <= 4);
        FUZZ_CHECK(bytes <= size - offset);
        offset += bytes;
    }

    FUZZ_CHECK(valid == decoded_all);

    free(input);
    return 0;
}
