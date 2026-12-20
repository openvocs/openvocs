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

     \file               ov_amr_wb_vad.h
     \date               2026-12-16

     \ingroup            ov_amr_wb

     \brief              Is there speech or a pause? (3GPP TS 26.194)

 **/

#ifndef ov_amr_wb_vad_h
#define ov_amr_wb_vad_h

#include "ov_amr_wb_internal.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define OV_AMR_WB_VAD_BANDS 12

typedef struct {

    /* The filter bank */
    float stage_5[5][2];
    float stage_3[6];

    /* Levels of the bands. The last 3/4 of a frame count for the next one. */
    float part[OV_AMR_WB_VAD_BANDS];
    float last[OV_AMR_WB_VAD_BANDS];
    float average[OV_AMR_WB_VAD_BANDS];
    float noise[OV_AMR_WB_VAD_BANDS];

    float last_power;

    /* One bit for each of the last 15 frames / tone detections, the newest one
     * is the uppermost */
    uint16_t active;
    uint16_t tones;

    unsigned burst;
    int hangover;
    unsigned stationary;

    float speech_level;
    float speech_peak;
    int speech_frames;
    int speech_active;

} ov_amr_wb_vad;

void ov_amr_wb_vad_init(ov_amr_wb_vad *self);

/* Tell how periodic the signal was: 0 to 1 */
void ov_amr_wb_vad_tone(ov_amr_wb_vad *self, float periodicity);

/* @param signal  frame at 12.8 kHz after the preemphasis
 * @return true if there is speech */
bool ov_amr_wb_vad_detect(ov_amr_wb_vad *self, float const *signal);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_amr_wb_vad_h */
