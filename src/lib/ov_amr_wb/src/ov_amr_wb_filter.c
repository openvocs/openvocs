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

     \file               ov_amr_wb_filter.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_internal.h"

#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define DEEMPHASIS 0.68f

#define FIR_MEMORY 30

/* Smaller than anything to be heard: silence shall become 0, calculating with
 * the tiniest numbers is slow */
#define TINY 1e-12f

/*----------------------------------------------------------------------------*/

typedef struct {
    double b0, b1, b2, a1, a2;
} coefficients;

static void biquad(ov_amr_wb_biquad *self, coefficients const *c, float *signal,
                   size_t count) {

    if (!isfinite(self->x1) || !isfinite(self->x2) || !isfinite(self->y1) ||
        !isfinite(self->y2)) {
        *self = (ov_amr_wb_biquad){0};
    }

    for (size_t i = 0; i < count; ++i) {

        const double x = isfinite(signal[i]) ? (double)signal[i] : 0.0;
        const double y = c->b0 * x + c->b1 * self->x1 + c->b2 * self->x2 +
                         c->a1 * self->y1 + c->a2 * self->y2;

        if (!isfinite(y)) {
            *self = (ov_amr_wb_biquad){0};
            signal[i] = 0.0f;
            continue;
        }

        self->x2 = self->x1;
        self->x1 = x;
        self->y2 = self->y1;
        self->y1 = (fabs(y) < TINY) ? 0 : y;

        signal[i] = (float)self->y1;
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_high_pass_50(ov_amr_wb_biquad *self, float *signal,
                            size_t count) {

    static const coefficients HIGH_PASS_50 = {8106.0 / 8192, -16212.0 / 8192,
                                              8106.0 / 8192, 32422.0 / 16384,
                                              -16042.0 / 16384};

    biquad(self, &HIGH_PASS_50, signal, count);
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_high_pass_400(ov_amr_wb_biquad *self, float *signal,
                             size_t count) {

    static const coefficients HIGH_PASS_400 = {915.0 / 1024, -1830.0 / 1024,
                                               915.0 / 1024, 29280.0 / 16384,
                                               -14160.0 / 16384};

    biquad(self, &HIGH_PASS_400, signal, count);
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_synthesis(float const *a, size_t order, float const *x, float *y,
                         size_t count, float *memory) {

    float buffer[OV_AMR_WB_ORDER_HF + OV_AMR_WB_SUBFRAME_16K];
    float *out = buffer + order;

    memcpy(buffer, memory, order * sizeof(*buffer));

    for (size_t n = 0; n < count; ++n) {

        float sum = x[n];

        for (size_t i = 1; i <= order; ++i) {
            sum -= a[i] * buffer[order + n - i];
        }

        if (!isfinite(sum) || (fabsf(sum) > 1e8f)) {
            memset(buffer + n, 0, (order + 1) * sizeof(*buffer));
            sum = 0;
        }

        out[n] = (fabsf(sum) < TINY) ? 0 : sum;
    }

    memcpy(memory, buffer + count, order * sizeof(*buffer));
    memcpy(y, out, count * sizeof(*y));
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_residual(float const *a, float const *x, float *y,
                        size_t count) {

    for (size_t n = 0; n < count; ++n) {

        float sum = x[n];

        for (ptrdiff_t i = 1; i <= OV_AMR_WB_ORDER; ++i) {
            sum += a[i] * x[(ptrdiff_t)n - i];
        }

        y[n] = sum;
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_weight(float const *a, float gamma, float *weighted,
                      size_t order) {

    float factor = 1;

    for (size_t i = 0; i <= order; ++i) {
        weighted[i] = factor * a[i];
        factor *= gamma;
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_deemphasis(float *signal, size_t count, float *memory) {

    float last = isfinite(*memory) ? *memory : 0.0f;

    for (size_t i = 0; i < count; ++i) {
        const float s = isfinite(signal[i]) ? signal[i] : 0.0f;
        last = s + DEEMPHASIS * last;
        if (!isfinite(last)) {
            last = 0.0f;
        }
        signal[i] = last;
    }

    *memory = (fabsf(last) < TINY) ? 0 : last;
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_fir_31(int16_t const *coefficients, float scale, float *signal,
                      float *memory) {

    float x[FIR_MEMORY + OV_AMR_WB_SUBFRAME_16K];

    memcpy(x, memory, FIR_MEMORY * sizeof(*x));
    memcpy(x + FIR_MEMORY, signal, OV_AMR_WB_SUBFRAME_16K * sizeof(*x));

    for (size_t n = 0; n < OV_AMR_WB_SUBFRAME_16K; ++n) {

        float sum = 0;

        for (size_t i = 0; i <= FIR_MEMORY; ++i) {
            sum += coefficients[i] * x[n + i];
        }

        signal[n] = scale * sum;
    }

    memcpy(memory, x + OV_AMR_WB_SUBFRAME_16K, FIR_MEMORY * sizeof(*x));
}

/*----------------------------------------------------------------------------*/

int16_t ov_amr_wb_random(int16_t *seed) {

    const uint32_t next = ((uint32_t)(uint16_t)*seed * 31821 + 13849) & 0xffff;

    *seed =
        (int16_t)((next < 0x8000) ? (int32_t)next : (int32_t)next - 0x10000);
    return *seed;
}

/*----------------------------------------------------------------------------*/

float ov_amr_wb_dot(float const *a, float const *b, size_t count) {

    float sum = 0;

    for (size_t i = 0; i < count; ++i) {
        sum += a[i] * b[i];
    }

    return sum;
}

/*----------------------------------------------------------------------------*/

float ov_amr_wb_energy(float const *signal, size_t count) {
    return ov_amr_wb_dot(signal, signal, count);
}
