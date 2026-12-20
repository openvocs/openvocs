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
#include "ov_io_internal.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    uint8_t *copy = fuzz_copy(data, size);

    const uint8_t *hostname = NULL;
    size_t hostname_len = 0;

    if (parse_sni_extension(copy, size, &hostname, &hostname_len)) {
        FUZZ_CHECK(hostname != NULL);
        FUZZ_CHECK(hostname_len > 0);
        FUZZ_CHECK(hostname == copy + 5);
        FUZZ_CHECK(size >= 5);
        size_t list_len = ((size_t)copy[0] << 8) | (size_t)copy[1];
        FUZZ_CHECK(list_len == hostname_len + 3);
        FUZZ_CHECK(list_len + 2 == size);
        FUZZ_CHECK((size_t)(hostname - copy) + hostname_len == size);
        for (size_t i = 0; i < hostname_len; i++) {
            uint8_t c = hostname[i];
            FUZZ_CHECK(c > 0x20);
            FUZZ_CHECK(c < 0x7f);
            FUZZ_CHECK(c != '/');
            FUZZ_CHECK(c != '\\');
        }
    }

    free(copy);
    return 0;
}
