/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_rtp_frame_test.c
        @author         Michael Beer

        @date           2019-02-15

        @ingroup        ov_rtp

        @brief          Unit tests of ov_rtp_frame


        ------------------------------------------------------------------------
*/
#include "ov_rtp_frame.c"
#include <ov_test/ov_test.h>

#include <ov_base/ov_utils.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

#define FRAME_HAS(frame, ...)                                                  \
    frames_equal((ov_rtp_frame_expansion){__VA_ARGS__}, frame)

bool frames_equal(const ov_rtp_frame_expansion ref, const ov_rtp_frame *frame) {

    const ov_rtp_frame_expansion *exp = &frame->expanded;

    if (ref.version != exp->version)
        return false;
    if (ref.payload.length != exp->payload.length)
        return false;
    if (ref.padding_bit != exp->padding_bit)
        return false;
    if (ref.padding.length != exp->padding.length)
        return false;
    if (ref.marker_bit != exp->marker_bit)
        return false;
    if (ref.extension_bit != exp->extension_bit)
        return false;
    if (ref.extension.type != exp->extension.type)
        return false;
    if (ref.extension.length != exp->extension.length)
        return false;
    if (ref.payload_type != exp->payload_type)
        return false;
    if (ref.sequence_number != exp->sequence_number)
        return false;
    if (ref.timestamp != exp->timestamp)
        return false;
    if (ref.ssrc != exp->ssrc)
        return false;
    if (ref.csrc_count != exp->csrc_count)
        return false;

    if (0 != ref.csrc_count) {

        OV_ASSERT(ref.csrc_ids);
        OV_ASSERT(exp->csrc_ids);

        if (0 != memcmp(ref.csrc_ids, exp->csrc_ids,
                        ref.csrc_count * sizeof(uint32_t))) {

            return false;
        }
    }

    if (0 != ref.extension.length) {

        bool ref_extension_present = 0 != ref.extension.data;
        bool exp_extension_present = 0 != exp->extension.data;

        if (ref_extension_present != exp_extension_present)
            return false;

        if (ref_extension_present) {

            if (0 != memcmp(ref.extension.data, exp->extension.data,
                            ref.extension.length)) {

                return false;
            }
        }
    }

    if (0 != ref.payload.length) {

        OV_ASSERT(ref.payload.data);
        OV_ASSERT(exp->payload.data);

        if (0 !=
            memcmp(ref.payload.data, exp->payload.data, ref.payload.length)) {

            return false;
        }
    }

    if (0 != ref.padding.length) {

        OV_ASSERT(ref.padding.data);
        OV_ASSERT(exp->padding.data);

        if (0 !=
            memcmp(ref.padding.data, exp->padding.data, ref.padding.length)) {

            return false;
        }
    }

    return true;
}

/*---------------------------------------------------------------------------*/

uint8_t *datadup(const uint8_t *src, size_t length) {

    uint8_t *dest = malloc(length * sizeof(uint8_t));
    return memcpy(dest, src, length);
}

/******************************************************************************
 *                                   TESTS
 ******************************************************************************/

