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

     \file               ov_mp3_frame_test.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_frame.c"

#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_frame_parse(void) {

    ov_mp3_frame frame = {0};

    /* MPEG 1, layer III, no CRC | 64 kbit/s, 48000 Hz | mono */
    uint8_t data[200] = {0xff, 0xfb, 0x54, 0xc4};

    testrun(ov_mp3_frame_parse(data, 192, &frame));
    testrun(48000 == frame.sample_rate_hertz);
    testrun(64 == frame.bitrate_kbps);
    testrun(1 == frame.channels);
    testrun(1152 == frame.samples);
    testrun(192 == frame.octets);

    testrun(!ov_mp3_frame_parse(0, 192, &frame));
    testrun(!ov_mp3_frame_parse(data, 192, 0));
    /* Failed parse on truncated buffer must not overwrite output struct */
    ov_mp3_frame sentinel = {.sample_rate_hertz = 12345, .octets = 999};
    testrun(!ov_mp3_frame_parse(data, 191, &sentinel));
    testrun(12345 == sentinel.sample_rate_hertz);
    testrun(999 == sentinel.octets);
    testrun(!ov_mp3_frame_parse(data, 3, &frame));
    testrun(!ov_mp3_frame_parse(data, 0, &frame));

    /* padding, CRC, stereo */
    data[1] = 0xfa;
    data[2] = 0x56;
    data[3] = 0x64;
    testrun(ov_mp3_frame_parse(data, 200, &frame));
    testrun(193 == frame.octets);
    testrun(2 == frame.channels);

    /* MPEG 2.5 at 8000 Hz */
    const uint8_t low[72] = {0xff, 0xe3, 0x18, 0xc4};
    testrun(ov_mp3_frame_parse(low, 72, &frame));
    testrun(8000 == frame.sample_rate_hertz);
    testrun(8 == frame.bitrate_kbps);
    testrun(576 == frame.samples);
    testrun(72 == frame.octets);

    const uint8_t invalid[][4] = {
        {0xfe, 0xfb, 0x54, 0xc4}, {0xff, 0xdb, 0x54, 0xc4}, /* sync */
        {0xff, 0xeb, 0x54, 0xc4},                           /* version */
        {0xff, 0xfd, 0x54, 0xc4}, {0xff, 0xf9, 0x54, 0xc4}, /* layer */
        {0xff, 0xfb, 0x04, 0xc4}, {0xff, 0xfb, 0xf4, 0xc4}, /* bit rate */
        {0xff, 0xfb, 0x5c, 0xc4},                           /* sample rate */
        {'I', 'D', '3', 4}};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        data[0] = invalid[i][0];
        data[1] = invalid[i][1];
        data[2] = invalid[i][2];
        data[3] = invalid[i][3];
        testrun(!ov_mp3_frame_parse(data, sizeof(data), &frame));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_frame_samples(void) {

    testrun(1152 == ov_mp3_frame_samples(48000));
    testrun(1152 == ov_mp3_frame_samples(44100));
    testrun(1152 == ov_mp3_frame_samples(32000));
    testrun(576 == ov_mp3_frame_samples(24000));
    testrun(576 == ov_mp3_frame_samples(8000));
    testrun(0 == ov_mp3_frame_samples(0));
    testrun(0 == ov_mp3_frame_samples(96000));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_mp3_frame_octets(void) {

    testrun(192 == ov_mp3_frame_octets(48000, 64));
    testrun(417 == ov_mp3_frame_octets(44100, 128));
    testrun(24 == ov_mp3_frame_octets(24000, 8));
    testrun(OV_MP3_MAX_FRAME_OCTETS - 1 == ov_mp3_frame_octets(8000, 160));
    testrun(OV_MP3_MAX_FRAME_OCTETS - 1 == ov_mp3_frame_octets(32000, 320));

    testrun(0 == ov_mp3_frame_octets(48000, 0));
    testrun(0 == ov_mp3_frame_octets(48000, 8));
    testrun(0 == ov_mp3_frame_octets(48000, 63));
    testrun(0 == ov_mp3_frame_octets(16000, 320));
    testrun(0 == ov_mp3_frame_octets(1, 64));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_mp3_frame_parse);
    testrun_test(test_ov_mp3_frame_samples);
    testrun_test(test_ov_mp3_frame_octets);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
