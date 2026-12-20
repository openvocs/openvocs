/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           fuzz_frame.c

        A datagram which is taken for a STUN frame, as the users of ov_stun
        do it: validate, slice, then each decoder on each attribute.

        Each attribute is given to the decoders in a buffer of exactly its
        size: whatever a decoder returns is part of that buffer. The checks
        of FINGERPRINT and MESSAGE-INTEGRITY leave the frame as it was.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include <ov_base/ov_list.h>

#include <ov_ice/ov_stun_alternate_server.h>
#include <ov_ice/ov_stun_attr_message_integrity_sha256.h>
#include <ov_ice/ov_stun_attr_password_algorithm.h>
#include <ov_ice/ov_stun_attr_userhash.h>
#include <ov_ice/ov_stun_attribute.h>
#include <ov_ice/ov_stun_attributes_rfc5245.h>
#include <ov_ice/ov_stun_error_code.h>
#include <ov_ice/ov_stun_fingerprint.h>
#include <ov_ice/ov_stun_frame.h>
#include <ov_ice/ov_stun_mapped_address.h>
#include <ov_ice/ov_stun_message_integrity.h>
#include <ov_ice/ov_stun_nonce.h>
#include <ov_ice/ov_stun_realm.h>
#include <ov_ice/ov_stun_software.h>
#include <ov_ice/ov_stun_unknown_attributes.h>
#include <ov_ice/ov_stun_username.h>
#include <ov_ice/ov_stun_xor_mapped_address.h>
#include <ov_ice/ov_turn_attr_additional_address_family.h>
#include <ov_ice/ov_turn_attr_address_error_code.h>
#include <ov_ice/ov_turn_attr_channel_number.h>
#include <ov_ice/ov_turn_attr_data.h>
#include <ov_ice/ov_turn_attr_even_port.h>
#include <ov_ice/ov_turn_attr_icmp.h>
#include <ov_ice/ov_turn_attr_lifetime.h>
#include <ov_ice/ov_turn_attr_requested_addr_family.h>
#include <ov_ice/ov_turn_attr_requested_transport.h>
#include <ov_ice/ov_turn_attr_reservation_token.h>
#include <ov_ice/ov_turn_attr_xor_peer_address.h>
#include <ov_ice/ov_turn_attr_xor_relayed_address.h>

#define ATTRIBUTES 50

/* What a decoder returned is part of the attribute it was given */
#define FUZZ_WITHIN(pointer, len, buffer, size)                                \
    FUZZ_CHECK(((len) == 0) ||                                                 \
               (((const uint8_t *)(pointer) >= (const uint8_t *)(buffer)) &&   \
                ((size_t)(len) <= (size)) &&                                   \
                ((const uint8_t *)(pointer) + (len) <=                         \
                 (const uint8_t *)(buffer) + (size))))

/*----------------------------------------------------------------------------*/

static void decode_address(bool ok, struct sockaddr_storage **address) {

    if (ok) {
        FUZZ_CHECK(0 != *address);
        FUZZ_CHECK((AF_INET == (*address)->ss_family) ||
                   (AF_INET6 == (*address)->ss_family));
    }

    if (*address)
        free(*address);

    *address = NULL;
}

/*----------------------------------------------------------------------------*/

