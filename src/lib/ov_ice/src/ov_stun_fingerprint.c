/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stun_fingerprint.c
        @author         Markus Toepfer

        @date           2018-10-22

        @ingroup        ov_stun

        @brief          Implementation of RFC 5389 attribute "fingerprint"


        ------------------------------------------------------------------------
*/
#include "../include/ov_stun_fingerprint.h"
#include <ov_base/ov_crc32.h>

/*      ------------------------------------------------------------------------
 *
 *                              FRAME CHECKING
 *
 *      ------------------------------------------------------------------------
 */

bool ov_stun_attribute_frame_is_fingerprint(const uint8_t *buffer,
                                            size_t length) {

    if (!buffer || length < 8)
        goto error;

    uint16_t type = ov_stun_attribute_get_type(buffer, length);
    int64_t size = ov_stun_attribute_get_length(buffer, length);

    if (type != STUN_FINGERPRINT)
        goto error;

    if (size != 4)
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

size_t ov_stun_fingerprint_encoding_length(void) { return 8; }

/*----------------------------------------------------------------------------*/

bool ov_stun_add_fingerprint(uint8_t *head, size_t length, uint8_t *start,
                             uint8_t **next) {

    if (!head || !start || !length || (start < head + 20))
        goto error;

    if (length < (size_t)(start - head) + 8)
        goto error;

    size_t len = (size_t)((start - head) + 8);

    if (len < 28)
        goto error;

    if (length < len)
        goto error;

    // the length of the header has 16 bit
    if (len - 20 > UINT16_MAX)
        goto error;

    // not starting at multiple of 32 bit
    if (((start - head) % 4) != 0)
        goto error;

    if (!ov_stun_attribute_set_type(start, 4, STUN_FINGERPRINT))
        goto error;

    if (!ov_stun_attribute_set_length(start, 4, 4))
        goto error;

    // set length including fingerprint, excluding the header
    if (!ov_stun_frame_set_length(head, length, (uint16_t)(len - 20)))
        goto error;

    // compute fingerprint

    uint32_t crc = ov_crc32_zlib(0, head, ((size_t)(start - head)));
    crc ^= 0x5354554e;

    start[4] = crc >> 24;
    start[5] = (crc >> 16) & 0xff;
    start[6] = (crc >> 8) & 0xff;
    start[7] = crc & 0xff;

    if (next)
        *next = start + 8;

    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_check_fingerprint(uint8_t *head, size_t length, uint8_t *attr[],
                               size_t attr_size, bool must_be_set) {

    if (!head || !attr || length < 20 || attr_size < 1)
        goto error;

    uint32_t crc = 0;
    size_t len = 0;
    uint8_t *finger = NULL;

    /* FINGERPRINT is the last attribute of a frame (RFC 8489 14.7). One
     * with something behind it is no fingerprint of that frame: attributes
     * had been dropped without a word. */

    for (size_t i = 0; i < attr_size; i++) {

        if (!attr[i])
            break;

        if ((attr[i] < head) || ((size_t)(attr[i] - head) >= length))
            goto error;

        if (ov_stun_attribute_frame_is_fingerprint(attr[i],
                                                   length - ((size_t)(attr[i] - head)))) {

            if ((i + 1 < attr_size) && attr[i + 1])
                goto error;

            if ((size_t)(attr[i] - head) + 8 != length)
                goto error;

            finger = attr[i];
        }
    }

    if (!finger) {

        if (must_be_set)
            goto error;

        // nothing to check
        return true;
    }

    /* The CRC is one over the frame with the length it has with the
     * fingerprint, which is the length it has: nothing is changed. */

    if (finger < head + 20)
        goto error;

    len = (size_t)((finger - head) - 12); // + 8 - 20

    if ((int64_t)len != ov_stun_frame_get_length(head, length))
        goto error;

    crc = ov_crc32_zlib(0, head, ((size_t)(finger - head)));
    crc = crc ^ 0x5354554e;

    uint32_t sent = ((uint32_t)finger[4] << 24) | ((uint32_t)finger[5] << 16) |
                    ((uint32_t)finger[6] << 8) | finger[7];

    if (crc != sent)
        goto error;

    return true;
error:
    return false;
}
