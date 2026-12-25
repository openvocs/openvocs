/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_msg_test.c
        @author         Markus Töpfer

        @date           2022-11-11


        ------------------------------------------------------------------------
*/
#include "ov_mixer_msg.c"
#include <ov_test/testrun.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_mixer_msg_acquire(void) {

    ov_value *par = NULL;
    ov_value *val = NULL;

    testrun(!ov_mixer_msg_acquire(NULL, (ov_mixer_forward){0}));
    testrun(!ov_mixer_msg_acquire("user", (ov_mixer_forward){0}));

    val = ov_mixer_msg_acquire("user",
                               (ov_mixer_forward){.ssrc = 1,
                                                  .socket.port = 1234,
                                                  .socket.host = "127.0.0.1",
                                                  .socket.type = UDP});

    testrun(val);
    testrun(ov_value_api_event_is(val, OV_KEY_ACQUIRE));
    testrun(ov_value_api_get_uuid(val));
    par = ov_value_api_get_parameter(val);
    testrun(par);
    testrun(1 == ov_value_get_number(ov_value_pointer_get(par, "/" OV_KEY_SSRC)));
    testrun(ov_value_pointer_get(par, "/" OV_KEY_SOCKET));
    testrun(ov_value_pointer_get(par, "/" OV_KEY_NAME));
    testrun(1234 == ov_value_get_number(
                        ov_value_pointer_get(par, "/" OV_KEY_SOCKET "/" OV_KEY_PORT)));

    testrun(NULL == ov_value_free(val));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_message_without_parameter(void) {

    /* A message without parameter was read as its own parameter object */
    ov_value *msg = ov_value_api_message_create(OV_KEY_ACQUIRE, NULL, 0);
    testrun(msg);
    testrun(ov_value_object_set(msg, OV_KEY_NAME, ov_value_string("user")));
    testrun(ov_value_object_set(msg, OV_KEY_LOOP, ov_value_string("loop")));
    testrun(ov_value_object_set(msg, OV_KEY_VOLUME, ov_value_number(50)));
    testrun(ov_value_object_set(msg, OV_KEY_SSRC, ov_value_number(7)));

    testrun(NULL == ov_mixer_msg_acquire_get_username(msg));
    testrun(0 == ov_mixer_msg_acquire_get_forward(msg).ssrc);
    testrun(0 == ov_mixer_msg_join_from_value(msg).name[0]);
    testrun(NULL == ov_mixer_msg_leave_from_value(msg));
    testrun(NULL == ov_mixer_msg_volume_get_name(msg));
    testrun(0 == ov_mixer_msg_volume_get_volume(msg));

    // the same keys as a parameter object (no event) are read
    ov_value *par = ov_value_object();
    testrun(par);
    testrun(ov_value_object_set(par, OV_KEY_NAME, ov_value_string("user")));
    testrun(ov_value_object_set(par, OV_KEY_LOOP, ov_value_string("loop")));
    testrun(ov_value_object_set(par, OV_KEY_VOLUME, ov_value_number(50)));

    testrun(0 == strcmp("user", ov_mixer_msg_acquire_get_username(par)));
    testrun(0 == strcmp("loop", ov_mixer_msg_leave_from_value(par)));
    testrun(0 == strcmp("loop", ov_mixer_msg_volume_get_name(par)));
    testrun(50 == ov_mixer_msg_volume_get_volume(par));

    // no object at all
    ov_value *str = ov_value_string("x");
    testrun(NULL == ov_mixer_msg_leave_from_value(str));

    ov_value_free(str);
    ov_value_free(par);
    ov_value_free(msg);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_acquire_get_username(void) {

    ov_value *val = val = ov_mixer_msg_acquire(
        "user", (ov_mixer_forward){.ssrc = 1,
                                   .socket.port = 1234,
                                   .socket.host = "127.0.0.1",
                                   .socket.type = UDP});

    const char *str = ov_mixer_msg_acquire_get_username(val);
    testrun(0 == strcmp(str, "user"));

    str = ov_mixer_msg_acquire_get_username(ov_value_api_get_parameter(val));
    testrun(0 == strcmp(str, "user"));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_acquire_get_forward(void) {

    ov_value *val = ov_mixer_msg_acquire(
        "user", (ov_mixer_forward){.ssrc = 1,
                                   .socket.port = 1234,
                                   .socket.host = "127.0.0.1",
                                   .socket.type = UDP});
    testrun(val);

    ov_mixer_forward data = ov_mixer_msg_acquire_get_forward(val);
    testrun(1 == data.ssrc);
    testrun(1234 == data.socket.port);
    testrun(UDP == data.socket.type);
    testrun(0 == strcmp("127.0.0.1", data.socket.host));

    data = (ov_mixer_forward){0};

    data = ov_mixer_msg_acquire_get_forward(ov_value_api_get_parameter(val));
    testrun(1 == data.ssrc);
    testrun(1234 == data.socket.port);
    testrun(UDP == data.socket.type);
    testrun(0 == strcmp("127.0.0.1", data.socket.host));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_numbers(void) {

    /* Numbers out of the range of the integer they are stored in were cast
     * nevertheless, which is undefined ("ssrc":-1 was 4294967295). They are
     * 0 now, as if they were not there. */

    struct {
        const char *in;
        uint32_t ssrc_out;
        uint32_t pt_out;
    } u32[] = {{"0", 0, 0},
               {"1", 1, 1},
               {"127", 127, 127},
               {"128", 128, 0},
               {"4294967295", 4294967295, 0},
               {"12.5", 0, 0},
               {"4294967296", 0, 0},
               {"-1", 0, 0},
               {"1e12", 0, 0},
               {"-1e300", 0, 0},
               {"1e300", 0, 0},
               {"\"12\"", 0, 0},
               {"null", 0, 0},
               {"true", 0, 0},
               {"[1]", 0, 0}};

    char str[500] = {0};

    for (size_t i = 0; i < sizeof(u32) / sizeof(u32[0]); i++) {

        snprintf(str, sizeof(str),
                 "{\"event\":\"acquire\",\"parameter\":"
                 "{\"ssrc\":%s,\"payload_type\":%s}}",
                 u32[i].in, u32[i].in);

        ov_value *val = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
        testrun(val);

        ov_mixer_forward data = ov_mixer_msg_acquire_get_forward(val);
        testrun(u32[i].ssrc_out == data.ssrc);
        testrun(u32[i].pt_out == data.payload_type);

        val = ov_value_free(val);
    }

    // payload_type > 127 rejected by serializer as well
    testrun(!ov_mixer_msg_acquire(
        "user", (ov_mixer_forward){.ssrc = 1,
                                   .payload_type = 128,
                                   .socket.port = 1234,
                                   .socket.host = "127.0.0.1",
                                   .socket.type = UDP}));
    testrun(!ov_mixer_msg_forward(
        "user", (ov_mixer_forward){.ssrc = 1,
                                   .payload_type = 128,
                                   .socket.port = 1234,
                                   .socket.host = "127.0.0.1",
                                   .socket.type = UDP}));

    struct {
        const char *in;
        uint64_t count;
        int16_t noise;
    } cfg[] = {{"0", 0, 0},
               {"48000", 48000, 0},
               {"32767", 32767, 32767},
               {"32768", 32768, 0},
               {"70000", 70000, 0},
               {"-3", 0, -3},
               {"-32768", 0, -32768},
               {"-32769", 0, 0},
               {"12.9", 0, 0},
               {"9007199254740992", 9007199254740992, 0},
               {"1e16", 0, 0},
               {"1e40", 0, 0},
               {"-1e40", 0, 0},
               {"\"48000\"", 0, 0},
               {"null", 0, 0}};

    for (size_t i = 0; i < sizeof(cfg) / sizeof(cfg[0]); i++) {

        snprintf(str, sizeof(str),
                 "{\"event\":\"configure\",\"parameter\":"
                 "{\"" OV_KEY_SAMPLE_RATE_HERTZ "\":%s,"
                 "\"" OV_KEY_COMFORT_NOISE "\":%s,"
                 "\"" OV_KEY_MAX_NUM_FRAMES "\":%s,"
                 "\"" OV_KEY_FRAME_BUFFER "\":%s,"
                 "\"" OV_KEY_STREAMS_PER_SENDER "\":%s}}",
                 cfg[i].in, cfg[i].in, cfg[i].in, cfg[i].in, cfg[i].in);

        ov_value *val = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
        testrun(val);

        // both readers

        ov_mixer_config one = ov_mixer_msg_configure_from_value(val);
        ov_mixer_config two =
            ov_mixer_config_from_value(ov_value_api_get_parameter(val));

        testrun(cfg[i].count == one.samplerate_hz);
        testrun(cfg[i].count == one.max_num_frames_to_mix);
        testrun(cfg[i].count == one.limit.frame_buffer_max);
        testrun(cfg[i].count == one.limit.streams_per_sender);
        testrun(cfg[i].noise == one.comfort_noise_max_amplitude);

        testrun(cfg[i].count == two.samplerate_hz);
        testrun(cfg[i].count == two.max_num_frames_to_mix);
        testrun(cfg[i].count == two.limit.frame_buffer_max);
        testrun(cfg[i].count == two.limit.streams_per_sender);
        testrun(cfg[i].noise == two.comfort_noise_max_amplitude);

        val = ov_value_free(val);
    }

    // configure and back

    ov_mixer_config config = {
        .vad.zero_crossings_rate_threshold_hertz = 5000,
        .vad.powerlevel_density_threshold_db = -40,
        .incoming_vad = true,
        .drop_no_va = true,
        .agc = {.enabled = true,
                .target_level_dbfs = -23.5,
                .min_gain_db = -6,
                .max_gain_db = 15,
                .noise_gate_dbfs = -45,
                .attack_ms = 20,
                .release_ms = 500,
                .soft_limiter = true},
        .samplerate_hz = 48000,
        .comfort_noise_max_amplitude = 200,
        .normalize_input = true,
        .rtp_keepalive = true,
        .max_num_frames_to_mix = 7,
        .normalize_mixing_result_by_square_root = true,
        .limit.frame_buffer_max = 11,
        .limit.streams_per_sender = 5,
    };

    ov_value *val = ov_mixer_msg_configure(config);
    testrun(val);

    ov_mixer_config read = ov_mixer_msg_configure_from_value(val);

    testrun(5000 == read.vad.zero_crossings_rate_threshold_hertz);
    testrun(-40 == read.vad.powerlevel_density_threshold_db);
    testrun(read.incoming_vad);
    testrun(read.drop_no_va);
    testrun(read.agc.enabled);
    testrun(-23.5 == read.agc.target_level_dbfs);
    testrun(-6 == read.agc.min_gain_db);
    testrun(15 == read.agc.max_gain_db);
    testrun(-45 == read.agc.noise_gate_dbfs);
    testrun(20 == read.agc.attack_ms);
    testrun(500 == read.agc.release_ms);
    testrun(read.agc.soft_limiter);
    testrun(48000 == read.samplerate_hz);
    testrun(200 == read.comfort_noise_max_amplitude);
    testrun(read.normalize_input);
    testrun(read.rtp_keepalive);
    testrun(7 == read.max_num_frames_to_mix);
    testrun(read.normalize_mixing_result_by_square_root);
    testrun(11 == read.limit.frame_buffer_max);
    testrun(5 == read.limit.streams_per_sender);

    // soft_limiter=false also roundtrips cleanly
    config.agc.soft_limiter = false;
    ov_value *val_no_lim = ov_mixer_msg_configure(config);
    testrun(val_no_lim);
    testrun(!ov_mixer_msg_configure_from_value(val_no_lim).agc.soft_limiter);
    val_no_lim = ov_value_free(val_no_lim);

    // non-finite floats rejected by ov_mixer_msg_configure
    ov_mixer_config bad = config;
    bad.vad.zero_crossings_rate_threshold_hertz = NAN;
    testrun(!ov_mixer_msg_configure(bad));
    bad = config;
    bad.vad.powerlevel_density_threshold_db = INFINITY;
    testrun(!ov_mixer_msg_configure(bad));
    bad = config;
    bad.agc.target_level_dbfs = -INFINITY;
    testrun(!ov_mixer_msg_configure(bad));
    bad = config;
    bad.agc.release_ms = NAN;
    testrun(!ov_mixer_msg_configure(bad));

    // not a configure message

    read = ov_mixer_msg_configure_from_value(ov_value_api_get_parameter(val));
    testrun(0 == read.samplerate_hz);
    testrun(48000 ==
            ov_mixer_config_from_value(ov_value_api_get_parameter(val))
                .samplerate_hz);

    val = ov_value_free(val);

    // volume

    struct {
        const char *in;
        uint8_t out;
    } vol[] = {{"0", 0},   {"50", 50},   {"100", 100}, {"101", 100},
               {"1e300", 100}, {"-1", 0}, {"-1e300", 0}, {"\"50\"", 0},
               {"null", 0}};

    for (size_t i = 0; i < sizeof(vol) / sizeof(vol[0]); i++) {

        snprintf(str, sizeof(str),
                 "{\"event\":\"volume\",\"parameter\":"
                 "{\"loop\":\"l\",\"volume\":%s}}",
                 vol[i].in);

        val = ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
        testrun(val);
        testrun(vol[i].out == ov_mixer_msg_volume_get_volume(val));
        val = ov_value_free(val);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_join(void) {

    ov_value *par = NULL;
    ov_value *val = ov_mixer_msg_join((ov_mc_loop_data){0});
    testrun(!val);

    val = ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "224.0.0.0",
                                              .socket.port = 12345,
                                              .socket.type = UDP,
                                              .name = "loop1"});

    testrun(val);
    testrun(ov_value_api_event_is(val, OV_KEY_JOIN));
    testrun(ov_value_api_get_uuid(val));
    par = ov_value_api_get_parameter(val);
    testrun(par);

    /* The parameter is the loop data as ov_mc_loop_data_to_value writes it
     * and as ov_mixer_msg_join_from_value and ov_mc_loop_data_from_value of the
     * mixer read it: the socket and the name of the loop. */

    testrun(0 == strcmp("224.0.0.0",
                        ov_value_get_string(ov_value_pointer_get(
                            par, "/" OV_KEY_SOCKET "/" OV_KEY_HOST))));
    testrun(12345 == ov_value_get_number(
                         ov_value_pointer_get(par, "/" OV_KEY_SOCKET "/" OV_KEY_PORT)));
    testrun(0 == strcmp("loop1",
                        ov_value_get_string(ov_value_pointer_get(par, "/" OV_KEY_NAME))));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_join_from_value(void) {

    ov_value *val =
        ov_mixer_msg_join((ov_mc_loop_data){.socket.host = "224.0.0.0",
                                            .socket.port = 12345,
                                            .socket.type = UDP,
                                            .name = "loop1"});

    testrun(val);

    ov_mc_loop_data data = ov_mixer_msg_join_from_value(val);
    testrun(0 == strcmp(data.socket.host, "224.0.0.0"));
    testrun(12345 == data.socket.port);
    testrun(UDP == data.socket.type);
    testrun(0 == strcmp(data.name, "loop1"));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_leave(void) {

    ov_value *par = NULL;
    ov_value *val = ov_mixer_msg_leave(NULL);
    testrun(!val);

    val = ov_mixer_msg_leave("loop1");
    testrun(val);
    testrun(ov_value_api_event_is(val, OV_KEY_LEAVE));
    testrun(ov_value_api_get_uuid(val));
    par = ov_value_api_get_parameter(val);
    testrun(par);

    testrun(ov_value_pointer_get(par, "/" OV_KEY_LOOP));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_leave_from_value(void) {

    ov_value *val = ov_mixer_msg_leave("loop1");
    testrun(val);

    const char *str = ov_mixer_msg_leave_from_value(val);
    testrun(0 == strcmp(str, "loop1"));

    str = ov_mixer_msg_leave_from_value(ov_value_api_get_parameter(val));
    testrun(0 == strcmp(str, "loop1"));

    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_shutdown(void) {

    ov_value *val = ov_mixer_msg_shutdown();
    testrun(val);
    testrun(ov_value_api_event_is(val, OV_KEY_SHUTDOWN));
    testrun(ov_value_api_get_uuid(val));
    testrun(!ov_value_api_get_parameter(val));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_release(void) {

    ov_value *val = ov_mixer_msg_release("name");
    testrun(val);
    testrun(ov_value_api_event_is(val, OV_KEY_RELEASE));
    testrun(ov_value_api_get_uuid(val));
    testrun(ov_value_api_get_parameter(val));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_msg_state(void) {

    ov_value *val = ov_mixer_msg_state();
    testrun(val);
    testrun(ov_value_api_event_is(val, OV_KEY_STATE));
    testrun(ov_value_api_get_uuid(val));
    testrun(!ov_value_api_get_parameter(val));
    val = ov_value_free(val);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_register_and_configure(void) {

    testrun(NULL == ov_mixer_msg_register(NULL, "mixer"));
    testrun(NULL == ov_mixer_msg_register("uuid", NULL));

    ov_value *msg = ov_mixer_msg_register("my-uuid", "mixer");
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_REGISTER));
    testrun(ov_value_api_get_uuid(msg));
    const ov_value *par = ov_value_api_get_parameter(msg);
    testrun(2 == ov_value_object_count(par));
    testrun(0 == strcmp("my-uuid", ov_value_api_get_uuid(par)));
    testrun(0 == strcmp("mixer", ov_value_api_get_type(par)));
    msg = ov_value_free(msg);

    /* configure: each item of the config is part of the message and read
     * out of it again */

    ov_mixer_config config = {
        .vad.zero_crossings_rate_threshold_hertz = 1234,
        .vad.powerlevel_density_threshold_db = -40.5,
        .incoming_vad = true,
        .drop_no_va = true,
        .agc = {.enabled = true,
                .target_level_dbfs = -23.5,
                .min_gain_db = -6,
                .max_gain_db = 15,
                .noise_gate_dbfs = -45,
                .attack_ms = 20,
                .release_ms = 500},
        .samplerate_hz = 48000,
        .comfort_noise_max_amplitude = -17,
        .normalize_input = true,
        .rtp_keepalive = true,
        .max_num_frames_to_mix = 12,
        .normalize_mixing_result_by_square_root = true,
        .limit.frame_buffer_max = 34,
        .limit.streams_per_sender = 17,
    };

    msg = ov_mixer_msg_configure(config);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_CONFIGURE));
    par = ov_value_api_get_parameter(msg);
    testrun(10 == ov_value_object_count(par));
    testrun(4 == ov_value_object_count(ov_value_object_get(par, OV_KEY_VAD)));
    testrun(8 == ov_value_object_count(ov_value_object_get(par, OV_KEY_AGC)));
    testrun(48000 == ov_value_get_number(
                         ov_value_object_get(par, OV_KEY_SAMPLE_RATE_HERTZ)));
    testrun(-17 == ov_value_get_number(
                       ov_value_object_get(par, OV_KEY_COMFORT_NOISE)));
    testrun(12 == ov_value_get_number(
                      ov_value_object_get(par, OV_KEY_MAX_NUM_FRAMES)));
    testrun(34 == ov_value_get_number(
                      ov_value_object_get(par, OV_KEY_FRAME_BUFFER)));
    testrun(17 == ov_value_get_number(
                      ov_value_object_get(par, OV_KEY_STREAMS_PER_SENDER)));
    testrun(ov_value_is_true(ov_value_object_get(par, OV_KEY_NORMALIZE_INPUT)));
    testrun(ov_value_is_true(ov_value_object_get(par, OV_KEY_RTP_KEEPALIVE)));
    testrun(ov_value_is_true(ov_value_object_get(par, OV_KEY_ROOT_MIX)));
    testrun(ov_value_is_true(
        ov_value_pointer_get(par, "/" OV_KEY_VAD "/" OV_KEY_ENABLED)));

    ov_mixer_config out = ov_mixer_msg_configure_from_value(msg);
    testrun(1234 == out.vad.zero_crossings_rate_threshold_hertz);
    testrun(-40.5 == out.vad.powerlevel_density_threshold_db);
    testrun(out.drop_no_va);
    testrun(out.agc.enabled);
    testrun(-23.5 == out.agc.target_level_dbfs);
    testrun(-6 == out.agc.min_gain_db);
    testrun(15 == out.agc.max_gain_db);
    testrun(-45 == out.agc.noise_gate_dbfs);
    testrun(20 == out.agc.attack_ms);
    testrun(500 == out.agc.release_ms);
    testrun(out.incoming_vad);
    testrun(48000 == out.samplerate_hz);
    testrun(-17 == out.comfort_noise_max_amplitude);
    testrun(out.normalize_input);
    testrun(out.rtp_keepalive);
    testrun(12 == out.max_num_frames_to_mix);
    testrun(out.normalize_mixing_result_by_square_root);
    testrun(34 == out.limit.frame_buffer_max);
    testrun(17 == out.limit.streams_per_sender);

    // the parameter as config: below "mixer", or as they are
    ov_value *copy = NULL;
    testrun(ov_value_copy((void **)&copy, par));
    out = ov_mixer_config_from_value(copy);
    testrun(48000 == out.samplerate_hz);
    testrun(out.rtp_keepalive);
    testrun(34 == out.limit.frame_buffer_max);
    testrun(17 == out.limit.streams_per_sender);

    ov_value *file = ov_value_object();
    testrun(ov_value_object_set(file, "mixer", copy));
    testrun(ov_value_object_set(file, OV_KEY_SAMPLE_RATE_HERTZ,
                                ov_value_number(8000)));
    out = ov_mixer_config_from_value(file);
    testrun(48000 == out.samplerate_hz);
    testrun(1234 == out.vad.zero_crossings_rate_threshold_hertz);
    testrun(out.incoming_vad);
    testrun(-17 == out.comfort_noise_max_amplitude);
    file = ov_value_free(file);

    out = ov_mixer_config_from_value(NULL);
    testrun(0 == out.samplerate_hz);
    testrun(!out.incoming_vad);

    // not the event configure: no config
    testrun(ov_value_api_set_event(msg, "other"));
    out = ov_mixer_msg_configure_from_value(msg);
    testrun(0 == out.samplerate_hz);
    testrun(!out.incoming_vad);
    testrun(!out.rtp_keepalive);
    testrun(0 == out.limit.frame_buffer_max);

    // no parameter: no config
    testrun(ov_value_api_set_event(msg, OV_KEY_CONFIGURE));
    testrun(ov_value_object_del(msg, OV_VALUE_API_KEY_PARAMETER));
    out = ov_mixer_msg_configure_from_value(msg);
    testrun(0 == out.samplerate_hz);
    out = ov_mixer_msg_configure_from_value(NULL);
    testrun(0 == out.samplerate_hz);
    msg = ov_value_free(msg);

    // all switched off
    msg = ov_mixer_msg_configure((ov_mixer_config){0});
    testrun(msg);
    par = ov_value_api_get_parameter(msg);
    testrun(ov_value_is_false(
        ov_value_object_get(par, OV_KEY_NORMALIZE_INPUT)));
    testrun(ov_value_is_false(ov_value_object_get(par, OV_KEY_RTP_KEEPALIVE)));
    testrun(ov_value_is_false(ov_value_object_get(par, OV_KEY_ROOT_MIX)));
    testrun(ov_value_is_false(
        ov_value_pointer_get(par, "/" OV_KEY_VAD "/" OV_KEY_ENABLED)));

    out = ov_mixer_msg_configure_from_value(msg);
    testrun(!out.incoming_vad);
    testrun(!out.agc.enabled);
    testrun(0 == out.agc.target_level_dbfs);
    testrun(!out.normalize_input);
    testrun(!out.rtp_keepalive);
    testrun(!out.normalize_mixing_result_by_square_root);
    testrun(0 == out.samplerate_hz);
    testrun(0 == out.comfort_noise_max_amplitude);
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_forward_and_volume(void) {

    ov_mixer_forward data = {
        .socket = {.type = UDP, .host = "127.0.0.1", .port = 12345},
        .ssrc = 4711,
        .payload_type = 100,
    };

    testrun(NULL == ov_mixer_msg_forward(NULL, data));

    ov_value *msg = ov_mixer_msg_forward("name", data);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_FORWARD));
    testrun(4 == ov_value_object_count(ov_value_api_get_parameter(msg)));
    testrun(0 == strcmp("name", ov_mixer_msg_acquire_get_username(msg)));

    ov_mixer_forward out = ov_mixer_msg_acquire_get_forward(msg);
    testrun(4711 == out.ssrc);
    testrun(100 == out.payload_type);
    testrun(12345 == out.socket.port);
    testrun(UDP == out.socket.type);
    testrun(0 == strcmp("127.0.0.1", out.socket.host));

    // the parameter without the message around them
    ov_value *par = NULL;
    testrun(ov_value_copy((void **)&par, ov_value_api_get_parameter(msg)));
    out = ov_mixer_msg_acquire_get_forward(par);
    testrun(4711 == out.ssrc);
    testrun(12345 == out.socket.port);
    testrun(0 == strcmp("name", ov_mixer_msg_acquire_get_username(par)));
    par = ov_value_free(par);
    msg = ov_value_free(msg);

    out = ov_mixer_msg_acquire_get_forward(NULL);
    testrun(0 == out.ssrc);
    testrun(0 == out.socket.port);
    testrun(NULL == ov_mixer_msg_acquire_get_username(NULL));

    testrun(NULL == ov_mixer_msg_acquire(NULL, data));
    testrun(NULL == ov_mixer_msg_release(NULL));
    testrun(NULL == ov_mixer_msg_leave(NULL));
    testrun(NULL == ov_mixer_msg_leave_from_value(NULL));

    // join needs a name and a host
    testrun(NULL == ov_mixer_msg_join((ov_mc_loop_data){0}));
    testrun(NULL == ov_mixer_msg_join((ov_mc_loop_data){.name = "loop"}));
    testrun(NULL == ov_mixer_msg_join(
                        (ov_mc_loop_data){.socket.host = "224.0.0.1"}));
    ov_mc_loop_data none = ov_mixer_msg_join_from_value(NULL);
    testrun(0 == none.name[0]);
    testrun(0 == none.socket.host[0]);

    /* volume */

    testrun(NULL == ov_mixer_msg_volume(NULL, 50));
    testrun(NULL == ov_mixer_msg_volume_get_name(NULL));
    testrun(0 == ov_mixer_msg_volume_get_volume(NULL));

    msg = ov_mixer_msg_volume("loop", 50);
    testrun(msg);
    testrun(ov_value_api_event_is(msg, OV_KEY_VOLUME));
    testrun(2 == ov_value_object_count(ov_value_api_get_parameter(msg)));
    testrun(0 == strcmp("loop", ov_mixer_msg_volume_get_name(msg)));
    testrun(50 == ov_mixer_msg_volume_get_volume(msg));

    // the parameter without the message around them
    testrun(ov_value_copy((void **)&par, ov_value_api_get_parameter(msg)));
    testrun(0 == strcmp("loop", ov_mixer_msg_volume_get_name(par)));
    testrun(50 == ov_mixer_msg_volume_get_volume(par));

    // a volume is 0 ... 100, whatever the message says
    const struct {
        double in;
        uint8_t out;
    } volumes[] = {{0, 0},     {1, 1},     {99.9, 99}, {100, 100},
                   {101, 100}, {255, 100}, {1e30, 100}, {-1, 0},
                   {-1e30, 0}};

    for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); i++) {

        testrun(ov_value_object_set(par, OV_KEY_VOLUME,
                                    ov_value_number(volumes[i].in)));
        testrun(volumes[i].out == ov_mixer_msg_volume_get_volume(par));
    }

    testrun(ov_value_object_set(par, OV_KEY_VOLUME, ov_value_string("50")));
    testrun(0 == ov_mixer_msg_volume_get_volume(par));
    testrun(ov_value_object_del(par, OV_KEY_VOLUME));
    testrun(0 == ov_mixer_msg_volume_get_volume(par));
    testrun(ov_value_object_set(par, OV_KEY_LOOP, ov_value_number(1)));
    testrun(NULL == ov_mixer_msg_volume_get_name(par));

    par = ov_value_free(par);
    msg = ov_value_free(msg);

    msg = ov_mixer_msg_volume("loop", 255);
    testrun(msg);
    testrun(255 == ov_value_get_number(ov_value_pointer_get(
                       msg, "/" OV_KEY_PARAMETER "/" OV_KEY_VOLUME)));
    testrun(100 == ov_mixer_msg_volume_get_volume(msg));
    msg = ov_value_free(msg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_ignore(void) {

    uint32_t in[OV_MIXER_MSG_IGNORE_MAX + 1] = {0};
    uint32_t out[OV_MIXER_MSG_IGNORE_MAX] = {0};
    size_t count = 1;

    for (size_t i = 0; i <= OV_MIXER_MSG_IGNORE_MAX; i++)
        in[i] = UINT32_MAX - (uint32_t)i;

    // as many as there may be, over the wire
    ov_value *msg = ov_mixer_msg_ignore(in, OV_MIXER_MSG_IGNORE_MAX);
    testrun(ov_value_api_event_is(msg, "ignore"));

    char *string = ov_value_json_encode(msg);
    msg = ov_value_free(msg);
    testrun(string);
    testrun(strlen(string) < 16 * 1024);
    msg = ov_value_json_decode(string);
    string = ov_data_pointer_free(string);

    testrun(ov_mixer_msg_ignore_get_ssrcs(msg, out, &count));
    testrun(OV_MIXER_MSG_IGNORE_MAX == count);
    testrun(0 == memcmp(in, out, sizeof(out)));

    testrun(!ov_mixer_msg_ignore_get_ssrcs(NULL, out, &count));
    testrun(!ov_mixer_msg_ignore_get_ssrcs(msg, NULL, &count));
    testrun(!ov_mixer_msg_ignore_get_ssrcs(msg, out, NULL));
    msg = ov_value_free(msg);

    // none
    msg = ov_mixer_msg_ignore(NULL, 0);
    testrun(ov_value_is_array(ov_value_pointer_get(msg, "/parameter/ssrcs")));
    count = 1;
    testrun(ov_mixer_msg_ignore_get_ssrcs(msg, out, &count));
    testrun(0 == count);
    msg = ov_value_free(msg);

    // too many, one missing, or 0
    testrun(!ov_mixer_msg_ignore(in, OV_MIXER_MSG_IGNORE_MAX + 1));
    testrun(!ov_mixer_msg_ignore(NULL, 1));
    in[1] = 0;
    testrun(!ov_mixer_msg_ignore(in, 2));

    const char *invalid[] = {
        "{\"event\":\"ignore\"}",
        "{\"event\":\"ignore\",\"parameter\":{}}",
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":1}}",
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":[1,\"2\"]}}",
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":[0]}}",
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":[-1]}}",
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":[1.5]}}",
        "{\"event\":\"ignore\",\"parameter\":{\"ssrcs\":[4294967296]}}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        msg = ov_value_json_decode(invalid[i]);
        testrun(msg);
        testrun(!ov_mixer_msg_ignore_get_ssrcs(msg, out, &count));
        testrun(0 == count);
        msg = ov_value_free(msg);
    }

    msg = ov_value_array();
    for (size_t i = 0; i <= OV_MIXER_MSG_IGNORE_MAX; i++)
        testrun(ov_value_array_push(msg, ov_value_number(1)));
    ov_value *parameter = ov_value_object();
    testrun(ov_value_object_set(parameter, "ssrcs", msg));
    testrun(!ov_mixer_msg_ignore_get_ssrcs(parameter, out, &count));
    parameter = ov_value_free(parameter);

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

    testrun_test(test_ov_mixer_msg_acquire);
    testrun_test(test_ov_mixer_msg_acquire_get_username);
    testrun_test(check_message_without_parameter);
    testrun_test(test_ov_mixer_msg_acquire_get_forward);
    testrun_test(test_ov_mixer_msg_numbers);

    testrun_test(test_ov_mixer_msg_join);
    testrun_test(test_ov_mixer_msg_join_from_value);

    testrun_test(test_ov_mixer_msg_leave);
    testrun_test(test_ov_mixer_msg_leave_from_value);

    testrun_test(test_ov_mixer_msg_shutdown);
    testrun_test(test_ov_mixer_msg_release);
    testrun_test(test_ov_mixer_msg_state);
    testrun_test(check_register_and_configure);
    testrun_test(check_forward_and_volume);
    testrun_test(check_ignore);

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
