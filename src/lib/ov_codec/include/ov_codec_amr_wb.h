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

     \file               ov_codec_amr_wb.h
     \date               2026-12-13

     \ingroup            ov_codec

     \brief              AMR-WB (G.722.2), encoded and decoded by ov_amr_wb

 **/

#ifndef ov_codec_amr_wb_h
#define ov_codec_amr_wb_h
#include "ov_codec_factory.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *  FUNCTIONS
 ******************************************************************************/

/**
 * AMR-WB runs at 16000 Hz with one channel and frames of 20 ms. The parameter
 * `sample_rate_hz` is not looked at, the codec factory resamples (as for
 * G.711).
 *
 * The encoded data is the RTP payload of RFC 4867, without interleaving, CRCs
 * and robust sorting. Its payload type is dynamic. There are two formats, both
 * sides MUST use the same one: it is negotiated with SDP (octet-align), the
 * payload does not tell.
 *
 * Parameters (JSON) of the codec:
 *
 * - `mode`: The bit rate of the encoder, the decoder decodes all of them:
 *   0: 6.60, 1: 8.85, 2: 12.65, 3: 14.25, 4: 15.85, 5: 18.25, 6: 19.85,
 *   7: 23.05, 8: 23.85 kbit/s (default).
 * - `octet_align`: If `true`, the octet-aligned format is used, else the
 *   bandwidth-efficient one (the default of RFC 4867 as well).
 * - `dtx`: If `true`, the encoder sends next to nothing within pauses: encode
 *   returns 0 for a frame which is not to be sent.
 *
 * Encoding: PCM of any length is taken, up to 240 ms at once. What is no
 * complete frame is kept for the next call, 0 is returned if there is none
 * yet. All frames of one call are one payload. Requests of the peer for another
 * mode (CMR) are ignored.
 *
 * Lost frames: as for opus. The decoder notices gaps in the sequence numbers
 * and conceals them internally. To get PCM for a lost payload, call decode
 * without input (`input` 0 and `length` 0) and its sequence number.
 */
#define OV_CODEC_AMR_WB_KEY_MODE "mode"
/** JSON parameter key: octet-aligned payload (default false). */
#define OV_CODEC_AMR_WB_KEY_OCTET_ALIGN "octet_align"
/** JSON parameter key: discontinuous transmission (default false). */
#define OV_CODEC_AMR_WB_KEY_DTX "dtx"

/** Return the codec identifier string for the AMR-WB codec. */
const char *ov_codec_amr_wb_id(void);

/**
 * Install the AMR-WB codec generator into @p factory and return any previously
 * installed generator under that ID.
 */
ov_codec_generator ov_codec_amr_wb_install(ov_codec_factory *factory);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_codec_amr_wb_h */
