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

#include <ov_ice/ov_ice_candidate.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_msg.h>
#include <ov_value/ov_value.h>
#include <ov_sdp/ov_sdp.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size == 0 || size > 4096)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (json) {
        (void)ov_ice_proxy_vocs_msg_get_session_id(json);
        (void)ov_ice_proxy_vocs_msg_get_response_session_id(json);

        ov_value *req = ov_ice_proxy_vocs_msg_create_session();
        ov_value *resp =
            ov_ice_proxy_vocs_msg_client_response_from_ice_session_create(req,
                                                                          json);
        resp = ov_value_free(resp);
        req = ov_value_free(req);

        ov_ice_candidate_info info = ov_ice_candidate_info_from_value(json);
        ov_value *cand =
            ov_ice_proxy_vocs_msg_candidate("sess-fuzz", &info);
        cand = ov_value_free(cand);

        json = ov_value_free(json);
    }

    ov_sdp_session *sdp = ov_sdp_parse((const char *)data, size);
    sdp = ov_sdp_session_free(sdp);

    return 0;
}
