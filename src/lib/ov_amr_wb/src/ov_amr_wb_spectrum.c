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

     \file               ov_amr_wb_spectrum.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_internal.h"

#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/* ISFs are at least that far from each other: 50 Hz */
#define ISF_GAP 128

/* 6400 Hz */
#define ISF_MAX 16384

/* All besides the last ISF are frequencies, that one is a coefficient */
#define NUM_FREQUENCIES (OV_AMR_WB_ORDER - 1)

const float OV_AMR_WB_ISF_INIT[OV_AMR_WB_ORDER] = {
    1024, 2048,  3072,  4096,  5120,  6144,  7168,  8192,
    9216, 10240, 11264, 12288, 13312, 14336, 15360, 3840};

const float OV_AMR_WB_INTERPOLATION[OV_AMR_WB_SUBFRAMES] = {0.45f, 0.8f, 0.96f,
                                                            1.0f};

/******************************************************************************
 *                                 CODEBOOKS
 ******************************************************************************/

/* Bits of the index of each book within a frame. The index which is read
 * selects the entry as it is. */
enum {
    BITS_OV_AMR_WB_ISF_1A = 8,
    BITS_OV_AMR_WB_ISF_1B = 8,
    BITS_OV_AMR_WB_ISF_2A = 6,
    BITS_OV_AMR_WB_ISF_2B = 7,
    BITS_OV_AMR_WB_ISF_2C = 7,
    BITS_OV_AMR_WB_ISF_2D = 5,
    BITS_OV_AMR_WB_ISF_2E = 5,
    BITS_OV_AMR_WB_ISF_36_2A = 7,
    BITS_OV_AMR_WB_ISF_36_2B = 7,
    BITS_OV_AMR_WB_ISF_36_2C = 6,
    BITS_OV_AMR_WB_ISF_NOISE_1 = 6,
    BITS_OV_AMR_WB_ISF_NOISE_2 = 6,
    BITS_OV_AMR_WB_ISF_NOISE_3 = 6,
    BITS_OV_AMR_WB_ISF_NOISE_4 = 5,
    BITS_OV_AMR_WB_ISF_NOISE_5 = 5,
};

/* A book has an entry for any value of its bits, and none of its entries
 * ends behind the last ISF */
