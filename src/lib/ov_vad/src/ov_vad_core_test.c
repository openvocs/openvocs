/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_core_test.c
        @author         Markus Töpfer

        @date           2025-01-10


        ------------------------------------------------------------------------
*/
#include "ov_vad_core.c"
#include <ov_test/ov_test_multicast.h>
#include <ov_test/testrun.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <poll.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

#define FRAME_SAMPLES 960
#define FRAME_USECS 20000

#define VOICE 8000.0
#define SILENCE 0.0

struct callbacks {

    size_t on;
    size_t off;
    char last_loop[255];
};

static void cb_vad(void *userdata, const char *loop, bool on) {

    struct callbacks *cb = userdata;

    if (on) {
        ++cb->on;
    } else {
        ++cb->off;
    }

    strncpy(cb->last_loop, loop, sizeof(cb->last_loop) - 1);
}

/*----------------------------------------------------------------------------*/

static ov_event_loop *g_event_loop = 0;
static ov_codec *g_encoder = 0;
static size_t g_phase = 0;
static uint16_t g_sequence_number = 0;

static ov_vad_core *core_create_with_share(struct callbacks *cb,
                                           uint32_t talkers_per_sender) {

    if (0 == g_event_loop) {
        g_event_loop = ov_event_loop_default(ov_event_loop_config_default());
    }

    if (0 == g_encoder) {
        g_encoder = ov_codec_factory_get_codec(0, ov_codec_opus_id(), 1, 0);
    }

    *cb = (struct callbacks){0};

    return ov_vad_core_create((ov_vad_core_config){
        .loop = g_event_loop,
        .callbacks.userdata = cb,
        .callbacks.vad = cb_vad,
        .limits.talkers_per_sender = talkers_per_sender,
    });
}

/*----------------------------------------------------------------------------*/

static ov_vad_core *core_create(struct callbacks *cb) {

    return core_create_with_share(cb, 0);
}

/*----------------------------------------------------------------------------*/

static void globals_free(void) {

    g_encoder = ov_codec_free(g_encoder);
    ov_codec_factory_free(0);
    g_event_loop = ov_event_loop_free(g_event_loop);
}

/*----------------------------------------------------------------------------*/

/**
 * A loop without socket - the frames are handed over by the tests
 */
static vad_loop *loop_without_socket(ov_vad_core *core, char const *name) {

    vad_loop *loop = calloc(1, sizeof(vad_loop));

    loop->magic_bytes = OV_VAD_LOOP_MAGIC_BYTES;
    loop->core = core;
    loop->socket = -1;
    loop->name = ov_string_dup(name);

    if (!ov_dict_set(core->loops, ov_string_dup(name), loop, 0)) {
        return 0;
    }

    return loop;
}

/*----------------------------------------------------------------------------*/

/**
 * RTP frame with 20 ms of a 300 Hz tone, opus
 * @return its length
 */
static size_t rtp_frame(uint8_t *out, size_t capacity, uint32_t ssrc,
                        double amplitude) {

    int16_t pcm[FRAME_SAMPLES];

    for (size_t i = 0; i < FRAME_SAMPLES; ++i, ++g_phase) {
        pcm[i] = (int16_t)(amplitude *
                           sin(2.0 * M_PI * 300.0 * (double)g_phase / 48000.0));
    }

    uint8_t payload[1500];

    int32_t payload_length = ov_codec_encode(
        g_encoder, (uint8_t *)pcm, sizeof(pcm), payload, sizeof(payload));

    if (0 >= payload_length) {
        return 0;
    }

    ov_rtp_frame_expansion expansion = {
        .version = RTP_VERSION_2,
        .payload_type = 100,
        .sequence_number = g_sequence_number++,
        .timestamp = (uint32_t)g_phase,
        .ssrc = ssrc,
        .payload.data = payload,
        .payload.length = (size_t)payload_length,
    };

    ov_rtp_frame *frame = ov_rtp_frame_encode(&expansion);

    if ((0 == frame) || (frame->bytes.length > capacity)) {
        frame = ov_rtp_frame_free(frame);
        return 0;
    }

    size_t length = frame->bytes.length;
    memcpy(out, frame->bytes.data, length);

    frame = ov_rtp_frame_free(frame);

    return length;
}

/*----------------------------------------------------------------------------*/

/**
 * `frames` frames of one talker, 20 ms apart, sent from `from`. `*now` is
 * advanced.
 */
