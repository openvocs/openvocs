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
*/
#include "fuzz.h"

#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_pcm16_signed.h>
#include <ov_media/ov_frame_data.h>
#include <ov_media/ov_frame_data_list.h>
#include <ov_media/ov_stream_parameters.h>
#include <ov_pcm16s/ov_pcm16_mod.h>
#include <ov_value/ov_value.h>

static void fuzz_stream_parameters(const uint8_t *data, size_t size) {

    ov_value *val = ov_value_json_parse((const char *)data, size,
                                        ov_value_config_default(), NULL);
    if (!val)
        return;

    ov_stream_parameters params = {0};
    if (ov_stream_parameters_from_value(val, &params)) {
        ov_value *out = ov_value_object();
        if (out) {
            if (ov_stream_parameters_to_value(params, out)) {
                ov_stream_parameters roundtrip = {0};
                FUZZ_CHECK(ov_stream_parameters_from_value(out, &roundtrip));
                FUZZ_CHECK(ov_stream_parameters_clear(&roundtrip));
            }
            ov_value_free(out);
        }
        FUZZ_CHECK(ov_stream_parameters_clear(&params));
    }

    ov_value_free(val);
}

static void fuzz_frame_data_and_list(const uint8_t *data, size_t size) {

    static bool cache_init = false;
    if (!cache_init) {
        ov_frame_data_enable_caching(8);
        ov_frame_data_list_enable_caching(4);
        cache_init = true;
    }

    if (size < 4)
        return;

    /* Exercise list creation boundaries including 0 and > 65536 */
    size_t cap = (size_t)(data[0] % 16);
    if (0xff == data[0])
        cap = 70000;

    ov_frame_data_list *list = ov_frame_data_list_create(cap);
    if (0 == cap || cap > 65536) {
        FUZZ_CHECK(NULL == list);
        list = ov_frame_data_list_create(4);
        FUZZ_CHECK(NULL != list);
        FUZZ_CHECK(4 == list->capacity);
    } else {
        FUZZ_CHECK(NULL != list);
        FUZZ_CHECK(cap == list->capacity);
    }

    /* Bogus magic pointer must be rejected and returned untouched */
    ov_frame_data bogus = {.magic_bytes = 0x1234, .ssid = 42};
    FUZZ_CHECK(&bogus == ov_frame_data_list_push_data(list, &bogus));

    /* Drive push/pop sequence from fuzzer bytes */
    size_t pos = 1;
    while (pos + 2 <= size && pos < 128) {
        uint8_t op = data[pos++];
        uint32_t ssid = (uint32_t)(data[pos++] % 12);

        if (0 == (op % 3)) {
            ov_frame_data *fd = ov_frame_data_create();
            FUZZ_CHECK(NULL != fd);
            fd->ssid = ssid;
            fd->payload_type = op;
            fd->marked = (0 != (op & 1));
            ov_frame_data *ret = ov_frame_data_list_push_data(list, fd);
            if (ret)
                ret = ov_frame_data_free(ret);
            FUZZ_CHECK(NULL == ret);
        } else if (1 == (op % 3)) {
            ov_frame_data *popped = ov_frame_data_list_pop_data(list, ssid);
            if (popped)
                popped = ov_frame_data_free(popped);
            FUZZ_CHECK(NULL == popped);
        } else {
            /* Reuse cached list with a different requested capacity */
            size_t new_cap = (size_t)(1 + (op % 8));
            list = ov_frame_data_list_free(list);
            FUZZ_CHECK(NULL == list);
            list = ov_frame_data_list_create(new_cap);
            FUZZ_CHECK(NULL != list);
            FUZZ_CHECK(new_cap == list->capacity);
        }
    }

    list = ov_frame_data_list_free(list);
    FUZZ_CHECK(NULL == list);

    /* Exercise ov_frame_data encoding with valid/invalid payload types,
     * unaligned buffers, and NULL codec->encode */
    ov_frame_data *fd = ov_frame_data_create();
    FUZZ_CHECK(NULL != fd);
    fd->payload_type = data[1];
    fd->sequence_number = (uint16_t)((data[2] << 8) | data[3]);
    fd->ssid = 0x11223344;
    fd->timestamp = 160;
    fd->marked = (0 != (data[0] & 1));

    size_t pcm_len = size - 4;
    if (pcm_len > 512)
        pcm_len = 512;

    if (pcm_len > 0) {
        fd->pcm16s_32bit = ov_buffer_create(pcm_len + 4);
        FUZZ_CHECK(NULL != fd->pcm16s_32bit);
        memcpy(fd->pcm16s_32bit->start, data + 4, pcm_len);
        fd->pcm16s_32bit->length = pcm_len;
        /* Optionally shift start pointer to exercise unaligned path */
        if ((0 != (data[0] & 2)) && (pcm_len > 1)) {
            ov_buffer_shift_length(fd->pcm16s_32bit, 1);
        }
    }

    /* Codec with NULL encode callback must return NULL without asserting */
    ov_codec null_codec = {0};
    FUZZ_CHECK(NULL == ov_frame_data_encode_with_codec(fd, &null_codec));

    ov_codec *codec =
        ov_codec_factory_get_codec(0, ov_codec_pcm16_signed_id(), fd->ssid, 0);
    if (codec) {
        ov_rtp_frame *rtp = (0 != (data[0] & 4))
                                ? ov_frame_data_encode_with_limiter(
                                      fd, codec, ov_pcm_32_clip_to_16)
                                : ov_frame_data_encode_with_codec(fd, codec);
        if (fd->payload_type > 127) {
            FUZZ_CHECK(NULL == rtp);
        }
        if (rtp) {
            FUZZ_CHECK(rtp->expanded.payload_type == fd->payload_type);
            FUZZ_CHECK(rtp->expanded.marker_bit == fd->marked);
            rtp = ov_rtp_frame_free(rtp);
            FUZZ_CHECK(NULL == rtp);
        }
        codec = ov_codec_free(codec);
    }

    fd = ov_frame_data_free(fd);
    FUZZ_CHECK(NULL == fd);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size == 0 || size > 4096)
        return 0;

    if (0 == (data[0] & 0x80))
        fuzz_stream_parameters(data + 1, size - 1);

    fuzz_frame_data_and_list(data, size);
    return 0;
}
