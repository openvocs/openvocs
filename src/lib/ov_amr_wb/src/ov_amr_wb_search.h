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

     \file               ov_amr_wb_search.h
     \date               2026-12-16

     \ingroup            ov_amr_wb

     \brief              The search of the encoder: which excitation fits best?

 **/

#ifndef ov_amr_wb_search_h
#define ov_amr_wb_search_h

#include "ov_amr_wb_internal.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

/* y = x * h, a subframe */
void ov_amr_wb_convolve(float const *x, float const *h, float *y);

/*
 * The lag whose excitation is the most similar one to target after h, between
 * least and the following OV_AMR_WB_LAG_WINDOW - 1 ones.
 *
 * @param absolute  long lags have a lower resolution
 * @param fraction  gets quarters of a sample
 */
int ov_amr_wb_search_lag(float const *exc, float const *target, float const *h,
                         uint8_t mode, bool absolute, int least, int *fraction);

/*
 * The pulses which fit best.
 *
 * @param target     of the speech the listener gets
 * @param residual   the same for the excitation: tells the signs
 * @param h          from excitation to target
 * @param positions  gets the pulses as ov_amr_wb_pulses_write needs them
 * @param code       gets the pulses
 * @param filtered   gets code after h
 */
void ov_amr_wb_search_code(uint8_t mode, float const *target,
                           float const *residual, float const *h,
                           uint8_t *positions, float *code, float *filtered);

/*
 * The gains which fit best.
 *
 * @param predicted  gain of the code which is expected
 * @param clip       no high gains of the pitch
 * @return index of the gains
 */
size_t ov_amr_wb_search_gains(uint8_t mode, float const *target,
                              float const *pitch, float const *code,
                              float gain_pitch, float predicted, bool clip);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_amr_wb_search_h */