int test_ov_rtp_frame_enable_caching(void) {

    /* With default cache size */
    ov_rtp_frame_enable_caching(0);

    // version 2 is the only one which is encoded
    ov_rtp_frame_expansion data = {.version = RTP_VERSION_2};

    /* Encode 2 frames with empty caches -> Should be different pointers */
    ov_rtp_frame *frame_1 = ov_rtp_frame_encode(&data);

    testrun(0 != frame_1);
    testrun(frame_1->expanded.version == RTP_VERSION_2);

    ov_rtp_frame *frame_2 = ov_rtp_frame_encode(&data);

    testrun(0 != frame_2);
    testrun(frame_2->expanded.version == RTP_VERSION_2);

    testrun(frame_1 != frame_2);

    /* Now free frame -> fill cache */
    testrun(0 == frame_1->free(frame_1));

    /* And encode again -> Should get pointer of frame_1 */
    ov_rtp_frame *frame_cached = ov_rtp_frame_encode(&data);

    testrun(0 != frame_cached);
    testrun(frame_cached->expanded.version == RTP_VERSION_2);

    testrun(frame_cached == frame_1);
    frame_1 = 0;

    frame_cached = frame_cached->free(frame_cached);
    testrun(0 == frame_cached);

    frame_2 = frame_2->free(frame_2);
    testrun(0 == frame_2);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_encode(void) {

#define ASSERT_BYTES_EQUAL(exp, frame, len)                                    \
    testrun((len == frame->bytes.length) &&                                    \
            0 == memcmp(exp, frame->bytes.data, len))

    uint8_t expected_bytes[1024] = {};

    testrun(0 == ov_rtp_frame_encode(0));

    ov_rtp_frame_expansion data = {};

    // without a version there is no frame
    testrun(0 == ov_rtp_frame_encode(&data));

    data.version = RTP_VERSION_2;
    expected_bytes[0] = RTP_VERSION_2 << 6;

    ov_rtp_frame *frame = ov_rtp_frame_encode(&data);

    testrun(frame);

    ov_rtp_frame_expansion *exp = &frame->expanded;

    testrun(exp->version == RTP_VERSION_2);
    testrun(exp->payload.data == 0);
    testrun(exp->payload.length == 0);
    testrun(exp->padding.data == 0);
    testrun(exp->padding.length == 0);
    testrun(exp->extension.data == 0);
    testrun(exp->extension.length == 0);
    testrun(exp->csrc_ids == 0);
    testrun(exp->payload_type == OV_RTP_PAYLOAD_TYPE_DEFAULT);
    testrun(exp->sequence_number == 0);
    testrun(exp->timestamp == 0);
    testrun(exp->ssrc == 0);
    testrun(exp->csrc_count == 0);

    testrun(frame->bytes.data);
    testrun(RTP_HEADER_MIN_LENGTH == frame->bytes.length);

    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH);

    frame = frame->free(frame);
    testrun(0 == frame);

    /*----------------------------*/
    /* Check encoding of 1st byte */

    /* ENCODE VERSION CORRECTLY */
    data.version = RTP_VERSION_2;

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[0] = RTP_VERSION_2 << 6;

    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH);

    /* ENCODE PADDING BIT WITHOUT PADDING SHOULD SUCCEED */
    data.padding_bit = true;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[0] |= 0x20;

    expected_bytes[RTP_HEADER_MIN_LENGTH] = 1;
    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH + 1);

    memset(expected_bytes, 0, 1024);
    expected_bytes[0] |= 0x20;

    data.padding_bit = false;

    /* Version 0 is no RTP: it is not encoded any more */
    data.version = 0;

    frame = frame->free(frame);
    testrun(0 == frame);

    testrun(0 == ov_rtp_frame_encode(&data));

    data.version = RTP_VERSION_2;

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    expected_bytes[0] = RTP_VERSION_2 << 6;

    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH);

    /* ENCODE EXTENSION BIT */
    data.extension_bit = true;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[0] |= 0x10;
    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH + 4);

    data.extension.type = 0x15aa;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[RTP_HEADER_MIN_LENGTH] = 0x15;
    expected_bytes[RTP_HEADER_MIN_LENGTH + 1] = 0xaa;
    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH + 4);

    data.version = RTP_VERSION_2;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[0] |= RTP_VERSION_2 << 6;

    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH + 4);

    data.padding_bit = false;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[0] &= ~0x20;
    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH + 4);

    /* ENCODE CSRCS */
    uint32_t csrcs[] = {3, 4, 7, 11, 0x192837ff};
    uint8_t csrcs_encoded[] = {0,    0,    0,    0x03, 0,    0,   0,
                               0x04, 0,    0,    0,    0x07, 0,   0,
                               0,    0x0b, 0x19, 0x28, 0x37, 0xff};

    data.csrc_ids = csrcs;

    /* CSRC count too high */
    data.csrc_count = 16;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(0 == frame);

    data.csrc_count = 5;

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    expected_bytes[0] |= 5;
    memcpy(expected_bytes + 12, csrcs_encoded, 5 * sizeof(uint32_t));
    expected_bytes[12 + +5 * sizeof(uint32_t)] = 0x15;
    expected_bytes[12 + +5 * sizeof(uint32_t) + 1] = 0xaa;

    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t) +
                           sizeof(uint32_t));

    data.extension_bit = false;
    expected_bytes[0] &= ~0x10;
    memset(frame->bytes.data, 0, frame->bytes.length);

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t));

    memset(frame->bytes.data, 0, frame->bytes.length);

    // (was encoded as version 1, which is not encoded any more)
    expected_bytes[0] |= 0x20;
    data.padding_bit = true;
    expected_bytes[RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t)] = 0x01;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t) + 1);

    /*--------------------*/
    /* Now check 2nd byte */

    /* Continue with old data to check for
     * cross-dependencies between 1st and 2nd byte */

    /* ENCODE MARKER BIT */
    data.marker_bit = true;
    expected_bytes[1] |= 1 << 7;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);

    testrun(frame);

    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t) + 1);

    /* ENCODE PAYLOAD TYPE CORRECTLY */
    data.payload_type = 0x7f;
    expected_bytes[1] |= 0x7f;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t) + 1);

    data.marker_bit = false;
    expected_bytes[1] &= ~(1 << 7);

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t) + 1);

    /* Alter some data in byte 0 to ensure no cross-relations */

    data.csrc_count = 0;
    expected_bytes[0] &= ~0x0f;
    expected_bytes[RTP_HEADER_MIN_LENGTH] = 0x01;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame, RTP_HEADER_MIN_LENGTH + 1);

    data.csrc_count = 5;
    expected_bytes[0] |= 0x05;

    /* Check Sequence number (byte 2 & 3) */
    data.sequence_number = 0x1234;
    expected_bytes[2] = 0x12;
    expected_bytes[3] = 0x34;
    expected_bytes[RTP_HEADER_MIN_LENGTH] = 0x00;
    expected_bytes[RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t)] = 0x01;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t) + 1);

    data.csrc_count = 2;
    expected_bytes[0] &= ~0x0f;
    expected_bytes[0] |= 0x02;
    expected_bytes[RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t)] = 0x01;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t) + 1);

    /* Check timestamp */
    data.timestamp = 0xa2b3c4d5;
    expected_bytes[4] = 0xa2;
    expected_bytes[5] = 0xb3;
    expected_bytes[6] = 0xc4;
    expected_bytes[7] = 0xd5;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t) + 1);

    data.extension_bit = false;
    expected_bytes[0] &= ~0x10;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t) + 1);

    /*Check synchronisation Source ID */
    data.ssrc = 0xd1c2b3a4;
    expected_bytes[8] = 0xd1;
    expected_bytes[9] = 0xc2;
    expected_bytes[10] = 0xb3;
    expected_bytes[11] = 0xa4;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t) + 1);

    data.marker_bit = false;
    expected_bytes[1] &= ~0x80;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t) + 1);

    data.csrc_count = 5;
    expected_bytes[0] &= ~0x0f;
    expected_bytes[0] |= 0x05;
    expected_bytes[RTP_HEADER_MIN_LENGTH + 2 * sizeof(uint32_t)] = 0x00;
    expected_bytes[RTP_HEADER_MIN_LENGTH + 5 * sizeof(uint32_t)] = 0x01;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame,
                       RTP_HEADER_MIN_LENGTH +
                           data.csrc_count * sizeof(uint32_t) + 1);

    /* Check payload */

    data.padding_bit = false;
    expected_bytes[0] &= ~0x20;

    size_t expected_index = RTP_HEADER_MIN_LENGTH;
    expected_index += data.csrc_count * sizeof(uint32_t);

    uint8_t payload[] = {0xf1, 0xe2, 0xd3, 0xc4, 0xb5, 0xa6};
    const size_t payload_length = 6;
    data.payload.data = payload;
    data.payload.length = payload_length;
    memcpy(expected_bytes + expected_index, payload, payload_length);
    expected_index += payload_length;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame, expected_index);

    /* Check padding */

    data.padding.data = (uint8_t[]){0x10, 0x02, 0x30};
    data.padding.length = 3;
    data.padding_bit = true;

    uint8_t *p = expected_bytes + expected_index;

    expected_bytes[0] |= 0x20;
    memcpy(p, data.padding.data, data.padding.length);
    p += data.padding.length;

    *p = 1 + data.padding.length;

    expected_index += 1 + data.padding.length;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame, expected_index);

    /* Alter some stuff in the lower bytes to check for cross-dependencies
     */
    data.payload_type = 0x71;
    expected_bytes[1] &= ~0x7f;
    expected_bytes[1] |= 0x71;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    ASSERT_BYTES_EQUAL(expected_bytes, frame, expected_index);

    /*-------------------------------------------------------------------*/
    /* Check Extension - without allocated extension data */

    testrun(0 == data.extension.allocated_bytes);
    data.extension.data =
        (uint8_t[]){0x43, 0x8f, 0x85, 0x86, 0x01, 0x1a, 0xf7, 0xdd};

    data.extension.length = 8;
    data.extension.type = 0x0102;

    data.extension_bit = true;

    expected_bytes[0] |= 0x10;

    expected_index = RTP_HEADER_MIN_LENGTH;
    expected_index += data.csrc_count * sizeof(uint32_t);

    p = expected_bytes;
    p += expected_index;

    *p = 0x01;
    *(++p) = 0x02;
    *(++p) = 0x00;
    *(++p) = 0x02; /* Length of extension */
    ++p;

    memcpy(p, data.extension.data, data.extension.length);

    p += data.extension.length;
    expected_index += sizeof(uint32_t) + data.extension.length;
    memcpy(p, data.payload.data, data.payload.length);
    p += data.payload.length;
    expected_index += data.payload.length;

    memcpy(p, data.padding.data, data.padding.length);

    p += data.padding.length;
    *p = 1 + data.padding.length;

    expected_index += 1 + data.padding.length;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    testrun(0 == frame->expanded.extension.allocated_bytes);
    testrun(data.extension.length == frame->expanded.extension.length);
    ASSERT_BYTES_EQUAL(expected_bytes, frame, expected_index);

    /*-------------------------------------------------------------------*/
    /* Check Extension - with allocated extension data  in input frame*/

    uint8_t extension_data[] = {0x43, 0x8f, 0x85, 0x86, 0x01, 0x1a, 0xf7, 0xdd};

    testrun(0 == data.extension.allocated_bytes);

    /* The allocated buffer should not be altered */
    data.extension.allocated_bytes = sizeof(extension_data) + 7;
    data.extension.data = calloc(1, sizeof(extension_data) + 7);
    memcpy(data.extension.data, extension_data, sizeof(extension_data));

    data.extension.length = 8;
    data.extension.type = 0x0102;

    data.extension_bit = true;

    expected_bytes[0] |= 0x10;

    expected_index = RTP_HEADER_MIN_LENGTH;
    expected_index += data.csrc_count * sizeof(uint32_t);

    p = expected_bytes;
    p += expected_index;

    *p = 0x01;
    *(++p) = 0x02;
    *(++p) = 0x00;
    *(++p) = 0x02; /* Length of extension */
    ++p;

    memcpy(p, data.extension.data, data.extension.length);

    p += data.extension.length;
    expected_index += sizeof(uint32_t) + data.extension.length;
    memcpy(p, data.payload.data, data.payload.length);
    p += data.payload.length;
    expected_index += data.payload.length;

    memcpy(p, data.padding.data, data.padding.length);

    p += data.padding.length;
    *p = 1 + data.padding.length;

    expected_index += 1 + data.padding.length;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    testrun(0 == frame->expanded.extension.allocated_bytes);

    testrun(sizeof(extension_data) + 7 == data.extension.allocated_bytes);

    ASSERT_BYTES_EQUAL(expected_bytes, frame, expected_index);

    free(data.extension.data);
    data.extension.allocated_bytes = 0;

    /*-------------------------------------------------------------------*/
    /* Check Extension - with allocated extension data in target frame */

    testrun(0 == data.extension.allocated_bytes);
    testrun(0 == frame->expanded.extension.allocated_bytes);

    /* The allocated buffer in target_frame should be freed */
    frame->expanded.extension.allocated_bytes = sizeof(extension_data) + 7;
    frame->expanded.extension.data = calloc(1, sizeof(extension_data) + 7);
    memcpy(frame->expanded.extension.data, extension_data,
           sizeof(extension_data));

    data.extension.data = extension_data;
    data.extension.length = 8;
    data.extension.type = 0x0102;

    data.extension_bit = true;

    expected_bytes[0] |= 0x10;

    expected_index = RTP_HEADER_MIN_LENGTH;
    expected_index += data.csrc_count * sizeof(uint32_t);

    p = expected_bytes;
    p += expected_index;

    *p = 0x01;
    *(++p) = 0x02;
    *(++p) = 0x00;
    *(++p) = 0x02; /* Length of extension */
    ++p;

    memcpy(p, data.extension.data, data.extension.length);

    p += data.extension.length;
    expected_index += sizeof(uint32_t) + data.extension.length;
    memcpy(p, data.payload.data, data.payload.length);
    p += data.payload.length;
    expected_index += data.payload.length;

    memcpy(p, data.padding.data, data.padding.length);

    p += data.padding.length;
    *p = 1 + data.padding.length;

    expected_index += 1 + data.padding.length;

    frame = frame->free(frame);
    testrun(0 == frame);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    testrun(0 == frame->expanded.extension.allocated_bytes);
    testrun(0 == data.extension.allocated_bytes);
    ASSERT_BYTES_EQUAL(expected_bytes, frame, expected_index);

    frame = frame->free(frame);
    testrun(0 == frame);

    return testrun_log_success();

