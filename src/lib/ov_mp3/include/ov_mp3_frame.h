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

     \file               ov_mp3_frame.h
     \date               2026-12-16

     \ingroup            ov_mp3

     \brief              MP3 (MPEG audio layer III): header and size of frames

 **/

#ifndef ov_mp3_frame_h
#define ov_mp3_frame_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Octets of the header of a frame */
#define OV_MP3_HEADER_OCTETS 4

/** Channels of a frame */
#define OV_MP3_MAX_CHANNELS 2

/** Samples of the longest frame, for each channel */
#define OV_MP3_MAX_FRAME_SAMPLES 1152

/** Octets of the longest frame: 160 kbit/s at 8000 Hz, and padding */
#define OV_MP3_MAX_FRAME_OCTETS 1441

/*----------------------------------------------------------------------------*/

/** What the header of a frame tells */
typedef struct {

    uint32_t sample_rate_hertz; /**< 8000 to 48000 */
    uint16_t bitrate_kbps;      /**< 8 to 320 */
    uint8_t channels;           /**< 1 or 2 */

    /** For each channel */
    size_t samples;

    /** All of the frame, with its header */
    size_t octets;

} ov_mp3_frame;
/* The layout is frozen: no member is added to it. */

/*----------------------------------------------------------------------------*/

/**
 * Parse the header of the frame data starts with.
 *
 * @return false if there is no frame of layer III, or if length is too short
 * for all of it. The `free format` (no bit rate within the header) is not
 * supported.
 */
bool ov_mp3_frame_parse(uint8_t const *data, size_t length,
                        ov_mp3_frame *frame);

/**
 * Samples of a frame for each channel: 1152 from 32000 Hz on, else 576.
 *
 * @return 0 if there is no MP3 with this sample rate
 */
size_t ov_mp3_frame_samples(uint32_t sample_rate_hertz);

/**
 * Octets of a frame without padding, with padding it is one more.
 *
 * @return 0 if there is no MP3 with this sample rate and bit rate
 */
size_t ov_mp3_frame_octets(uint32_t sample_rate_hertz, uint16_t bitrate_kbps);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mp3_frame_h */
