/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_app_msg.c
        @author         Markus Töpfer

        @date           2025-01-11


        ------------------------------------------------------------------------
*/
#include "../include/ov_vad_app_msg.h"

#include <ov_app/ov_app_protocol.h>
#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value_api.h>

/*---------------------------------------------------------------------------*/

ov_value *ov_vad_app_msg_register(void) {

    ov_value *out = ov_value_api_message_create(OV_KEY_REGISTER, NULL, 0);

    // (an optional one)
    (void)ov_app_protocol_set(ov_value_api_set_parameter(out));
    return out;
}

/*---------------------------------------------------------------------------*/

ov_value *ov_vad_app_msg_loops(void) {

    ov_value *out = ov_value_api_message_create(OV_KEY_LOOPS, NULL, 0);
    return out;
}
