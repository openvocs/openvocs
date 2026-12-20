/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mc_loop_data.c
        @author         Markus

        @date           2022-11-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_mc_loop_data.h"

ov_mc_loop_data ov_mc_loop_data_from_value(const ov_value *value) {

    ov_mc_loop_data out = {0};

    if (!value)
        goto error;

    const ov_value *socket = ov_value_pointer_get(value, "/" OV_KEY_SOCKET);
    const char *name = ov_value_get_string(ov_value_pointer_get(value, "/" OV_KEY_NAME));

    /* The volume is clamped as a double: a negative number cast to an
     * unsigned type is undefined and became the maximum volume. */

    double vol = ov_value_get_number(ov_value_pointer_get(value, "/" OV_KEY_VOLUME));

    if (!(vol > 0))
        vol = 0;

    if (vol > 100)
        vol = 100;

    /* A name that does not fit with its terminator is an error: cut short it
     * would be the name of another loop, and unterminated it was read beyond
     * the array. */

    if (name && (strlen(name) >= OV_MC_LOOP_NAME_MAX))
        goto error;

    out.socket =
        ov_socket_configuration_from_value(socket, (ov_socket_configuration){0});
    out.socket.type = UDP;

    if (name)
        strncpy(out.name, name, OV_MC_LOOP_NAME_MAX - 1);

    out.name[OV_MC_LOOP_NAME_MAX - 1] = 0;

    out.volume = (uint8_t)vol;

    return out;
error:
    return (ov_mc_loop_data){0};
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mc_loop_data_to_value(ov_mc_loop_data data) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (0 == data.socket.host[0])
        goto error;
    if (0 == data.name[0])
        goto error;

    /* data.name may have been filled by hand: never read beyond it */
    data.name[OV_MC_LOOP_NAME_MAX - 1] = 0;

    out = ov_value_object();
    if (!out)
        goto error;

    val = NULL;
    if (!ov_socket_configuration_to_value(data.socket, &val))
        goto error;
    if (!ov_value_object_set(out, OV_KEY_SOCKET, val))
        goto error;

    val = ov_value_string(data.name);
    if (!ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;

    val = ov_value_number(data.volume);
    if (!ov_value_object_set(out, OV_KEY_VOLUME, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}