static bool talk_from(ov_vad_core *core, vad_loop *loop,
                      struct sockaddr_storage const *from, uint32_t ssrc,
                      double amplitude, size_t frames, uint64_t *now) {

    for (size_t i = 0; i < frames; ++i) {

        uint8_t buffer[2000];
        size_t length = rtp_frame(buffer, sizeof(buffer), ssrc, amplitude);

        *now += FRAME_USECS;

        if ((0 == length) ||
            (!handle_loop_io(core, loop, buffer, length, from, *now))) {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
 * As talk_from, all of the talkers on a host of their own: 10.x.x.x, the
 * SSRC is the rest of the address.
 */
static bool talk(ov_vad_core *core, vad_loop *loop, uint32_t ssrc,
                 double amplitude, size_t frames, uint64_t *now) {

    struct sockaddr_storage from = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&from;

    in->sin_family = AF_INET;
    in->sin_addr.s_addr = htonl(0x0a000000u | (ssrc & 0x00ffffffu));

    return talk_from(core, loop, &from, ssrc, amplitude, frames, now);
}

/*----------------------------------------------------------------------------*/

static struct sockaddr_storage host_v4(uint32_t address) {

    struct sockaddr_storage from = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&from;

    in->sin_family = AF_INET;
    in->sin_addr.s_addr = htonl(address);
    in->sin_port = htons(12345);

    return from;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vad_core_create(void) {

    struct callbacks cb = {0};

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(0 != loop);

    testrun(0 == ov_vad_core_create((ov_vad_core_config){0}));

    // No callback
    testrun(0 == ov_vad_core_create((ov_vad_core_config){.loop = loop}));

    // No loop
    testrun(0 ==
            ov_vad_core_create((ov_vad_core_config){.callbacks.vad = cb_vad}));

    ov_vad_core *core = ov_vad_core_create((ov_vad_core_config){
        .loop = loop, .callbacks.vad = cb_vad, .callbacks.userdata = &cb});

    testrun(0 != core);
    testrun(ov_vad_core_cast(core));

    // Defaults
    testrun(DEFAULT_FRAMES_ACTIVATE == core->config.limits.frames_activate);
    testrun(DEFAULT_FRAMES_DEACTIVATE == core->config.limits.frames_deactivate);
    testrun(OV_DEFAULT_ZERO_CROSSINGS_RATE_THRESHOLD_HZ ==
            core->config.vad.zero_crossings_rate_threshold_hertz);
    testrun(OV_DEFAULT_POWERLEVEL_DENSITY_THRESHOLD_DB ==
            core->config.vad.powerlevel_density_threshold_db);

    testrun(OV_TIMER_INVALID != core->gc_timer);
    testrun(OV_TIMER_INVALID != core->idle_check);
    testrun(0 == ov_vad_core_count_loops(core));

    testrun(0 == ov_vad_core_free(core));

    // Our timers are gone: Nothing must happen to the freed core
    testrun(loop->run(loop, 2 * IDLE_CHECK_INTERVAL_USECS));

    loop = ov_event_loop_free(loop);
    testrun(0 == loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_free(void) {

    struct callbacks cb = {0};

    testrun(0 == ov_vad_core_free(0));

    // Not a core
    uint16_t no_core = 0;
    testrun((void *)&no_core == (void *)ov_vad_core_free((void *)&no_core));

    // With loops and talkers
    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);
    testrun(0 != loop_without_socket(core, "loop2"));

    uint64_t now = 1000000;

    testrun(talk(core, loop, 1, VOICE, 5, &now));
    testrun(talk(core, loop, 2, VOICE, 5, &now));
    testrun(2 == loop->num_talkers);

    testrun(0 == ov_vad_core_free(core));

    // Freeing does not report anything
    testrun(1 == cb.on);
    testrun(0 == cb.off);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_cast(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    testrun(0 == ov_vad_core_cast(0));
    testrun(core == ov_vad_core_cast(core));

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    testrun(0 == ov_vad_core_cast(loop));
    testrun(0 == loop_cast(core));
    testrun(loop == loop_cast(loop));
    testrun(0 == loop_cast(0));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_config_from_value(void) {

    ov_vad_core_config config = ov_vad_core_config_from_value(0);

    testrun(0 == config.limits.frames_activate);
    testrun(0 == config.limits.frames_deactivate);
    testrun(0 == config.limits.talkers_per_sender);
    testrun(0 == config.vad.zero_crossings_rate_threshold_hertz);
    testrun(0 == config.vad.powerlevel_density_threshold_db);

    char const *str = "{\"limits\":{\"activate\":5,\"deactivate\":40,"
                      "\"talkers_per_sender\":8},"
                      "\"vad\":{\"zero_crossings_rate_hertz\":7000,"
                      "\"powerlevel_density_dbfs\":-35}}";

    ov_value *json = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(0 != json);

    config = ov_vad_core_config_from_value(json);
    json = ov_value_free(json);

    testrun(5 == config.limits.frames_activate);
    testrun(40 == config.limits.frames_deactivate);
    testrun(8 == config.limits.talkers_per_sender);
    testrun(7000 == config.vad.zero_crossings_rate_threshold_hertz);
    testrun(-35 == config.vad.powerlevel_density_threshold_db);

    // Nonsense becomes 0 - the default
    str = "{\"limits\":{\"activate\":-5,\"deactivate\":\"many\","
          "\"talkers_per_sender\":-1}}";

    json = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(0 != json);

    config = ov_vad_core_config_from_value(json);
    json = ov_value_free(json);

    testrun(0 == config.limits.frames_activate);
    testrun(0 == config.limits.frames_deactivate);
    testrun(0 == config.limits.talkers_per_sender);
    testrun(0 == config.vad.zero_crossings_rate_threshold_hertz);

    // Too large is limited
    str = "{\"limits\":{\"activate\":1e30,\"deactivate\":0.5}}";

    json = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
    testrun(0 != json);

    config = ov_vad_core_config_from_value(json);
    json = ov_value_free(json);

    testrun(UINT32_MAX == config.limits.frames_activate);
    testrun(0 == config.limits.frames_deactivate);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_set_vad(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    testrun(!ov_vad_core_set_vad(0, (ov_vad_config){0}));

    testrun(ov_vad_core_set_vad(
        core, (ov_vad_config){.zero_crossings_rate_threshold_hertz = 4000,
                              .powerlevel_density_threshold_db = -20}));

    testrun(4000 == core->config.vad.zero_crossings_rate_threshold_hertz);
    testrun(-20 == core->config.vad.powerlevel_density_threshold_db);

    // No number: Refused, nothing changes
    testrun(!ov_vad_core_set_vad(
        core, (ov_vad_config){.zero_crossings_rate_threshold_hertz = NAN,
                              .powerlevel_density_threshold_db = -20}));

    testrun(4000 == core->config.vad.zero_crossings_rate_threshold_hertz);

    // Infinite: Refused as well - it would switch the VAD off silently
    testrun(!ov_vad_core_set_vad(
        core, (ov_vad_config){.zero_crossings_rate_threshold_hertz = INFINITY,
                              .powerlevel_density_threshold_db = -20}));

    testrun(!ov_vad_core_set_vad(
        core, (ov_vad_config){.zero_crossings_rate_threshold_hertz = 4000,
                              .powerlevel_density_threshold_db = -INFINITY}));

    testrun(4000 == core->config.vad.zero_crossings_rate_threshold_hertz);
    testrun(-20 == core->config.vad.powerlevel_density_threshold_db);

    // 0: Defaults
    testrun(ov_vad_core_set_vad(core, (ov_vad_config){0}));

    testrun(OV_DEFAULT_ZERO_CROSSINGS_RATE_THRESHOLD_HZ ==
            core->config.vad.zero_crossings_rate_threshold_hertz);
    testrun(OV_DEFAULT_POWERLEVEL_DENSITY_THRESHOLD_DB ==
            core->config.vad.powerlevel_density_threshold_db);

    // The threshold decides: Our voice has about -15 dBFS
    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    testrun(ov_vad_core_set_vad(
        core, (ov_vad_config){.powerlevel_density_threshold_db = -5}));

    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(0 == cb.on);

    testrun(ov_vad_core_set_vad(
        core, (ov_vad_config){.powerlevel_density_threshold_db = -30}));

    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_talker_update(void) {

    /* The counting itself - exact, without a codec in between */

    ov_vad_core_config config = {
        .limits.frames_activate = 3,
        .limits.frames_deactivate = 5,
    };

    talker t = {0};

    talker_update(&t, false, &config, "loop");
    testrun(!t.active);

    talker_update(&t, true, &config, "loop");
    talker_update(&t, true, &config, "loop");
    testrun(!t.active);

    // The frames which activate must be consecutive
    talker_update(&t, false, &config, "loop");
    talker_update(&t, true, &config, "loop");
    talker_update(&t, true, &config, "loop");
    testrun(!t.active);

    talker_update(&t, true, &config, "loop");
    testrun(t.active);

    // So must be the ones which deactivate
    for (size_t i = 0; i < 4; ++i) {
        talker_update(&t, false, &config, "loop");
    }

    testrun(t.active);

    talker_update(&t, true, &config, "loop");

    for (size_t i = 0; i < 4; ++i) {
        talker_update(&t, false, &config, "loop");
    }

    testrun(t.active);

    talker_update(&t, false, &config, "loop");
    testrun(!t.active);
    testrun(0 == t.on);
    testrun(0 == t.off);

    // And all over again
    talker_update(&t, true, &config, "loop");
    talker_update(&t, true, &config, "loop");
    testrun(!t.active);

    talker_update(&t, true, &config, "loop");
    testrun(t.active);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A codec smears: The frame after the last one with voice still carries
 * some. Hence the tests which go through the codec leave a margin. */
#define MARGIN 5

int test_voice_switches_loop(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    // Silence does nothing
    testrun(talk(core, loop, 1, SILENCE, 10, &now));
    testrun(0 == cb.on);
    testrun(0 == cb.off);

    // Not enough frames with voice
    testrun(talk(core, loop, 1, VOICE, 1, &now));
    testrun(talk(core, loop, 1, SILENCE, MARGIN, &now));
    testrun(talk(core, loop, 1, VOICE, 1, &now));
    testrun(talk(core, loop, 1, SILENCE, MARGIN, &now));
    testrun(0 == cb.on);

    testrun(talk(core, loop, 1, VOICE, DEFAULT_FRAMES_ACTIVATE + MARGIN, &now));
    testrun(1 == cb.on);
    testrun(0 == cb.off);
    testrun(0 == strcmp("loop1", cb.last_loop));
    testrun(loop->on);

    // Going on talking changes nothing
    testrun(talk(core, loop, 1, VOICE, 100, &now));
    testrun(1 == cb.on);
    testrun(0 == cb.off);

    // A short break neither
    testrun(
        talk(core, loop, 1, SILENCE, DEFAULT_FRAMES_DEACTIVATE - MARGIN, &now));
    testrun(talk(core, loop, 1, VOICE, MARGIN, &now));
    testrun(
        talk(core, loop, 1, SILENCE, DEFAULT_FRAMES_DEACTIVATE - MARGIN, &now));
    testrun(0 == cb.off);

    testrun(talk(core, loop, 1, SILENCE, 2 * MARGIN, &now));
    testrun(1 == cb.on);
    testrun(1 == cb.off);
    testrun(!loop->on);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ssrc_zero(void) {

    /* 0 is an SSRC like any other */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    testrun(talk(core, loop, 0, VOICE, 20, &now));
    testrun(1 == cb.on);
    testrun(0 == cb.off);

    testrun(
        talk(core, loop, 0, SILENCE, DEFAULT_FRAMES_DEACTIVATE + MARGIN, &now));
    testrun(1 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_several_talkers(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop1 = loop_without_socket(core, "loop1");
    vad_loop *loop2 = loop_without_socket(core, "loop2");
    testrun(0 != loop1);
    testrun(0 != loop2);

    uint64_t now = 1000000;

    // Two talkers in one loop: The loop is reported once
    for (size_t i = 0; i < 10; ++i) {

        uint64_t same_time = now;
        testrun(talk(core, loop1, 1, VOICE, 1, &same_time));
        testrun(talk(core, loop1, 2, VOICE, 1, &now));
    }

    testrun(1 == cb.on);
    testrun(2 == loop1->num_talkers);

    // One of them stops: The loop stays on
    for (size_t i = 0; i < DEFAULT_FRAMES_DEACTIVATE + MARGIN; ++i) {

        uint64_t same_time = now;
        testrun(talk(core, loop1, 1, SILENCE, 1, &same_time));
        testrun(talk(core, loop1, 2, VOICE, 1, &now));
    }

    testrun(0 == cb.off);

    // The same SSRC in another loop is another talker with another decoder
    testrun(talk(core, loop2, 2, VOICE, 1, &now));
    testrun(1 == loop2->num_talkers);
    testrun(talker_find(loop1, 2) != talker_find(loop2, 2));
    testrun(talker_find(loop1, 2)->codec != talker_find(loop2, 2)->codec);
    testrun(!loop2->on);
    testrun(1 == cb.on);

    // The other one stops as well
    testrun(talk(core, loop1, 2, SILENCE, DEFAULT_FRAMES_DEACTIVATE + MARGIN,
                 &now));
    testrun(1 == cb.off);
    testrun(0 == strcmp("loop1", cb.last_loop));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_frames_stop_coming(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    // What the timer does
    now += TALKER_SILENT_USECS;
    testrun(check_idle(loop->name, loop, &now));
    testrun(0 == cb.off);

    now += 1;
    testrun(check_idle(loop->name, loop, &now));
    testrun(1 == cb.off);
    testrun(!loop->on);

    // Not reported twice
    now += IDLE_CHECK_INTERVAL_USECS;
    testrun(check_idle(loop->name, loop, &now));
    testrun(1 == cb.off);

    // The talker starts from scratch
    testrun(talk(core, loop, 1, VOICE, 1, &now));
    testrun(1 == cb.on);

    testrun(talk(core, loop, 1, VOICE, DEFAULT_FRAMES_ACTIVATE + MARGIN, &now));
    testrun(2 == cb.on);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_garbage_collection(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    // Someone who said something long ago, someone who is talking
    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    for (size_t i = 0; i < 10; ++i) {

        testrun(talk(core, loop, 2, VOICE,
                     (TALKER_OUTDATED_USECS / 10) / FRAME_USECS, &now));

        // Collecting garbage does not interrupt whoever talks
        testrun(gc_loop(loop->name, loop, &now));
        testrun(1 == cb.on);
        testrun(0 == cb.off);
    }

    testrun(2 == loop->num_talkers);

    testrun(talk(core, loop, 2, VOICE, 1, &now));
    testrun(gc_loop(loop->name, loop, &now));

    testrun(1 == loop->num_talkers);
    testrun(0 == talker_find(loop, 1));
    testrun(0 != talker_find(loop, 2));
    testrun(1 == cb.on);
    testrun(0 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_talker_limit(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    // Someone who keeps on talking is not the one who is replaced
    testrun(talk(core, loop, 4711, VOICE, 5, &now));
    testrun(1 == cb.on);

    for (uint32_t ssrc = 0; ssrc < 3 * MAX_TALKERS_PER_LOOP; ++ssrc) {

        testrun(talk(core, loop, 4711, VOICE, 1, &now));
        testrun(talk(core, loop, ssrc, SILENCE, 1, &now));
        testrun(loop->num_talkers <= MAX_TALKERS_PER_LOOP);
    }

    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);
    testrun(0 != talker_find(loop, 4711));
    testrun(0 == talker_find(loop, 0));
    testrun(0 != talker_find(loop, 3 * MAX_TALKERS_PER_LOOP - 1));

    testrun(1 == cb.on);
    testrun(0 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    // A burst of new SSRCs does not replace a talker which is on
    core = core_create(&cb);
    testrun(0 != core);

    loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    now = 1000000;
    testrun(talk(core, loop, 4711, VOICE, 5, &now));
    testrun(1 == cb.on);

    for (uint32_t ssrc = 0; ssrc < 2 * MAX_TALKERS_PER_LOOP; ++ssrc) {

        // All of them at once
        uint64_t burst = now;
        testrun(talk(core, loop, ssrc, SILENCE, 1, &burst));
    }

    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);
    testrun(0 != talker_find(loop, 4711));
    testrun(talker_find(loop, 4711)->active);
    testrun(loop->on);
    testrun(0 == cb.off);

    // All talkers on: A new SSRC is not listened to
    for (talker *t = loop->talkers; 0 != t; t = t->next) {
        t->active = true;
        t->last_frame_usecs = now;
    }

    uint64_t later = now;
    testrun(talk(core, loop, 99999, VOICE, 1, &later));
    testrun(0 == talker_find(loop, 99999));
    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);
    testrun(0 != talker_find(loop, 4711));

    for (talker *t = loop->talkers; 0 != t; t = t->next) {
        testrun(t->active);
    }

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_new_talker_rate(void) {

    /* Each new SSRC costs a decoder. A sender with a new SSRC in each of
     * its frames got one for each frame - now there are no more new
     * talkers of a loop within NEW_TALKERS_WINDOW_USECS than talkers. */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    const uint64_t start = 1000000;

    for (uint32_t ssrc = 0; ssrc < 3 * MAX_TALKERS_PER_LOOP; ++ssrc) {

        // All of them within the same window
        uint64_t now = start + ssrc;
        testrun(talk(core, loop, ssrc, SILENCE, 1, &now));
    }

    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);

    // The first ones were taken, nobody was replaced
    for (uint32_t ssrc = 0; ssrc < MAX_TALKERS_PER_LOOP; ++ssrc) {
        testrun(0 != talker_find(loop, ssrc));
    }

    testrun(0 == talker_find(loop, MAX_TALKERS_PER_LOOP));
    testrun(0 == talker_find(loop, 3 * MAX_TALKERS_PER_LOOP - 1));

    // Talkers which are known are heard as before
    uint64_t now = start + 1000;
    testrun(talk(core, loop, 3, VOICE, 5, &now));
    testrun(1 == cb.on);

    // Still the same window
    now = start + FRAME_USECS + NEW_TALKERS_WINDOW_USECS - 2 * FRAME_USECS;
    testrun(talk(core, loop, 5000, SILENCE, 1, &now));
    testrun(0 == talker_find(loop, 5000));

    // The next window: new talkers again
    now = start + FRAME_USECS + NEW_TALKERS_WINDOW_USECS;
    testrun(talk(core, loop, 5001, SILENCE, 1, &now));
    testrun(0 != talker_find(loop, 5001));
    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);

    // The decision itself, a clock which was set back included
    vad_loop probe = {0};
    const uint64_t t0 = 5 * NEW_TALKERS_WINDOW_USECS;

    for (uint32_t i = 0; i < MAX_TALKERS_PER_LOOP; ++i) {
        struct sockaddr_storage host = host_v4(0x0a000001 + i);
        testrun(new_talker_allowed(&probe, &host, t0, true));
    }

    struct sockaddr_storage other = host_v4(0x0b000001);

    testrun(!new_talker_allowed(&probe, &other, t0, true));
    testrun(!new_talker_allowed(&probe, &other,
                                t0 + NEW_TALKERS_WINDOW_USECS - 1, true));
    testrun(new_talker_allowed(&probe, &other, t0 + NEW_TALKERS_WINDOW_USECS, true));
    testrun(new_talker_allowed(&probe, &other, 50, true));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_failed_talker_costs_no_budget(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    struct sockaddr_storage sender = host_v4(0x0a000003);
    uint64_t now = 1000000;

    // no codec: no talker, and nothing of the budget is used
    g_test_codec_fails = true;
    for (uint32_t i = 0; i < 2 * MAX_NEW_TALKERS_PER_SENDER; ++i)
        testrun(0 == talker_get(loop, 100 + i, &sender, now));
    g_test_codec_fails = false;

    testrun(0 == loop->new_talkers);
    testrun(0 == loop->num_talkers);

    // the sender gets its new talkers all the same
    for (uint32_t i = 0; i < MAX_NEW_TALKERS_PER_SENDER; ++i)
        testrun(0 != talker_get(loop, 1000 + i, &sender, now));

    testrun(MAX_NEW_TALKERS_PER_SENDER == loop->new_talkers);
    testrun(0 == talker_get(loop, 5000, &sender, now));

    core = ov_vad_core_free(core);
    testrun(0 == core);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_new_talker_flood_of_one_sender(void) {

    /* One sender with a new SSRC in each of its frames took all the new
     * talkers of each window: whoever started to talk while that went on
     * was not listened to. */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    struct sockaddr_storage flooder = host_v4(0x0a000001);
    struct sockaddr_storage real = host_v4(0x0a000002);

    // Another port is not another sender
    struct sockaddr_storage flooder_other_port = flooder;
    ((struct sockaddr_in *)&flooder_other_port)->sin_port = htons(999);

    const uint32_t real_ssrc = 0xabcdef01;

    uint64_t now = 1000000;
    uint32_t flood_ssrc = 1;

    /* More than a window of flood before the real talker starts, 20 frames
     * of the flooder for each of its frames then */

    for (size_t tick = 0; tick < 60; ++tick) {

        for (size_t i = 0; i < 20; ++i) {
            uint64_t at = now + 10 * i;
            testrun(talk_from(core, loop,
                              (0 == i % 2) ? &flooder : &flooder_other_port,
                              flood_ssrc++, SILENCE, 1, &at));
        }

        testrun(loop->new_talkers <= MAX_NEW_TALKERS_PER_SENDER);
        testrun(0 == cb.on);

        now += FRAME_USECS;
    }

    testrun(0 == talker_find(loop, real_ssrc));

    size_t frames_until_on = 0;

    for (size_t tick = 0; (tick < 150) && (0 == cb.on); ++tick) {

        for (size_t i = 0; i < 20; ++i) {
            uint64_t at = now + 10 * i;
            testrun(talk_from(core, loop, &flooder, flood_ssrc++, SILENCE, 1,
                              &at));
        }

        // talk_from advances by one frame
        uint64_t at = now + 1000 - FRAME_USECS;
        testrun(talk_from(core, loop, &real, real_ssrc, VOICE, 1, &at));
        ++frames_until_on;

        // Heard with its very first frame
        testrun(0 != talker_find(loop, real_ssrc));
        testrun(loop->num_talkers <= MAX_TALKERS_PER_LOOP);

        now += FRAME_USECS;
    }

    testrun(1 == cb.on);
    testrun(DEFAULT_FRAMES_ACTIVATE == frames_until_on);
    testrun(talker_find(loop, real_ssrc)->active);

    /* The decision itself */

    vad_loop probe = {0};
    const uint64_t t0 = 5 * NEW_TALKERS_WINDOW_USECS;

    for (size_t i = 0; i < MAX_NEW_TALKERS_PER_SENDER; ++i) {
        testrun(new_talker_allowed(&probe, &flooder, t0, true));
    }

    testrun(!new_talker_allowed(&probe, &flooder, t0, true));
    testrun(!new_talker_allowed(&probe, &flooder_other_port, t0, true));
    testrun(1 == probe.num_senders);
    testrun(MAX_NEW_TALKERS_PER_SENDER == probe.new_talkers);

    // Senders we do not know the address of are one sender
    struct sockaddr_storage no_ip = {0};

    for (size_t i = 0; i < MAX_NEW_TALKERS_PER_SENDER / 2; ++i) {
        testrun(new_talker_allowed(&probe, 0, t0, true));
        testrun(new_talker_allowed(&probe, &no_ip, t0, true));
    }

    testrun(!new_talker_allowed(&probe, 0, t0, true));
    testrun(!new_talker_allowed(&probe, &no_ip, t0, true));
    testrun(2 == probe.num_senders);

    // One sender takes a quarter of a window at most: two flooders leave
    // half of it to the others
    testrun(MAX_NEW_TALKERS_PER_SENDER == MAX_TALKERS_PER_LOOP / 4);
    testrun(MAX_TALKERS_PER_LOOP / 2 == probe.new_talkers);

    // others take the rest, each its share
    uint32_t other = 0x0b000000;
    while (probe.new_talkers < MAX_TALKERS_PER_LOOP) {
        struct sockaddr_storage sender = host_v4(other++);
        for (size_t i = 0; i < MAX_NEW_TALKERS_PER_SENDER; ++i) {
            testrun(new_talker_allowed(&probe, &sender, t0, true));
        }
        testrun(!new_talker_allowed(&probe, &sender, t0, true));
    }

    const size_t senders = MAX_TALKERS_PER_LOOP / MAX_NEW_TALKERS_PER_SENDER;
    testrun(senders == probe.num_senders);

    // The loop is full for this window, for whomever
    testrun(MAX_TALKERS_PER_LOOP == probe.new_talkers);
    testrun(!new_talker_allowed(&probe, &real, t0, true));
    testrun(senders == probe.num_senders);

    // IPv6, and the next window
    struct sockaddr_storage v6 = {0};
    struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)&v6;
    in6->sin6_family = AF_INET6;
    in6->sin6_addr.s6_addr[15] = 1;

    struct sockaddr_storage v6_other = v6;
    ((struct sockaddr_in6 *)&v6_other)->sin6_addr.s6_addr[0] = 0xfd;

    const uint64_t t1 = t0 + NEW_TALKERS_WINDOW_USECS;

    for (size_t i = 0; i < MAX_NEW_TALKERS_PER_SENDER; ++i) {
        testrun(new_talker_allowed(&probe, &v6, t1, true));
    }

    testrun(!new_talker_allowed(&probe, &v6, t1, true));
    testrun(new_talker_allowed(&probe, &v6_other, t1, true));
    testrun(new_talker_allowed(&probe, &flooder, t1, true));
    testrun(3 == probe.num_senders);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_talker_of_other_sender(void) {

    /* A talker is the one of the address its first frame came from: the
     * frames of its SSRC from another address are not listened to */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    struct sockaddr_storage first = host_v4(0x0a000001);
    struct sockaddr_storage other = host_v4(0x0a000002);

    struct sockaddr_storage first_other_port = first;
    ((struct sockaddr_in *)&first_other_port)->sin_port = htons(999);

    sender_id first_id = {0};
    testrun(sender_id_from_sockaddr(&first_id, &first));

    const uint32_t ssrc = 0x1234;
    uint64_t now = 1000000;

    testrun(talk_from(core, loop, &first, ssrc, SILENCE, 1, &now));
    talker *t = talker_find(loop, ssrc);
    testrun(0 != t);
    uint64_t last = t->last_frame_usecs;

    // voice of somebody else with the SSRC: not heard, the talker is kept
    testrun(talk_from(core, loop, &other, ssrc, VOICE,
                      2 * DEFAULT_FRAMES_ACTIVATE, &now));
    testrun(0 == cb.on);
    testrun(t == talker_find(loop, ssrc));
    testrun(!t->active);
    testrun(last == t->last_frame_usecs);
    testrun(sender_id_equal(&first_id, &t->sender));
    testrun(1 == loop->num_talkers);

    // the sender itself, from any port
    testrun(talk_from(core, loop, &first_other_port, ssrc, VOICE,
                      DEFAULT_FRAMES_ACTIVATE, &now));
    testrun(1 == cb.on);
    testrun(t->active);

    /* Silent for a moment, the other address gets it: he talked in a loop
     * which is merged with this one (heard from the merge service), and
     * talks here himself now */
    now += TALKER_SILENT_USECS + 1;
    testrun(talk_from(core, loop, &other, ssrc, VOICE,
                      DEFAULT_FRAMES_ACTIVATE, &now));
    t = talker_find(loop, ssrc);
    testrun(0 != t);
    testrun(t->active);
    testrun(!sender_id_equal(&first_id, &t->sender));
    testrun(1 == loop->num_talkers);

    // which is the only one from now on
    last = t->last_frame_usecs;
    testrun(talk_from(core, loop, &first, ssrc, VOICE, 1, &now));
    testrun(last == talker_find(loop, ssrc)->last_frame_usecs);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void all_talkers_on(vad_loop *loop, uint64_t now) {

    for (talker *t = loop->talkers; 0 != t; t = t->next) {
        t->active = true;
        t->last_frame_usecs = now;
    }
}

/*----------------------------------------------------------------------------*/

/* A share configured: one sender holds at most half of the talkers */
#define SHARE (MAX_TALKERS_PER_LOOP / 2)

int test_talkers_per_sender(void) {

    /* A share configured: one sender with a new SSRC in each frame, all
     * with voice, takes no more than its share of the talkers */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create_with_share(&cb, SHARE);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    struct sockaddr_storage flooder = host_v4(0x0b000001);
    struct sockaddr_storage real = host_v4(0x0b000002);

    uint64_t now = 1000000;
    uint32_t flood_ssrc = 1;

    for (size_t window = 0; window < 4; ++window) {

        for (size_t i = 0; i < MAX_TALKERS_PER_LOOP; ++i) {
            testrun(talk_from(core, loop, &flooder, flood_ssrc++, VOICE, 1,
                              &now));
        }

        all_talkers_on(loop, now);
        now += NEW_TALKERS_WINDOW_USECS;
    }

    testrun(SHARE == loop->num_talkers);

    sender_id flood_id = {0};
    testrun(sender_id_from_sockaddr(&flood_id, &flooder));
    testrun(SHARE == talkers_of(loop, &flood_id));

    // At its share, it replaces its own silent talkers only
    loop->talkers->active = false;
    testrun(talk_from(core, loop, &flooder, flood_ssrc++, VOICE, 1, &now));
    testrun(0 != talker_find(loop, flood_ssrc - 1));
    testrun(SHARE == loop->num_talkers);

    all_talkers_on(loop, now);
    testrun(talk_from(core, loop, &flooder, flood_ssrc++, VOICE, 1, &now));
    testrun(0 == talker_find(loop, flood_ssrc - 1));
    testrun(SHARE == loop->num_talkers);

    // Others fill the loop, all of them on
    for (uint32_t i = 0; i < MAX_TALKERS_PER_LOOP - SHARE; ++i) {
        testrun(talk(core, loop, 0x1000 + i, VOICE, 1, &now));
    }

    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);
    now += NEW_TALKERS_WINDOW_USECS;
    all_talkers_on(loop, now);

    // The flood gets no more of them
    testrun(talk_from(core, loop, &flooder, flood_ssrc++, VOICE, 1, &now));
    testrun(0 == talker_find(loop, flood_ssrc - 1));

    // Somebody new is heard: the sender holding most gives one up
    const uint32_t real_ssrc = 0xabcdef01;
    testrun(talk_from(core, loop, &real, real_ssrc, VOICE, 1, &now));
    testrun(0 != talker_find(loop, real_ssrc));
    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);

    testrun(SHARE - 1 == talkers_of(loop, &flood_id));

    // ... and for the next one
    all_talkers_on(loop, now);
    testrun(talk(core, loop, 0x2000, VOICE, 1, &now));
    testrun(0 != talker_find(loop, 0x2000));
    testrun(SHARE - 2 == talkers_of(loop, &flood_id));

    // Not for a sender holding about as many as the one holding most
    all_talkers_on(loop, now);
    testrun(talk_from(core, loop, &flooder, flood_ssrc++, VOICE, 1, &now));
    testrun(0 == talker_find(loop, flood_ssrc - 1));
    testrun(talk(core, loop, 0x2001, VOICE, 1, &now));
    testrun(0 != talker_find(loop, 0x2001));
    testrun(SHARE - 3 == talkers_of(loop, &flood_id));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_talkers_per_sender_default(void) {

    /* Without a share one sender (the ice proxy) may hold all talkers */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);
    testrun(MAX_TALKERS_PER_LOOP == core->config.limits.talkers_per_sender);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    struct sockaddr_storage proxy = host_v4(0x0b000001);
    struct sockaddr_storage other = host_v4(0x0b000002);

    uint64_t now = 1000000;
    uint32_t ssrc = 1;

    for (size_t window = 0; window < 4; ++window) {

        for (size_t i = 0; i < MAX_TALKERS_PER_LOOP; ++i) {
            testrun(talk_from(core, loop, &proxy, ssrc++, VOICE, 1, &now));
        }

        all_talkers_on(loop, now);
        now += NEW_TALKERS_WINDOW_USECS;
    }

    sender_id proxy_id = {0};
    testrun(sender_id_from_sockaddr(&proxy_id, &proxy));
    testrun(MAX_TALKERS_PER_LOOP == loop->num_talkers);
    testrun(MAX_TALKERS_PER_LOOP == talkers_of(loop, &proxy_id));

    // All on: it gets no more, but replaces its own silent talkers
    all_talkers_on(loop, now);
    testrun(talk_from(core, loop, &proxy, ssrc++, VOICE, 1, &now));
    testrun(0 == talker_find(loop, ssrc - 1));

    loop->talkers->active = false;
    testrun(talk_from(core, loop, &proxy, ssrc++, VOICE, 1, &now));
    testrun(0 != talker_find(loop, ssrc - 1));
    testrun(MAX_TALKERS_PER_LOOP == talkers_of(loop, &proxy_id));

    // Somebody else is heard: the sender holding all gives one up
    all_talkers_on(loop, now);
    testrun(talk_from(core, loop, &other, 0xabcdef01, VOICE, 1, &now));
    testrun(0 != talker_find(loop, 0xabcdef01));
    testrun(MAX_TALKERS_PER_LOOP - 1 == talkers_of(loop, &proxy_id));

    testrun(0 == ov_vad_core_free(core));

    // More than all is all
    core = core_create_with_share(&cb, MAX_TALKERS_PER_LOOP + 1);
    testrun(0 != core);
    testrun(MAX_TALKERS_PER_LOOP == core->config.limits.talkers_per_sender);
    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_invalid_frames(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 1000000;

    // No RTP
    uint8_t garbage[] = {1, 2, 3};
    testrun(!handle_loop_io(core, loop, garbage, sizeof(garbage), 0, now));
    testrun(!handle_loop_io(core, loop, garbage, 0, 0, now));
    testrun(0 == loop->num_talkers);

    // RTCP: RFC 5761 range 192..223, long enough to be read as RTP with payload
    for (uint8_t pt = 192; pt <= 223; ++pt) {
        uint8_t report[28] = {0x80, pt, 0, 6, 0, 0, 0, 7};
        testrun(!handle_loop_io(core, loop, report, sizeof(report), 0, now));
    }
    testrun(0 == loop->num_talkers);

    uint8_t buffer[2000];
    size_t length = rtp_frame(buffer, sizeof(buffer), 1, VOICE);
    testrun(12 < length);

    // RTP without payload: Must not count as a frame - the decoder would
    // make up audio for it
    testrun(talk(core, loop, 1, VOICE, 2, &now));

    for (size_t i = 0; i < 10; ++i) {
        now += FRAME_USECS;
        testrun(handle_loop_io(core, loop, buffer, 12, 0, now));
    }

    testrun(0 == cb.on);

    // RTP whose payload is no opus: As if it did not arrive
    uint8_t no_opus[200];
    memcpy(no_opus, buffer, 12);
    memset(no_opus + 12, 0xff, sizeof(no_opus) - 12);

    for (size_t i = 0; i < 10; ++i) {
        now += FRAME_USECS;
        testrun(handle_loop_io(core, loop, no_opus, sizeof(no_opus), 0,
                               now));
    }

    testrun(0 == cb.on);
    testrun(0 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_long_frames(void) {

    /* Frames of 60 ms: 3 times the PCM of the frames we send */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    static int16_t pcm[3 * FRAME_SAMPLES];

    for (size_t i = 0; i < 3 * FRAME_SAMPLES; ++i) {
        pcm[i] =
            (int16_t)(VOICE * sin(2.0 * M_PI * 300.0 * (double)i / 48000.0));
    }

    uint64_t now = 1000000;

    for (uint16_t i = 0; i < DEFAULT_FRAMES_ACTIVATE; ++i) {

        uint8_t payload[1500];

        int32_t payload_length = ov_codec_encode(
            g_encoder, (uint8_t *)pcm, sizeof(pcm), payload, sizeof(payload));

        testrun(0 < payload_length);

        ov_rtp_frame_expansion expansion = {
            .version = RTP_VERSION_2,
            .payload_type = 100,
            .sequence_number = i,
            .ssrc = 1,
            .payload.data = payload,
            .payload.length = (size_t)payload_length,
        };

        ov_rtp_frame *frame = ov_rtp_frame_encode(&expansion);
        testrun(0 != frame);

        now += 3 * FRAME_USECS;

        testrun(handle_loop_io(core, loop, frame->bytes.data,
                               frame->bytes.length, 0, now));

        frame = ov_rtp_frame_free(frame);
    }

    testrun(1 == cb.on);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_socket_configuration multicast_socket(void) {

    return ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "239.255.255.255"});
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_add_loop(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    ov_socket_configuration socket = multicast_socket();

    testrun(!ov_vad_core_add_loop(0, "loop1", socket));
    testrun(!ov_vad_core_add_loop(core, 0, socket));

    // No socket to listen to
    testrun(!ov_vad_core_add_loop(core, "loop1", (ov_socket_configuration){0}));
    testrun(0 == ov_vad_core_count_loops(core));

    testrun(ov_vad_core_add_loop(core, "loop1", socket));
    testrun(1 == ov_vad_core_count_loops(core));

    vad_loop *loop = loop_cast(ov_dict_get(core->loops, "loop1"));
    testrun(0 != loop);
    testrun(0 <= loop->socket);

    int fd = loop->socket;

    // Once more: Nothing happens, the socket stays
    testrun(ov_vad_core_add_loop(core, "loop1", socket));
    testrun(1 == ov_vad_core_count_loops(core));
    testrun(loop == loop_cast(ov_dict_get(core->loops, "loop1")));
    testrun(fd == loop->socket);

    // Another loop
    testrun(ov_vad_core_add_loop(core, "loop2", multicast_socket()));
    testrun(2 == ov_vad_core_count_loops(core));

    // The loop moved: It is on, hence it is reported off
    uint64_t now = 1000000;
    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    testrun(ov_vad_core_add_loop(core, "loop1", multicast_socket()));
    testrun(2 == ov_vad_core_count_loops(core));
    testrun(1 == cb.off);
    testrun(0 == strcmp("loop1", cb.last_loop));

    loop = loop_cast(ov_dict_get(core->loops, "loop1"));
    testrun(0 != loop);
    testrun(!loop->on);
    testrun(0 == loop->num_talkers);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_socket_lost(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    ov_socket_configuration socket = multicast_socket();

    testrun(ov_vad_core_add_loop(core, "loop1", socket));

    vad_loop *loop = loop_cast(ov_dict_get(core->loops, "loop1"));
    testrun(0 != loop);
    testrun(0 <= loop->socket);

    uint64_t now = 1000000;
    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);
    testrun(1 == loop->num_talkers);

    // The socket fails: The loop stays, is off, gets a socket anew
    // (it was open for long enough, see test_socket_lost_again_and_again)
    loop_socket_lost(core, loop, loop->opened_usecs + REOPEN_INTERVAL_USECS);

    testrun(1 == ov_vad_core_count_loops(core));
    testrun(loop == loop_cast(ov_dict_get(core->loops, "loop1")));
    testrun(1 == cb.off);
    testrun(0 == strcmp("loop1", cb.last_loop));
    testrun(!loop->on);
    testrun(0 == loop->num_talkers);
    testrun(0 <= loop->socket);

    // And still works
    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(2 == cb.on);

    // The socket cannot be opened again at once: Tried later on
    loop->config = (ov_socket_configuration){0};

    now = loop->opened_usecs + REOPEN_INTERVAL_USECS;
    loop_socket_lost(core, loop, now);
    testrun(2 == cb.off);
    testrun(0 > loop->socket);
    testrun(1 == ov_vad_core_count_loops(core));

    testrun(loop->reopen_usecs == now + REOPEN_INTERVAL_USECS);

    // Not yet
    loop->config = socket;
    uint64_t early = loop->reopen_usecs - 1;
    testrun(check_idle("loop1", loop, &early));
    testrun(0 > loop->socket);

    // Fails once more: Next try later
    loop->config = (ov_socket_configuration){0};
    uint64_t due = loop->reopen_usecs;
    testrun(check_idle("loop1", loop, &due));
    testrun(0 > loop->socket);
    testrun(loop->reopen_usecs == due + REOPEN_INTERVAL_USECS);

    // Works
    loop->config = socket;
    due = loop->reopen_usecs;
    testrun(check_idle("loop1", loop, &due));
    testrun(0 <= loop->socket);
    testrun(2 == cb.off);

    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(3 == cb.on);

    // The membership is gone (as with an interface which is created again),
    // the socket tells nothing: seen by the check, each 5 s
    testrun(ov_mc_socket_drop_membership(loop->socket));
    due = loop->member_usecs + REOPEN_INTERVAL_USECS - 1;
    testrun(check_idle("loop1", loop, &due));
    testrun(due != loop->member_usecs);
    due++;
    testrun(check_idle("loop1", loop, &due));
    testrun(due == loop->member_usecs);
    if (0 > loop->socket) {
        due = loop->reopen_usecs;
        testrun(check_idle("loop1", loop, &due));
    }
    testrun(0 <= loop->socket);
    testrun(!ov_mc_socket_membership_lost(loop->socket));
    testrun(!loop->on);

    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(loop->on);

    // Not our socket: Nothing happens
    int fd = loop->socket;
    testrun(!callback_io_loop(fd + 1, OV_EVENT_IO_ERR, loop));
    testrun(fd == loop->socket);
    testrun(loop->on);

    /* As the event loop reports it: closed, or an error. Either way the
     * loop stays, is off, and gets a socket again - at once or by timer. */

    uint8_t const lost_events[] = {OV_EVENT_IO_CLOSE, OV_EVENT_IO_ERR,
                                   OV_EVENT_IO_IN | OV_EVENT_IO_CLOSE};

    for (size_t i = 0; i < sizeof(lost_events); ++i) {

        testrun(talk(core, loop, 1, VOICE, 10, &now));
        testrun(loop->on);
        size_t off = cb.off;

        testrun(callback_io_loop(loop->socket, lost_events[i], loop));
        testrun(off + 1 == cb.off);
        testrun(!loop->on);
        testrun(0 == loop->num_talkers);
        testrun(loop == loop_cast(ov_dict_get(core->loops, "loop1")));

        if (0 > loop->socket) {
            due = loop->reopen_usecs;
            testrun(check_idle("loop1", loop, &due));
        }
        testrun(0 <= loop->socket);
    }

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_socket_lost_again_and_again(void) {

    /* A socket which was lost was opened again at once - each time: one
     * which can be opened but fails right away was closed, opened and
     * logged as fast as the event loop turns. */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    ov_socket_configuration socket = multicast_socket();

    testrun(ov_vad_core_add_loop(core, "loop1", socket));

    vad_loop *loop = loop_cast(ov_dict_get(core->loops, "loop1"));
    testrun(0 != loop);
    testrun(0 <= loop->socket);

    // Opened just now, lost at once: left to the timer
    uint64_t before = now_usecs();
    testrun(callback_io_loop(loop->socket, OV_EVENT_IO_ERR, loop));
    testrun(0 > loop->socket);
    testrun(loop->reopen_usecs >= before + REOPEN_INTERVAL_USECS);
    testrun(loop->reopen_usecs <= now_usecs() + REOPEN_INTERVAL_USECS);
    testrun(1 == ov_vad_core_count_loops(core));

    // The timer opens it when it is due, not earlier
    uint64_t early = loop->reopen_usecs - 1;
    testrun(check_idle("loop1", loop, &early));
    testrun(0 > loop->socket);

    uint64_t due = loop->reopen_usecs;
    testrun(check_idle("loop1", loop, &due));
    testrun(0 <= loop->socket);
    testrun(due == loop->opened_usecs);

    // Lost before it was open for an interval: the timer again
    loop_socket_lost(core, loop, due + REOPEN_INTERVAL_USECS - 1);
    testrun(0 > loop->socket);
    testrun(loop->reopen_usecs == due + 2 * REOPEN_INTERVAL_USECS - 1);

    due = loop->reopen_usecs;
    testrun(check_idle("loop1", loop, &due));
    testrun(0 <= loop->socket);

    // Open for an interval: opened again at once
    loop_socket_lost(core, loop, due + REOPEN_INTERVAL_USECS);
    testrun(0 <= loop->socket);
    testrun(due + REOPEN_INTERVAL_USECS == loop->opened_usecs);

    // ... which makes it one which was opened just now
    uint64_t opened = loop->opened_usecs;
    loop_socket_lost(core, loop, opened + 1);
    testrun(0 > loop->socket);

    /* The decision itself */

    testrun(!reopen_at_once(1000, 1000));
    testrun(!reopen_at_once(1000, 1000 + REOPEN_INTERVAL_USECS - 1));
    testrun(reopen_at_once(1000, 1000 + REOPEN_INTERVAL_USECS));
    testrun(reopen_at_once(1000, 1000 + REOPEN_INTERVAL_USECS + 1));
    testrun(reopen_at_once(0, REOPEN_INTERVAL_USECS));
    testrun(!reopen_at_once(0, REOPEN_INTERVAL_USECS - 1));
    testrun(!reopen_at_once(0, 0));
    testrun(reopen_at_once(0, UINT64_MAX));
    testrun(!reopen_at_once(UINT64_MAX, UINT64_MAX));

    // The clock set back
    testrun(!reopen_at_once(1000, 999));
    testrun(!reopen_at_once(1000, 0));
    testrun(!reopen_at_once(UINT64_MAX, 0));
    testrun(!reopen_at_once(UINT64_MAX, REOPEN_INTERVAL_USECS));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add_loop_socket_fails(void) {

    /* A loop whose socket cannot be opened when it is added was dropped,
     * and never tried again - unlike a loop which lost its socket later */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    // No multicast group: the socket cannot join it
    ov_socket_configuration no_group = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});

    uint64_t before = now_usecs();

    testrun(ov_vad_core_add_loop(core, "loop1", no_group));
    testrun(1 == ov_vad_core_count_loops(core));

    vad_loop *loop = loop_cast(ov_dict_get(core->loops, "loop1"));
    testrun(0 != loop);
    testrun(0 > loop->socket);
    testrun(loop->reopen_usecs >= before + REOPEN_INTERVAL_USECS);
    testrun(loop->reopen_usecs <= now_usecs() + REOPEN_INTERVAL_USECS);

    // Once more: known, nothing happens
    testrun(ov_vad_core_add_loop(core, "loop1", no_group));
    testrun(loop == loop_cast(ov_dict_get(core->loops, "loop1")));

    // Still fails: next try later
    uint64_t due = loop->reopen_usecs;
    testrun(check_idle("loop1", loop, &due));
    testrun(0 > loop->socket);
    testrun(loop->reopen_usecs == due + REOPEN_INTERVAL_USECS);

    // The socket is to be had now
    loop->config = multicast_socket();
    due = loop->reopen_usecs;
    testrun(check_idle("loop1", loop, &due));
    testrun(0 <= loop->socket);

    uint64_t now = 1000000;
    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    // A loop without socket is removed like any other
    testrun(ov_vad_core_add_loop(core, "loop2", no_group));
    testrun(2 == ov_vad_core_count_loops(core));
    testrun(ov_vad_core_remove_loop(core, "loop2"));
    testrun(1 == ov_vad_core_count_loops(core));

    // Nothing to listen to at all is no loop
    testrun(!ov_vad_core_add_loop(core, "loop3", (ov_socket_configuration){0}));
    testrun(1 == ov_vad_core_count_loops(core));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_remove_loop(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    testrun(ov_vad_core_add_loop(core, "loop1", multicast_socket()));
    testrun(ov_vad_core_add_loop(core, "loop2", multicast_socket()));

    testrun(!ov_vad_core_remove_loop(0, "loop1"));
    testrun(!ov_vad_core_remove_loop(core, 0));
    testrun(!ov_vad_core_remove_loop(core, "loop3"));
    testrun(2 == ov_vad_core_count_loops(core));

    // A silent loop goes silently
    testrun(ov_vad_core_remove_loop(core, "loop1"));
    testrun(1 == ov_vad_core_count_loops(core));
    testrun(0 == cb.off);
    testrun(!ov_vad_core_remove_loop(core, "loop1"));

    // A loop which is on is reported off
    vad_loop *loop = loop_cast(ov_dict_get(core->loops, "loop2"));
    testrun(0 != loop);

    uint64_t now = 1000000;
    testrun(talk(core, loop, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    testrun(ov_vad_core_remove_loop(core, "loop2"));
    testrun(0 == ov_vad_core_count_loops(core));
    testrun(1 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_update_loops(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    testrun(!ov_vad_core_update_loops_begin(0));
    testrun(!ov_vad_core_update_loops_end(0));

    ov_socket_configuration socket1 = multicast_socket();
    ov_socket_configuration socket2 = multicast_socket();
    ov_socket_configuration socket3 = multicast_socket();

    testrun(ov_vad_core_update_loops_begin(core));
    testrun(ov_vad_core_add_loop(core, "loop1", socket1));
    testrun(ov_vad_core_add_loop(core, "loop2", socket2));
    testrun(ov_vad_core_update_loops_end(core));

    testrun(2 == ov_vad_core_count_loops(core));

    vad_loop *loop1 = loop_cast(ov_dict_get(core->loops, "loop1"));
    testrun(0 != loop1);

    uint64_t now = 1000000;
    testrun(talk(core, loop1, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    // The same loops again, as often as you like: Nothing changes
    for (size_t i = 0; i < 5; ++i) {

        testrun(ov_vad_core_update_loops_begin(core));
        testrun(ov_vad_core_add_loop(core, "loop1", socket1));
        testrun(ov_vad_core_add_loop(core, "loop2", socket2));
        testrun(ov_vad_core_update_loops_end(core));
    }

    testrun(2 == ov_vad_core_count_loops(core));
    testrun(loop1 == loop_cast(ov_dict_get(core->loops, "loop1")));
    testrun(loop1->on);
    testrun(1 == loop1->num_talkers);
    testrun(1 == cb.on);
    testrun(0 == cb.off);

    // loop2 is gone, loop3 is new
    testrun(ov_vad_core_update_loops_begin(core));
    testrun(ov_vad_core_add_loop(core, "loop1", socket1));
    testrun(ov_vad_core_add_loop(core, "loop3", socket3));
    testrun(ov_vad_core_update_loops_end(core));

    testrun(2 == ov_vad_core_count_loops(core));
    testrun(0 != ov_dict_get(core->loops, "loop1"));
    testrun(0 == ov_dict_get(core->loops, "loop2"));
    testrun(0 != ov_dict_get(core->loops, "loop3"));
    testrun(0 == cb.off);

    // No loops at all: The one which is on is reported off
    testrun(ov_vad_core_update_loops_begin(core));
    testrun(ov_vad_core_update_loops_end(core));

    testrun(0 == ov_vad_core_count_loops(core));
    testrun(1 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_report_active_loops(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    testrun(!ov_vad_core_report_active_loops(0));

    vad_loop *loop1 = loop_without_socket(core, "loop1");
    vad_loop *loop2 = loop_without_socket(core, "loop2");
    testrun(0 != loop1);
    testrun(0 != loop2);

    testrun(ov_vad_core_report_active_loops(core));
    testrun(0 == cb.on);

    uint64_t now = 1000000;
    testrun(talk(core, loop2, 1, VOICE, 10, &now));
    testrun(1 == cb.on);

    memset(cb.last_loop, 0, sizeof(cb.last_loop));

    testrun(ov_vad_core_report_active_loops(core));
    testrun(2 == cb.on);
    testrun(0 == cb.off);
    testrun(0 == strcmp("loop2", cb.last_loop));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A callback which tries to change the loops it is told about */
struct meddler {
    ov_vad_core *core;
    size_t calls;
    size_t changed;
    size_t freed;
};

static void cb_meddle(void *userdata, const char *loop, bool on) {

    UNUSED(on);

    struct meddler *m = userdata;
    ++m->calls;

    char other[32] = {0};
    snprintf(other, sizeof(other), "%s", loop);
    other[4] = ('1' == other[4]) ? '2' : '1';

    m->changed += ov_vad_core_remove_loop(m->core, other) ? 1 : 0;
    m->changed += ov_vad_core_remove_loop(m->core, loop) ? 1 : 0;
    m->changed += ov_vad_core_add_loop(m->core, "loop9", multicast_socket())
                      ? 1
                      : 0;
    m->changed += ov_vad_core_update_loops_begin(m->core) ? 1 : 0;
    m->changed += ov_vad_core_update_loops_end(m->core) ? 1 : 0;

    // the core is at work on the loop: it is not freed from here
    m->freed += (0 == ov_vad_core_free(m->core)) ? 1 : 0;
}

int test_callback_changes_loops(void) {

    /* The callback is called while the loops are walked through: a callback
     * which removed a loop freed what was walked through. Refused now. */

    if (0 == g_event_loop) {
        g_event_loop = ov_event_loop_default(ov_event_loop_config_default());
    }
    if (0 == g_encoder) {
        g_encoder = ov_codec_factory_get_codec(0, ov_codec_opus_id(), 1, 0);
    }

    struct meddler m = {0};

    ov_vad_core *core = ov_vad_core_create((ov_vad_core_config){
        .loop = g_event_loop,
        .callbacks.userdata = &m,
        .callbacks.vad = cb_meddle,
    });
    testrun(0 != core);
    m.core = core;

    vad_loop *loop1 = loop_without_socket(core, "loop1");
    vad_loop *loop2 = loop_without_socket(core, "loop2");
    testrun(0 != loop1);
    testrun(0 != loop2);

    // On: told from the frame received, not while walking
    uint64_t now = 1000000;
    testrun(talk(core, loop1, 1, VOICE, 10, &now));
    testrun(talk(core, loop2, 2, VOICE, 10, &now));
    testrun(2 == m.calls);
    testrun(0 == m.changed);
    testrun(0 == m.freed);
    testrun(2 == ov_vad_core_count_loops(core));

    // Reported again: while walking through the loops
    testrun(ov_vad_core_report_active_loops(core));
    testrun(4 == m.calls);
    testrun(0 == m.changed);
    testrun(2 == ov_vad_core_count_loops(core));

    // Off by the idle check, while walking through the loops. Run besides
    // its timer, which stays pending: the core unsets it when freed.
    uint32_t pending = core->idle_check;
    testrun(OV_TIMER_INVALID != pending);
    testrun(check_idle_loops(0, core));
    testrun(pending == core->idle_check);
    testrun(6 == m.calls);
    testrun(0 == m.changed);
    testrun(0 == m.freed);
    testrun(2 == ov_vad_core_count_loops(core));
    testrun(!loop1->on);
    testrun(!loop2->on);

    // Outside of the callback all of it works
    testrun(ov_vad_core_remove_loop(core, "loop1"));
    testrun(1 == ov_vad_core_count_loops(core));

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_voice_over_multicast(void) {

    /* The whole way: RTP sent to the multicast group of a loop */

    // nothing to wait for where multicast is not delivered
    if (!ov_test_multicast_delivered())
        return testrun_log_success();

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    ov_socket_configuration config = multicast_socket();
    testrun(ov_vad_core_add_loop(core, "loop1", config));

    int sender = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(0 <= sender);

    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = inet_addr(config.host),
        .sin_port = htons(config.port),
    };

    // 10 frames, more if some are lost (macOS may lose the first multicast
    // messages of a process), or off again: a host which stands still between
    // two of them is silent
    for (size_t i = 0; (i < 10) || ((i < 200) && (cb.on <= cb.off)); ++i) {

        uint8_t buffer[2000];
        size_t length = rtp_frame(buffer, sizeof(buffer), 17, VOICE);
        testrun(0 < length);

        testrun((ssize_t)length == sendto(sender, buffer, length, 0,
                                          (struct sockaddr *)&address,
                                          sizeof(address)));

        testrun(g_event_loop->run(g_event_loop, FRAME_USECS));
    }

    testrun(cb.on == cb.off + 1);
    testrun(0 == strcmp("loop1", cb.last_loop));
    const size_t on = (size_t)cb.on;

    // Nothing is sent any more: The timer notices
    testrun(g_event_loop->run(g_event_loop, TALKER_SILENT_USECS +
                                                2 * IDLE_CHECK_INTERVAL_USECS));

    testrun(on == (size_t)cb.on);
    testrun(on == (size_t)cb.off);

    close(sender);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vad_core_create_config(void) {

    struct callbacks cb = {0};

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(0 != loop);

    // What is configured is kept, only what is missing is a default
    ov_vad_core *core = ov_vad_core_create((ov_vad_core_config){
        .loop = loop,
        .callbacks.vad = cb_vad,
        .callbacks.userdata = &cb,
        .limits.frames_activate = 7,
        .limits.frames_deactivate = 9,
        .vad.zero_crossings_rate_threshold_hertz = 1234,
        .vad.powerlevel_density_threshold_db = -12,
    });

    testrun(0 != core);
    testrun(7 == core->config.limits.frames_activate);
    testrun(9 == core->config.limits.frames_deactivate);
    testrun(1234 == core->config.vad.zero_crossings_rate_threshold_hertz);
    testrun(-12 == core->config.vad.powerlevel_density_threshold_db);

    ov_vad_config vad = ov_vad_core_get_vad(core);
    testrun(1234 == vad.zero_crossings_rate_threshold_hertz);
    testrun(-12 == vad.powerlevel_density_threshold_db);

    testrun(0 == ov_vad_core_free(core));

    // Thresholds which are no finite numbers are refused
    testrun(0 == ov_vad_core_create((ov_vad_core_config){
                     .loop = loop,
                     .callbacks.vad = cb_vad,
                     .vad.zero_crossings_rate_threshold_hertz = NAN,
                 }));

    testrun(0 == ov_vad_core_create((ov_vad_core_config){
                     .loop = loop,
                     .callbacks.vad = cb_vad,
                     .vad.powerlevel_density_threshold_db = -INFINITY,
                 }));

    // Not a core: Nothing to tell
    uint16_t no_core = 0;

    testrun(0 == ov_vad_core_count_loops(0));
    testrun(0 == ov_vad_core_count_loops((ov_vad_core *)&no_core));

    vad = ov_vad_core_get_vad(0);
    testrun(0 == vad.zero_crossings_rate_threshold_hertz);
    testrun(0 == vad.powerlevel_density_threshold_db);

    vad = ov_vad_core_get_vad((ov_vad_core *)&no_core);
    testrun(0 == vad.zero_crossings_rate_threshold_hertz);
    testrun(0 == vad.powerlevel_density_threshold_db);

    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_clock_set_back(void) {

    /* Frames 'from the future' (now < last frame) must neither silence nor
     * drop a talker */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    testrun(0 == talker_free(0));

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    uint64_t now = 100000000;

    testrun(talk(core, loop, 1, VOICE, 5, &now));
    testrun(1 == cb.on);
    testrun(loop->on);

    talker *t = talker_find(loop, 1);
    testrun(0 != t);
    testrun(t->active);
    testrun(now == t->last_frame_usecs);

    uint64_t before = now - 50000000;

    loop_update_state(core, loop, before);
    testrun(t->active);
    testrun(loop->on);
    testrun(0 == cb.off);

    talkers_drop_outdated(loop, before);
    testrun(1 == loop->num_talkers);
    testrun(t == talker_find(loop, 1));

    testrun(gc_loop(loop->name, loop, &before));
    testrun(1 == loop->num_talkers);

    testrun(check_idle(loop->name, loop, &before));
    testrun(t->active);
    testrun(0 == cb.off);

    // Nothing to work with: Nothing happens, the walk goes on
    uint64_t late = now + TALKER_OUTDATED_USECS + 1;

    testrun(gc_loop(0, loop, &late));
    testrun(gc_loop(loop->name, core, &late));
    testrun(gc_loop(loop->name, loop, 0));
    testrun(1 == loop->num_talkers);

    testrun(check_idle(0, loop, &late));
    testrun(check_idle(loop->name, core, &late));
    testrun(check_idle(loop->name, loop, 0));
    testrun(t->active);
    testrun(loop->on);
    testrun(0 == cb.off);

    // In time again: silent, then gone
    testrun(check_idle(loop->name, loop, &late));
    testrun(!loop->on);
    testrun(1 == cb.off);
    testrun(1 == loop->num_talkers);

    testrun(gc_loop(loop->name, loop, &late));
    testrun(0 == loop->num_talkers);
    testrun(0 == loop->talkers);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_timer_callbacks(void) {

    struct callbacks cb = {0};

    uint16_t no_core = 0;

    testrun(!run_gc(0, 0));
    testrun(!run_gc(0, &no_core));
    testrun(!check_idle_loops(0, 0));
    testrun(!check_idle_loops(0, &no_core));

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    // Both talkers are heard right now ...
    uint64_t now = now_usecs();
    testrun(now > 2 * TALKER_OUTDATED_USECS);

    testrun(talk(core, loop, 1, VOICE, 5, &now));
    testrun(talk(core, loop, 2, SILENCE, 1, &now));
    testrun(2 == loop->num_talkers);
    testrun(1 == cb.on);
    testrun(0 == cb.off);
    testrun(loop->on);

    // ... but talker 1 has in fact not been heard for long
    talker *t1 = talker_find(loop, 1);
    testrun(0 != t1);
    testrun(t1->active);
    t1->last_frame_usecs = now - 2 * TALKER_OUTDATED_USECS;

    // The timer of the idle check: Talker 1 is silent, the loop is off.
    // The callbacks set their timers anew - the ones pending are removed
    // first, as they are when a timer fires.
    testrun(ov_event_loop_timer_unset(g_event_loop, core->idle_check, NULL));
    core->idle_check = OV_TIMER_INVALID;

    testrun(check_idle_loops(0, core));
    testrun(OV_TIMER_INVALID != core->idle_check);
    testrun(1 == cb.off);
    testrun(0 == strcmp("loop1", cb.last_loop));
    testrun(!loop->on);
    testrun(2 == loop->num_talkers);

    // The timer of the garbage collection: Talker 1 is forgotten
    testrun(ov_event_loop_timer_unset(g_event_loop, core->gc_timer, NULL));
    core->gc_timer = OV_TIMER_INVALID;

    testrun(run_gc(0, core));
    testrun(OV_TIMER_INVALID != core->gc_timer);
    testrun(1 == loop->num_talkers);
    testrun(0 == talker_find(loop, 1));
    testrun(0 != talker_find(loop, 2));

    testrun(1 == cb.on);
    testrun(1 == cb.off);

    /* A timer which could not be set anew when it fired (invalid since
     * then) was gone for good. The other timer sets it now. */

    testrun(ov_event_loop_timer_unset(g_event_loop, core->idle_check, NULL));
    core->idle_check = OV_TIMER_INVALID;
    testrun(ov_event_loop_timer_unset(g_event_loop, core->gc_timer, NULL));
    core->gc_timer = OV_TIMER_INVALID;

    testrun(run_gc(0, core));
    testrun(OV_TIMER_INVALID != core->gc_timer);
    testrun(OV_TIMER_INVALID != core->idle_check);

    testrun(ov_event_loop_timer_unset(g_event_loop, core->idle_check, NULL));
    core->idle_check = OV_TIMER_INVALID;
    testrun(ov_event_loop_timer_unset(g_event_loop, core->gc_timer, NULL));
    core->gc_timer = OV_TIMER_INVALID;

    testrun(check_idle_loops(0, core));
    testrun(OV_TIMER_INVALID != core->gc_timer);
    testrun(OV_TIMER_INVALID != core->idle_check);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool readable(int fd) {

    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    return (1 == poll(&pfd, 1, 2000)) && (0 != (pfd.revents & POLLIN));
}

/*----------------------------------------------------------------------------*/

int test_callback_io_loop_receives(void) {

    /* What arrives at the socket of a loop - unicast on the loopback
     * device, the loop does not care where its socket came from */

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(0 <= fd);

    struct sockaddr_in address = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        .sin_port = 0,
    };

    socklen_t address_length = sizeof(address);

    testrun(0 == bind(fd, (struct sockaddr *)&address, sizeof(address)));
    testrun(0 ==
            getsockname(fd, (struct sockaddr *)&address, &address_length));
    testrun(ov_socket_ensure_nonblocking(fd));

    int sender = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(0 <= sender);

    // Neither a loop nor a loop of a core
    testrun(!callback_io_loop(fd, OV_EVENT_IO_IN, 0));
    testrun(!callback_io_loop(fd, OV_EVENT_IO_IN, core));

    vad_loop orphan = {.magic_bytes = OV_VAD_LOOP_MAGIC_BYTES, .socket = fd};
    testrun(!callback_io_loop(fd, OV_EVENT_IO_IN, &orphan));
    testrun(fd == orphan.socket);

    // The loop owns the socket from now on
    loop->socket = fd;

    // Nothing to read - but timers which are missing are set anew
    testrun(ov_event_loop_timer_unset(g_event_loop, core->idle_check, NULL));
    core->idle_check = OV_TIMER_INVALID;
    testrun(ov_event_loop_timer_unset(g_event_loop, core->gc_timer, NULL));
    core->gc_timer = OV_TIMER_INVALID;

    testrun(callback_io_loop(fd, OV_EVENT_IO_IN, loop));
    testrun(0 == loop->num_talkers);
    testrun(OV_TIMER_INVALID != core->gc_timer);
    testrun(OV_TIMER_INVALID != core->idle_check);

    // An empty datagram
    testrun(0 == sendto(sender, "", 0, 0, (struct sockaddr *)&address,
                        sizeof(address)));
    testrun(readable(fd));
    testrun(callback_io_loop(fd, OV_EVENT_IO_IN, loop));
    testrun(0 == loop->num_talkers);

    // No RTP
    testrun(3 == sendto(sender, "abc", 3, 0, (struct sockaddr *)&address,
                        sizeof(address)));
    testrun(readable(fd));
    testrun(callback_io_loop(fd, OV_EVENT_IO_IN, loop));
    testrun(0 == loop->num_talkers);
    testrun(0 == cb.on);

    /* Voice in datagrams larger than the buffer: dropped, not taken cut */
    int sndbuf = 65536;
    setsockopt(sender, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    for (size_t i = 0; i < DEFAULT_FRAMES_ACTIVATE + 2; ++i) {

        uint8_t big[sizeof(core->rx_buf) + 100];
        memset(big, 0, sizeof(big));
        size_t length = rtp_frame(big, sizeof(big), 4712, VOICE);
        testrun(0 < length);

        testrun((ssize_t)sizeof(big) == sendto(sender, big, sizeof(big), 0,
                                               (struct sockaddr *)&address,
                                               sizeof(address)));
        testrun(readable(fd));
        testrun(callback_io_loop(fd, OV_EVENT_IO_IN, loop));
    }

    testrun(0 == loop->num_talkers);
    testrun(0 == talker_find(loop, 4712));
    testrun(0 == cb.on);

    // Voice: One frame per datagram, each one is read by one call
    for (size_t i = 0; i < DEFAULT_FRAMES_ACTIVATE; ++i) {

        testrun(0 == cb.on);

        uint8_t buffer[2000];
        size_t length = rtp_frame(buffer, sizeof(buffer), 4711, VOICE);
        testrun(0 < length);

        testrun((ssize_t)length == sendto(sender, buffer, length, 0,
                                          (struct sockaddr *)&address,
                                          sizeof(address)));
        testrun(readable(fd));
        testrun(callback_io_loop(fd, OV_EVENT_IO_IN, loop));
    }

    testrun(1 == loop->num_talkers);

    talker *t = talker_find(loop, 4711);
    testrun(0 != t);
    testrun(t->active);
    testrun(0 != t->last_frame_usecs);

    testrun(1 == cb.on);
    testrun(0 == cb.off);
    testrun(0 == strcmp("loop1", cb.last_loop));
    testrun(loop->on);

    // All of it was read
    testrun(callback_io_loop(fd, OV_EVENT_IO_IN, loop));
    testrun(1 == loop->num_talkers);
    testrun(1 == cb.on);

    close(sender);

    // What cannot be received from: The loop stays as it is
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    vad_loop *loop2 = loop_without_socket(core, "loop2");
    testrun(0 != loop2);
    loop2->socket = fds[0];

    testrun(1 == write(fds[1], "x", 1));
    testrun(callback_io_loop(fds[0], OV_EVENT_IO_IN, loop2));
    testrun(fds[0] == loop2->socket);
    testrun(0 == loop2->num_talkers);
    testrun(!loop2->on);
    testrun(1 == cb.on);
    testrun(0 == cb.off);

    close(fds[1]);

    // The sockets of the loops are closed with them
    testrun(0 == ov_vad_core_free(core));
    testrun(-1 == fcntl(fd, F_GETFD));
    testrun(-1 == fcntl(fds[0], F_GETFD));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_loop_helpers(void) {

    struct callbacks cb = {0};

    ov_vad_core *core = core_create(&cb);
    testrun(0 != core);

    vad_loop *loop = loop_without_socket(core, "loop1");
    testrun(0 != loop);

    // A loop without core closes its socket nevertheless
    int fds[2] = {-1, -1};
    testrun(0 == pipe(fds));

    vad_loop orphan = {.magic_bytes = OV_VAD_LOOP_MAGIC_BYTES,
                       .socket = fds[0]};

    loop_close_socket(&orphan);
    testrun(-1 == orphan.socket);
    testrun(-1 == fcntl(fds[0], F_GETFD));
    testrun(-1 != fcntl(fds[1], F_GETFD));

    // No socket: Nothing to close
    loop_close_socket(&orphan);
    testrun(-1 == orphan.socket);
    testrun(-1 != fcntl(fds[1], F_GETFD));
    close(fds[1]);

    // Walking the loops: Without key or without loop nothing is done
    testrun(mark_stale(0, loop, 0));
    testrun(!loop->stale);
    testrun(mark_stale("loop1", core, 0));
    testrun(!loop->stale);

    ov_list *list = ov_linked_list_create((ov_list_config){0});
    testrun(0 != list);

    testrun(collect_stale("loop1", loop, list));
    testrun(0 == ov_list_count(list));

    testrun(mark_stale("loop1", loop, 0));
    testrun(loop->stale);

    testrun(collect_stale(0, loop, list));
    testrun(collect_stale("loop1", core, list));
    testrun(0 == ov_list_count(list));

    testrun(collect_stale("loop1", loop, list));
    testrun(1 == ov_list_count(list));
    testrun(loop == ov_list_get(list, 1));

    list = ov_list_free(list);

    testrun(remove_collected(core, core));
    testrun(remove_collected(loop, 0));
    testrun(remove_collected(loop, loop));
    testrun(1 == ov_vad_core_count_loops(core));
    testrun(loop == loop_cast(ov_dict_get(core->loops, "loop1")));

    // Only loops which are on are reported
    testrun(tell_if_on("loop1", loop, 0));
    testrun(0 == cb.on);

    loop->on = true;

    testrun(tell_if_on(0, loop, 0));
    testrun(tell_if_on("loop1", core, 0));
    testrun(0 == cb.on);

    testrun(tell_if_on("loop1", loop, 0));
    testrun(1 == cb.on);
    testrun(0 == strcmp("loop1", cb.last_loop));

    // Removing a loop which is on tells it is off
    testrun(remove_collected(loop, core));
    testrun(0 == ov_vad_core_count_loops(core));
    testrun(1 == cb.off);

    // Without callback the state is kept, nobody is told
    loop = loop_without_socket(core, "loop2");
    testrun(0 != loop);

    core->config.callbacks.vad = 0;

    loop_tell_state(core, loop, true);
    testrun(loop->on);
    loop_tell_state(core, loop, false);
    testrun(!loop->on);

    testrun(1 == cb.on);
    testrun(1 == cb.off);

    testrun(0 == ov_vad_core_free(core));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cleanup(void) {

    globals_free();
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_vad_core_create);
    testrun_test(test_ov_vad_core_free);
    testrun_test(test_ov_vad_core_cast);
    testrun_test(test_ov_vad_core_config_from_value);
    testrun_test(test_ov_vad_core_set_vad);
    testrun_test(test_talker_update);
    testrun_test(test_voice_switches_loop);
    testrun_test(test_ssrc_zero);
    testrun_test(test_several_talkers);
    testrun_test(test_frames_stop_coming);
    testrun_test(test_garbage_collection);
    testrun_test(test_talker_limit);
    testrun_test(test_new_talker_rate);
    testrun_test(check_failed_talker_costs_no_budget);
    testrun_test(test_new_talker_flood_of_one_sender);
    testrun_test(test_talker_of_other_sender);
    testrun_test(test_talkers_per_sender);
    testrun_test(test_talkers_per_sender_default);
    testrun_test(test_invalid_frames);
    testrun_test(test_long_frames);
    testrun_test(test_ov_vad_core_add_loop);
    testrun_test(test_add_loop_socket_fails);
    testrun_test(test_socket_lost);
    testrun_test(test_socket_lost_again_and_again);
    testrun_test(test_ov_vad_core_remove_loop);
    testrun_test(test_ov_vad_core_update_loops);
    testrun_test(test_ov_vad_core_report_active_loops);
    testrun_test(test_callback_changes_loops);
    testrun_test(test_voice_over_multicast);
    testrun_test(test_ov_vad_core_create_config);
    testrun_test(test_clock_set_back);
    testrun_test(test_timer_callbacks);
    testrun_test(test_callback_io_loop_receives);
    testrun_test(test_loop_helpers);
    testrun_test(test_cleanup);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
