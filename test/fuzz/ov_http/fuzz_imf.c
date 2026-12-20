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

#include <ov_base/ov_imf.h>
#include <ov_http/ov_mimetype.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    // Exact-size non-NUL-terminated copy detects any OOB read under ASan
    uint8_t *copy = fuzz_copy(data, size);

    char *next = NULL;
    struct tm tm_out = ov_imf_timestamp_to_tm((const char *)copy, size, &next);
    if (tm_out.tm_mday != 0) {
        FUZZ_CHECK(tm_out.tm_sec >= 0 && tm_out.tm_sec <= 60);
        FUZZ_CHECK(tm_out.tm_min >= 0 && tm_out.tm_min <= 59);
        FUZZ_CHECK(tm_out.tm_hour >= 0 && tm_out.tm_hour <= 23);
        FUZZ_CHECK(tm_out.tm_mday >= 1 && tm_out.tm_mday <= 31);
        FUZZ_CHECK(tm_out.tm_mon >= 0 && tm_out.tm_mon <= 11);
        FUZZ_CHECK(tm_out.tm_wday >= 0 && tm_out.tm_wday <= 6);
        FUZZ_CHECK(next != NULL);
        FUZZ_CHECK((const uint8_t *)next >= copy &&
                   (const uint8_t *)next <= copy + size);
    }

    (void)ov_mimetype_from_file_extension((const char *)copy, size);

    free(copy);
    return 0;
}
