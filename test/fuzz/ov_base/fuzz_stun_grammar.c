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
        @file           fuzz_stun_grammar.c

        STUN/SIP quoted-string and linear whitespace grammar validators.

        Checks exact-buffer bounds safety and basic invariants across all
        validators in ov_stun_grammar.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_stun_grammar.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    char *next = 0;
    if (ov_stun_grammar_offset_linear_whitespace((const char *)input, size,
                                                 &next)) {
        FUZZ_CHECK(0 != next);
        FUZZ_CHECK((uint8_t *)next >= input);
        FUZZ_CHECK((uint8_t *)next < input + size);
    }

    bool is_qdtext = ov_stun_grammar_is_qdtext(input, size);
    bool is_pair = ov_stun_grammar_is_quoted_pair(input, size);
    bool is_content = ov_stun_grammar_is_quoted_string_content(input, size);
    bool is_qs = ov_stun_grammar_is_quoted_string(input, size);

    if (is_pair)
        FUZZ_CHECK(size == 2 && input[0] == '\\');

    if (is_qs)
        FUZZ_CHECK(size >= 2 && input[size - 1] == '"');

    /* Valid qdtext or quoted-pair must also be valid quoted-string content */
    if (is_qdtext || is_pair)
        FUZZ_CHECK(is_content);

    free(input);
    return 0;
}
