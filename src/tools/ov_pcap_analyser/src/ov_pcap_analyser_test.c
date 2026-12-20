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
        @file           ov_pcap_analyser_test.c

        @brief          Unit tests of ov_pcap_analyser: the streams of a PCAP file

        ------------------------------------------------------------------------
*/

#define main ov_pcap_analyser_main
#include "ov_pcap_analyser.c"
#undef main

#include <ov_base/ov_registered_cache.h>
#include <ov_test/testrun.h>

#include <sys/stat.h>

#define PCAP "/src/tools/ov_pcap_analyser/test/01_ethernet_udp_rtp_opus.pcap"

static char path[PATH_MAX] = {0};

/*----------------------------------------------------------------------------*/

static ov_format *open_pcap(void) {
    return open_pcap_as_rtp_format(path);
}

static off_t size_of(const char *name) {

    struct stat st = {0};
    return (0 == stat(name, &st)) ? st.st_size : -1;
}

/* The stream with the most frames, 0 if there is none */
struct longest {

    uintptr_t ssrc;
    uintptr_t frames;
};

static bool find_longest(const void *key, void *value, void *data) {

    struct longest *self = data;

    if (self->frames < (uintptr_t)value)
        *self = (struct longest){(uintptr_t)key, (uintptr_t)value};

    return true;
}

static struct longest longest_stream(void) {

    struct longest found = {0};
    ov_dict *dict = ov_dict_create((ov_dict_config){
        .slots = 20, .key.hash = hash_uintptr_t, .key.match = match_uintptr_t});
    ov_format *rtp = open_pcap();

    while (rtp && ov_format_has_more_data(rtp)) {
        ov_buffer audio = ov_format_payload_read_chunk_nocopy(rtp, 0);
        if (audio.start && !is_srtp(rtp)) track_ssrc(dict, rtp);
    }

    ov_dict_for_each(dict, &found, find_longest);
    ov_format_close(rtp);
    ov_dict_free(dict);
    return found;
}

/*----------------------------------------------------------------------------*/

static int test_parse_ssid(void) {

    uint32_t ssid = 0;
    testrun(parse_ssid("17", &ssid));
    testrun(17 == ssid);
    testrun(parse_ssid("0xffffffff", &ssid));
    testrun(UINT32_MAX == ssid);
    testrun(!parse_ssid("4294967296", &ssid));
    testrun(!parse_ssid("-1", &ssid));
    testrun(!parse_ssid("", &ssid));
    testrun(!parse_ssid("12x", &ssid));
    testrun(!parse_ssid(0, &ssid));
    testrun(!parse_ssid("1", 0));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_streams(void) {

    struct longest stream = longest_stream();
    testrun(0 < stream.frames);

    ov_format *rtp = open_pcap();
    testrun(rtp);
    testrun(parse_rtp(rtp, true));
    testrun(0 == ov_format_close(rtp));

    rtp = open_pcap();
    testrun(parse_rtp(rtp, false));
    testrun(0 == ov_format_close(rtp));

    char name[100] = {0};
    const uint32_t ssid = (uint32_t)stream.ssrc;

    // done by the main function
    testrun(create_codec(ov_codec_opus_id(), ssid));
    testrun(create_codec(ov_codec_opus_id(), ssid + 1));

    // PCM of at least 2.5 ms for each packet
    rtp = open_pcap();
    testrun(parse_rtp_analyze_stream(rtp, ssid));
    testrun(0 == ov_format_close(rtp));
    snprintf(name, sizeof(name), "%" PRIu32 ".pcm", ssid);
    testrun((off_t)(stream.frames * 120 * sizeof(int16_t)) <= size_of(name));
    testrun(0 == unlink(name));

    configuration.stream.csv = true;
    rtp = open_pcap();
    testrun(parse_rtp_analyze_stream(rtp, ssid));
    testrun(0 == ov_format_close(rtp));
    snprintf(name, sizeof(name), "%" PRIu32 ".csv", ssid);
    testrun(0 < size_of(name));
    testrun(0 == unlink(name));
    configuration.stream.csv = false;

    // one which is not there: an error, and no empty file
    rtp = open_pcap();
    testrun(!parse_rtp_analyze_stream(rtp, ssid + 1));
    testrun(0 == ov_format_close(rtp));
    snprintf(name, sizeof(name), "%" PRIu32 ".pcm", ssid + 1);
    testrun(-1 == size_of(name));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();

    const char *root = getenv("OPENVOCS_ROOT");
    snprintf(path, sizeof(path), "%s" PCAP, root ? root : ".");

    char dir[] = "/tmp/ov_pcap_analyser_test_XXXXXX";
    testrun(mkdtemp(dir));
    testrun(0 == chdir(dir)); // where the files are written to
    testrun(ov_format_registry_register_default(0));
    testrun(initialize_codec_registry());

    testrun_test(test_parse_ssid);
    testrun_test(test_streams);

    testrun(free_codec_registry());
    ov_format_registry_clear(0);
    ov_registered_cache_free_all();
    testrun(0 == chdir("/"));
    testrun(0 == rmdir(dir));

    return testrun_counter;
}

testrun_run(all_tests);
