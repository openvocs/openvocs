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

     \file               ov_mp3_encoder.h
     \date               2026-12-16

     \ingroup            ov_mp3

     \brief              Encoder for MP3 (MPEG 1, 2 and 2.5, layer III)

 **/

#ifndef ov_mp3_encoder_h
#define ov_mp3_encoder_h

#include "ov_mp3_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Encodes with a constant bit rate and without bit reservoir: no frame needs
 * the data of another one, any of them might get lost. The frames written one
 * after the other are an MP3 file, there are no tags.
 *
 * A frame is complete 576 samples after its own ones: the encoder needs to see
 * whether there is an attack to come. To get all of a signal, encode 2 frames
 * of silence after it.
 *
 * What is decoded is late by 1057 samples.
 *
 * Encoders share nothing which changes, different ones may be used in parallel.
 */
typedef struct ov_mp3_encoder_struct ov_mp3_encoder;

/** What is encoded */
typedef struct {

    /** 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100 or 48000 */
    uint32_t sample_rate_hertz;

    /** 1 or 2 */
    uint8_t channels;

    /** One of the sample rate, see ov_mp3_frame_octets. Below 16000 Hz 64 at
     * most, as not all decoders know more there. */
    uint16_t bitrate_kbps;

    uint64_t reserved[8]; /**< For later versions, MUST be 0. */
} ov_mp3_encoder_config;

/*----------------------------------------------------------------------------*/

/** @return whether there can be an encoder with this configuration */
bool ov_mp3_encoder_config_valid(ov_mp3_encoder_config config);

/** @return 0 if the configuration is not valid */
ov_mp3_encoder *ov_mp3_encoder_create(ov_mp3_encoder_config config);

/** @return 0 */
ov_mp3_encoder *ov_mp3_encoder_free(ov_mp3_encoder *self);

/*----------------------------------------------------------------------------*/

/**
 * Encode any number of samples.
 *
 * @param self      the encoder
 * @param pcm       interleaved if there are 2 channels
 * @param samples   for each channel
 * @param output    gets the frames completed by these samples
 * @param capacity  octets output has room for. There must be room for each of
 *                  these frames with padding.
 * @param octets    gets the number of octets written, 0 if no frame got
 *                  complete
 * @return false in case of an error, the encoder does not change then
 */
bool ov_mp3_encoder_encode(ov_mp3_encoder *self, int16_t const *pcm,
                           size_t samples, uint8_t *output, size_t capacity,
                           size_t *octets);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mp3_encoder_h */
