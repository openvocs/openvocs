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

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static bool muted = false;
    if (!muted) {
        ov_log_mute();
        muted = true;
    }

    (void)ov_sdp_validate((const char *)data, size);

    ov_sdp_session *sess = ov_sdp_parse((const char *)data, size);
    if (sess) {
        char *str = ov_sdp_stringify(sess, false);
        free(str);

        ov_value *val = ov_sdp_to_value(sess);
        if (val) {
            ov_sdp_session *rt = ov_sdp_from_value(val);
            ov_sdp_session_free(rt);
            ov_value_free(val);
        }

        ov_sdp_session *copy = ov_sdp_session_copy(sess);
        ov_sdp_session_free(copy);
        ov_sdp_session_free(sess);
    }

    return 0;
}
