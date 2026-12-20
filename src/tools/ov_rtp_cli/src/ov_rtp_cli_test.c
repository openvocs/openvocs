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
        @file           ov_rtp_cli_test.c

        Tests of the command line of ov_rtp_cli

        ------------------------------------------------------------------------
*/

#define main ov_rtp_cli_main
#include "ov_rtp_cli.c"
#undef main

#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

#define ARGC(argv) ((int)(sizeof(argv) / sizeof(argv[0]) - 1))

static bool parse(char **argv, int argc, ov_rtp_client_parameters *cp,
                  ov_rtp_client_audio_parameters *ap) {

    *cp = default_client_parameters;
    *ap = default_audio_parameters;

    /* getopt starts over */
    optind = 0;

    return parse_command_line_args(argc, argv, cp, ap);
}

#define PARSE(...)                                                             \
    ({                                                                         \
        char *_argv[] = {"ov_rtp_cli", __VA_ARGS__, 0};                        \
        parse(_argv, ARGC(_argv), &cp, &ap);                                   \
    })

/*----------------------------------------------------------------------------*/

static int test_parse_defaults(void) {

    ov_rtp_client_parameters cp = {0};
    ov_rtp_client_audio_parameters ap = {0};

    char *argv[] = {"ov_rtp_cli", 0};

    testrun(parse(argv, 1, &cp, &ap));
    testrun(SEND == cp.mode);
    testrun(55555 == cp.remote_port);
    testrun(0 == strcmp("127.0.0.1", cp.remote_if));

    /* sending needs any interface to reach other hosts */
    testrun(0 == strcmp("0.0.0.0", cp.local_if));

    /* receiving listens on the loopback only - was 0.0.0.0 */
    testrun(PARSE("-o", "/tmp/out.pcm"));
    testrun(RECEIVE == cp.mode);
    testrun(0 == strcmp("127.0.0.1", cp.local_if));

    testrun(PARSE("-o", "/tmp/out.pcm", "-f", "0.0.0.0"));
    testrun(0 == strcmp("0.0.0.0", cp.local_if));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_long_options(void) {

    ov_rtp_client_parameters cp = {0};
    ov_rtp_client_audio_parameters ap = {0};

    /* The array of long options had no terminating entry: getopt_long read
     * past its end, for the last option and any unknown one */

    testrun(PARSE("--multicast", "239.1.2.3"));
    testrun(0 == strcmp("239.1.2.3", cp.multicast_group));

    testrun(PARSE("--rport", "1234", "--codec", "pcm16_signed"));
    testrun(1234 == cp.remote_port);
    testrun(0 == strcmp("pcm16_signed", ap.codec_name));

    testrun(!PARSE("--nosuchoption"));
    testrun(!PARSE("--rport"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_numbers(void) {

    ov_rtp_client_parameters cp = {0};
    ov_rtp_client_audio_parameters ap = {0};

    /* Invalid numbers were taken as 0 */

    testrun(!PARSE("-p", "abc"));
    testrun(!PARSE("-p", "-1"));
    testrun(!PARSE("-p", ""));
    testrun(!PARSE("-p", "0"));
    testrun(!PARSE("-p", "65535"));
    testrun(!PARSE("-p", "65536"));
    testrun(PARSE("-p", "65534"));
    testrun(65534 == cp.remote_port);

    testrun(!PARSE("-q", "65535"));
    testrun(!PARSE("-q", "x"));
    testrun(PARSE("-q", "0"));
    testrun(0 == cp.local_port);
    testrun(PARSE("-q", "5000"));
    testrun(5000 == cp.local_port);

    /* 0 was a timer of 0, small ones frames of 0 octets */
    testrun(!PARSE("-i", "0"));
    testrun(!PARSE("-i", "999"));
    testrun(!PARSE("-i", "65536"));
    testrun(PARSE("-i", "1000"));
    testrun(1000 == ap.general_config.frame_length_usecs);

    /* was cut to 8 bit, the RTP header holds 7 */
    testrun(!PARSE("-P", "128"));
    testrun(!PARSE("-P", "300"));
    testrun(PARSE("-P", "127"));
    testrun(127 == cp.payload_type);

    /* was parsed as 16 bit */
    testrun(PARSE("-r", "96000"));
    testrun(96000 == ap.general_config.sample_rate_hertz);
    testrun(!PARSE("-r", "0"));
    testrun(!PARSE("-r", "abc"));

    testrun(PARSE("-s", "4294967295"));
    testrun(UINT32_MAX == cp.ssrc_id);
    testrun(!PARSE("-s", "4294967296"));

    testrun(PARSE("-j", "5000"));
    testrun(5000 == cp.max_jitter_usec);
    testrun(!PARSE("-j", "x"));

    testrun(PARSE("-t", "1000", "-w", "100", "-u", "2"));
    testrun(1000 == ap.send.sinusoids.frequency_hertz);
    testrun(100 == ap.send.sinusoids.wobble.frequency_disp_hertz);
    testrun(2 == ap.send.sinusoids.wobble.period_secs);
    testrun(!PARSE("-t", "1k"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_parse_invalid(void) {

    ov_rtp_client_parameters cp = {0};
    ov_rtp_client_audio_parameters ap = {0};

    /* were ignored */
    testrun(!PARSE("extra"));
    testrun(!PARSE("-p", "1234", "extra"));

    /* the last one won, the others were ignored */
    testrun(!PARSE("-o", "/tmp/x", "-a", "/tmp/y"));
    testrun(!PARSE("-a", "/tmp/x", "-a", "/tmp/y"));

    testrun(PARSE("-a", "/tmp/x"));
    testrun(SEND == cp.mode);
    testrun(OV_FROM_FILE == ap.send.type);

    /* an SDES of more than 255 octets could not be encoded: a crash */
    char cname[300] = {0};
    memset(cname, 'a', 256);
    testrun(!PARSE("-S", cname));
    testrun(!PARSE("-S", ""));
    cname[255] = 0;
    testrun(PARSE("-S", cname));
    testrun(255 == strlen(cp.sdes));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_rtp_cli", test_parse_defaults, test_parse_long_options,
            test_parse_numbers, test_parse_invalid);
