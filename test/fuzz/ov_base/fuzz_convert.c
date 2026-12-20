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
        @file           fuzz_convert.c

        String/number and hex/binary conversions in ov_convert.

        Checks bounds safety, no UB on extreme inputs, and hex <-> binary
        round-trip consistency.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_convert.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *input = fuzz_copy(data, size);

    /* Numeric string conversions on exact-sized buffer (not NUL-terminated) */
    uint64_t u64 = 0;
    uint32_t u32 = 0;
    uint16_t u16 = 0;
    int64_t i64 = 0;
    double dbl = 0;

    if (ov_convert_string_to_uint64((const char *)input, size, &u64)) {
        char *str = 0;
        size_t slen = 0;
        FUZZ_CHECK(ov_convert_uint64_to_string(u64, &str, &slen));
        FUZZ_CHECK(0 != str);
        uint64_t again = 0;
        FUZZ_CHECK(ov_convert_string_to_uint64(str, slen, &again));
        FUZZ_CHECK(again == u64);
        free(str);
    }

    (void)ov_convert_string_to_uint32((const char *)input, size, &u32);
    (void)ov_convert_string_to_uint16((const char *)input, size, &u16);

    if (ov_convert_string_to_int64((const char *)input, size, &i64)) {
        char *str = 0;
        size_t slen = 0;
        FUZZ_CHECK(ov_convert_int64_to_string(i64, &str, &slen));
        FUZZ_CHECK(0 != str);
        int64_t again = 0;
        FUZZ_CHECK(ov_convert_string_to_int64(str, slen, &again));
        FUZZ_CHECK(again == i64);
        free(str);
    }

    (void)ov_convert_string_to_double((const char *)input, size, &dbl);
    (void)ov_convert_hex_string_to_uint64((const char *)input, size, &u64);

    /* Hex -> Binary -> Hex -> Binary round-trip */
    uint8_t *bin = 0;
    size_t bin_len = 0;
    if (ov_convert_hex_to_binary(input, size, &bin, &bin_len)) {
        FUZZ_CHECK(0 != bin);
        FUZZ_CHECK(bin_len > 0 && bin_len <= size / 2);

        uint8_t *hex = 0;
        size_t hex_len = 0;
        FUZZ_CHECK(ov_convert_binary_to_hex(bin, bin_len, &hex, &hex_len));
        FUZZ_CHECK(hex_len == bin_len * 2);

        uint8_t *bin2 = 0;
        size_t bin2_len = 0;
        FUZZ_CHECK(ov_convert_hex_to_binary(hex, hex_len, &bin2, &bin2_len));
        FUZZ_CHECK(bin2_len == bin_len);
        FUZZ_CHECK(0 == memcmp(bin, bin2, bin_len));

        free(bin2);
        free(hex);
        free(bin);
    }

    /* Binary -> Hex -> Binary round-trip */
    if (size > 0) {
        uint8_t *hex = 0;
        size_t hex_len = 0;
        FUZZ_CHECK(ov_convert_binary_to_hex(input, size, &hex, &hex_len));
        FUZZ_CHECK(hex_len == size * 2);

        uint8_t *back = 0;
        size_t back_len = 0;
        FUZZ_CHECK(ov_convert_hex_to_binary(hex, hex_len, &back, &back_len));
        FUZZ_CHECK(back_len == size);
        FUZZ_CHECK(0 == memcmp(input, back, size));

        free(back);
        free(hex);
    }

    free(input);
    return 0;
}