#undef ASSERT_BYTES_EQUAL
}

/*---------------------------------------------------------------------------*/

int test_ov_rtp_frame_decode(void) {

    uint8_t input_bytes[1024] = {0};

    testrun(0 == ov_rtp_frame_decode(0, 0));

    size_t num_bytes = RTP_HEADER_MIN_LENGTH;

    /* Bytes of zero are of version 0: no RTP (RFC 3550 5.1) */

    ov_rtp_frame *frame = ov_rtp_frame_decode(input_bytes, num_bytes);

    testrun(0 == frame);

    /*--------------------------------------------------------------------*/
    /* Check decoding of 1st byte */

    /* DECODE VERSION CORRECTLY */
    input_bytes[0] = RTP_VERSION_2 << 6;

    frame = ov_rtp_frame_decode(input_bytes, num_bytes);

    testrun(0 != frame);

    testrun(FRAME_HAS(frame, .version = RTP_VERSION_2));
    testrun(frame->bytes.length == num_bytes);

    frame = frame->free(frame);

    /* DECODE PADDING BIT CORRECTLY  - Should fail because of missing
     * payload */
    input_bytes[0] |= 0x20;

    frame = ov_rtp_frame_decode(input_bytes, num_bytes);
    testrun(0 == frame);

    input_bytes[0] &= ~0xc0;

    frame = ov_rtp_frame_decode(input_bytes, num_bytes);
    testrun(0 == frame);

    /* Actual padding checked later */

    /* DECODE EXTENSION BIT */
    input_bytes[0] &= ~0x20;
    input_bytes[0] |= 0x10;

    frame = ov_rtp_frame_decode(input_bytes, num_bytes);
    testrun(0 == frame);

    input_bytes[0] &= ~0x10;

    uint32_t extension[] = {0x11223344, 0x55667788, 0x99aabbcc};

    ov_rtp_frame_expansion ref = {
        .version = RTP_VERSION_2,
        .extension_bit = true,
        .extension.type = 0x14,
    };

    ov_rtp_frame *encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);

    testrun(frames_equal(ref, frame));
    testrun(0 == frame->expanded.extension.allocated_bytes);

    ref.extension.length = 3 * sizeof(uint32_t);
    ref.extension.data = (uint8_t *)&extension;

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    frame = frame->free(frame);

    encoded = ov_rtp_frame_encode(&ref);
    testrun(encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);

    testrun(0 == frame->expanded.extension.allocated_bytes);
    testrun(frames_equal(ref, frame));

    ref = (ov_rtp_frame_expansion){
        .version = RTP_VERSION_2,
        .padding_bit = true,
        .extension_bit = true,
        .extension.type = 0x14,
    };

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    frame = frame->free(frame);

    encoded = ov_rtp_frame_encode(&ref);
    testrun(encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);

    testrun(0 == frame->expanded.extension.allocated_bytes);
    testrun(frames_equal(ref, frame));

    ref.padding_bit = false;

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    encoded = ov_rtp_frame_encode(&ref);
    testrun(encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /*--------------------------------------------------------------------*/
    /* ENCODE CSRCS */
    uint32_t csrcs[] = {3, 4, 7, 11, 0x192837ff};

    ref = (ov_rtp_frame_expansion){
        .version = RTP_VERSION_2,
        .csrc_count = 5,
        .csrc_ids = csrcs,
    };

    encoded = ov_rtp_frame_encode(&ref);
    testrun(encoded);

    /* Cut away the csrcs - should fail */
    encoded->bytes.length = RTP_HEADER_MIN_LENGTH;
    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 == frame);

    /* With CSRCs */
    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    encoded = ov_rtp_frame_encode(&ref);
    testrun(encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /* extension */

    /*Header only */
    ref.extension.length = 0;
    ref.extension.type = 0x0102;
    ref.extension_bit = true;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /* Header & Additional Extension data */
    ref.extension.data =
        (uint8_t[]){0x43, 0x8f, 0x85, 0x86, 0x01, 0x1a, 0xf7, 0xdd};

    ref.extension.length = 8;

    encoded = ov_rtp_frame_encode(&ref);

    testrun(encoded);
    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /* A version which is not 2 is neither encoded nor a frame to decode */

    ref.version = RTP_VERSION_1;

    testrun(0 == ov_rtp_frame_encode(&ref));

    ref.version = RTP_VERSION_2;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    encoded->bytes.data[0] =
        (uint8_t)((encoded->bytes.data[0] & 0x3f) | (RTP_VERSION_1 << 6));

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /*--------------------------------------------------------------------*/
    /* Now check 2nd byte */

    ref.marker_bit = true;

    encoded = ov_rtp_frame_encode(&ref);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.payload_type = 0x7f;

    encoded = ov_rtp_frame_encode(&ref);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.payload_type = 0x78;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.marker_bit = false;

    encoded = ov_rtp_frame_encode(&ref);

    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.version = RTP_VERSION_2;

    encoded = ov_rtp_frame_encode(&ref);

    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /* Check sequence number */

    ref.sequence_number = 0x1001;

    encoded = ov_rtp_frame_encode(&ref);

    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /* Check timestamp */

    ref.timestamp = 0xf1e77ea;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /* Check SSRC */

    ref.ssrc = 0x98fe76dc;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);

    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /*--------------------------------------------------------------------*/
    /* Check payload */
    uint8_t payload[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                         0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10};

    ref.payload.length = 9;
    ref.payload.data = payload;

    encoded = ov_rtp_frame_encode(&ref);

    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.padding_bit = true;
    ref.padding.data = (uint8_t[]){0xf1, 0xf2, 0xf3};
    ref.padding.length = 3;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /*------------------------------------------------------------------------*/
    /* Check some random configurations */
    /* With caching */

    ov_rtp_frame_enable_caching(15);

    ref.csrc_count = 2;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.csrc_count = 0;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.csrc_count = 5;
    ref.extension_bit = true;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    ref.padding.length = 0;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    frame = frame->free(frame);
    testrun(0 == frame);

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    /*--------------------------------------------------------------------*/
    /* Check with allocated extension data */

    ref.padding.length = 0;

    encoded = ov_rtp_frame_encode(&ref);
    testrun(0 != encoded);

    frame = ov_rtp_frame_decode(encoded->bytes.data, encoded->bytes.length);
    testrun(0 != frame);
    testrun(frames_equal(ref, frame));

    encoded = encoded->free(encoded);
    testrun(0 == encoded);

    frame = frame->free(frame);
    testrun(0 == frame);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

