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

#include <ov_ice_proxy/ov_ice_config_from_generic.h>
#include <ov_ice_proxy/ov_ice_proxy_generic.h>
#include <ov_ice_proxy/ov_ice_proxy_generic_dtls_config.h>
#include <ov_ice_proxy/ov_ice_proxy_vocs_stream_forward.h>
#include <ov_value/ov_value.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    ov_ice_proxy_generic_config gcfg =
        ov_ice_proxy_generic_config_from_value(json);
    ov_ice_config icfg = ov_ice_config_from_generic(gcfg);
    (void)icfg;

    ov_ice_proxy_generic_dtls_config dcfg =
        ov_ice_proxy_generic_dtls_config_from_value(json);
    (void)dcfg;

    ov_ice_proxy_vocs_stream_forward_data fdata =
        ov_ice_proxy_vocs_stream_forward_data_from_value(json);
    ov_value *back =
        ov_ice_proxy_vocs_stream_forward_data_to_value(fdata);
    back = ov_value_free(back);

    ov_ice_proxy_vocs_stream_forward_data rdata =
        ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(json);
    (void)rdata;

    json = ov_value_free(json);
    return 0;
}
