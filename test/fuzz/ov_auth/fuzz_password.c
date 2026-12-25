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

#include <ov_auth/ov_password.h>
#include <ov_value/ov_value.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    /* Skip only valid, expensive KDF configurations so mutation fuzzing stays
     * fast while still exercising invalid/out-of-range/negative/malformed JSON. */
    bool skip_expensive = false;
    if (ov_value_is_object(json)) {
        const ov_value *wf =
            ov_value_object_get(json, OV_AUTH_KEY_WORKFACTOR);
        const ov_value *bs =
            ov_value_object_get(json, OV_AUTH_KEY_BLOCKSIZE);
        const ov_value *pa =
            ov_value_object_get(json, OV_AUTH_KEY_PARALLEL);

        const double r = bs ? ov_value_get_number(bs) : 0;
        const double p = pa ? ov_value_get_number(pa) : 0;

        // as ov_password_is_valid(): 0 is as if it was missing
        if ((0 != r) || (0 != p)) {
            const double n = wf ? ov_value_get_number(wf) : 0;
            if ((n > 1024 && n <= 1048576) || (r > 8 && r <= 1024) ||
                (p > 2 && p <= 65535))
                skip_expensive = true;
        } else if (wf && ov_value_is_number(wf)) {
            double iters = ov_value_get_number(wf);
            if (iters > 2048 && iters <= 10000000)
                skip_expensive = true;
        }
    }

    if (!skip_expensive) {
        (void)ov_password_is_valid("fuzz-password", json);
    }

    json = ov_value_free(json);
    return 0;
}
