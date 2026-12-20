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
*//**
        @file           ov_rtp_client_send_test.c

        ------------------------------------------------------------------------
*/

#include "ov_rtp_client_send.c"

#include <ov_test/ov_test.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_g711.h>
#include <ov_codec/ov_codec_opus.h>
#include <ov_codec/ov_codec_pcm16_signed.h>

/*----------------------------------------------------------------------------*/

static int test_get_jitter_usec(void) {

    ov_rtp_client client = {
        .mode = SEND,
        .audio.general_config.frame_length_usecs = 20000,
    };

    /* -j was ignored */
    testrun(0 == get_jitter_usec(&client));

    client.send.max_jitter_usec = 5000;

    bool varied = false;

    for (size_t i = 0; i < 1000; ++i) {

        int64_t jitter = get_jitter_usec(&client);
        testrun(-5000 <= jitter);
        testrun(5000 >= jitter);
        varied = varied || (0 != jitter);
    }

    testrun(varied);

    /* The next frame is never due before now */
    client.audio.general_config.frame_length_usecs = 1000;

    for (size_t i = 0; i < 1000; ++i) {

        int64_t jitter = get_jitter_usec(&client);
        testrun(-999 <= jitter);
        testrun(5000 >= jitter);
        testrun(0 < 1000 + jitter);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* 20 ms are 960 units of the timestamp at 48 kHz, 160 at 8 kHz */
static int test_rtp_samples(void) {

    const size_t bytes = 960 * sizeof(int16_t);

    const struct {
        char const *name;
        uint32_t rate;
        uint32_t samples;
    } tests[] = {{ov_codec_pcm16_signed_id(), 48000, 960},
                 {ov_codec_g711_id(), 8000, 160},
                 {ov_codec_opus_id(), 48000, 960}};

    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {

        ov_value *parameters = ov_value_object();
        testrun(ov_codec_parameters_set_sample_rate_hertz(parameters,
                                                          tests[i].rate));
        ov_codec *codec =
            ov_codec_factory_get_codec(0, tests[i].name, 1, parameters);
        testrun(codec);
        testrun(tests[i].samples == rtp_samples(codec, bytes));
        codec = ov_codec_free(codec);
        parameters = ov_value_free(parameters);
    }

    ov_codec_factory_free(0);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_client_send", test_get_jitter_usec, test_rtp_samples);
