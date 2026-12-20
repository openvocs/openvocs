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

     \file               ov_mp3_model.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_model.h"

#include <math.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/* A sine of full scale is taken as that loud */
#define FULL_SCALE_DB 96.0

/* ... and has this energy within the spectrum of a granule */
#define FULL_SCALE_ENERGY 1.0

/* Noise is masked by noise better than by a tone: distance in dB */
#define NOISE_MASKING_DB 10.0f
#define TONE_MASKING_DB 18.0f

/* Masking gets less with the distance, dB for each Bark */
#define SPREAD_UPWARDS_DB 10.0
#define SPREAD_DOWNWARDS_DB 27.0

/* Flatness of a band: geometric by arithmetic mean of the energies, in dB.
 * The lines of noise have about -5 dB, the more it is below the more it is a
 * tone. */
#define FLATNESS_NOISE_DB (-6.0f)
#define FLATNESS_TONE_DB (-20.0f)

#define TINY 1e-20f

/* A loud sound masks what comes after it for a while: of the threshold of a
 * short window, for the band of the next one. The end of a signal in a short
 * block takes no bits for the silence after it then. */
#define POST_MASKING 0.1f

/*----------------------------------------------------------------------------*/

static double bark(double hertz) {
    return 13 * atan(0.00076 * hertz) +
           3.5 * atan((hertz / 7500) * (hertz / 7500));
}

/*----------------------------------------------------------------------------*/

/* Threshold in quiet (Terhardt), in dB */
static double quiet_db(double hertz) {

    const double khz = fmax(hertz, 50) / 1000;

    return fmin(3.64 * pow(khz, -0.8) -
                    6.5 * exp(-0.6 * (khz - 3.3) * (khz - 3.3)) +
                    0.001 * pow(khz, 4),
                FULL_SCALE_DB);
}

/*----------------------------------------------------------------------------*/

void ov_mp3_model_init(ov_mp3_model *self, size_t rate, bool is_short) {

    memset(self, 0, sizeof(*self));
    ov_mp3_bands_get(&self->bands, rate, is_short, false);

    self->step = is_short ? OV_MP3_WINDOWS : 1;
    self->num = self->bands.num / self->step;

    /* Lines of a window, they are from 0 to half of the sample rate */
    const double width = (double)OV_MP3_RATES[rate].hertz / 2 /
                         ((double)OV_MP3_GRANULE / (double)self->step);

    double center[OV_MP3_LONG_BANDS_NUM] = {0};

    for (size_t i = 0; i < self->num; ++i) {

        const double from =
            (double)self->bands.start[i * self->step] / (double)self->step;
        const size_t lines = (size_t)(self->bands.start[i * self->step + 1] -
                                      self->bands.start[i * self->step]);

        center[i] = bark(width * (from + (double)lines / 2));

        /* (the most sensitive frequency within the band) */
        double quiet = FULL_SCALE_DB;

        for (size_t line = 0; line < lines; ++line) {
            quiet = fmin(quiet,
                         quiet_db(width * (from + ((double)line + 0.5))));
        }

        self->quiet[i] = (float)(FULL_SCALE_ENERGY / (double)self->step *
                                 pow(10, (quiet - FULL_SCALE_DB) / 10));
    }

    for (size_t i = 0; i < self->num; ++i) {
        for (size_t j = 0; j < self->num; ++j) {

            const double distance = center[i] - center[j];
            const double db = (distance > 0) ? SPREAD_UPWARDS_DB * distance
                                             : -SPREAD_DOWNWARDS_DB * distance;

            self->spread[i][j] = (float)pow(10, -db / 10);
        }
    }
}

/*----------------------------------------------------------------------------*/

/* @return part of the energy of the band which masks noise within it */
static float masking(float const *lines, size_t num, float energy) {

    float log_sum = 0;

    for (size_t i = 0; i < num; ++i) {
        log_sum += log10f(lines[i] * lines[i] + TINY);
    }

    const float flatness_db =
        10 * (log_sum / (float)num - log10f(energy / (float)num + TINY));

    const float tone =
        fminf(1, fmaxf(0, (flatness_db - FLATNESS_NOISE_DB) /
                              (FLATNESS_TONE_DB - FLATNESS_NOISE_DB)));

    return powf(
        10,
        -(NOISE_MASKING_DB + tone * (TONE_MASKING_DB - NOISE_MASKING_DB)) / 10);
}

/*----------------------------------------------------------------------------*/

void ov_mp3_model_thresholds(ov_mp3_model const *self,
                             float const lines[OV_MP3_GRANULE],
                             float energy[OV_MP3_MAX_BANDS],
                             float threshold[OV_MP3_MAX_BANDS]) {

    for (size_t window = 0; window < self->step; ++window) {

        float masks[OV_MP3_LONG_BANDS_NUM] = {0};

        for (size_t i = 0; i < self->num; ++i) {

            const size_t band = i * self->step + window;
            const size_t start = self->bands.start[band];
            const size_t num = self->bands.start[band + 1] - start;

            energy[band] = 0;

            for (size_t k = start; k < start + num; ++k) {
                energy[band] += lines[k] * lines[k];
            }

            masks[i] = energy[band] * masking(lines + start, num, energy[band]);
        }

        for (size_t i = 0; i < self->num; ++i) {

            float sum = 0;

            for (size_t j = 0; j < self->num; ++j) {
                sum += self->spread[i][j] * masks[j];
            }

            threshold[i * self->step + window] = fmaxf(sum, self->quiet[i]);
        }
    }

    for (size_t window = 1; window < self->step; ++window) {
        for (size_t i = 0; i < self->num; ++i) {
            float *threshold_of = &threshold[i * self->step + window];
            *threshold_of =
                fmaxf(*threshold_of, POST_MASKING * *(threshold_of - 1));
        }
    }
}

/*----------------------------------------------------------------------------*/

float ov_mp3_model_demand(ov_mp3_bands const *bands,
                          float const energy[OV_MP3_MAX_BANDS],
                          float const threshold[OV_MP3_MAX_BANDS]) {

    float demand = 0;

    for (size_t band = 0; band < bands->num; ++band) {
        if (energy[band] > threshold[band]) {
            demand += (float)(bands->start[band + 1] - bands->start[band]) *
                      log2f(1 + sqrtf(energy[band] / threshold[band]));
        }
    }

    return demand;
}
