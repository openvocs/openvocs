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
        @file           ov_stun_attr_message_integrity_sha256.c
        @author         Markus Töpfer

        @date           2022-01-22


        ------------------------------------------------------------------------
*/
#include "../include/ov_stun_attr_message_integrity_sha256.h"

#include <openssl/crypto.h>

/*      ------------------------------------------------------------------------
 *
 *                              FRAME CHECKING
 *
 *      ------------------------------------------------------------------------
 */

bool ov_stun_attribute_frame_is_message_integrity_sha256(const uint8_t *buffer,
                                                         size_t length) {

    if (!buffer || length < 36)
        goto error;

    uint16_t type = ov_stun_attribute_get_type(buffer, length);
    int64_t size = ov_stun_attribute_get_length(buffer, length);

    if (type != STUN_ATTR_MESSAGE_INTEGRITY_SHA256)
        goto error;

    if (size != 32)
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

size_t ov_stun_message_integrity_sha256_encoding_length(void) { return 36; }

/*----------------------------------------------------------------------------*/

bool ov_stun_add_message_integrity_sha256(uint8_t *head, size_t length,
                                          uint8_t *start, uint8_t **next,
                                          const uint8_t *key, size_t keylen) {

    if (!head || !start || !key || length < 56 || keylen < 1)
        goto error;

    if (start < head + 20)
        goto error;

    uint8_t *content = start + 4;
    size_t len = (size_t)((start - head) + 36);
    size_t hmac_len = 32; // space for the HMAC at content

    if (len > length || (len - 20 > UINT16_MAX))
        goto error;

    // not starting at multiple of 32 bit
    if (((start - head) % 4) != 0)
        goto error;

    if (!ov_stun_attribute_set_type(start, 36,
                                    STUN_ATTR_MESSAGE_INTEGRITY_SHA256))
        goto error;

    if (!ov_stun_attribute_set_length(start, 36, 32))
        goto error;

    // set length including message integrity, excluding the header
    if (!ov_stun_frame_set_length(head, length, (uint16_t)(len - 20)))
        goto error;

    // write HMAC

    if (!ov_hmac(OV_HASH_SHA256, head, len - 36, key, keylen, content,
                 &hmac_len))
        goto error;

    // check HMAC length
    if (hmac_len != 32)
        goto error;

    if (next)
        *next = start + 36;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_stun_check_message_integrity_sha256(uint8_t *head, size_t length,
                                            uint8_t *attr[], size_t attr_size,
                                            uint8_t *key, size_t keylen,
                                            bool must_be_set) {

    if (!head || length < 56 || !attr || attr_size < 1)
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

        if (ov_stun_attribute_frame_is_message_integrity_sha256(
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

    if (!key || keylen < 1 || (integrity < head + 20))
        goto error;

    uint8_t hmac_buffer[36] = {0};
    size_t prefix_len = (size_t)(integrity - head);
    validate_length = prefix_len + 16; // + 36 - 20
    if (validate_length > UINT16_MAX)
        goto error;

    /* Copy frame prefix to avoid mutating caller's buffer in-place. */
    uint8_t stack_copy[1500];
    uint8_t *heap_copy = NULL;
    uint8_t *work = stack_copy;
    if (prefix_len > sizeof(stack_copy)) {
        heap_copy = malloc(prefix_len);
        if (!heap_copy)
            goto error;
        work = heap_copy;
    }
    memcpy(work, head, prefix_len);

    if (!ov_stun_frame_set_length(work, prefix_len, (uint16_t)validate_length)) {
        free(heap_copy);
        goto error;
    }

    len = sizeof(hmac_buffer);

    if (!ov_hmac(OV_HASH_SHA256, work, prefix_len, key, keylen, hmac_buffer,
                 &len)) {
        free(heap_copy);
        goto error;
    }

    free(heap_copy);

    bool match =
        (32 == len) && (0 == CRYPTO_memcmp(hmac_buffer, integrity + 4, 32));

    return match;
error:
    return false;
}