static void decode_all(const uint8_t *a, size_t size, const uint8_t *head) {

    uint8_t *text = NULL;
    const uint8_t *ctext = NULL;
    size_t len = 0;
    uint16_t u16 = 0;
    uint16_t u16b = 0;
    uint32_t u32 = 0;
    uint64_t u64 = 0;
    uint8_t u8 = 0;
    uint8_t u8b = 0;
    bool flag = false;
    struct sockaddr_storage *address = NULL;

    /* The attribute as such: its content can be written again */

    uint16_t type = 0;
    uint8_t *content = NULL;

    if (ov_stun_attribute_decode(a, size, &type, &content)) {

        int64_t clen = ov_stun_attribute_get_length(a, size);
        FUZZ_CHECK(clen >= 0);
        FUZZ_CHECK((size_t)clen + 4 <= size);
        FUZZ_CHECK(type == ov_stun_attribute_get_type(a, size));

        if (clen > 0) {

            FUZZ_CHECK(0 != content);
            FUZZ_CHECK(0 == memcmp(content, a + 4, clen));

            uint8_t *again = calloc(1, clen + 8);
            uint8_t *next = NULL;
            FUZZ_CHECK(0 != again);
            FUZZ_CHECK(ov_stun_attribute_encode(again, clen + 8, &next, type,
                                                content, clen));
            FUZZ_CHECK(next <= again + clen + 8);
            FUZZ_CHECK(0 == memcmp(again, a, clen + 4));
            free(again);
        }
    }

    free(content);

    /* Text */

    if (ov_stun_username_decode(a, size, &text, &len))
        FUZZ_WITHIN(text, len, a, size);

    if (ov_stun_realm_decode(a, size, &text, &len))
        FUZZ_WITHIN(text, len, a, size);

    if (ov_stun_software_decode(a, size, &text, &len))
        FUZZ_WITHIN(text, len, a, size);

    if (ov_stun_nonce_decode(a, size, &text, &len)) {

        FUZZ_WITHIN(text, len, a, size);
        ov_stun_nonce_is_rfc8489(text, len);
        ov_stun_nonce_decode_rfc8489_password_algorithm_set(text, len);
        ov_stun_nonce_decode_rfc8489_username_anonymity_set(text, len);
    }

    if (ov_stun_attr_userhash_decode(a, size, &text, &len))
        FUZZ_WITHIN(text, len, a, size);

    /* Error codes */

    uint16_t code = ov_stun_error_code_decode_code(a, size);
    FUZZ_CHECK((0 == code) || ((code >= 300) && (code <= 699)));

    if (ov_stun_error_code_decode_phrase(a, size, &text, &len))
        FUZZ_WITHIN(text, len, a, size);

    if (ov_turn_attr_address_error_code_decode(a, size, &u8, &u16, &ctext,
                                               &len)) {
        FUZZ_WITHIN(ctext, len, a, size);
        FUZZ_CHECK((u16 >= 300) && (u16 <= 699));
    }

    ov_list *unknown = ov_stun_unknown_attributes_decode(a, size);

    if (unknown) {

        size_t items = ov_list_count(unknown);
        FUZZ_CHECK(items * 2 + 4 <= size);

        for (size_t i = 1; i <= items; i++) {

            const uint8_t *p = ov_list_get(unknown, i);
            FUZZ_WITHIN(p, 2, a, size);
            ov_stun_unknown_attributes_decode_pointer(p);
        }

        ov_list_free(unknown);
    }

    /* Addresses */

    decode_address(ov_stun_mapped_address_decode(a, size, &address), &address);
    decode_address(ov_stun_alternate_server_decode(a, size, &address),
                   &address);
    decode_address(ov_stun_xor_mapped_address_decode(a, size, head, &address),
                   &address);
    decode_address(
        ov_turn_attr_xor_peer_address_decode(a, size, head, &address),
        &address);
    decode_address(
        ov_turn_attr_xor_relayed_address_decode(a, size, head, &address),
        &address);

    /* Numbers */

    ov_stun_ice_priority_decode(a, size, &u32);
    ov_stun_ice_controlled_decode(a, size, &u64);
    ov_stun_ice_controlling_decode(a, size, &u64);

    ov_turn_attr_lifetime_decode(a, size, &u32);
    ov_turn_attr_channel_number_decode(a, size, &u16);
    ov_turn_attr_even_port_decode(a, size, &flag);
    ov_turn_attr_icmp_decode(a, size, &u8, &u8b, &u32);
    ov_turn_attr_requested_transport_decode(a, size, &u8);
    ov_turn_attr_requested_addr_family_decode(a, size, &u16);
    ov_turn_attr_additional_addr_family_decode(a, size, &u16);

    /* What points into the attribute */

    if (ov_turn_attr_data_decode(a, size, &ctext, &len))
        FUZZ_WITHIN(ctext, len, a, size);

    if (ov_turn_attr_reservaton_token_decode(a, size, &ctext, &len))
        FUZZ_WITHIN(ctext, len, a, size);

    if (ov_stun_attr_password_algorithm_decode(a, size, &u16, &u16b, &ctext))
        FUZZ_WITHIN(ctext, u16b, a, size);
}

