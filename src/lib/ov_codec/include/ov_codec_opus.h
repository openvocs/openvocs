/***

Copyright   2018        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)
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

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec_opus.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-02-28

     @ingroup        ov_codec
     @brief          Implements the opus codec

 **/

#ifndef ov_codec_opus_h
#define ov_codec_opus_h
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
 * - `sample_rate_hz` (OV_KEY_SAMPLE_RATE_HERTZ): One of the rates opus
 *   supports - 8000, 12000, 16000, 24000, 48000 (default)
 * - `channels` (OV_KEY_CHANNELS): Number of audio channels - 1 (mono, default)
 *   or 2 (interleaved stereo).
 * - `inband_fec`: If `true`, the encoder adds redundancy to its frames, from
 *   which a receiver restores a frame which got lost. Costs bit rate.
 * - `packet_loss_percent`: The loss the encoder shall expect (0 - 100,
 *   default 10) - the more, the more redundancy. Only used with `inband_fec`.
 *
 * Lost frames:
 *
 * - The decoder notices gaps in the sequence numbers and conceals them
 *   internally (using the redundancy of the sender if there is some), so the
 *   frame after a gap is decoded without a click. It still returns just the
 *   frame it was given.
 * - To get PCM for a lost frame, call decode without input (`input` 0 and
 *   `length` 0) and the sequence number of the lost frame: The decoder
 *   returns a concealed frame of the length of the frame before.
 */
#define OV_CODEC_OPUS_KEY_INBAND_FEC "inband_fec"
/** JSON parameter key for expected packet loss percentage (0-100, default 10). */
#define OV_CODEC_OPUS_KEY_PACKET_LOSS_PERCENT "packet_loss_percent"

/**
 * PCM of a lost frame, whose follower is there already: restored from the
 * redundancy within the follower if the sender provided some (in-band FEC),
 * concealed otherwise. The follower is to be decoded next, as usual.
 *
 * @param codec       an opus codec which is not resampled
 * @param seq_number  the one of the lost frame
 * @param next        payload of the follower
 * @param length      bytes of next
 * @param output      gets the PCM
 * @param max_out_length bytes output has room for
 * @return bytes written (a frame of the length of the one before), or a
 * negative number in case of error
 */
int32_t ov_codec_opus_decode_lost(ov_codec *codec, uint64_t seq_number,
                                  const uint8_t *next, size_t length,
                                  uint8_t *output, size_t max_out_length);

/** Return the codec identifier string for the Opus codec. */
const char *ov_codec_opus_id(void);

/**
 * Install the Opus codec generator into @p factory (or the global factory if
 * NULL) and return any previously installed generator under that ID.
 */
ov_codec_generator ov_codec_opus_install(ov_codec_factory *factory);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_codec_opus_h */
