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

     \file               ov_mp3_model.h
     \date               2026-12-16

     \ingroup            ov_mp3

     \brief              How much noise nobody hears

 **/

#ifndef ov_mp3_model_h
#define ov_mp3_model_h

#include "ov_mp3_internal.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

/* Depends on the sample rate and on the kind of block only */
typedef struct {

    ov_mp3_bands bands;

    /* Bands of one window, and what is between neighbours within bands */
    size_t num;
    size_t step;

    /* Energy of noise within a band which is not audible in silence */
    float quiet[OV_MP3_LONG_BANDS_NUM];

    /* spread[i][j]: part of the energy of band j which masks noise of band i */
    float spread[OV_MP3_LONG_BANDS_NUM][OV_MP3_LONG_BANDS_NUM];

} ov_mp3_model;

void ov_mp3_model_init(ov_mp3_model *self, size_t rate, bool is_short);

/*
 * @param lines      spectrum in the order it is coded
 * @param energy     gets the energy of each band
 * @param threshold  gets the energy of noise which is masked, for each band
 */
void ov_mp3_model_thresholds(ov_mp3_model const *self,
                             float const lines[OV_MP3_GRANULE],
                             float energy[OV_MP3_MAX_BANDS],
                             float threshold[OV_MP3_MAX_BANDS]);

/*
 * Estimate of the bits a granule needs if noise is to be masked
 */
float ov_mp3_model_demand(ov_mp3_bands const *bands,
                          float const energy[OV_MP3_MAX_BANDS],
                          float const threshold[OV_MP3_MAX_BANDS]);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mp3_model_h */
