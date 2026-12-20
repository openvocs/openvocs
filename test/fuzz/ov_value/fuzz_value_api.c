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

#include <ov_value/ov_value_api.h>
#include <ov_value/ov_value.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    (void)ov_value_api_get_event(json);
    (void)ov_value_api_get_uuid(json);
    (void)ov_value_api_get_type(json);
    (void)ov_value_api_get_error_code(json);
    (void)ov_value_api_get_error_desc(json);
    (void)ov_value_api_get_parameter(json);
    (void)ov_value_api_get_response(json);

    ov_value *ok_resp = ov_value_api_create_success_response(json);
    if (ok_resp) {
        FUZZ_CHECK(ov_value_api_get_response(ok_resp) != NULL);
        ok_resp = ov_value_free(ok_resp);
    }

    ov_value *err_resp =
        ov_value_api_create_error_response(json, 400, "fuzz error");
    if (err_resp) {
        FUZZ_CHECK(400 == ov_value_api_get_error_code(err_resp));
        err_resp = ov_value_free(err_resp);
    }

    json = ov_value_free(json);
    return 0;
}
