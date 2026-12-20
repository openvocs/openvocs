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

     \file               ov_amr_wb_frame_test.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_frame.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_frame_octets(void) {

    /* RFC 4867 3.6 */
    static const size_t OCTETS[] = {18, 24, 33, 37, 41, 47, 51, 59, 61,
                                    6,  0,  0,  0,  0,  1,  1,  0,  0};

    for (uint8_t i = 0; i < sizeof(OCTETS) / sizeof(OCTETS[0]); ++i) {
        testrun(OCTETS[i] == ov_amr_wb_frame_octets(i));
    }

    testrun(0 == ov_amr_wb_frame_octets(255));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_bits_write(void) {

    ov_amr_wb_bits bits = {0};

    ov_amr_wb_bits_write(&bits, 5, 3);
    ov_amr_wb_bits_write(&bits, 0, 0);
    ov_amr_wb_bits_write(&bits, 0x1ffff, 4);
    ov_amr_wb_bits_write(&bits, 0xdeadbeef, 32);

    testrun(39 == bits.position);

    bits.position = 0;

    testrun(5 == ov_amr_wb_bits_read(&bits, 3));
    testrun(0 == ov_amr_wb_bits_read(&bits, 0));
    testrun(15 == ov_amr_wb_bits_read(&bits, 4));
    testrun(0xdeadbeef == ov_amr_wb_bits_read(&bits, 32));
    testrun(39 == bits.position);

    /* Bounds protection at OV_AMR_WB_MAX_BITS */
    bits.position = OV_AMR_WB_MAX_BITS - 2;
    ov_amr_wb_bits_write(&bits, 0xff, 8);
    testrun(OV_AMR_WB_MAX_BITS == bits.position);

    bits.position = OV_AMR_WB_MAX_BITS - 2;
    testrun(0 == ov_amr_wb_bits_read(&bits, 8));
    testrun(OV_AMR_WB_MAX_BITS == bits.position);
    testrun(0 == ov_amr_wb_bits_read(&bits, 4));
    testrun(OV_AMR_WB_MAX_BITS == bits.position);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_amr_wb_bits_pack(void) {

    for (uint8_t type = 0; type <= OV_AMR_WB_TYPE_SID; ++type) {

        const size_t count = ov_amr_wb_bits_count(type);
        testrun(0 < count);

        /* Each bit has a place of its own, within the frame */
        uint8_t all[OV_AMR_WB_MAX_FRAME_OCTETS] = {0};

        for (size_t i = 0; i < count; ++i) {

            ov_amr_wb_bits bits = {0};
            bits.values[i] = 1;

            uint8_t octets[OV_AMR_WB_MAX_FRAME_OCTETS] = {0};
            ov_amr_wb_bits_pack(&bits, type, octets);

            ov_amr_wb_bits unpacked;
            memset(&unpacked, 0xff, sizeof(unpacked));
            ov_amr_wb_bits_unpack(&unpacked, type, octets);
            testrun(0 == memcmp(&bits, &unpacked, sizeof(bits)));

            for (size_t k = 0; k < sizeof(all); ++k) {
                testrun(0 == (all[k] & octets[k]));
                all[k] |= octets[k];
            }
        }

        for (size_t k = 0; k < 8 * sizeof(all); ++k) {
            testrun((k < count) == (0 != (all[k / 8] & (0x80 >> (k % 8)))));
        }
    }

    testrun(0 == ov_amr_wb_bits_count(OV_AMR_WB_TYPE_LOST));
    testrun(0 == ov_amr_wb_bits_count(OV_AMR_WB_TYPE_NO_DATA));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_amr_wb_frame_octets);
    testrun_test(test_ov_amr_wb_bits_write);
    testrun_test(test_ov_amr_wb_bits_pack);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
