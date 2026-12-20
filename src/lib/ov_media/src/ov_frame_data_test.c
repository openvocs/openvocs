/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/

#include <ov_base/ov_utils.h>

#include <ov_test/ov_test.h>

#include <ov_base/ov_linked_list.h>
#include <ov_net/ov_socket.h>

#include <ov_codec/ov_codec_raw.h>

#include "ov_frame_data.c"
#include <inttypes.h>
#include <ov_base/ov_constants.h>
#include <ov_codec/ov_codec_pcm16_signed.h>

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_enable_caching(void) {

    // Get clean
    ov_registered_cache_free_all();

    // No real caching probably - however, we should be able to create & free
    ov_frame_data_enable_caching(0);

    ov_frame_data *data = ov_frame_data_create();

    testrun(0 != data);

    data = ov_frame_data_free(data);
    testrun(0 == data);

    // Empty cache if there
    for (size_t i = 0; i < 10; ++i) {
        data = ov_frame_data_create();
        free_frame_data(data);
    }

    // Real caching
    ov_frame_data_enable_caching(3);

    data = ov_frame_data_create();
    testrun(0 != data);

    ov_frame_data *cached = data;

    data = ov_frame_data_free(data);
    testrun(0 == data);

    // should have been cached
    data = ov_frame_data_create();
    testrun(data == cached);
    cached = 0;

    data = ov_frame_data_free(data);

    // Dealing with more datas than cache buckets available

    const size_t CACHE_SIZE = 20;

    for (size_t i = 0; i < CACHE_SIZE; ++i) {
        data = ov_frame_data_create();
        testrun(0 != data);

        data->ssid = 1 + i;

        testrun(0 == data->pcm16s_32bit);

        data = ov_frame_data_free(data);
        testrun(0 == data);
    }

    // Put non-empty datas into cache

    data = ov_frame_data_create();
    testrun(0 != data);

    testrun(0 == data->pcm16s_32bit);

    data->pcm16s_32bit = ov_buffer_create(12);

    data = ov_frame_data_free(data);
    testrun(0 == data);

    ov_frame_data **datas = calloc(CACHE_SIZE + 1, sizeof(ov_frame_data *));

    // Check that there are really only empty frames in cache
    // We need to buffer all the lists, otherwise they are put back into the
    // cache and we will not see all cached lists
    for (size_t i = 0; i < CACHE_SIZE + 1; ++i) {

        data = ov_frame_data_create();

        testrun(0 == data->pcm16s_32bit);
        datas[i] = data;

        data = 0;
    }

    // and free the lists
    for (size_t i = 0; i < CACHE_SIZE + 1; ++i) {

        datas[i] = ov_frame_data_free(datas[i]);
        testrun(0 == datas[i]);
    }

    free(datas);
    datas = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_create(void) {

    ov_frame_data *data = ov_frame_data_create();

    testrun(0 != data);
    testrun(0 == data->pcm16s_32bit);
    testrun(FRAME_DATA_MAGIC_BYTES == data->magic_bytes);

    data = ov_frame_data_free(data);
    testrun(0 == data);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_free(void) {

    testrun(0 == ov_frame_data_free(0));

    ov_frame_data *data = ov_frame_data_create();
    testrun(0 != data);

    data->ssid = 12;
    data->pcm16s_32bit = ov_buffer_create(8);
    testrun(0 != data->pcm16s_32bit);

    data = ov_frame_data_free(data);

    testrun(0 == data);

    return testrun_log_success();
}

/*****************************************************************************
                                    ENCODING
 ****************************************************************************/

static int32_t test_payload[] = {1, -1, 2, -2, 3, -3, 4, -4};

static void fill_frame_data(ov_frame_data *data) {

    _Static_assert(sizeof(test_payload) % 4 == 0,
                   "Test payload needs to be a multiple of 4");
    OV_ASSERT(0 != data);

    data->payload_type = 18;
    data->sequence_number = 3812;
    data->ssid = 0x12131415;
    data->timestamp = 0x91827364;

    data->pcm16s_32bit = ov_buffer_create(sizeof(test_payload));

    int32_t *data_ptr = (int32_t *)data->pcm16s_32bit->start;

    for (size_t i = 0; i < sizeof(test_payload) / 4; ++i) {
        data_ptr[i] = test_payload[i];
    }

    data->pcm16s_32bit->length = sizeof(test_payload);
}

/*----------------------------------------------------------------------------*/

static ov_codec *get_test_codec(uint32_t ssid) {

    return ov_codec_factory_get_codec(0, ov_codec_pcm16_signed_id(), ssid, 0);
}

/*----------------------------------------------------------------------------*/

#define ENSURE(cond, message)                                                  \
    if (!(cond)) {                                                             \
        testrun_log_error(message);                                            \
        return false;                                                          \
    }

static bool rtp_frame_equals_data(ov_rtp_frame const *frame,
                                  ov_frame_data const *data, ov_codec *codec) {

    if (0 == frame) {

        return 0 == data;
    }

    OV_ASSERT(0 != frame);

    if (0 == data) {

        testrun_log_error("data is 0, while frame is not");
        return false;
    }

    if (0 == codec) {
        testrun_log_error("No codec given");
        return false;
    }

    ov_rtp_frame_expansion const *exp = &frame->expanded;

    OV_ASSERT(0 != exp);

    OV_ASSERT(0 != codec);

    ov_buffer *decoded = ov_buffer_create(data->pcm16s_32bit->length);
    OV_ASSERT(0 != decoded);

    int32_t bytes_decoded =
        ov_codec_decode(codec, exp->sequence_number, exp->payload.data,
                        exp->payload.length, decoded->start, decoded->capacity);

    ENSURE(0 < bytes_decoded, "Decoding failed");
    ENSURE((ssize_t)data->pcm16s_32bit->length == 2 * bytes_decoded,
           "Payload lengths do not match");

    int32_t *data_ptr = (int32_t *)data->pcm16s_32bit->start;
    int16_t *decoded_ptr = (int16_t *)decoded->start;

    for (size_t i = 0; i < (size_t)(bytes_decoded / 2); ++i) {

        fprintf(stderr, "%" PRIi16 "   %" PRIi16 "   %" PRIi32 "\n",
                decoded_ptr[i], decoded_ptr[i], data_ptr[i]);
        ENSURE(data_ptr[i] == decoded_ptr[i], "Payloads do not match");
    }

    decoded = ov_buffer_free(decoded);
    OV_ASSERT(0 == decoded);

    ENSURE(exp->sequence_number == data->sequence_number, "SEQ do not equal");
    ENSURE(exp->timestamp == data->timestamp, "Timestamps do not equal");

    ENSURE(exp->payload_type == data->payload_type,
           "Payload types do not equal");

    ENSURE(exp->ssrc == data->ssid, "SSIDs do not equal");

    return true;
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_encode_with_codec(void) {

    testrun(0 == ov_frame_data_encode_with_codec(0, 0));

    ov_frame_data *data = ov_frame_data_create();
    testrun(0 != data);

    fill_frame_data(data);

    /*-----------------------------------------------------------------------*/

    testrun(0 == ov_frame_data_encode_with_codec(data, 0));

    /*------------------------------------------------------------------------*/

    ov_codec *codec = get_test_codec(data->ssid);
    testrun(0 != codec);

    testrun(0 == ov_frame_data_encode_with_codec(0, codec));

    ov_rtp_frame *frame = ov_frame_data_encode_with_codec(data, codec);
    testrun(0 != frame);

    ov_rtp_frame *decoded =
        ov_rtp_frame_decode(frame->bytes.data, frame->bytes.length);

    testrun(0 != decoded);

    testrun(rtp_frame_equals_data(frame, data, codec));

    decoded = ov_rtp_frame_free(decoded);
    testrun(0 == decoded);

    frame = ov_rtp_frame_free(frame);
    testrun(0 == frame);

    codec = ov_codec_free(codec);
    testrun(0 == codec);

    data = ov_frame_data_free(data);
    testrun(0 == data);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_frame_data_encode_edge_cases(void) {

    ov_codec *codec = get_test_codec(1);
    testrun(0 != codec);

    ov_frame_data *data = ov_frame_data_create();
    testrun(0 != data);

    data->payload_type = 96;
    data->sequence_number = 77;
    data->ssid = 0xcafe;
    data->timestamp = 4711;

    // No PCM at all

    testrun(0 == ov_frame_data_encode_with_codec(data, codec));

    /* Samples beyond 16 bit are clipped, not wrapped around */

    const int32_t loud[] = {40000,     -40000,    INT16_MAX, INT16_MIN,
                            INT32_MAX, INT32_MIN, 5,         -5};
    const int16_t clipped[] = {INT16_MAX, INT16_MIN, INT16_MAX, INT16_MIN,
                               INT16_MAX, INT16_MIN, 5,         -5};

    data->pcm16s_32bit = ov_buffer_create(sizeof(loud));
    testrun(0 != data->pcm16s_32bit);
    memcpy(data->pcm16s_32bit->start, loud, sizeof(loud));
    data->pcm16s_32bit->length = sizeof(loud);

    ov_rtp_frame *frame = ov_frame_data_encode_with_codec(data, codec);
    testrun(0 != frame);

    testrun(96 == frame->expanded.payload_type);
    testrun(77 == frame->expanded.sequence_number);
    testrun(0xcafe == frame->expanded.ssrc);
    testrun(4711 == frame->expanded.timestamp);
    testrun(!frame->expanded.marker_bit);
    testrun(sizeof(clipped) == frame->expanded.payload.length);

    int16_t decoded[8] = {0};

    testrun((int32_t)sizeof(clipped) ==
            ov_codec_decode(codec, frame->expanded.sequence_number,
                            frame->expanded.payload.data,
                            frame->expanded.payload.length, (uint8_t *)decoded,
                            sizeof(decoded)));
    testrun(0 == memcmp(clipped, decoded, sizeof(clipped)));

    frame = ov_rtp_frame_free(frame);

    // The PCM is still there, and as it was

    testrun(sizeof(loud) == data->pcm16s_32bit->length);
    testrun(0 == memcmp(loud, data->pcm16s_32bit->start, sizeof(loud)));

    /* The marker of the frame data is the marker bit of the RTP frame */

    data->marked = true;
    frame = ov_frame_data_encode_with_codec(data, codec);
    testrun(0 != frame);
    testrun(frame->expanded.marker_bit);
    testrun(0 != (0x80 & frame->bytes.data[1]));
    frame = ov_rtp_frame_free(frame);
    data->marked = false;

    /* Half a sample at the end, or no sample at all: no frame */

    data->pcm16s_32bit->length = sizeof(loud) - 2;
    testrun(0 == ov_frame_data_encode_with_codec(data, codec));

    data->pcm16s_32bit->length = 3;
    testrun(0 == ov_frame_data_encode_with_codec(data, codec));

    data->pcm16s_32bit->length = 0;
    testrun(0 == ov_frame_data_encode_with_codec(data, codec));

    // A single sample is a frame

    data->pcm16s_32bit->length = sizeof(int32_t);
    frame = ov_frame_data_encode_with_codec(data, codec);
    testrun(0 != frame);
    testrun(sizeof(int16_t) == frame->expanded.payload.length);
    frame = ov_rtp_frame_free(frame);

    /* PCM which does not start where an int32_t may start */

    int32_t backing[9] = {0};
    uint8_t *odd_start = ((uint8_t *)backing) + 1;
    memcpy(odd_start, loud, sizeof(loud));

    ov_buffer *real = data->pcm16s_32bit;
    ov_buffer shifted = *real;
    shifted.start = odd_start;
    shifted.length = sizeof(loud);

    data->pcm16s_32bit = &shifted;
    frame = ov_frame_data_encode_with_codec(data, codec);
    data->pcm16s_32bit = real;

    testrun(0 != frame);
    testrun(sizeof(clipped) == frame->expanded.payload.length);

    memset(decoded, 0, sizeof(decoded));
    testrun((int32_t)sizeof(clipped) ==
            ov_codec_decode(codec, frame->expanded.sequence_number,
                            frame->expanded.payload.data,
                            frame->expanded.payload.length, (uint8_t *)decoded,
                            sizeof(decoded)));
    testrun(0 == memcmp(clipped, decoded, sizeof(clipped)));

    frame = ov_rtp_frame_free(frame);

    // without data the buffer points to

    shifted.start = 0;
    data->pcm16s_32bit = &shifted;
    frame = ov_frame_data_encode_with_codec(data, codec);
    data->pcm16s_32bit = real;
    testrun(0 == frame);

    data = ov_frame_data_free(data);
    testrun(0 == data);

    /* What is no frame data is not freed */

    // on the heap: gcc refuses a free function called with an object of
    // the stack
    uint32_t *no_frame_data = calloc(16, sizeof(uint32_t));
    testrun(0 != no_frame_data);
    no_frame_data[1] = 0x12345678;

    testrun((void *)no_frame_data ==
            (void *)ov_frame_data_free((ov_frame_data *)no_frame_data));
    testrun(0 == free_frame_data(no_frame_data));
    testrun(0 == free_frame_data(0));
    testrun(0 == no_frame_data[0]);
    testrun(0x12345678 == no_frame_data[1]);
    free(no_frame_data);

    codec = ov_codec_free(codec);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The mixer limits softly, others clip: one encoder for both */
static int test_ov_frame_data_encode_with_limiter(void) {

    ov_frame_data *data = ov_frame_data_create();
    testrun(0 != data);
    fill_frame_data(data);

    int32_t *pcm = (int32_t *)data->pcm16s_32bit->start;
    pcm[0] = 40000;
    pcm[1] = -40000;
    data->marked = true;

    ov_codec *codec = get_test_codec(data->ssid);
    testrun(0 != codec);

    testrun(0 == ov_frame_data_encode_with_limiter(0, codec, 0));
    testrun(0 == ov_frame_data_encode_with_limiter(data, 0, 0));

    ov_frame_data_limiter limiters[] = {0, ov_pcm_32_clip_to_16,
                                        ov_pcm_32_compress_to_16};

    for (size_t i = 0; i < 3; ++i) {

        ov_rtp_frame *frame =
            ov_frame_data_encode_with_limiter(data, codec, limiters[i]);
        testrun(0 != frame);
        testrun(frame->expanded.marker_bit);
        testrun(data->sequence_number == frame->expanded.sequence_number);

        int16_t decoded[8] = {0};
        testrun((int32_t)sizeof(decoded) ==
                ov_codec_decode(codec, frame->expanded.sequence_number,
                                frame->expanded.payload.data,
                                frame->expanded.payload.length,
                                (uint8_t *)decoded, sizeof(decoded)));

        if (2 > i) {
            testrun(INT16_MAX == decoded[0]);
            testrun(INT16_MIN == decoded[1]);
        } else {
            testrun(INT16_MAX > decoded[0]);
            testrun(3 * (INT16_MAX / 4) < decoded[0]);
            testrun(INT16_MIN < decoded[1]);
        }

        // quiet samples stay as they are
        testrun(2 == decoded[2]);
        testrun(-4 == decoded[7]);

        frame = ov_rtp_frame_free(frame);
    }

    codec = ov_codec_free(codec);
    data = ov_frame_data_free(data);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_codec_factory_free(0);
    ov_registered_cache_free_all();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_frame_data", test_ov_frame_data_enable_caching,
            test_ov_frame_data_create, test_ov_frame_data_free,
            test_ov_frame_data_encode_with_codec,
            test_ov_frame_data_encode_edge_cases,
            test_ov_frame_data_encode_with_limiter, tear_down)

/*----------------------------------------------------------------------------*/
