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
        @file           ov_app_protocol.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_app_protocol.h"

#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <stdio.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

bool ov_app_protocol_set(ov_value *parameter) {

    char text[30] = {0};
    snprintf(text, sizeof(text), "%i.%i", OV_APP_PROTOCOL_MAJOR,
             OV_APP_PROTOCOL_MINOR);

    ov_value *version = ov_value_string(text);
    if (version && ov_value_object_set(parameter, OV_APP_PROTOCOL_KEY, version))
        return true;

    ov_value_free(version);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Up to 5 digits. @returns the first character after them, NULL without */
static const char *read_number(const char *text, uint32_t *out) {

    size_t digits = strspn(text, "0123456789");
    if ((0 == digits) || (5 < digits)) return NULL;

    *out = 0;
    for (size_t i = 0; i < digits; i++)
        *out = 10 * *out + (uint32_t)(text[i] - '0');

    return text + digits;
}

/*----------------------------------------------------------------------------*/

ov_app_protocol_result ov_app_protocol_check(const ov_value *input,
                                             const char *type, int socket) {

    uint32_t major = 0;
    uint32_t minor = 0;

    const char *text = ov_value_get_string(
        ov_value_pointer_get(input, "/parameter/" OV_APP_PROTOCOL_KEY));
    if (!text) return OV_APP_PROTOCOL_NONE;

    const char *next = read_number(text, &major);
    next = (next && ('.' == *next)) ? read_number(next + 1, &minor) : NULL;

    // (not logged: it may be anything)
    if (!next || (0 != *next)) return OV_APP_PROTOCOL_NONE;

    if (OV_APP_PROTOCOL_MAJOR != major) {

        ov_log_error("%s at socket %i has version %u.%u of the protocol, this "
                     "service %i.%i: they may not understand each other, update "
                     "both to the same version",
                     type ? type : "peer", socket, major, minor,
                     OV_APP_PROTOCOL_MAJOR, OV_APP_PROTOCOL_MINOR);
        return OV_APP_PROTOCOL_MAJOR_DIFFERS;
    }

    if (OV_APP_PROTOCOL_MINOR != minor) {

        ov_log_info("%s at socket %i has version %u.%u of the protocol, this "
                    "service %i.%i: what only one of them has is not used",
                    type ? type : "peer", socket, major, minor,
                    OV_APP_PROTOCOL_MAJOR, OV_APP_PROTOCOL_MINOR);
        return OV_APP_PROTOCOL_MINOR_DIFFERS;
    }

    return OV_APP_PROTOCOL_SAME;
}