#define BOOK_CHECK(table, first)                                               \
    _Static_assert(OV_AMR_WB_ENTRIES(table) == 1u << BITS_##table,             \
                   #table ": an entry for each index");                        \
    _Static_assert((first) + OV_AMR_WB_ENTRIES((table)[0]) <= OV_AMR_WB_ORDER, \
                   #table ": within the ISFs")

BOOK_CHECK(OV_AMR_WB_ISF_1A, 0);
BOOK_CHECK(OV_AMR_WB_ISF_1B, 9);
BOOK_CHECK(OV_AMR_WB_ISF_2A, 0);
BOOK_CHECK(OV_AMR_WB_ISF_2B, 3);
BOOK_CHECK(OV_AMR_WB_ISF_2C, 6);
BOOK_CHECK(OV_AMR_WB_ISF_2D, 9);
BOOK_CHECK(OV_AMR_WB_ISF_2E, 12);
BOOK_CHECK(OV_AMR_WB_ISF_36_2A, 0);
BOOK_CHECK(OV_AMR_WB_ISF_36_2B, 5);
BOOK_CHECK(OV_AMR_WB_ISF_36_2C, 9);
BOOK_CHECK(OV_AMR_WB_ISF_NOISE_1, 0);
BOOK_CHECK(OV_AMR_WB_ISF_NOISE_2, 2);
BOOK_CHECK(OV_AMR_WB_ISF_NOISE_3, 5);
BOOK_CHECK(OV_AMR_WB_ISF_NOISE_4, 8);
BOOK_CHECK(OV_AMR_WB_ISF_NOISE_5, 12);

/* Bits and dimension are the ones of the table, as checked above */
#define BOOK(table, first)                                                     \
    {&(table)[0][0], BITS_##table, OV_AMR_WB_ENTRIES((table)[0]), (first)}

static const ov_amr_wb_codebook BOOKS_46[] = {
    BOOK(OV_AMR_WB_ISF_1A, 0), BOOK(OV_AMR_WB_ISF_1B, 9),
    BOOK(OV_AMR_WB_ISF_2A, 0), BOOK(OV_AMR_WB_ISF_2B, 3),
    BOOK(OV_AMR_WB_ISF_2C, 6), BOOK(OV_AMR_WB_ISF_2D, 9),
    BOOK(OV_AMR_WB_ISF_2E, 12)};

static const ov_amr_wb_codebook BOOKS_36[] = {
    BOOK(OV_AMR_WB_ISF_1A, 0), BOOK(OV_AMR_WB_ISF_1B, 9),
    BOOK(OV_AMR_WB_ISF_36_2A, 0), BOOK(OV_AMR_WB_ISF_36_2B, 5),
    BOOK(OV_AMR_WB_ISF_36_2C, 9)};

static const ov_amr_wb_codebook BOOKS_NOISE[] = {
    BOOK(OV_AMR_WB_ISF_NOISE_1, 0), BOOK(OV_AMR_WB_ISF_NOISE_2, 2),
    BOOK(OV_AMR_WB_ISF_NOISE_3, 5), BOOK(OV_AMR_WB_ISF_NOISE_4, 8),
    BOOK(OV_AMR_WB_ISF_NOISE_5, 12)};

/* (read_isf and noise_read of the decoder, and the encoder, hold an index
 * for each book) */
_Static_assert(OV_AMR_WB_ENTRIES(BOOKS_46) <= OV_AMR_WB_MAX_BOOKS,
               "OV_AMR_WB_MAX_BOOKS is too small");
_Static_assert(OV_AMR_WB_ENTRIES(BOOKS_36) <= OV_AMR_WB_MAX_BOOKS,
               "OV_AMR_WB_MAX_BOOKS is too small");
_Static_assert(OV_AMR_WB_ENTRIES(BOOKS_NOISE) <= OV_AMR_WB_MAX_BOOKS,
               "OV_AMR_WB_MAX_BOOKS is too small");

/*----------------------------------------------------------------------------*/

ov_amr_wb_codebook const *ov_amr_wb_isf_books(uint8_t mode, size_t *num) {

    if (0 == mode) {
        *num = sizeof(BOOKS_36) / sizeof(BOOKS_36[0]);
        return BOOKS_36;
    }

    *num = sizeof(BOOKS_46) / sizeof(BOOKS_46[0]);
    return BOOKS_46;
}

/*----------------------------------------------------------------------------*/

ov_amr_wb_codebook const *ov_amr_wb_noise_books(size_t *num) {

    *num = sizeof(BOOKS_NOISE) / sizeof(BOOKS_NOISE[0]);
    return BOOKS_NOISE;
}

/*----------------------------------------------------------------------------*/

static void books_add(ov_amr_wb_codebook const *books, size_t num,
                      uint16_t const *indices, float *isf) {

    memset(isf, 0, OV_AMR_WB_ORDER * sizeof(*isf));

    for (size_t b = 0; b < num; ++b) {

        int16_t const *entry =
            books[b].values + indices[b] * books[b].dimension;

        for (size_t i = 0; i < books[b].dimension; ++i) {
            isf[books[b].first + i] += entry[i];
        }
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_isf_dequantize(uint8_t mode, uint16_t const *indices,
                              float *past, float *isf) {

    size_t num = 0;
    ov_amr_wb_codebook const *books = ov_amr_wb_isf_books(mode, &num);

    books_add(books, num, indices, isf);

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {

        const float residual = isf[i];

        isf[i] += OV_AMR_WB_ISF_MEAN[i] + past[i] / 3;
        past[i] = residual;
    }

    ov_amr_wb_isf_order(isf);
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_noise_dequantize(uint16_t const *indices, float *isf) {

    size_t num = 0;
    ov_amr_wb_codebook const *books = ov_amr_wb_noise_books(&num);

    books_add(books, num, indices, isf);

    for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
        isf[i] += OV_AMR_WB_ISF_NOISE_MEAN[i];
    }

    ov_amr_wb_isf_order(isf);
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_isf_order(float *isf) {

    float least = ISF_GAP;

    for (size_t i = 0; i < NUM_FREQUENCIES; ++i) {
        isf[i] = fmaxf(isf[i], least);
        least = isf[i] + ISF_GAP;
    }

    /* Beyond the end of the band: only for data which is no speech */
    float most = ISF_MAX - 1;

    for (size_t i = NUM_FREQUENCIES; (i > 0) && (isf[i - 1] > most); --i) {
        isf[i - 1] = most;
        most -= ISF_GAP;
    }

    if (!isfinite(isf[NUM_FREQUENCIES])) {
        isf[NUM_FREQUENCIES] = OV_AMR_WB_ISF_INIT[NUM_FREQUENCIES];
    } else {
        isf[NUM_FREQUENCIES] = fminf(fmaxf(isf[NUM_FREQUENCIES], ISF_GAP * 8),
                                     ISF_MAX * 0.5f - ISF_GAP * 8);
    }
}

/******************************************************************************
 *                                CONVERSIONS
 ******************************************************************************/

void ov_amr_wb_isf_to_isp(float const *isf, float *isp, size_t order) {

    for (size_t i = 0; i + 1 < order; ++i) {
        isp[i] = cosf((float)OV_AMR_WB_PI / ISF_MAX * isf[i]);
    }

    isp[order - 1] = cosf((float)OV_AMR_WB_PI / ISF_MAX * 2 * isf[order - 1]);
}

/*----------------------------------------------------------------------------*/

/* Product of (1 - 2 isp z^-1 + z^-2) for every second isp. It is symmetric:
 * just the first half, num + 1 coefficients. */
static void isp_polynomial(float const *isp, size_t num, double *f) {

    f[0] = 1;
    f[1] = -2.0 * isp[0];

    for (size_t i = 2; i <= num; ++i) {

        const double b = -2.0 * isp[2 * (i - 1)];

        f[i] = b * f[i - 1] + 2 * f[i - 2];

        for (size_t j = i - 1; j > 1; --j) {
            f[j] += b * f[j - 1] + f[j - 2];
        }

        f[1] += b;
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_isp_to_lpc(float const *isp, float *a, size_t order) {

    double f1[OV_AMR_WB_ORDER_HF / 2 + 1];
    double f2[OV_AMR_WB_ORDER_HF / 2 + 1];

    const size_t half = order / 2;
    const double last = isp[order - 1];

    isp_polynomial(isp, half, f1);
    isp_polynomial(isp + 1, half - 1, f2);

    /* * (1 - z^-2) */
    for (size_t i = half - 1; i > 1; --i) {
        f2[i] -= f2[i - 2];
    }

    a[0] = 1;

    for (size_t i = 1; i < half; ++i) {

        const double sum = f1[i] * (1 + last);
        const double difference = f2[i] * (1 - last);

        a[i] = (float)(0.5 * (sum + difference));
        a[order - i] = (float)(0.5 * (sum - difference));
    }

    a[half] = (float)(0.5 * f1[half] * (1 + last));
    a[order] = (float)last;
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_isp_interpolate(float const *old, float const *isp,
                               float (*a)[OV_AMR_WB_ORDER + 1]) {

    for (size_t s = 0; s < OV_AMR_WB_SUBFRAMES; ++s) {

        const float weight = OV_AMR_WB_INTERPOLATION[s];
        float between[OV_AMR_WB_ORDER];

        for (size_t i = 0; i < OV_AMR_WB_ORDER; ++i) {
            between[i] = (1 - weight) * old[i] + weight * isp[i];
        }

        ov_amr_wb_isp_to_lpc(between, a[s], OV_AMR_WB_ORDER);
    }
}

/*----------------------------------------------------------------------------*/

float ov_amr_wb_isf_stability(float const *isf, float const *old) {

    float distance = 0;

    for (size_t i = 0; i < NUM_FREQUENCIES; ++i) {
        distance += (isf[i] - old[i]) * (isf[i] - old[i]);
    }

    return fminf(1, fmaxf(0, 1.25f - distance / (160.0f * ISF_MAX)));
}
