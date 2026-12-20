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
        @file           fuzz_base64.c

        Base64 and base64url: decode.

        What was decoded must be encoded, and decoded again to the same
        bytes.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_base64.h>

typedef bool (*coder)(const uint8_t *, size_t, uint8_t **, size_t *);

static void check(const uint8_t *input, size_t size, coder decode,
                  coder encode) {

    uint8_t *bytes = 0;
    size_t bytes_length = 0;

    if (!decode(input, size, &bytes, &bytes_length)) {
        free(bytes);
        return;
    }

    FUZZ_CHECK(0 != bytes);
    FUZZ_CHECK(bytes_length <= size);

    uint8_t *text = 0;
    size_t text_length = 0;

    if (encode(bytes, bytes_length, &text, &text_length)) {

        uint8_t *again = 0;
        size_t again_length = 0;

        FUZZ_CHECK(decode(text, text_length, &again, &again_length));
        FUZZ_CHECK(again_length == bytes_length);
        FUZZ_CHECK(0 == memcmp(again, bytes, bytes_length));

        free(again);
    }

    free(text);
    free(bytes);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    check(input, size, ov_base64_decode, ov_base64_encode);
    check(input, size, ov_base64_url_decode, ov_base64_url_encode);

    free(input);
    return 0;
}