static int test_ov_rtp_frame_free(void) {

    testrun(0 == ov_rtp_frame_free(0));

    uint8_t input_bytes[1024] = {RTP_VERSION_2 << 6};
    size_t num_bytes = RTP_HEADER_MIN_LENGTH;

    ov_rtp_frame *frame = ov_rtp_frame_decode(input_bytes, num_bytes);
    testrun(0 != frame);

    frame = ov_rtp_frame_free(frame);

    testrun(0 == frame);

    return testrun_log_success();
}

/*****************************************************************************
                               ov_rtp_frame_dump
 ****************************************************************************/

bool assert_dump_equals(const ov_rtp_frame_expansion *exp, const char *ref) {

    bool retval = false;

    char *buffer = 0;
    size_t buflen = 0;

    FILE *s = open_memstream(&buffer, &buflen);

    if (!s)
        goto error;

    if (!ov_rtp_frame_dump(exp, s)) {
        goto error;
    }

    if (0 == s) {

        fprintf(stderr, "%s\n\n", strerror(errno));
        exit(1);
    }

    fflush(s);

    if (strlen(ref) != buflen)
        goto error;

    size_t i;
    for (i = 0; i < buflen + 1; i++) {

        if (ref[i] != buffer[i])
            goto error;
    }

    retval = true;

error:

    if (s)
        fclose(s);
    s = 0;

    if (buffer)
        free(buffer);
    buffer = 0;

    return retval;
}

/*----------------------------------------------------------------------------*/

int test_ov_rtp_frame_dump(void) {

/* Macro required in order to retain correct code line */
#define ASSERT_DUMP_EQUALS(e, c) testrun(assert_dump_equals(e, c))

    testrun(!ov_rtp_frame_dump(0, stderr));

    ov_rtp_frame_expansion exp = {0};

    testrun(!ov_rtp_frame_dump(&exp, 0));

    exp.version = RTP_VERSION_INVALID;
    exp.payload_type = OV_RTP_PAYLOAD_TYPE_DEFAULT;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             0\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.version = RTP_VERSION_2;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             2\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.padding_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             2\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.padding_bit = false;
    exp.version = 0;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             0\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.extension_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             0\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit    true\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension type            0\n"
                             "RTP Extension Length          0\n"
                             "\n");

    exp.extension.type = 0x15aa;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             0\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit    true\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension type         5546\n"
                             "RTP Extension Length          0\n"
                             "\n");

    exp.version = RTP_VERSION_2;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             2\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit    true\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension type         5546\n"
                             "RTP Extension Length          0\n"
                             "\n");

    /* ENCODE CSRCS */
    uint32_t csrcs[] = {3, 4, 7, 11, 0x192837ff};

    exp.csrc_ids = csrcs;
    exp.csrc_count = 5;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             2\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit    true\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension type         5546\n"
                             "RTP Extension Length          0\n"
                             "\n");

    exp.extension_bit = false;
    exp.version = RTP_VERSION_1;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.padding_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.marker_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type        0\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.payload_type = 0x7f;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.marker_bit = false;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.csrc_count = 0;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  0\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.csrc_count = 5;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number     0\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.sequence_number = 0x1234;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.csrc_count = 2;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)                      0\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  2\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.timestamp = 0xa2b3c4d5;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                                   0\n"
                             "RTP CSRC IDs                                  2\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.ssrc = 0xd1c2b3a4;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit      false\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  2\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.marker_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  2\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.csrc_count = 5;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding Length            1\n"
                             "\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.padding_bit = false;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload   NONE\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension NONE\n"
                             "\n");

    uint8_t payload[] = {0xf1, 0xe2, 0xd3, 0xc4, 0xb5, 0xa6};
    const size_t payload_length = 6;
    exp.payload.data = payload;
    exp.payload.length = payload_length;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit     false\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload Length            6\n"
                             " f1 e2 d3 c4 b5 a6\n"
                             "\n"
                             "RTP Padding   NONE\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.padding.data = (uint8_t[]){0x10, 0x02, 0x30};
    exp.padding.length = 3;
    exp.padding_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      127\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload Length            6\n"
                             " f1 e2 d3 c4 b5 a6\n"
                             "\n"
                             "RTP Padding Length            4\n"
                             " 10 02 30\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    exp.payload_type = 0x71;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit   false\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      113\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload Length            6\n"
                             " f1 e2 d3 c4 b5 a6\n"
                             "\n"
                             "RTP Padding Length            4\n"
                             " 10 02 30\n"
                             "\n"
                             "RTP Extension NONE\n"
                             "\n");

    /* Check Extension */
    exp.extension.data =
        (uint8_t[]){0x43, 0x8f, 0x85, 0x86, 0x01, 0x1a, 0xf7, 0xdd};

    exp.extension.length = 8;
    exp.extension.type = 0x0102;

    exp.extension_bit = true;

    ASSERT_DUMP_EQUALS(&exp, "\n"
                             "RTP Frame dump\n"
                             "\n"
                             "RTP Version             1\n"
                             "RTP Padding bit      true\n"
                             "RTP Extension bit    true\n"
                             "RTP Marker bit       true\n"
                             "RTP Payload type      113\n"
                             "RTP Sequence number  4660\n"
                             "RTP Timestamp (SR Units)             2729690325\n"
                             "RTP SSRC ID                          3519198116\n"
                             "RTP CSRC IDs                                  5\n"
                             "     CSRC ID                                  3\n"
                             "     CSRC ID                                  4\n"
                             "     CSRC ID                                  7\n"
                             "     CSRC ID                                 11\n"
                             "     CSRC ID                          422066175\n"
                             "\n"
                             "RTP Payload Length            6\n"
                             " f1 e2 d3 c4 b5 a6\n"
                             "\n"
                             "RTP Padding Length            4\n"
                             " 10 02 30\n"
                             "\n"
                             "RTP Extension type          258\n"
                             "RTP Extension Length          8\n"
                             " 43 8f 85 86 01 1a f7 dd\n");

    return testrun_log_success();

