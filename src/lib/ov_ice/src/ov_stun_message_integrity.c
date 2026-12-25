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
        @file           ov_stun_message_integrity.c
        @author         Markus Toepfer

        @date           2018-10-22

        @ingroup        ov_stun

        @brief          Implementation of RFC 5389 attribute "message integrity"


        ------------------------------------------------------------------------
*/
#include "../include/ov_stun_message_integrity.h"

#include <openssl/crypto.h>

/*      ------------------------------------------------------------------------
 *
 *                              FRAME CHECKING
 *
 *      ------------------------------------------------------------------------
 */

bool ov_stun_attribute_frame_is_message_integrity(const uint8_t *buffer,
                                                  size_t length) {

    if (!buffer || length < 24)
        goto error;

    uint16_t type = ov_stun_attribute_get_type(buffer, length);
    int64_t size = ov_stun_attribute_get_length(buffer, length);

    if (type != STUN_MESSAGE_INTEGRITY)
        goto error;

    if (size != 20)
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

size_t ov_stun_message_integrity_encoding_length(void) { return 24; }

/*----------------------------------------------------------------------------*/

bool ov_stun_add_message_integrity(uint8_t *head, size_t length, uint8_t *start,
                                   uint8_t **next, const uint8_t *key,
                                   size_t keylen) {

    if (!head || !start || !key || length < 44 || keylen < 1)
        goto error;

    /* behind the header: within it (or before it) the header was written
     * over, and the length of the HMAC wrapped */
    if (start < head + 20)
        goto error;

    uint8_t *content = start + 4;
    size_t len = (size_t)((start - head) + 24);
    size_t hmac_len = 20; // space for the HMAC at content

    if (len > length || (len - 20 > UINT16_MAX))
        goto error;

    // not starting at multiple of 32 bit
    if (((start - head) % 4) != 0)
        goto error;

    if (!ov_stun_attribute_set_type(start, 24, STUN_MESSAGE_INTEGRITY))
        goto error;

    if (!ov_stun_attribute_set_length(start, 24, 20))
        goto error;

    // set length including message integrity, excluding the header
    if (!ov_stun_frame_set_length(head, length, (uint16_t)(len - 20)))
        goto error;

    // write HMAC

    if (!ov_hmac(OV_HASH_SHA1, head, len - 24, key, keylen, content, &hmac_len))
        goto error;

    // check HMAC length
    if (hmac_len != 20)
        goto error;

    if (next)
        *next = start + 24;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_check_message_integrity(uint8_t *head, size_t length,
                                     uint8_t *attr[], size_t attr_size,
                                     uint8_t *key, size_t keylen,
                                     bool must_be_set) {

    if (!head || length < 44 || !attr || attr_size < 1)
        return false;

    uint8_t *integrity = NULL;
    size_t validate_length = 0;
    size_t len = 0;

    for (size_t i = 0; i < attr_size; i++) {

        // ignore all following attributes
        if (integrity) {
            attr[i] = NULL;
            continue;
        }

        if (!attr[i] || (attr[i] < head) ||
            ((size_t)(attr[i] - head) >= length))
            continue;

        if (ov_stun_attribute_frame_is_message_integrity(
                attr[i], length - (size_t)(attr[i] - head))) {

            integrity = attr[i];

            // allow fingerprint as follower
            if (i + 1 >= attr_size)
                break;

            if (attr[i + 1] && (attr[i + 1] >= head) &&
                ((size_t)(attr[i + 1] - head) < length) &&
                ov_stun_attribute_frame_is_fingerprint(
                    attr[i + 1], length - (size_t)(attr[i + 1] - head)))
                i++;
        }
    }

    if (!integrity) {

        if (must_be_set)
            goto error;

        // nothing to check
        return true;
    }

    if (!key || keylen < 1)
        goto error;

    uint8_t hmac_buffer[20] = {0};
    size_t hmac_input_len = (size_t)(integrity - head);
    if (hmac_input_len < 20)
        goto error;

    validate_length = hmac_input_len + 4; // + 24 - 20
    if (validate_length > UINT16_MAX)
        goto error;

    /* Copy frame prefix to patch STUN length without mutating caller memory
     * (safe even when caller passes a read-only buffer). */
    uint8_t stack_copy[2048];
    uint8_t *copy = stack_copy;
    if (hmac_input_len > sizeof(stack_copy)) {
        copy = malloc(hmac_input_len);
        if (!copy)
            goto error;
    }

    memcpy(copy, head, hmac_input_len);

    bool ok = ov_stun_frame_set_length(copy, hmac_input_len, (uint16_t)validate_length);
    if (ok) {
        len = sizeof(hmac_buffer);
        ok = ov_hmac(OV_HASH_SHA1, copy, hmac_input_len, key, keylen,
                     hmac_buffer, &len);
    }

    if (copy != stack_copy)
        free(copy);

    if (!ok)
        goto error;

    /* Compared in constant time so timing reveals nothing about HMAC bytes. */
    return (0 == CRYPTO_memcmp(hmac_buffer, integrity + 4, 20));
error:
    return false;
}

/*----------------------------------------------------------------------------*/
