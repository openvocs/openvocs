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

     \file               ov_mp3_transform_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_transform.c"

#include <ov_test/testrun.h>
#include <stdlib.h>

/*----------------------------------------------------------------------------*/

#define GRANULES 40

/* Of the filter bank, and the overlap of the blocks */
#define DELAY (481 + OV_MP3_GRANULE)

/* Noise through analysis and synthesis
 * @return distance of the error in dB */
static double reconstruct(ov_mp3_block const *blocks, size_t num) {

    static int16_t in[GRANULES * OV_MP3_GRANULE];
    static int16_t out[GRANULES * OV_MP3_GRANULE];

    ov_mp3_analysis analysis = {0};
    ov_mp3_synthesis synthesis = {0};
    uint32_t random = 1;

    for (size_t i = 0; i < GRANULES * OV_MP3_GRANULE; ++i) {
        random = random * 1103515245u + 12345u;
        in[i] = (int16_t)((int32_t)((random >> 16) & 0x7fff) - 0x4000);
    }

    for (size_t g = 0; g < GRANULES; ++g) {

        float pcm[OV_MP3_GRANULE];
        float subbands[OV_MP3_SUBBANDS][OV_MP3_SLOTS];
        float spectrum[OV_MP3_GRANULE];

        for (size_t i = 0; i < OV_MP3_GRANULE; ++i) {
            pcm[i] = (float)in[g * OV_MP3_GRANULE + i] / 32768;
        }

        ov_mp3_analysis_subbands(&analysis, pcm, subbands);
        ov_mp3_analysis_spectrum(&analysis, subbands, blocks[g % num],
                                 spectrum);
        ov_mp3_synthesis_pcm(&synthesis, spectrum, blocks[g % num], false,
                             out + g * OV_MP3_GRANULE, 1);
    }

    double signal = 0;
    double error = 0;

    for (size_t i = 0; i + DELAY < GRANULES * OV_MP3_GRANULE; ++i) {
        const double difference = in[i] - out[i + DELAY];
        signal += (double)in[i] * in[i];
        error += difference * difference;
    }

    return 10 * log10(signal / error);
}

/*----------------------------------------------------------------------------*/

static int test_reconstruction(void) {

    ov_mp3_transform_init();

    const ov_mp3_block wide[] = {OV_MP3_BLOCK_LONG};
    const ov_mp3_block narrow[] = {OV_MP3_BLOCK_SHORT};
    const ov_mp3_block all[] = {OV_MP3_BLOCK_LONG,  OV_MP3_BLOCK_START,
                                OV_MP3_BLOCK_SHORT, OV_MP3_BLOCK_SHORT,
                                OV_MP3_BLOCK_STOP,  OV_MP3_BLOCK_LONG};

    testrun(80 < reconstruct(wide, 1));
    testrun(80 < reconstruct(narrow, 1));
    testrun(80 < reconstruct(all, 6));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_to_pcm(void) {

    testrun(0 == to_pcm(0));
    testrun(16384 == to_pcm(0.5f));
    testrun(-16384 == to_pcm(-0.5f));
    testrun(32767 == to_pcm(1));
    testrun(-32768 == to_pcm(-1));
    testrun(32767 == to_pcm(1e20f));
    testrun(-32768 == to_pcm(-1e20f));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_reconstruction);
    testrun_test(test_to_pcm);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
