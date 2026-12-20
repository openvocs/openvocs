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

     \file               ov_amr_wb_internal.h
     \date               2026-12-16

     \ingroup            ov_amr_wb

     \brief              What encoder and decoder share

 **/

#ifndef ov_amr_wb_internal_h
#define ov_amr_wb_internal_h

#include "../include/ov_amr_wb_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*
 * AMR-WB is an ACELP codec: the speech is split into a filter (LPC, coded as
 * ISF: frequencies) and what goes into it, the excitation. The latter is a sum
 * of what was there one pitch period before (gain_pitch) and of some pulses
 * (the code, gain_code).
 *
 * All of that takes place at 12.8 kHz, for a frame of 20 ms with 4 subframes.
 * The band from 6.4 to 7 kHz is made of noise by the decoder.
 *
 * Units:
 * - Pulses of the code are +-1
 * - An ISF of 16384 is 6400 Hz
 */

/*----------------------------------------------------------------------------*/

#define OV_AMR_WB_PI 3.14159265358979323846

#define OV_AMR_WB_SUBFRAMES 4

/* Samples of a frame and a subframe at 12.8 kHz */
#define OV_AMR_WB_FRAME 256
#define OV_AMR_WB_SUBFRAME 64

/* Samples of a subframe at 16 kHz */
#define OV_AMR_WB_SUBFRAME_16K 80

/* Order of the LPC filter, and the one for the high band of mode 0 */
#define OV_AMR_WB_ORDER 16
#define OV_AMR_WB_ORDER_HF 20

/* Least and greatest period of the pitch */
#define OV_AMR_WB_LAG_MIN 34
#define OV_AMR_WB_LAG_MAX 231

/* Up to this one lags have a resolution of 1/2 for the modes 0 and 1 */
#define OV_AMR_WB_LAG_HALF_8 92

/* The same for the other modes, with 1/4 up to the first one */
#define OV_AMR_WB_LAG_QUARTER_9 128
#define OV_AMR_WB_LAG_HALF_9 160

/* Lags which are coded relative to another one */
#define OV_AMR_WB_LAG_WINDOW 16

/* Excitation kept for the next frame: the longest lag and what is needed to
 * interpolate there */
#define OV_AMR_WB_PAST (OV_AMR_WB_LAG_MAX + 17)

/* Frames looked at for the comfort noise */
#define OV_AMR_WB_DTX_HISTORY 8

/* Frames of speech sent on although there is a pause already */
#define OV_AMR_WB_DTX_HANGOVER 7

/* Pauses sooner than that after the last one have no hangover */
#define OV_AMR_WB_DTX_ELAPSED 30

#define OV_AMR_WB_SEED 21845

/******************************************************************************
 *                                   TABLES
 ******************************************************************************/

extern const int16_t OV_AMR_WB_ISF_MEAN[16];
extern const int16_t OV_AMR_WB_ISF_1A[256][9];
extern const int16_t OV_AMR_WB_ISF_1B[256][7];
extern const int16_t OV_AMR_WB_ISF_2A[64][3];
extern const int16_t OV_AMR_WB_ISF_2B[128][3];
extern const int16_t OV_AMR_WB_ISF_2C[128][3];
extern const int16_t OV_AMR_WB_ISF_2D[32][3];
extern const int16_t OV_AMR_WB_ISF_2E[32][4];
extern const int16_t OV_AMR_WB_ISF_36_2A[128][5];
extern const int16_t OV_AMR_WB_ISF_36_2B[128][4];
extern const int16_t OV_AMR_WB_ISF_36_2C[64][7];
extern const int16_t OV_AMR_WB_ISF_NOISE_MEAN[16];
extern const int16_t OV_AMR_WB_ISF_NOISE_1[64][2];
extern const int16_t OV_AMR_WB_ISF_NOISE_2[64][3];
extern const int16_t OV_AMR_WB_ISF_NOISE_3[64][3];
extern const int16_t OV_AMR_WB_ISF_NOISE_4[32][4];
extern const int16_t OV_AMR_WB_ISF_NOISE_5[32][4];
extern const int16_t OV_AMR_WB_GAINS_6[64][2];
extern const int16_t OV_AMR_WB_GAINS_7[128][2];
extern const int16_t OV_AMR_WB_GAINS_HF[16];
extern const int16_t OV_AMR_WB_FIR_PITCH[4][32];
extern const int16_t OV_AMR_WB_FIR_LAG[4][8];
extern const int16_t OV_AMR_WB_FIR_UP[4][24];
extern const int16_t OV_AMR_WB_FIR_DOWN[4][30];
extern const int16_t OV_AMR_WB_FIR_6K_7K[31];
extern const int16_t OV_AMR_WB_FIR_7K[31];
extern const int16_t OV_AMR_WB_IMPULSE_LOW[64];
extern const int16_t OV_AMR_WB_IMPULSE_MID[64];
extern const int16_t OV_AMR_WB_LAG_WEIGHT[199];
extern const uint16_t *const OV_AMR_WB_BIT_ORDER[OV_AMR_WB_NUM_MODES];
/* Start values: equally spaced frequencies */
extern const float OV_AMR_WB_ISF_INIT[OV_AMR_WB_ORDER];

