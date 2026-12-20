/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           fuzz_grammar.c

        The text of USERNAME, REALM, NONCE and SOFTWARE, and what a text is
        made of.

        Text which is valid can be written as attribute and read again.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_stun_grammar.h>
#include <ov_ice/ov_stun_nonce.h>
#include <ov_ice/ov_stun_realm.h>
#include <ov_ice/ov_stun_software.h>
#include <ov_ice/ov_stun_username.h>

typedef bool (*validate)(const uint8_t *, size_t);
typedef bool (*encode)(uint8_t *, size_t, uint8_t **, const uint8_t *, size_t);
typedef bool (*decode)(const uint8_t *, size_t, uint8_t **, size_t *);

static void round_trip(const uint8_t *text, size_t size, validate v, encode e,
                       decode d) {

    if (!v(text, size))
        return;

    FUZZ_CHECK(size > 0);

    size_t padded = (size + 3) & ~(size_t)3;
    uint8_t *buffer = calloc(1, padded + 4);
    uint8_t *next = NULL;
    FUZZ_CHECK(0 != buffer);

    // one byte less is not enough
    FUZZ_CHECK(!e(buffer, padded + 3, &next, text, size));

    FUZZ_CHECK(e(buffer, padded + 4, &next, text, size));
    FUZZ_CHECK(next == buffer + padded + 4);

    uint8_t *out = NULL;
    size_t len = 0;

    FUZZ_CHECK(d(buffer, padded + 4, &out, &len));
    FUZZ_CHECK(len == size);
    FUZZ_CHECK(out == buffer + 4);
    FUZZ_CHECK(0 == memcmp(out, text, size));

    free(buffer);
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *text = fuzz_copy(data, size);

    char *next = NULL;

    if (ov_stun_grammar_offset_linear_whitespace((char *)text, size, &next)) {

        // something which is no whitespace, within the text
        FUZZ_CHECK(next >= (char *)text);
        FUZZ_CHECK(next < (char *)text + size);
    }

    bool qdtext = ov_stun_grammar_is_qdtext(text, size);
    bool content = ov_stun_grammar_is_quoted_string_content(text, size);
    bool quoted = ov_stun_grammar_is_quoted_string(text, size);
    ov_stun_grammar_is_quoted_pair(text, size);

    if (qdtext) {

        FUZZ_CHECK(size > 0);

        // nothing a quoted string ends at, or is cut at
        for (size_t i = 0; i < size; i++) {
            FUZZ_CHECK('"' != text[i]);
            FUZZ_CHECK('\\' != text[i]);
            FUZZ_CHECK(0 != text[i]);
        }

        // text is content of a quoted string
        FUZZ_CHECK(content);
    }

    if (quoted) {
        FUZZ_CHECK(size >= 2);
        FUZZ_CHECK('"' == text[size - 1]);
    }

    round_trip(text, size, ov_stun_username_validate, ov_stun_username_encode,
               ov_stun_username_decode);
    round_trip(text, size, ov_stun_realm_validate, ov_stun_realm_encode,
               ov_stun_realm_decode);
    round_trip(text, size, ov_stun_software_validate, ov_stun_software_encode,
               ov_stun_software_decode);
    round_trip(text, size, ov_stun_nonce_validate, ov_stun_nonce_encode,
               ov_stun_nonce_decode);

    ov_stun_nonce_is_rfc8489(text, size);
    ov_stun_nonce_decode_rfc8489_password_algorithm_set(text, size);
    ov_stun_nonce_decode_rfc8489_username_anonymity_set(text, size);

    free(text);
    return 0;
}
