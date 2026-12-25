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
/**

     \file               ov_mp3_decoder.h
     \date               2026-12-16

     \ingroup            ov_mp3

     \brief              Decoder for MP3 (MPEG 1, 2 and 2.5, layer III)

 **/

#ifndef ov_mp3_decoder_h
#define ov_mp3_decoder_h

#include "ov_mp3_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Decodes frame by frame: each one gives its PCM at once. Decoders share
 * nothing which changes, different ones may be used in parallel.
 */
typedef struct ov_mp3_decoder_struct ov_mp3_decoder;

/*----------------------------------------------------------------------------*/

/** @return 0 if there is no memory */
ov_mp3_decoder *ov_mp3_decoder_create(void);

/** @return 0 */
ov_mp3_decoder *ov_mp3_decoder_free(ov_mp3_decoder *self);

/*----------------------------------------------------------------------------*/

/**
 * Decode the frame data starts with, the frames may differ in sample rate and
 * number of channels.
 *
 * A frame whose content is damaged, or needs data of a frame which was not
 * seen (bit reservoir), is silent.
 *
 * @param self      the decoder
 * @param data      starts with a frame
 * @param length    octets of data
 * @param pcm       gets the samples, interleaved if there are 2 channels
 * @param capacity  number of values pcm has room for
 * @return samples for each channel, 0 if there is no complete frame or if
 * capacity is too small: the decoder does not change then.
 */
size_t ov_mp3_decoder_decode(ov_mp3_decoder *self, uint8_t const *data,
                             size_t length, int16_t *pcm, size_t capacity);

/*----------------------------------------------------------------------------*/

/**
 * Instead of a frame which got lost: fades out what was decoded last. The next
 * frame fades in.
 *
 * @return as ov_mp3_decoder_decode. There are as many samples as the frame
 * decoded last had, 0 if there was none.
 */
size_t ov_mp3_decoder_conceal(ov_mp3_decoder *self, int16_t *pcm,
                              size_t capacity);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mp3_decoder_h */