/* Weight of the new filter for each subframe */
extern const float OV_AMR_WB_INTERPOLATION[OV_AMR_WB_SUBFRAMES];

/* Bits of an index of the gains within a frame. What is read selects the
 * entry as it is: each of these tables has an entry for any value of its
 * bits. */
#define OV_AMR_WB_GAINS_6_BITS 6
#define OV_AMR_WB_GAINS_7_BITS 7
#define OV_AMR_WB_GAINS_HF_BITS 4

#define OV_AMR_WB_ENTRIES(table) (sizeof(table) / sizeof((table)[0]))

_Static_assert(OV_AMR_WB_ENTRIES(OV_AMR_WB_GAINS_6) ==
                   1u << OV_AMR_WB_GAINS_6_BITS,
               "an entry for each index of 6 bits");
_Static_assert(OV_AMR_WB_ENTRIES(OV_AMR_WB_GAINS_7) ==
                   1u << OV_AMR_WB_GAINS_7_BITS,
               "an entry for each index of 7 bits");
_Static_assert(OV_AMR_WB_ENTRIES(OV_AMR_WB_GAINS_HF) ==
                   1u << OV_AMR_WB_GAINS_HF_BITS,
               "an entry for each index of the gain of the high band");

/******************************************************************************
 *                                    BITS
 ******************************************************************************/

#define OV_AMR_WB_MAX_BITS 477

/* The parameters of a frame in the order they are calculated, the most
 * significant bit of each one first */
typedef struct {

    size_t position;
    uint8_t values[OV_AMR_WB_MAX_BITS];

} ov_amr_wb_bits;

void ov_amr_wb_bits_write(ov_amr_wb_bits *self, uint32_t value, unsigned count);
uint32_t ov_amr_wb_bits_read(ov_amr_wb_bits *self, unsigned count);

/* Bits of the parameters, 0 if there are none */
size_t ov_amr_wb_bits_count(uint8_t type);

/* Between the parameters and the frame: the bits are ordered by importance
 * there. The frame is without its first octet. */
void ov_amr_wb_bits_pack(ov_amr_wb_bits const *self, uint8_t type,
                         uint8_t *octets);
void ov_amr_wb_bits_unpack(ov_amr_wb_bits *self, uint8_t type,
                           uint8_t const *octets);

/******************************************************************************
 *                                  SPECTRUM
 ******************************************************************************/

/* A part of the ISFs is coded by the number of the best entry. The entries of
 * several books are added. */
typedef struct {

    int16_t const *values;

    /* 2^bits entries */
    unsigned bits;

    /* ISFs of an entry, and the first one of them */
    size_t dimension;
    size_t first;

} ov_amr_wb_codebook;

#define OV_AMR_WB_MAX_BOOKS 7

/* Books for a mode: there are 2 ones for the first stage, the others refine
 * them */
ov_amr_wb_codebook const *ov_amr_wb_isf_books(uint8_t mode, size_t *num);

/* Books for the comfort noise: just one stage */
ov_amr_wb_codebook const *ov_amr_wb_noise_books(size_t *num);

/* The ISFs are predicted by a third of the last residual, past (updated) */
void ov_amr_wb_isf_dequantize(uint8_t mode, uint16_t const *indices,
                              float *past, float *isf);
void ov_amr_wb_noise_dequantize(uint16_t const *indices, float *isf);

/* Makes sure that the frequencies ascend */
void ov_amr_wb_isf_order(float *isf);

/* ISP: the same as the ISF, but their cosine. */
void ov_amr_wb_isf_to_isp(float const *isf, float *isp, size_t order);

/* a has order + 1 values, the first one is 1 */
void ov_amr_wb_isp_to_lpc(float const *isp, float *a, size_t order);

/* One filter for each subframe between the one of the last frame and isp */
void ov_amr_wb_isp_interpolate(float const *old, float const *isp,
                               float (*a)[OV_AMR_WB_ORDER + 1]);

/* 1 if the spectrum does not change, 0 if it changes a lot */
float ov_amr_wb_isf_stability(float const *isf, float const *old);

/******************************************************************************
 *                                   FILTERS
 ******************************************************************************/

/* Filters with memory of up to 2 samples */
typedef struct {
    double x1, x2, y1, y2;
} ov_amr_wb_biquad;

/* High pass at 50 Hz and at 400 Hz (12.8 kHz) */
void ov_amr_wb_high_pass_50(ov_amr_wb_biquad *self, float *signal,
                            size_t count);
