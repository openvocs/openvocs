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

#include <ov_value/ov_value.h>
#include <ov_loop/ov_mixer_msg.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    ov_value *json = ov_value_json_parse(
        (const char *)data, size, ov_value_config_default(), NULL);
    if (!json)
        return 0;

    ov_mixer_config cfg = ov_mixer_msg_configure_from_value(json);
    (void)cfg;

    (void)ov_mixer_msg_acquire_get_username(json);
    ov_mixer_forward fwd = ov_mixer_msg_acquire_get_forward(json);
    (void)fwd;

    ov_mc_loop_data ldata = ov_mixer_msg_join_from_value(json);
    (void)ldata;

    (void)ov_mixer_msg_leave_from_value(json);
    (void)ov_mixer_msg_volume_get_name(json);
    (void)ov_mixer_msg_volume_get_volume(json);

    uint32_t ssrcs[OV_MIXER_MSG_IGNORE_MAX];
    size_t ssrcs_count = 0;
    (void)ov_mixer_msg_ignore_get_ssrcs(json, ssrcs, &ssrcs_count);

    json = ov_value_free(json);
    return 0;
}
