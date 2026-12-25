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

        @file           ov_frame_data.h
        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/
#ifndef OV_FRAME_DATA_H
#define OV_FRAME_DATA_H
/*----------------------------------------------------------------------------*/

#include <stddef.h>

#include <ov_base/ov_buffer.h>
#include <ov_base/ov_list.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_value/ov_vad_config.h>
#include <ov_codec/ov_codec.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Decoded audio frame with associated RTP metadata and VAD metrics. */
typedef struct {

    uint16_t magic_bytes; /**< Structure magic identifier for runtime validation. */

    ov_buffer *pcm16s_32bit; /**< Decoded 32-bit mixed/scaled PCM buffer. */

    uint16_t sequence_number; /**< RTP sequence number of the source packet. */
    uint32_t timestamp;       /**< RTP timestamp of the source packet. */

    uint8_t payload_type; /**< RTP payload type. */
    uint32_t ssid;        /**< RTP SSRC identifier of the stream. */

    size_t num_samples; /**< Number of PCM samples contained in pcm16s_32bit. */

    ov_vad_parameters vad_params; /**< Measured VAD parameters for this frame. */

    int16_t max_amplitude; /**< Peak absolute 16-bit amplitude in this frame. */

    bool marked; /**< RTP marker bit state. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_frame_data;
/* The layout is frozen within version 4; reserved[] is for later versions
 * (callers may have one of their own, as ov_mixer does). */

/*----------------------------------------------------------------------------*/

/** Enable global object pooling for ov_frame_data with up to capacity cached entries. */
void ov_frame_data_enable_caching(size_t capacity);

/** Allocate (or pop from cache) a zero-initialized ov_frame_data instance. */
ov_frame_data *ov_frame_data_create(void);

/** Free (or return to cache) an ov_frame_data instance and its PCM buffer. */
ov_frame_data *ov_frame_data_free(ov_frame_data *data);

/*****************************************************************************
                                    ENCODING
 ****************************************************************************/

/*----------------------------------------------------------------------------*/

/**
 * Clip frame_data's 32-bit PCM buffer to 16-bit PCM and encode it into a new
 * ov_rtp_frame using out_codec.
 *
 * @param frame_data Source decoded frame data.
 * @param out_codec  Target audio codec instance.
 * @return Newly allocated encoded ov_rtp_frame, or NULL on error, or if the codec
 * waits for more PCM (mp3: its frames are longer than 20 ms).
 */
ov_rtp_frame *ov_frame_data_encode_with_codec(ov_frame_data *frame_data,
                                              ov_codec *out_codec);

/*----------------------------------------------------------------------------*/

/**
 * Reduces 32-bit PCM to 16-bit PCM, e.g. ov_pcm_32_clip_to_16 or
 * ov_pcm_32_compress_to_16 (ov_pcm16_mod.h).
 */
typedef bool (*ov_frame_data_limiter)(size_t number_of_samples,
                                      int32_t const *in, int16_t *out);

/**
 * Like ov_frame_data_encode_with_codec, but the 32-bit PCM is reduced to
 * 16 bit by `limiter` (0: clipped, as ov_frame_data_encode_with_codec does).
 * The marker bit of the frame is frame_data->marked.
 */
ov_rtp_frame *ov_frame_data_encode_with_limiter(ov_frame_data const *frame_data,
                                                ov_codec *out_codec,
                                                ov_frame_data_limiter limiter);

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
