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

     \file               ov_mp3_tables_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_tables.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

/* Each sequence of bits is exactly one code: decoders rely on it */
static bool is_complete(ov_mp3_code const *codes, size_t num) {

    uint64_t sum = 0;

    for (size_t i = 0; i < num; ++i) {

        if ((0 == codes[i].bits) || (32 < codes[i].bits)) {
            return false;
        }

        sum += UINT64_C(1) << (32 - codes[i].bits);

        for (size_t k = 0; k < num; ++k) {
            if ((i != k) && (codes[i].bits <= codes[k].bits) &&
                (codes[i].code ==
                 codes[k].code >> (codes[k].bits - codes[i].bits))) {
                return false;
            }
        }
    }

    return (UINT64_C(1) << 32) == sum;
}

/*----------------------------------------------------------------------------*/

static int test_books(void) {

    for (size_t i = 0; i < OV_MP3_NUM_BOOKS; ++i) {

        ov_mp3_book const *book = OV_MP3_BOOKS + i;

        testrun((0 == book->codes) ||
                is_complete(book->codes, (size_t)book->size * book->size));
        testrun((15 < i) == (0 < book->linbits));
        testrun((0 == book->linbits) || (OV_MP3_ESCAPE + 1 == book->size));
        testrun(OV_MP3_MAX_VALUE >= OV_MP3_ESCAPE + (1 << book->linbits) - 1);
    }

    testrun(0 == OV_MP3_BOOKS[4].size);
    testrun(0 == OV_MP3_BOOKS[14].size);
    testrun(is_complete(OV_MP3_QUAD_BOOKS[0], OV_MP3_QUADS));
    testrun(is_complete(OV_MP3_QUAD_BOOKS[1], OV_MP3_QUADS));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_bands_get(void) {

    for (size_t rate = 0; rate < OV_MP3_NUM_RATES; ++rate) {
        for (size_t kind = 0; kind < 3; ++kind) {

            ov_mp3_bands bands = {0};
            ov_mp3_bands_get(&bands, rate, 0 < kind, 2 == kind);

            testrun(OV_MP3_MAX_BANDS >= bands.num);
            testrun(OV_MP3_GRANULE == bands.start[bands.num]);
            testrun((0 == kind) == (bands.num == bands.num_long));
            testrun((1 == kind) == (0 == bands.num_long));
            testrun((2 != kind) || (36 == bands.start[bands.num_long]));

            /* each line of the spectrum belongs to one band */
            bool used[OV_MP3_GRANULE] = {false};

            for (size_t band = 0; band < bands.num; ++band) {

                testrun(bands.start[band] < bands.start[band + 1]);

                for (size_t i = 0;
                     i < (size_t)(bands.start[band + 1] - bands.start[band]);
                     ++i) {
                    const size_t line = ov_mp3_bands_line(&bands, band, i);
                    testrun(OV_MP3_GRANULE > line);
                    testrun(!used[line]);
                    used[line] = true;
                }
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The limits of the regions the decoder reads pairs of values up to */
static int test_ov_mp3_bands_even(void) {

    testrun(ov_mp3_bands_even());

    for (size_t rate = 0; rate < OV_MP3_NUM_RATES; ++rate) {

        /* long blocks: any band may end a region. Start and stop blocks:
         * band 8 */
        ov_mp3_bands bands = {0};
        ov_mp3_bands_get(&bands, rate, false, false);

        testrun(OV_MP3_LONG_BANDS_NUM == bands.num);

        for (size_t band = 0; band <= bands.num; ++band) {
            testrun(0 == (bands.start[band] & 1));
        }

        /* mixed blocks: where the long bands end */
        ov_mp3_bands_get(&bands, rate, true, true);
        testrun(0 == (bands.start[bands.num_long] & 1));

        /* short blocks: 3 windows of the first 3 bands, which are as wide as
         * the first one */
        testrun(OV_MP3_SHORT_BANDS[rate][0] == OV_MP3_SHORT_BANDS[rate][1]);
        testrun(OV_MP3_SHORT_BANDS[rate][0] == OV_MP3_SHORT_BANDS[rate][2]);
        testrun(0 == ((9 * OV_MP3_SHORT_BANDS[rate][0]) & 1));
        testrun(OV_MP3_GRANULE > 9 * OV_MP3_SHORT_BANDS[rate][0]);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_books);
    testrun_test(test_ov_mp3_bands_get);
    testrun_test(test_ov_mp3_bands_even);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