void ov_amr_wb_high_pass_400(ov_amr_wb_biquad *self, float *signal,
                             size_t count);

/* y = x / A(z): memory has the last order values of y, the latest at its end */
void ov_amr_wb_synthesis(float const *a, size_t order, float const *x, float *y,
                         size_t count, float *memory);

/* y = x * A(z): x has ORDER values before its start */
void ov_amr_wb_residual(float const *a, float const *x, float *y, size_t count);

/* A(z / gamma) */
void ov_amr_wb_weight(float const *a, float gamma, float *weighted,
                      size_t order);

/* y(n) = x(n) + 0.68 y(n-1), memory is y(n-1) */
void ov_amr_wb_deemphasis(float *signal, size_t count, float *memory);

/* FIR of 31 coefficients in place, memory are the last 30 values of x */
void ov_amr_wb_fir_31(int16_t const *coefficients, float scale, float *signal,
                      float *memory);

/* Next number of the noise */
int16_t ov_amr_wb_random(int16_t *seed);

float ov_amr_wb_energy(float const *signal, size_t count);
float ov_amr_wb_dot(float const *a, float const *b, size_t count);

/******************************************************************************
 *                                 EXCITATION
 ******************************************************************************/

/* Pulses within each of the 4 tracks: a track are the positions with the same
 * rest of a division by 4. Mode 0 has 2 tracks with a pulse each. */
extern const uint8_t OV_AMR_WB_PULSES[OV_AMR_WB_NUM_MODES][4];

#define OV_AMR_WB_MAX_PULSES 24

/* positions of the pulses, the ones of a track in a row. Negative ones have
 * OV_AMR_WB_NEGATIVE set. */
#define OV_AMR_WB_NEGATIVE 0x40
void ov_amr_wb_pulses_write(ov_amr_wb_bits *bits, uint8_t mode,
                            uint8_t const *positions);
void ov_amr_wb_pulses_read(ov_amr_wb_bits *bits, uint8_t mode, float *code);

/* Spectrum and pitch of the code: tilt and lag are the ones of the pitch */
void ov_amr_wb_code_shape(float *code, float tilt, int lag);

/* exc = what was there lag + fraction / 4 samples before. 65 samples. */
void ov_amr_wb_pitch_predict(float *exc, int lag, int fraction);

/* The same with less of high frequencies: needs one sample more at both ends */
void ov_amr_wb_pitch_smooth(float const *exc, float *smooth);

/* The gain of the code is predicted by the last 4 ones (dB) */
#define OV_AMR_WB_GAIN_PAST 4
#define OV_AMR_WB_GAIN_PAST_INIT -14.0f

/* Gain which makes the energy of code 1 for each sample */
float ov_amr_wb_code_norm(float const *code);
float ov_amr_wb_gain_predict(float const *past);
void ov_amr_wb_gain_push(float *past, float decibel);

/* 1 if the excitation is voiced (there is pitch only), -1 if not */
float ov_amr_wb_voicing(float const *pitch, float gain_pitch, float const *code,
                        float gain_code);

/* exc = gain_pitch * exc + gain_code * code */
void ov_amr_wb_excitation_add(float *exc, float gain_pitch, float const *code,
                              float gain_code);

/*
 * The excitation the listener gets: less changes of the gain for stationary
 * noise (threshold is the last gain), less low frequencies of the code.
 */
void ov_amr_wb_excitation_enhance(float const *pitch, float gain_pitch,
                                  float const *code, float gain_code,
                                  float voicing, float stability,
                                  float *threshold, float *enhanced);

/******************************************************************************
 *                                   OUTPUT
 ******************************************************************************/

/* From excitation to speech */
typedef struct {

    float synthesis[OV_AMR_WB_ORDER];
    float deemphasis;
    ov_amr_wb_biquad high_pass_50;

    /* High band */
    ov_amr_wb_biquad high_pass_400;
    float noise_synthesis[OV_AMR_WB_ORDER_HF];
    float noise_band[30];
    int16_t seed;

} ov_amr_wb_output;

void ov_amr_wb_output_init(ov_amr_wb_output *self);

/*
 * @param low   gets PCM at 12.8 kHz
 * @param high  gets noise at 16 kHz as strong as the excitation
 * @return gain for this noise by the tilt of the spectrum
 */
float ov_amr_wb_output_synthesize(ov_amr_wb_output *self, float const *a,
                                  float const *exc, bool pause, float *low,
                                  float *high);

/* Gives the noise the shape of a (of some order) and cuts out its band */
void ov_amr_wb_output_high_band(ov_amr_wb_output *self, float const *a,
                                size_t order, float gamma, float *high);

/*
 * Comfort noise
 *
 * @param level  root mean square
 */
void ov_amr_wb_noise_excitation(int16_t *seed, float level, float *exc);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_amr_wb_internal_h */
