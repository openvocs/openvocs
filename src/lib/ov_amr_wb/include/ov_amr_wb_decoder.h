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

     \file               ov_amr_wb_decoder.h
     \date               2026-12-16

     \ingroup            ov_amr_wb

     \brief              Decoder for AMR-WB (G.722.2)

 **/

#ifndef ov_amr_wb_decoder_h
#define ov_amr_wb_decoder_h

#include "ov_amr_wb_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Decoders share nothing which changes, different ones may be used in parallel.
 */
typedef struct ov_amr_wb_decoder_struct ov_amr_wb_decoder;

/*----------------------------------------------------------------------------*/

/** @return 0 if there is no memory */
ov_amr_wb_decoder *ov_amr_wb_decoder_create(void);

/** @return 0 */
ov_amr_wb_decoder *ov_amr_wb_decoder_free(ov_amr_wb_decoder *self);

/*----------------------------------------------------------------------------*/

/**
 * Decode one frame.
 *
 * For a frame which got lost pass one of type OV_AMR_WB_TYPE_LOST, its first
 * octet is enough: it is concealed. A frame whose quality bit is 0 is treated
 * like that as well. After a frame of type SID there is comfort noise, until
 * there is speech again.
 *
 * @return false if there is no complete frame of a known type: the decoder and
 * pcm do not change then.
 */
bool ov_amr_wb_decoder_decode(ov_amr_wb_decoder *self, uint8_t const *frame,
                              size_t length,
                              int16_t pcm[OV_AMR_WB_FRAME_SAMPLES]);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_amr_wb_decoder_h */
