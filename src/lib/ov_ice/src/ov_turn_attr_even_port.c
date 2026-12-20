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
        @file           ov_turn_attr_even_port.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "../include/ov_turn_attr_even_port.h"

bool ov_turn_attr_is_even_port(const uint8_t *buffer, size_t length) {

    if (!buffer || length < 8)
        goto error;

    uint16_t type = ov_stun_attribute_get_type(buffer, length);
    int64_t size = ov_stun_attribute_get_length(buffer, length);

    if (type != TURN_EVEN_PORT)
        goto error;

    // one octet, and 3 of padding (RFC 8656 18.6)
    if (size != 1)
        goto error;

    return true;

error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *                        SERIALIZATION / DESERIALIZATION
 *
 *      ------------------------------------------------------------------------
 */

size_t ov_turn_attr_even_port_encoding_length(void) { return 8; }

/*----------------------------------------------------------------------------*/

bool ov_turn_attr_even_port_encode(uint8_t *buffer, size_t length,
                                   uint8_t **next, bool set) {

    if (!buffer)
        goto error;

    size_t len = ov_turn_attr_even_port_encoding_length();

    if (length < len)
        goto error;

    uint8_t value = set ? 0x80 : 0;

    return ov_stun_attribute_encode(buffer, length, next, TURN_EVEN_PORT,
                                    &value, 1);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_turn_attr_even_port_decode(const uint8_t *buffer, size_t length,
                                   bool *set) {

    if (!buffer || length < 8 || !set)
        goto error;

    if (!ov_turn_attr_is_even_port(buffer, length))
        goto error;

    *set = false;

    if (buffer[4] & 0x80)
        *set = true;

    return true;
error:
    return false;
}