#undef ASSERT_DUMP_EQUALS
}

/******************************************************************************
 *
 *  Additional functions
 *
 ******************************************************************************/

int test_rtp_frame_create(void) {

    ov_rtp_frame *frame = rtp_frame_create();

    testrun(frame);

    testrun(frame->bytes.length == 0);
    testrun(frame->bytes.data == 0);
    testrun(frame->expanded.version == RTP_VERSION_2);

    testrun(frame->expanded.padding_bit == false);
    testrun(frame->expanded.extension_bit == false);
    testrun(frame->expanded.marker_bit == false);

    testrun(frame->expanded.payload_type == 0);
    testrun(frame->expanded.sequence_number == 0);
    testrun(frame->expanded.timestamp == 0);

    testrun(frame->expanded.ssrc == 0);

    testrun(frame->expanded.csrc_count == 0);
    testrun(frame->expanded.csrc_ids == 0);
    testrun(frame->expanded.payload.length == 0);
    testrun(frame->expanded.payload.data == 0);
    testrun(frame->expanded.padding.length == 0);
    testrun(frame->expanded.padding.data == 0);

    testrun(0 == frame->expanded.extension.allocated_bytes);

    testrun(frame->free == impl_rtp_frame_free);
    testrun(frame->copy == impl_rtp_frame_copy);

    frame->free(frame);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_rtp_frame_free(void) {

    ov_rtp_frame *frame = rtp_frame_create();
    ov_rtp_frame_expansion *expanded = 0;

    testrun(0 == impl_rtp_frame_free(0));

    // empty
    testrun(0 == impl_rtp_frame_free(frame));

    frame = rtp_frame_create();
    expanded = (ov_rtp_frame_expansion *)frame;

    frame->bytes.data = calloc(1, 27);
    expanded->payload.data = frame->bytes.data + 2;
    expanded->padding.data = frame->bytes.data + 10;
    expanded->extension.data = frame->bytes.data + 7;

    expanded->version = RTP_VERSION_1;
    expanded->padding_bit = true;
    expanded->extension_bit = true;
    expanded->marker_bit = true;
    expanded->csrc_count = 1;
    expanded->payload_type = 10;
    expanded->sequence_number = 123;
    expanded->timestamp = 1234;
    expanded->ssrc = 12;
    expanded->csrc_ids = (uint32_t *)(frame->bytes.data + 2);

    testrun(0 == impl_rtp_frame_free(frame));

    /*-------------------------------------------------------------------*/
    /* With allocated extension header */

    frame = rtp_frame_create();

    expanded = (ov_rtp_frame_expansion *)frame;

    frame->bytes.data = calloc(1, 27);
    expanded->payload.data = frame->bytes.data + 2;
    expanded->padding.data = frame->bytes.data + 10;

    const size_t NUM_BYTES = 4 * 5;
    expanded->extension.data = calloc(1, NUM_BYTES);
    expanded->extension.allocated_bytes = NUM_BYTES;

    expanded->version = RTP_VERSION_1;
    expanded->padding_bit = true;
    expanded->extension_bit = true;
    expanded->marker_bit = true;
    expanded->csrc_count = 1;
    expanded->payload_type = 10;
    expanded->sequence_number = 123;
    expanded->timestamp = 1234;
    expanded->ssrc = 12;
    expanded->csrc_ids = (uint32_t *)(frame->bytes.data + 2);

    testrun(0 == impl_rtp_frame_free(frame));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_impl_rtp_frame_copy(void) {

    ov_rtp_frame_expansion *expanded = 0;
    ov_rtp_frame *frame = rtp_frame_create();
    ov_rtp_frame *copy = NULL;

    copy = impl_rtp_frame_copy(frame);
    testrun(!copy);

    expanded = (ov_rtp_frame_expansion *)frame;

    frame->bytes.allocated_bytes = 412;
    frame->bytes.length = 412;
    frame->bytes.data = calloc(1, frame->bytes.allocated_bytes);
    expanded->payload.data = frame->bytes.data + 2;
    expanded->padding.data = frame->bytes.data + 9;

    /* The copy is decoded from the bytes: they are of version 2 */
    frame->bytes.data[0] = 0x80;

    expanded->version = RTP_VERSION_1;
    expanded->padding_bit = true;
    expanded->extension_bit = true;
    expanded->marker_bit = true;
    expanded->csrc_count = 17;
    expanded->payload_type = 10;
    expanded->sequence_number = 123;
    expanded->timestamp = 1234;
    expanded->ssrc = 12;

    copy = impl_rtp_frame_copy(frame);
    testrun(copy);

    /* The copy is a frame of its own with the bytes of the original */

    testrun(copy != frame);
    testrun(copy->bytes.data != frame->bytes.data);
    testrun(copy->bytes.length == frame->bytes.length);
    testrun(0 ==
            memcmp(copy->bytes.data, frame->bytes.data, frame->bytes.length));

    testrun(0 == impl_rtp_frame_free(frame));
    testrun(0 == impl_rtp_frame_free(copy));

    /* DATA COPY: a frame with all parts set */

    uint32_t csrcs[] = {0x01020304, 0xa1b2c3d4, 0xffffffff};
    uint8_t payload[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    uint8_t padding[] = {0xaa, 0xbb, 0xcc};
    uint8_t extension[] = {0x43, 0x8f, 0x85, 0x86, 0x01, 0x1a, 0xf7, 0xdd};

    ov_rtp_frame_expansion data = {

        .version = RTP_VERSION_2,
        .padding_bit = true,
        .extension_bit = true,
        .marker_bit = true,
        .payload_type = 0x7f,
        .sequence_number = 0xfffe,
        .timestamp = 0xfffffffe,
        .ssrc = 0x80000001,
        .csrc_count = sizeof(csrcs) / sizeof(csrcs[0]),
        .csrc_ids = csrcs,
        .payload = {.length = sizeof(payload), .data = payload},
        .padding = {.length = sizeof(padding), .data = padding},
        .extension = {.type = 0x15aa,
                      .length = sizeof(extension),
                      .data = extension},
    };

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    testrun(frames_equal(data, frame));

    copy = frame->copy(frame);
    testrun(copy);
    testrun(copy != frame);

    // same content ...
    testrun(frames_equal(data, copy));
    testrun(copy->bytes.length == frame->bytes.length);
    testrun(0 ==
            memcmp(copy->bytes.data, frame->bytes.data, frame->bytes.length));

    // ... in memory of its own: nothing of the copy points to the original
    testrun(copy->bytes.data != frame->bytes.data);

    const uint8_t *begin = copy->bytes.data;
    const uint8_t *end = copy->bytes.data + copy->bytes.length;

    testrun(copy->expanded.payload.data >= begin);
    testrun(copy->expanded.payload.data + copy->expanded.payload.length <=
            end);
    testrun(copy->expanded.padding.data >= begin);
    testrun(copy->expanded.padding.data + copy->expanded.padding.length <=
            end);
    testrun((const uint8_t *)copy->expanded.csrc_ids != (uint8_t *)csrcs);
    testrun((const uint8_t *)copy->expanded.csrc_ids !=
            (const uint8_t *)frame->expanded.csrc_ids);
    testrun(copy->expanded.extension.data != extension);
    testrun(copy->expanded.extension.data != frame->expanded.extension.data);

    // the copy is a copy function as well
    testrun(copy->copy == frame->copy);
    testrun(copy->free == frame->free);

    // changes of the original (and of the input) do not reach the copy
    memset(frame->bytes.data + RTP_HEADER_MIN_LENGTH, 0,
           frame->bytes.length - RTP_HEADER_MIN_LENGTH);

    uint32_t csrcs_orig[] = {0x01020304, 0xa1b2c3d4, 0xffffffff};
    uint8_t payload_orig[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    uint8_t padding_orig[] = {0xaa, 0xbb, 0xcc};
    uint8_t extension_orig[] = {0x43, 0x8f, 0x85, 0x86, 0x01, 0x1a, 0xf7, 0xdd};

    memset(csrcs, 0, sizeof(csrcs));
    memset(payload, 0, sizeof(payload));
    memset(padding, 0, sizeof(padding));
    memset(extension, 0, sizeof(extension));

    data.csrc_ids = csrcs_orig;
    data.payload.data = payload_orig;
    data.padding.data = padding_orig;
    data.extension.data = extension_orig;

    testrun(frames_equal(data, copy));

    // the copy outlives the original
    testrun(0 == frame->free(frame));
    testrun(frames_equal(data, copy));

    // a copy of the copy
    ov_rtp_frame *second = copy->copy(copy);
    testrun(second);
    testrun(second != copy);
    testrun(second->bytes.data != copy->bytes.data);
    testrun(frames_equal(data, second));

    testrun(0 == copy->free(copy));
    testrun(frames_equal(data, second));
    testrun(0 == second->free(second));

    /* DATA COPY: boundaries - the header only, and one byte of payload */

    for (size_t len = 0; len < 3; len++) {

        ov_rtp_frame_expansion small = {
            .version = RTP_VERSION_2,
            .ssrc = 1,
            .payload = {.length = len, .data = payload_orig},
        };

        frame = ov_rtp_frame_encode(&small);
        testrun(frame);
        testrun(RTP_HEADER_MIN_LENGTH + len == frame->bytes.length);

        copy = frame->copy(frame);
        testrun(copy);
        testrun(copy->bytes.data != frame->bytes.data);
        testrun(RTP_HEADER_MIN_LENGTH + len == copy->bytes.length);
        testrun(frames_equal(small, copy));

        // a frame cut by one byte is no frame: nothing is copied
        if (0 == len) {
            frame->bytes.length = RTP_HEADER_MIN_LENGTH - 1;
            testrun(0 == frame->copy(frame));
            frame->bytes.length = RTP_HEADER_MIN_LENGTH;
        }

        testrun(0 == frame->free(frame));
        testrun(0 == copy->free(copy));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_registered_cache_free_all();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_frame_limits(void) {

    uint8_t payload[] = {1, 2, 3, 4, 5, 6, 7, 8};

    /* ------------------------------------------------------------------
     * 15 CSRCs, which the count of 4 bit allows: they were encoded, but
     * not decoded (nor copied, which decodes).
     * ------------------------------------------------------------------ */

    ov_rtp_frame *frame = NULL;

    {
        uint32_t csrcs[15] = {0};

        for (size_t i = 0; i < 15; i++)
            csrcs[i] = 0x01020300 + (uint32_t)i;

        ov_rtp_frame_expansion data = {
            .version = RTP_VERSION_2,
            .payload_type = 8,
            .sequence_number = 17,
            .timestamp = 4711,
            .ssrc = 0xcafe,
            .csrc_count = 15,
            .csrc_ids = csrcs,
            .payload.data = payload,
            .payload.length = sizeof(payload),
        };

        frame = ov_rtp_frame_encode(&data);
        testrun(frame);
        testrun(12 + 15 * 4 + sizeof(payload) == frame->bytes.length);

        /* The ids of the frame are its own, not the array of the caller
         * (which is gone at the end of this block). */
        testrun(frame->expanded.csrc_ids);
        testrun(frame->expanded.csrc_ids != csrcs);

        // ids are required
        data.csrc_ids = NULL;
        testrun(NULL == ov_rtp_frame_encode(&data));

        data.csrc_count = 16;
        data.csrc_ids = csrcs;
        testrun(NULL == ov_rtp_frame_encode(&data));
    }

    testrun(15 == frame->expanded.csrc_count);

    for (size_t i = 0; i < 15; i++)
        testrun(0x01020300 + i == frame->expanded.csrc_ids[i]);

    ov_rtp_frame *decoded =
        ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);
    testrun(decoded);
    testrun(15 == decoded->expanded.csrc_count);
    testrun(0xcafe == decoded->expanded.ssrc);
    testrun(sizeof(payload) == decoded->expanded.payload.length);
    testrun(0 == memcmp(payload, decoded->expanded.payload.data,
                        sizeof(payload)));

    for (size_t i = 0; i < 15; i++)
        testrun(0x01020300 + i == decoded->expanded.csrc_ids[i]);

    ov_rtp_frame *copy = frame->copy(frame);
    testrun(copy);
    testrun(15 == copy->expanded.csrc_count);

    copy = copy->free(copy);
    decoded = decoded->free(decoded);
    frame = frame->free(frame);

    /* ------------------------------------------------------------------
     * Padding: the last byte counts the padding and itself, 255 at most.
     * 255 bytes of padding were encoded with a count of 0.
     * ------------------------------------------------------------------ */

    uint8_t padding[255] = {0};

    ov_rtp_frame_expansion data = {
        .version = RTP_VERSION_2,
        .padding_bit = true,
        .payload.data = payload,
        .payload.length = sizeof(payload),
        .padding.data = padding,
        .padding.length = 255,
    };

    testrun(NULL == ov_rtp_frame_encode(&data));

    data.padding.length = 254;
    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    testrun(12 + sizeof(payload) + 255 == frame->bytes.length);
    testrun(255 == frame->bytes.data[frame->bytes.length - 1]);

    decoded = ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);
    testrun(decoded);
    testrun(decoded->expanded.padding_bit);
    testrun(254 == decoded->expanded.padding.length);
    testrun(sizeof(payload) == decoded->expanded.payload.length);
    testrun(0 == memcmp(payload, decoded->expanded.payload.data,
                        sizeof(payload)));

    decoded = decoded->free(decoded);
    frame = frame->free(frame);

    /* ------------------------------------------------------------------
     * A frame from the cache: the pointer to the extension of its former
     * content was kept, into bytes which are freed.
     * ------------------------------------------------------------------ */

    ov_rtp_frame_enable_caching(4);

    uint8_t extension[4] = {9, 9, 9, 9};

    data = (ov_rtp_frame_expansion){
        .version = RTP_VERSION_2,
        .extension_bit = true,
        .extension.type = 1,
        .extension.data = extension,
        .extension.length = sizeof(extension),
    };

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);

    uint8_t with_extension[64] = {0};
    size_t with_extension_length = frame->bytes.length;
    testrun(with_extension_length <= sizeof(with_extension));
    memcpy(with_extension, frame->bytes.data, with_extension_length);
    frame = frame->free(frame);

    decoded = ov_rtp_frame_decode(with_extension, with_extension_length);
    testrun(decoded);
    testrun(decoded->expanded.extension.data);
    testrun(4 == decoded->expanded.extension.length);
    decoded = decoded->free(decoded);

    // larger than the former one, without extension
    uint8_t plain[200] = {0};
    plain[0] = 0x80;

    decoded = ov_rtp_frame_decode(plain, sizeof(plain));
    testrun(decoded);
    testrun(0 == decoded->expanded.extension.length);
    testrun(NULL == decoded->expanded.extension.data);
    testrun(0 == decoded->expanded.csrc_count);
    testrun(NULL == decoded->expanded.csrc_ids);
    decoded = decoded->free(decoded);

    ov_registered_cache_free_all();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_encode_decode_regressions(void) {

    // 1. extension_bit=true, extension.data=NULL, extension.length=4 + payload + padding
    //    must reserve 4 zeroed extension bytes and NOT shift payload/padding left.
    uint8_t payload[] = {0xAA, 0xBB, 0xCC};
    uint8_t pad[] = {0x11, 0x22};

    ov_rtp_frame_expansion exp = {
        .version = RTP_VERSION_2,
        .extension_bit = true,
        .padding_bit = true,
        .extension.type = 0x1234,
        .extension.length = 4,
        .extension.data = NULL,
        .payload.data = payload,
        .payload.length = sizeof(payload),
        .padding.data = pad,
        .padding.length = sizeof(pad),
    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&exp);
    testrun(frame);
    // 12 header + 4 ext hdr + 4 ext body + 3 payload + 2 pad + 1 pad len = 26
    testrun(26 == frame->bytes.length);

    ov_rtp_frame *dec =
        ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);
    testrun(dec);
    testrun(4 == dec->expanded.extension.length);
    testrun(0 == dec->expanded.extension.data[0]);
    testrun(3 == dec->expanded.payload.length);
    testrun(0 == memcmp(dec->expanded.payload.data, payload, sizeof(payload)));
    testrun(2 == dec->expanded.padding.length);
    dec = dec->free(dec);
    frame = frame->free(frame);

    // 2. Invalid version (not 2) and SIZE_MAX overflow rejected
    ov_rtp_frame_expansion bad_ver = {.version = 4};
    testrun(NULL == ov_rtp_frame_encode(&bad_ver));

    ov_rtp_frame_expansion bad_overflow = {
        .version = RTP_VERSION_2,
        .payload.data = payload,
        .payload.length = SIZE_MAX,
    };
    testrun(NULL == ov_rtp_frame_encode(&bad_overflow));

    // 3. Unaligned extension.length is ignored when extension_bit == false
    ov_rtp_frame_expansion no_ext = {
        .version = RTP_VERSION_2,
        .extension_bit = false,
        .extension.length = 3,
    };
    frame = ov_rtp_frame_encode(&no_ext);
    testrun(frame);
    testrun(12 == frame->bytes.length);
    frame = frame->free(frame);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Only version 2 is RTP (RFC 3550 5.1): whatever else arrives is no frame,
 * neither STUN, DTLS nor an RTP of another version on the same socket. */
static int check_decode_refuses_other_versions(void) {

    uint8_t payload[] = {0xAA, 0xBB, 0xCC};

    for (unsigned version = 0; version < 4; version++) {

        ov_rtp_frame_expansion exp = {
            .version = version,
            .payload_type = 8,
            .sequence_number = 17,
            .payload.data = payload,
            .payload.length = sizeof(payload),
        };

        ov_rtp_frame *frame = ov_rtp_frame_encode(&exp);

        /* ... and no other is encoded: the frame of it could be neither
         * decoded nor copied, and whoever received it dropped it. */
        if (RTP_VERSION_2 != version)
            testrun(0 == frame);

        exp.version = RTP_VERSION_2;

        if (0 == frame)
            frame = ov_rtp_frame_encode(&exp);

        testrun(frame);

        // the bytes of the other version, as they arrive
        frame->bytes.data[0] =
            (uint8_t)((frame->bytes.data[0] & 0x3f) | (version << 6));
        testrun(version == (unsigned)(frame->bytes.data[0] >> 6));

        ov_rtp_frame *decoded =
            ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);
        ov_rtp_frame *copy = frame->copy(frame);

        if (RTP_VERSION_2 == version) {

            testrun(decoded);
            testrun(RTP_VERSION_2 == decoded->expanded.version);
            testrun(copy);
            decoded = decoded->free(decoded);
            copy = copy->free(copy);

        } else {

            testrun(0 == decoded);
            testrun(0 == copy);
        }

        frame = frame->free(frame);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_inconsistent_data_is_refused(void) {

    testrun(0 == frame_free(0));

    ov_rtp_frame_expansion base = {
        .version = RTP_VERSION_2,
        .ssrc = 5,
        .sequence_number = 6,
    };

    /* ------------------------------------------------------------------
     * CSRC ids of a frame
     * ------------------------------------------------------------------ */

    uint32_t csrcs[2] = {htonl(1), htonl(0x01020304)};
    uint32_t more_csrcs[3] = {htonl(7), htonl(8), htonl(9)};

    ov_rtp_frame *frame = ov_rtp_frame_encode(&base);
    testrun(frame);
    testrun(0 == frame->expanded.csrc_ids);

    // nothing to set
    testrun(set_csrc_array_to_little_endian(0, 0, 0));
    testrun(!set_csrc_array_to_little_endian(0, csrcs, 2));
    testrun(!set_csrc_array_to_little_endian(frame, 0, 2));
    testrun(0 == frame->expanded.csrc_ids);

    testrun(set_csrc_array_to_little_endian(frame, csrcs, 2));
    testrun(frame->expanded.csrc_ids);
    testrun(1 == frame->expanded.csrc_ids[0]);
    testrun(0x01020304 == frame->expanded.csrc_ids[1]);
    testrun(2 == ((internal_frame *)frame)
                     ->internal_csrc_ids.num_allocated_entries);

    // more ids than there is room for
    testrun(set_csrc_array_to_little_endian(frame, more_csrcs, 3));
    testrun(7 == frame->expanded.csrc_ids[0]);
    testrun(8 == frame->expanded.csrc_ids[1]);
    testrun(9 == frame->expanded.csrc_ids[2]);
    testrun(3 == ((internal_frame *)frame)
                     ->internal_csrc_ids.num_allocated_entries);

    // less ids: the room is kept
    testrun(set_csrc_array_to_little_endian(frame, csrcs, 1));
    testrun(1 == frame->expanded.csrc_ids[0]);
    testrun(3 == ((internal_frame *)frame)
                     ->internal_csrc_ids.num_allocated_entries);

    frame = ov_rtp_frame_free(frame);
    testrun(0 == frame);

    /* ------------------------------------------------------------------
     * Header extension
     * ------------------------------------------------------------------ */

    uint8_t extension[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t payload[4] = {0xa, 0xb, 0xc, 0xd};
    uint8_t padding[254] = {0};
    memset(padding, 0x55, sizeof(padding));

    ov_rtp_frame_expansion data = base;
    data.extension_bit = true;
    data.extension.type = 0xabcd;
    data.extension.data = extension;

    // not a multiple of 32 bit
    data.extension.length = 6;
    testrun(0 == ov_rtp_frame_encode(&data));

    // more than its 16 bit length (in 32 bit words) can tell
    data.extension.length = ((size_t)UINT16_MAX * 4) + 4;
    testrun(0 == ov_rtp_frame_encode(&data));

    // data without length
    data.extension.length = 0;
    testrun(0 == ov_rtp_frame_encode(&data));

    // a length without data: the extension is zeroed, the payload
    // follows behind it
    data.extension.data = 0;
    data.extension.length = 8;
    data.payload.data = payload;
    data.payload.length = sizeof(payload);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    testrun(RTP_HEADER_MIN_LENGTH + 4 + 8 + 4 == frame->bytes.length);
    testrun(0x90 == frame->bytes.data[0]);
    testrun(0xab == frame->bytes.data[RTP_HEADER_MIN_LENGTH]);
    testrun(0xcd == frame->bytes.data[RTP_HEADER_MIN_LENGTH + 1]);
    testrun(0 == frame->bytes.data[RTP_HEADER_MIN_LENGTH + 2]);
    testrun(2 == frame->bytes.data[RTP_HEADER_MIN_LENGTH + 3]);

    for (size_t i = 0; i < 8; ++i) {
        testrun(0 == frame->bytes.data[RTP_HEADER_MIN_LENGTH + 4 + i]);
    }

    testrun(0 == memcmp(payload,
                        frame->bytes.data + RTP_HEADER_MIN_LENGTH + 4 + 8,
                        sizeof(payload)));
    testrun(8 == frame->expanded.extension.length);
    testrun(frame->bytes.data + RTP_HEADER_MIN_LENGTH + 4 ==
            frame->expanded.extension.data);

    ov_rtp_frame *decoded =
        ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);
    testrun(decoded);
    testrun(decoded->expanded.extension_bit);
    testrun(0xabcd == decoded->expanded.extension.type);
    testrun(8 == decoded->expanded.extension.length);
    testrun(sizeof(payload) == decoded->expanded.payload.length);
    testrun(0 == memcmp(payload, decoded->expanded.payload.data,
                        sizeof(payload)));
    testrun(5 == decoded->expanded.ssrc);
    testrun(6 == decoded->expanded.sequence_number);

    /* The frame as received: the extension is said to be longer than the
     * frame is */

    uint8_t wire[28] = {0};
    testrun(sizeof(wire) == frame->bytes.length);
    memcpy(wire, frame->bytes.data, sizeof(wire));

    decoded = ov_rtp_frame_free(decoded);
    frame = ov_rtp_frame_free(frame);

    wire[RTP_HEADER_MIN_LENGTH + 3] = 4;
    testrun(0 == ov_rtp_frame_decode(wire, sizeof(wire)));

    // ... exactly as long as the frame is: no payload
    wire[RTP_HEADER_MIN_LENGTH + 3] = 3;
    decoded = ov_rtp_frame_decode(wire, sizeof(wire));
    testrun(decoded);
    testrun(12 == decoded->expanded.extension.length);
    testrun(0 == decoded->expanded.payload.length);
    testrun(0 == decoded->expanded.payload.data);
    decoded = ov_rtp_frame_free(decoded);

    // the extension header is missing
    testrun(0 == ov_rtp_frame_decode(wire, RTP_HEADER_MIN_LENGTH + 3));

    // 2 CSRCs announced, none there
    wire[0] = 0x82;
    testrun(0 == ov_rtp_frame_decode(wire, RTP_HEADER_MIN_LENGTH + 7));

    testrun(0 == ov_rtp_frame_decode(0, sizeof(wire)));
    testrun(0 == ov_rtp_frame_decode(wire, RTP_HEADER_MIN_LENGTH - 1));

    /* ------------------------------------------------------------------
     * Payload and padding
     * ------------------------------------------------------------------ */

    // a payload length without payload
    data = base;
    data.payload.length = sizeof(payload);
    testrun(0 == ov_rtp_frame_encode(&data));

    // padding without the padding bit
    data = base;
    data.padding.data = padding;
    data.padding.length = 3;
    testrun(0 == ov_rtp_frame_encode(&data));

    // a padding length without padding
    data.padding_bit = true;
    data.padding.data = 0;
    testrun(0 == ov_rtp_frame_encode(&data));

    // more padding than its length byte can tell
    data.padding.data = padding;
    data.padding.length = 255;
    testrun(0 == ov_rtp_frame_encode(&data));

    data.padding.length = 254;
    data.payload.data = payload;
    data.payload.length = sizeof(payload);

    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    testrun(RTP_HEADER_MIN_LENGTH + 4 + 254 + 1 == frame->bytes.length);
    testrun(0xa0 == frame->bytes.data[0]);
    testrun(255 == frame->bytes.data[frame->bytes.length - 1]);
    testrun(0x55 == frame->bytes.data[frame->bytes.length - 2]);
    testrun(0x55 == frame->bytes.data[RTP_HEADER_MIN_LENGTH + 4]);

    decoded = ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);
    testrun(decoded);
    testrun(decoded->expanded.padding_bit);
    testrun(254 == decoded->expanded.padding.length);
    testrun(sizeof(payload) == decoded->expanded.payload.length);
    testrun(0 == memcmp(payload, decoded->expanded.payload.data,
                        sizeof(payload)));
    decoded = ov_rtp_frame_free(decoded);

    // received with a padding length of 0, and one beyond the payload
    frame->bytes.data[frame->bytes.length - 1] = 0;
    testrun(0 == ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length));

    testrun(0 == ov_rtp_frame_decode(frame->bytes.data,
                                     RTP_HEADER_MIN_LENGTH + 4 + 2));

    // the padding bit only: the length byte is the padding
    data = base;
    data.padding_bit = true;
    frame = ov_rtp_frame_free(frame);
    frame = ov_rtp_frame_encode(&data);
    testrun(frame);
    testrun(RTP_HEADER_MIN_LENGTH + 1 == frame->bytes.length);
    testrun(1 == frame->bytes.data[RTP_HEADER_MIN_LENGTH]);
    frame = ov_rtp_frame_free(frame);

    // CSRCs announced, but none given
    data = base;
    data.csrc_count = 2;
    testrun(0 == ov_rtp_frame_encode(&data));
    testrun(0 == ov_rtp_frame_encode(0));

    testrun(0 == ov_rtp_frame_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_frame", test_ov_rtp_frame_enable_caching,
            test_ov_rtp_frame_encode, test_ov_rtp_frame_decode,
            test_ov_rtp_frame_free, test_ov_rtp_frame_dump,
            test_rtp_frame_create, test_impl_rtp_frame_free,
            test_impl_rtp_frame_copy, tear_down, check_frame_limits,
            check_encode_decode_regressions,
            check_decode_refuses_other_versions,
            check_inconsistent_data_is_refused);
