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
        @file           ov_turn_attr_xor_peer_address.c
        @author         Markus Töpfer

        @date           2022-01-21


        ------------------------------------------------------------------------
*/
#include "../include/ov_turn_attr_xor_peer_address.h"
#include "../include/ov_stun_xor_mapped_address.h"

/*
 *      ------------------------------------------------------------------------
 *
 *                              FRAME CHECKING
 *
 *      ------------------------------------------------------------------------
 */

bool ov_turn_attr_frame_is_xor_peer_address(const uint8_t *buffer,
                                            size_t length) {

    if (!buffer || length < 12)
        goto error;

    uint16_t type = ov_stun_attribute_get_type(buffer, length);
    int64_t size = ov_stun_attribute_get_length(buffer, length);

    if (type != TURN_XOR_PEER_ADDRESS)
        goto error;

    // check family + size
    switch (*(uint8_t *)(buffer + 5)) {

    case 0x01:

        if (size != 8)
            goto error;
        break;

    case 0x02:

        if (size != 20)
            goto error;
        break;

    default:
        goto error;
    }

    // all of the address is part of the buffer
    if (length < (size_t)size + 4)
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

size_t ov_turn_attr_xor_peer_address_encoding_length(
    const struct sockaddr_storage *sa) {

    if (!sa)
        goto error;

    if (sa->ss_family == AF_INET)
        return 12;

    if (sa->ss_family == AF_INET6)
        return 24;

error:
    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_turn_attr_xor_peer_address_encode(uint8_t *buffer, size_t length,
                                          const uint8_t *head, uint8_t **next,
                                          const struct sockaddr_storage *sa) {

    return ov_stun_xor_address_encode(buffer, length, head, next, sa,
                                      TURN_XOR_PEER_ADDRESS);
}

/*----------------------------------------------------------------------------*/

bool ov_turn_attr_xor_peer_address_decode(const uint8_t *buffer, size_t length,
                                          const uint8_t *head,
                                          struct sockaddr_storage **address) {

    if (!buffer || (length < 12) ||
        !ov_turn_attr_frame_is_xor_peer_address(buffer, length))
        return false;

    return ov_stun_xor_address_decode(buffer, length, head, address);
}
