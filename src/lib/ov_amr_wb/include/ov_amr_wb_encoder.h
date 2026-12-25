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

     \file               ov_amr_wb_encoder.h
     \date               2026-12-16

     \ingroup            ov_amr_wb

     \brief              Encoder for AMR-WB (G.722.2)

 **/

#ifndef ov_amr_wb_encoder_h
#define ov_amr_wb_encoder_h

#include "ov_amr_wb_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Encoders share nothing which changes, different ones may be used in parallel.
 */
typedef struct ov_amr_wb_encoder_struct ov_amr_wb_encoder;

/*----------------------------------------------------------------------------*/

/** @return 0 if there is no memory */
ov_amr_wb_encoder *ov_amr_wb_encoder_create(void);

/** @return 0 */
ov_amr_wb_encoder *ov_amr_wb_encoder_free(ov_amr_wb_encoder *self);

/*----------------------------------------------------------------------------*/

/**
 * Encode one frame.
 *
 * @param self      the encoder
 * @param mode      0 to 8, may change from frame to frame
 * @param dtx       discontinuous transmission: within pauses there are frames
 * of type SID (comfort noise) and OV_AMR_WB_TYPE_NO_DATA, the latter need not
 * be sent.
 * @param pcm       the samples
 * @param frame     gets the frame
 * @param capacity  octets frame has room for, OV_AMR_WB_MAX_FRAME_OCTETS are
 * always enough
 * @return octets of the frame, 0 if mode is none or capacity is too small for
 * it: the encoder does not change then.
 */
size_t ov_amr_wb_encoder_encode(ov_amr_wb_encoder *self, uint8_t mode, bool dtx,
                                int16_t const pcm[OV_AMR_WB_FRAME_SAMPLES],
                                uint8_t *frame, size_t capacity);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_amr_wb_encoder_h */
