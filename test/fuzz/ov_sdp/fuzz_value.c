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
#include <ov_value/ov_value.h>
#include <stdlib.h>
#include <string.h>

/* SDP in its JSON form (ov_sdp_from_value), as a peer may send it:
 *
 *  1) Any JSON: what ov_sdp_from_value accepts is written as valid SDP.
 *  2) The JSON form of a session is accepted again, and gives the same JSON
 *     form (a fixpoint after one round).
 *  3) The same for the session of an input which is SDP: its JSON form MUST be
 *     accepted. */

static void round_trip(const ov_value *json, bool must) {

    ov_sdp_session *sess = ov_sdp_from_value(json);

    if (must)
        FUZZ_CHECK(NULL != sess);

    if (!sess)
        return;

    char *first = ov_sdp_stringify(sess, false);
    FUZZ_CHECK(NULL != first);
    FUZZ_CHECK(ov_sdp_validate(first, strlen(first)));

    ov_value *val = ov_sdp_to_value(sess);
    FUZZ_CHECK(NULL != val);

    ov_sdp_session *again = ov_sdp_from_value(val);
    FUZZ_CHECK(NULL != again);

    char *second = ov_sdp_stringify(again, false);
    FUZZ_CHECK(NULL != second);

    ov_value *val_again = ov_sdp_to_value(again);
    FUZZ_CHECK(ov_value_equals(val, val_again));

    ov_value_free(val_again);
    ov_value_free(val);
    free(second);
    free(first);
    ov_sdp_session_free(again);
    ov_sdp_session_free(sess);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (0 == size)
        return 0;

    char *input = (char *)fuzz_copy(data, size);

    ov_value *json =
        ov_value_json_parse(input, size, ov_value_config_default(), NULL);

    if (json) {

        round_trip(json, false);

        // {"sdp": ...} as within the messages
        ov_sdp_session_free(ov_sdp_session_from_value(json));
        ov_value_free(json);
    }

    ov_sdp_session *sess = ov_sdp_parse(input, size);

    if (sess) {

        ov_value *val = ov_sdp_to_value(sess);
        FUZZ_CHECK(NULL != val);
        round_trip(val, true);

        ov_value_free(val);
        ov_sdp_session_free(sess);
    }

    free(input);
    return 0;
}
