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

     \file               ov_codec_mp3.h
     \date               2026-12-14

     \ingroup            ov_codec

     \brief              MP3 (MPEG audio layer III), encoded and decoded by ov_mp3

 **/

#ifndef ov_codec_mp3_h
#define ov_codec_mp3_h
#include "ov_codec_factory.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *  FUNCTIONS
 ******************************************************************************/

/**
 * Parameters (JSON) of the codec:
 *
 * - `sample_rate_hz` (OV_KEY_SAMPLE_RATE_HERTZ): 8000, 11025, 12000, 16000,
 *   22050, 24000, 32000, 44100 or 48000 (default)
 * - `channels` (OV_KEY_CHANNELS): 1 (mono, default) or 2 (interleaved stereo)
 * - `bitrate_kbps`: The constant bit rate of the encoder, the decoder decodes
 *   all of them. Default is 64 for each channel, below 32000 Hz 32.
 *   From 32000 Hz: 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256,
 *   320. Below: 8, 16, 24, 32, 40, 48, 56, 64, and from 16000 Hz on 80, 96,
 *   112, 128, 144, 160 as well.
 *
 * The encoded data are complete MP3 frames and nothing else: written one after
 * the other they are an MP3 file. It is not the RTP payload of RFC 2250 (static
 * payload type 14), which has a header of its own: there is no fixed payload
 * type.
 *
 * A frame has 1152 samples from 32000 Hz on, else 576: 24 ms at 48000 Hz. These
 * are never the 20 ms openvocs uses, hence:
 *
 * Encoding: PCM of any length is taken, up to 11 frames at once. Encode returns
 * 0 if there is no complete frame yet, some of the first calls always do.
 * `max_out_length` must have room for one frame for each 1152 (576) samples
 * begun, else nothing is encoded and it is an error. The encoder looks ahead:
 * what it still has when the codec is freed (less than 3 frames) is lost.
 * Nothing is to be sent if it returns 0: an empty packet with a sequence number
 * of its own looks like a lost frame to the decoder.
 *
 * Delay: what is decoded is late by 1057 samples: 22 ms at 48000 Hz, 66 ms at
 * 16000 Hz and 132 ms at 8000 Hz. A frame needs to be complete, and is encoded
 * 576 samples later (12 ms, 36 ms, 72 ms). Too much for a conversation at the
 * low rates.
 *
 * Decoding: each payload gives the PCM of its frames. It must consist of
 * complete frames (12 at most) with the sample rate and the number of channels
 * of the codec, anything else is an error (ID3 tags as well). An MP3 file has to
 * be handed over in parts.
 *
 * Lost frames: MP3 knows no concealment. If there is a gap in the sequence
 * numbers, the next frame is faded in. To get PCM for a lost payload, call
 * decode without input (`input` 0 and `length` 0) and its sequence number: the
 * signal is faded out to silence, as long as the payload before.
 */
#define OV_CODEC_MP3_KEY_BITRATE_KBPS "bitrate_kbps"

/** Return the codec identifier string for the MP3 codec. */
const char *ov_codec_mp3_id(void);

/**
 * Install the MP3 codec generator into @p factory (or the global factory if
 * NULL) and return any previously installed generator under that ID.
 */
ov_codec_generator ov_codec_mp3_install(ov_codec_factory *factory);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_codec_mp3_h */
