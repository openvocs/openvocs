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
/*----------------------------------------------------------------------------*/

#include <ov_base/ov_utils.h>

#include <ov_base/ov_constants.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_pcm16s/ov_pcm16_mod.h>
#include <stdatomic.h>

#include "../include/ov_frame_data.h"
#include "ov_frame_data_internal.h"

/*----------------------------------------------------------------------------*/

static _Atomic(ov_registered_cache *) g_cache = 0;

/*----------------------------------------------------------------------------*/

static void *free_frame_data(void *vptr) {

    if (0 == vptr)
        return vptr;

    ov_frame_data *data = as_frame_data(vptr);

    if (0 == data) {
        return data;
    }

    data->pcm16s_32bit = ov_buffer_free(data->pcm16s_32bit);
    data->magic_bytes = 0;

    free(data);

    return 0;
}

/*----------------------------------------------------------------------------*/

void ov_frame_data_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = free_frame_data,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache = ov_registered_cache_extend("frame_data", cfg);
    if (cache)
        atomic_store_explicit(&g_cache, cache, memory_order_release);
}

/*----------------------------------------------------------------------------*/

ov_frame_data *ov_frame_data_create(void) {

    ov_frame_data *data = ov_registered_cache_get(
        atomic_load_explicit(&g_cache, memory_order_acquire));

    if (0 == data) {
        data = calloc(1, sizeof(ov_frame_data));
        if (0 == data)
            return 0;
    } else {
        OV_ASSERT(0 == data->pcm16s_32bit);
        memset(data, 0, sizeof(ov_frame_data));
    }

    data->magic_bytes = FRAME_DATA_MAGIC_BYTES;

    OV_ASSERT(0 == data->pcm16s_32bit);

    return data;
}

/*----------------------------------------------------------------------------*/

ov_frame_data *ov_frame_data_free(ov_frame_data *data) {

    if (0 == as_frame_data(data)) {
        return data;
    }

    data->pcm16s_32bit = ov_buffer_free(data->pcm16s_32bit);
    OV_ASSERT(0 == data->pcm16s_32bit);

    data = ov_registered_cache_put(
        atomic_load_explicit(&g_cache, memory_order_acquire), data);

    if (0 != data) {
        data = free_frame_data(data);
    }

    return data;
}


static ov_rtp_frame *encode_frame(ov_frame_data const *frame_data,
                                  ov_codec *codec, bool mark,
                                  ov_frame_data_limiter limiter) {

    if ((!ov_ptr_valid(codec, "Cannot encode frame data: No codec")) ||
        (!ov_ptr_valid(frame_data, "Cannot encode frame data: No data")) ||
        (!ov_ptr_valid(frame_data->pcm16s_32bit,
                       "Cannot encode frame data: No data"))) {
        return 0;
    }

    if (0 == codec->encode) {
        ov_log_error("Cannot encode frame data: codec has no encode callback");
        return 0;
    }

    if (frame_data->payload_type > 127) {
        ov_log_error("Cannot encode frame data: invalid RTP payload type %u",
                     frame_data->payload_type);
        return 0;
    }

    ov_buffer *out = 0;

    if ((0 == frame_data->pcm16s_32bit->start) ||
        (0 != (frame_data->pcm16s_32bit->length % sizeof(int32_t)))) {
        ov_log_error("Cannot encode misaligned or partial 32-bit PCM frame");
        goto error;
    }

    const size_t num_samples =
        frame_data->pcm16s_32bit->length / sizeof(int32_t);

    if (0 == num_samples) {
        ov_log_error("Cannot encode empty frame data");
        goto error;
    }

    // First step: 32bit -> 16bit (ensure int32_t alignment if buffer was shifted)
    ov_buffer *reduced = ov_buffer_create(num_samples * sizeof(int16_t));
    if (0 == reduced)
        goto error;
    OV_ASSERT(num_samples * sizeof(int16_t) <= reduced->capacity);

    reduced->length = num_samples * sizeof(int16_t);

    int32_t *aligned_copy = NULL;
    const int32_t *src32 = NULL;
    if (0 == ((uintptr_t)frame_data->pcm16s_32bit->start % _Alignof(int32_t))) {
        src32 = (const int32_t *)frame_data->pcm16s_32bit->start;
    } else {
        aligned_copy = malloc(num_samples * sizeof(int32_t));
        if (!aligned_copy) {
            reduced = ov_buffer_free(reduced);
            goto error;
        }
        memcpy(aligned_copy, frame_data->pcm16s_32bit->start,
               num_samples * sizeof(int32_t));
        src32 = aligned_copy;
    }

    if (0 == limiter)
        limiter = ov_pcm_32_clip_to_16;

    /* The limiter returns false on error, not whether it clipped */
    bool limited = limiter(num_samples, src32, (int16_t *)reduced->start);
    free(aligned_copy);
    if (!limited) {
        reduced = ov_buffer_free(reduced);
        goto error;
    }

    /* Twice the 16 bit PCM handed to the codec. No codec of ov_codec makes
     * more of it: raw and pcm16 copy it, G.711 halves it, opus and mp3 stay
     * below.
     * Each of them checks the room it is given and fails rather than write
     * beyond it, so a codec which needed more would give an error here, not
     * an overflow. */
    out = ov_buffer_create(frame_data->pcm16s_32bit->length);
    if (0 == out) {
        reduced = ov_buffer_free(reduced);
        goto error;
    }

    int32_t encoded_bytes = ov_codec_encode(
        codec, reduced->start, reduced->length, out->start, out->capacity);

    reduced = ov_buffer_free(reduced);
    OV_ASSERT(0 == reduced);

    if (0 > encoded_bytes) {
        ov_log_error("Could not encode payload");
        goto error;
    }

    // no frame yet. An empty packet would be taken for a lost one
    if (0 == encoded_bytes) goto error;

    ov_rtp_frame_expansion exp = {

        .version = RTP_VERSION_2,
        /* This stuff needs to come from mixed_data  in the end*/
        .payload_type = frame_data->payload_type,
        .sequence_number = frame_data->sequence_number,
        .timestamp = frame_data->timestamp,
        .ssrc = frame_data->ssid,

        .marker_bit = mark,

        .payload.length = (size_t)encoded_bytes,
        .payload.data = out->start,

    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&exp);

    out = ov_buffer_free(out);
    OV_ASSERT(0 == out);

    return frame;

error:

    out = ov_buffer_free(out);

    OV_ASSERT(0 == out);

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_frame_data_encode_with_codec(ov_frame_data *frame_data,
                                              ov_codec *out_codec) {

    if (0 == frame_data) {

        ov_log_error("Not frame data to encode (0 pointer)");
        return 0;
    }

    if (0 == out_codec) {

        ov_log_error("No Codec to encode audio (0 -pointer)");
        return 0;
    }

    /* The marker of the frame data was dropped here: each frame went out
     * without marker bit, whatever its marker was. */
    return encode_frame(frame_data, out_codec, frame_data->marked, 0);
}

/*----------------------------------------------------------------------------*/

ov_rtp_frame *ov_frame_data_encode_with_limiter(ov_frame_data const *frame_data,
                                                ov_codec *out_codec,
                                                ov_frame_data_limiter limiter) {

    if (0 == frame_data) {

        ov_log_error("Not frame data to encode (0 pointer)");
        return 0;
    }

    return encode_frame(frame_data, out_codec, frame_data->marked, limiter);
}