/*----------------------------------------------------------------------------*/

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    uint8_t *frame = fuzz_copy(data, size);

    /* The array is used for one frame after the other: whatever is in
     * it, behind the attributes of this frame it is empty */

    uint8_t *attr[ATTRIBUTES];
    for (size_t i = 0; i < ATTRIBUTES; i++)
        attr[i] = frame;

    if (!ov_stun_frame_is_valid(frame, size)) {
        free(frame);
        return 0;
    }

    FUZZ_CHECK(size >= 20);
    FUZZ_CHECK(0 == (size % 4));
    FUZZ_CHECK((int64_t)size == ov_stun_frame_get_length(frame, size) + 20);

    ov_stun_frame_get_method(frame, size);
    ov_stun_frame_class_is_request(frame, size);
    ov_stun_frame_class_is_indication(frame, size);
    ov_stun_frame_class_is_success_response(frame, size);
    ov_stun_frame_class_is_error_response(frame, size);

    bool sliced = ov_stun_frame_slice(frame, size, attr, ATTRIBUTES);

    if (!sliced) {

        for (size_t i = 0; i < ATTRIBUTES; i++)
            FUZZ_CHECK(0 == attr[i]);

        free(frame);
        return 0;
    }

    /* The attributes: one behind the other, all of each within the frame */

    const uint8_t *expect = frame + 20;
    size_t count = 0;

    for (; count < ATTRIBUTES; count++) {

        if (!attr[count])
            break;

        FUZZ_CHECK(attr[count] == expect);
        FUZZ_CHECK(attr[count] + 4 <= frame + size);

        size_t rest = size - (attr[count] - frame);
        int64_t len = ov_stun_attribute_get_length(attr[count], rest);

        FUZZ_CHECK(len >= 0);
        FUZZ_CHECK((size_t)len + 4 <= rest);

        size_t padded = (len + 3) & ~(size_t)3;
        FUZZ_CHECK(padded + 4 <= rest);
        expect = attr[count] + 4 + padded;
    }

    for (size_t i = count; i < ATTRIBUTES; i++)
        FUZZ_CHECK(0 == attr[i]);

    if (count < ATTRIBUTES)
        FUZZ_CHECK(expect == frame + size);

    for (size_t i = 0; i < count; i++) {

        size_t rest = size - (attr[i] - frame);
        size_t len = ov_stun_attribute_get_length(attr[i], rest);

        // as the users do it: the rest of the frame
        decode_all(attr[i], rest, frame);

        // the attribute alone, without its padding
        uint8_t *alone = fuzz_copy(attr[i], len + 4);
        decode_all(alone, len + 4, frame);
        free(alone);

        // and cut within
        if (len > 0) {
            alone = fuzz_copy(attr[i], len + 3);
            decode_all(alone, len + 3, frame);
            free(alone);
        }
    }

    /* The checks do not change the frame, whatever they say */

    uint8_t *key = (uint8_t *)"key";
    uint8_t *work[ATTRIBUTES];

    memcpy(work, attr, sizeof(work));
    bool fingerprint =
        ov_stun_check_fingerprint(frame, size, work, ATTRIBUTES, true);
    FUZZ_CHECK(0 == memcmp(frame, data, size));

    if (fingerprint) {

        // it is the last attribute
        FUZZ_CHECK(count > 0);
        FUZZ_CHECK(STUN_FINGERPRINT ==
                   ov_stun_attribute_get_type(attr[count - 1], 8));
        FUZZ_CHECK(attr[count - 1] + 8 == frame + size);
    }

    memcpy(work, attr, sizeof(work));
    ov_stun_check_fingerprint(frame, size, work, ATTRIBUTES, false);
    FUZZ_CHECK(0 == memcmp(frame, data, size));

    memcpy(work, attr, sizeof(work));
    ov_stun_check_message_integrity(frame, size, work, ATTRIBUTES, key, 3,
                                    true);
    FUZZ_CHECK(0 == memcmp(frame, data, size));

    memcpy(work, attr, sizeof(work));
    ov_stun_check_message_integrity(frame, size, work, ATTRIBUTES, key, 3,
                                    false);
    FUZZ_CHECK(0 == memcmp(frame, data, size));

    memcpy(work, attr, sizeof(work));
    ov_stun_check_message_integrity_sha256(frame, size, work, ATTRIBUTES, key,
                                           3, true);
    FUZZ_CHECK(0 == memcmp(frame, data, size));

    free(frame);
    return 0;
}
