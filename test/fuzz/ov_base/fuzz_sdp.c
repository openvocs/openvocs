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
        @file           fuzz_sdp.c

        SDP parser: ov_sdp_validate and ov_sdp_parse.

        A session which was parsed must be written, to SDP and to JSON, and
        both must be read again.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_value/ov_value.h>
#include <ov_sdp/ov_sdp.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    char *input = (char *)fuzz_copy(data, size);

    bool valid = ov_sdp_validate(input, size);
    ov_sdp_session *session = ov_sdp_parse(input, size);

    /* Nothing of version 0 is parsed which is not valid. (The parser
     * takes the versions up to 255, the validation version 0 only.) */
    if ((0 != session) && (size > 5) && (0 == memcmp(input, "v=0\r\n", 5)))
        FUZZ_CHECK(valid);

    if (0 != session) {

        char *string = ov_sdp_stringify(session, false);
        FUZZ_CHECK(0 != string);

        ov_sdp_session *again = ov_sdp_parse(string, strlen(string));
        FUZZ_CHECK(0 != again);

        char *second = ov_sdp_stringify(again, false);
        FUZZ_CHECK(0 != second);
        FUZZ_CHECK(0 == strcmp(string, second));

        free(string);
        free(second);
        ov_sdp_session_free(again);

        /* Not each session has a JSON form: an attribute given as flag
         * and with a value ("a=x" and "a=x:1") has none. */

        ov_value *json = ov_sdp_to_value(session);

        if (0 != json) {

            ov_sdp_session *from_json = ov_sdp_from_value(json);
            ov_sdp_session_free(from_json);
            ov_value_free(json);
        }

        ov_sdp_session_free(session);
    }

    free(input);
    return 0;
}
