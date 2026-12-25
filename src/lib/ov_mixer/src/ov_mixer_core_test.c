/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_core_test.c
        @author         Markus Töpfer

        @date           2023-01-21


        ------------------------------------------------------------------------
*/
#include "ov_mixer_core.c"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <ov_test/ov_test_multicast.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_test/testrun.h>
#include <poll.h>

/* The stream of an SSRC, created if there is none (no takeover) */
static RtpStream *rtp_stream_for_ssrc(ov_mixer_core *self, uint32_t ssrc,
                                      const sender_id *from) {

    return rtp_stream_create(self, ssrc, from, false);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_mixer_core_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));
    testrun(core->loops);
    testrun(core->frame_buffer);
    testrun(core->codec.factory);
    testrun(core->codec.codecs);
    testrun(core->comfort_noise_32bit);
    testrun(-1 == core->socket);

    testrun(NULL == ov_mixer_core_free(core));

    // Comfort noise levels above full scale are clipped to it, levels too
    // low to yield an amplitude give silence
    testrun(INT16_MAX == get_max_amplitude(10));
    testrun(INT16_MAX == get_max_amplitude(0));
    testrun(0 == get_max_amplitude(-1000));
    testrun(0 == get_max_amplitude(NAN));

    // levels above 0 dB were full scale noise: refused
    int16_t refused[] = {20, 1};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {

        config.mixer.comfort_noise_max_amplitude = refused[i];
        testrun(NULL == ov_mixer_core_create(config));
    }

    int16_t levels[] = {-1, -200};

    for (size_t i = 0; i < sizeof(levels) / sizeof(levels[0]); ++i) {

        config.mixer.comfort_noise_max_amplitude = levels[i];
        core = ov_mixer_core_create(config);
        testrun(core);
        testrun(core->comfort_noise_32bit);
        testrun(core->config.mixer.comfort_noise_max_amplitude >= 0);

        if (-100 > levels[i]) {
            // Silence
            int32_t const *noise =
                (int32_t const *)core->comfort_noise_32bit->start;
            for (size_t n = 0;
                 n < core->comfort_noise_32bit->length / sizeof(int32_t); ++n) {
                testrun(0 == noise[n]);
            }
        }

        testrun(NULL == ov_mixer_core_free(core));
    }

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_free(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(ov_mixer_core_set_name(core, "username"));
    testrun(ov_mixer_core_set_forward(
        core, (ov_mixer_forward){.ssrc = 12345,
                                         .payload_type = 1,
                                         .socket.host = "127.0.0.1",
                                         .socket.port = 12345,
                                         .socket.type = UDP}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1",
                                                    .volume = 50}));

    testrun(ov_mixer_core_set_volume(core, "loop1", 100));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_cast(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    for (size_t i = 0; i < 0xffff; i++) {

        core->magic_bytes = i;

        if (i == OV_MIXER_CORE_MAGIC_BYTES) {
            testrun(ov_mixer_core_cast(core));
        } else {
            testrun(!ov_mixer_core_cast(core));
        }
    }

    core->magic_bytes = OV_MIXER_CORE_MAGIC_BYTES;

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_reconfigure(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(ov_mixer_core_reconfigure(core, (ov_mixer_config){0}));

    testrun(0 != core->mix_timer);
    testrun(NULL != core->comfort_noise_32bit);

    // A level above full scale is refused, the config kept
    int16_t amplitude = core->config.mixer.comfort_noise_max_amplitude;
    testrun(!ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.comfort_noise_max_amplitude = 30}));
    testrun(NULL != core->comfort_noise_32bit);
    testrun(amplitude == core->config.mixer.comfort_noise_max_amplitude);

    // just below 0 dB is fine
    testrun(ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.comfort_noise_max_amplitude = -1}));
    testrun(0 < core->config.mixer.comfort_noise_max_amplitude);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_set_name(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(ov_mixer_core_set_name(core, "username"));
    testrun(0 == strcmp("username", ov_mixer_core_get_name(core)));
    testrun(0 == strcmp("username", core->name));

    // check override
    testrun(ov_mixer_core_set_name(core, "name"));
    testrun(0 == strcmp("name", ov_mixer_core_get_name(core)));
    testrun(0 == strcmp("name", core->name));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_get_name(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(NULL == ov_mixer_core_get_name(core));

    testrun(ov_mixer_core_set_name(core, "username"));
    testrun(0 == strcmp("username", ov_mixer_core_get_name(core)));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_forward_data_is_valid(void) {

    ov_mixer_forward data = {0};

    testrun(!ov_mixer_core_forward_data_is_valid(&data));

    data = (ov_mixer_forward){.ssrc = 12345,
                                      .payload_type = 1,
                                      .socket.host = "127.0.0.1",
                                      .socket.port = 12345,
                                      .socket.type = UDP};

    testrun(ov_mixer_core_forward_data_is_valid(&data));

    data = (ov_mixer_forward){.ssrc = 0,
                                      .payload_type = 1,
                                      .socket.host = "127.0.0.1",
                                      .socket.port = 12345,
                                      .socket.type = UDP};

    testrun(!ov_mixer_core_forward_data_is_valid(&data));

    data = (ov_mixer_forward){
        .ssrc = 12345, .socket.port = 12345, .socket.type = UDP};

    testrun(!ov_mixer_core_forward_data_is_valid(&data));

    data = (ov_mixer_forward){.ssrc = 12345,
                                      .payload_type = 1,
                                      .socket.host = "127.0.0.1",
                                      .socket.port = 0,
                                      .socket.type = UDP};

    testrun(!ov_mixer_core_forward_data_is_valid(&data));

    data = (ov_mixer_forward){.ssrc = 12345,
                                      .payload_type = 1,
                                      .socket.host = "127.0.0.1",
                                      .socket.port = 12345,
                                      .socket.type = TCP};

    testrun(!ov_mixer_core_forward_data_is_valid(&data));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_set_forward(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    ov_mixer_forward data = {0};

    testrun(!ov_mixer_core_set_forward(core, data));

    data = (ov_mixer_forward){.ssrc = 12345,
                                      .payload_type = 1,
                                      .socket.host = "127.0.0.1",
                                      .socket.port = 12345,
                                      .socket.type = UDP};

    testrun(ov_mixer_core_set_forward(core, data));

    testrun(12345 == core->forward.ssrc);
    testrun(12345 == core->forward.socket.port);
    testrun(0 == strcmp(core->forward.socket.host, "127.0.0.1"));
    testrun(-1 != core->socket);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_get_forward(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    ov_mixer_forward data =
        (ov_mixer_forward){.ssrc = 12345,
                                   .payload_type = 1,
                                   .socket.host = "127.0.0.1",
                                   .socket.port = 12345,
                                   .socket.type = UDP};

    testrun(ov_mixer_core_set_forward(core, data));

    data = ov_mixer_core_get_forward(core);

    testrun(12345 == data.ssrc);
    testrun(12345 == data.socket.port);
    testrun(0 == strcmp(data.socket.host, "127.0.0.1"));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_join(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(!ov_mixer_core_join(
        core, (ov_mc_loop_data){.socket.host = "229.0.0.1"}));

    testrun(!ov_mixer_core_join(core, (ov_mc_loop_data){.name = "loop1"}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1"}));

    testrun(1 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.2",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop2"}));

    testrun(2 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(ov_dict_get(core->loops, "loop2"));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.3",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop3"}));

    testrun(3 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(ov_dict_get(core->loops, "loop2"));
    testrun(ov_dict_get(core->loops, "loop3"));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_leave(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1"}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.2",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop2"}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.3",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop3"}));

    testrun(3 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(ov_dict_get(core->loops, "loop2"));
    testrun(ov_dict_get(core->loops, "loop3"));

    testrun(ov_mixer_core_leave(core, "loop4"));
    testrun(ov_mixer_core_leave(core, "unknown"));

    testrun(3 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(ov_dict_get(core->loops, "loop2"));
    testrun(ov_dict_get(core->loops, "loop3"));

    testrun(ov_mixer_core_leave(core, "loop2"));

    testrun(2 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(!ov_dict_get(core->loops, "loop2"));
    testrun(ov_dict_get(core->loops, "loop3"));

    testrun(ov_mixer_core_leave(core, "loop3"));

    testrun(1 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(!ov_dict_get(core->loops, "loop2"));
    testrun(!ov_dict_get(core->loops, "loop3"));

    testrun(ov_mixer_core_leave(core, "loop1"));
    testrun(0 == ov_dict_count(core->loops));
    testrun(!ov_dict_get(core->loops, "loop1"));
    testrun(!ov_dict_get(core->loops, "loop2"));
    testrun(!ov_dict_get(core->loops, "loop3"));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_release(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(ov_mixer_core_release(core));
    testrun(0 == ov_dict_count(core->loops));
    testrun(NULL == core->name);

    ov_mixer_forward data = ov_mixer_core_get_forward(core);

    testrun(0 == data.ssrc);
    testrun(0 == data.socket.port);
    testrun(0 == data.socket.host[0]);

    testrun(ov_mixer_core_set_name(core, "username"));

    data = (ov_mixer_forward){.ssrc = 12345,
                                      .payload_type = 1,
                                      .socket.host = "127.0.0.1",
                                      .socket.port = 12345,
                                      .socket.type = UDP};

    testrun(ov_mixer_core_set_forward(core, data));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1"}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.2",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop2"}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.3",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop3"}));

    testrun(3 == ov_dict_count(core->loops));
    testrun(ov_dict_get(core->loops, "loop1"));
    testrun(ov_dict_get(core->loops, "loop2"));
    testrun(ov_dict_get(core->loops, "loop3"));

    testrun(ov_mixer_core_release(core));
    testrun(0 == ov_dict_count(core->loops));
    testrun(NULL == core->name);

    data = ov_mixer_core_get_forward(core);

    testrun(0 == data.ssrc);
    testrun(0 == data.socket.port);
    testrun(0 == data.socket.host[0]);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_set_volume(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(!ov_mixer_core_set_volume(core, "loop1", 20));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1"}));

    testrun(ov_mixer_core_set_volume(core, "loop1", 20));
    ov_mixer_loop *l = ov_dict_get(core->loops, "loop1");
    testrun(20 == ov_mixer_loop_get_volume(l));

    testrun(ov_mixer_core_set_volume(core, "loop1", 30));
    testrun(30 == ov_mixer_loop_get_volume(l));

    testrun(ov_mixer_core_set_volume(core, "loop1", 101));
    testrun(100 == ov_mixer_loop_get_volume(l));

    testrun(ov_mixer_core_set_volume(core, "loop1", 255));
    testrun(100 == ov_mixer_loop_get_volume(l));

    testrun(ov_mixer_core_set_volume(core, "loop1", 0));
    testrun(0 == ov_mixer_loop_get_volume(l));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_get_volume(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    testrun(0 == ov_mixer_core_get_volume(core, "loop1"));
    testrun(!ov_mixer_core_set_volume(core, "loop1", 20));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1"}));

    testrun(ov_mixer_core_set_volume(core, "loop1", 20));
    ov_mixer_loop *l = ov_dict_get(core->loops, "loop1");
    testrun(20 == ov_mixer_loop_get_volume(l));
    testrun(20 == ov_mixer_core_get_volume(core, "loop1"));

    testrun(ov_mixer_core_set_volume(core, "loop1", 30));
    testrun(30 == ov_mixer_loop_get_volume(l));
    testrun(30 == ov_mixer_core_get_volume(core, "loop1"));

    testrun(ov_mixer_core_set_volume(core, "loop1", 101));
    testrun(100 == ov_mixer_loop_get_volume(l));
    testrun(100 == ov_mixer_core_get_volume(core, "loop1"));

    testrun(ov_mixer_core_set_volume(core, "loop1", 255));
    testrun(100 == ov_mixer_loop_get_volume(l));
    testrun(100 == ov_mixer_core_get_volume(core, "loop1"));

    testrun(ov_mixer_core_set_volume(core, "loop1", 0));
    testrun(0 == ov_mixer_loop_get_volume(l));
    testrun(0 == ov_mixer_core_get_volume(core, "loop1"));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_mixer_core_state(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    testrun(loop);

    ov_mixer_core_config config = (ov_mixer_core_config){.loop = loop};

    ov_mixer_core *core = ov_mixer_core_create(config);
    testrun(core);
    testrun(ov_mixer_core_cast(core));

    ov_value *state = ov_mixer_core_state(core);
    ov_value_dump(stdout, state);
    state = ov_value_free(state);

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop1"}));

    testrun(ov_mixer_core_join(core,
                                  (ov_mc_loop_data){.socket.host = "229.0.0.2",
                                                    .socket.port = 12345,
                                                    .socket.type = UDP,
                                                    .name = "loop3"}));

    testrun(ov_mixer_core_set_volume(core, "loop1", 20));

    state = ov_mixer_core_state(core);
    ov_value_dump(stdout, state);
    state = ov_value_free(state);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

/*
 *      ------------------------------------------------------------------------
 *
 *      REGRESSION TESTS
 *
 *      ------------------------------------------------------------------------
 */

static ov_event_loop *test_loop(void) {

    return ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
}

/*----------------------------------------------------------------------------*/

static void run_loop_usecs(ov_event_loop *loop, uint64_t usecs) {

    uint64_t end = ov_time_get_current_time_usecs() + usecs;

    while (ov_time_get_current_time_usecs() < end)
        loop->run(loop, 1000);
}

/*----------------------------------------------------------------------------*/

static ov_mixer_forward forward_to(const char *host, uint16_t port) {

    ov_mixer_forward forward = {.ssrc = 12345,
                                        .payload_type = 100,
                                        .socket.port = port,
                                        .socket.type = UDP};

    strncpy(forward.socket.host, host, sizeof(forward.socket.host) - 1);
    return forward;
}

/*----------------------------------------------------------------------------*/

static ov_rtp_frame *opus_frame(ov_codec *encoder, size_t samples,
                                uint32_t ssrc, uint16_t seq, uint8_t volume) {

    int16_t pcm[3 * FRAME_SAMPLES] = {0};
    uint8_t encoded[4000] = {0};

    for (size_t i = 0; i < samples; ++i) {
        pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 400 * i / 48000.0));
    }

    int32_t bytes =
        ov_codec_encode(encoder, (uint8_t *)pcm, samples * sizeof(int16_t),
                        encoded, sizeof(encoded));

    if (bytes <= 0)
        return NULL;

    ov_rtp_frame_expansion exp = {.version = RTP_VERSION_2,
                                  .payload_type = volume,
                                  .sequence_number = seq,
                                  .timestamp = seq * samples,
                                  .ssrc = ssrc,
                                  .payload.length = (size_t)bytes,
                                  .payload.data = encoded};

    return ov_rtp_frame_encode(&exp);
}

/*----------------------------------------------------------------------------*/

/* The stream of a frame is created when it comes in (stream_for_frame): only
 * frames of a stream are mixed */
static ov_rtp_frame *received(ov_mixer_core *core, ov_rtp_frame *frame) {

    if (frame) rtp_stream_for_ssrc(core, frame->expanded.ssrc, NULL);
    return frame;
}

/*----------------------------------------------------------------------------*/

int check_free_with_timer_and_forward(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    testrun(ov_mixer_core_set_forward(core, forward_to("127.0.0.1", 40000)));

    int fd = core->socket;
    testrun(-1 != fd);

    /* The mix timer was kept: 20 ms later it called the freed mixer, the
     * forward socket stayed open and set at the loop */

    testrun(NULL == ov_mixer_core_free(core));
    testrun(-1 == fcntl(fd, F_GETFD));

    run_loop_usecs(loop, 100000);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_frames_of_other_length(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 99, 0);
    testrun(encoder);

    /* Only frames of 20 ms were mixed: 10 ms frames are collected up to
     * 20 ms. Without the next one in the buffer, nothing is mixed yet. */

    ov_rtp_frame *frame =
        received(core, opus_frame(encoder, FRAME_SAMPLES / 2, 1, 1, 100));
    testrun(frame);
    testrun(NULL == frame_data_extract(core, frame));
    frame = ov_rtp_frame_free(frame);

    frame = received(core, opus_frame(encoder, FRAME_SAMPLES / 2, 1, 2, 100));
    ov_frame_data *data = frame_data_extract(core, frame);
    testrun(data);
    testrun(1 == data->ssid);
    testrun(FRAME_SAMPLES == data->num_samples);
    data = ov_frame_data_free(data);
    frame = ov_rtp_frame_free(frame);

    frame = received(core, opus_frame(encoder, FRAME_SAMPLES, 2, 1, 100));
    testrun(frame);

    data = frame_data_extract(core, frame);
    testrun(data);
    testrun(FRAME_SAMPLES == data->num_samples);

    data = ov_frame_data_free(data);
    frame = ov_rtp_frame_free(frame);
    encoder = ov_codec_free(encoder);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One mix: the number of streams mixed, their SSRCs in ssrcs. 0 if a
 * frame is not of the length of the mix. */
static size_t mix_once(ov_mixer_core *core, uint32_t *ssrcs, size_t max) {

    ov_list *frames =
        ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
    ov_frame_data_list *list = ov_frame_data_list_create(8);

    extract_frame_data(core, list, frames);

    size_t found = 0;

    for (size_t i = 0; i < list->capacity; i++) {

        if (!list->frames[i])
            continue;

        if (FRAME_SAMPLES != list->frames[i]->num_samples)
            return 0;

        if (found < max)
            ssrcs[found] = list->frames[i]->ssid;

        found++;
    }

    ov_frame_data_list_free(list);
    frame_list_free(frames);
    return found;
}

/*----------------------------------------------------------------------------*/

static bool to_buffer(ov_mixer_core *core, ov_codec *encoder, size_t samples,
                      uint32_t ssrc, uint16_t seq) {

    ov_rtp_frame *frame =
        received(core, opus_frame(encoder, samples, ssrc, seq, 100));
    if (!frame)
        return false;

    frame = ov_rtp_frame_buffer_add(core->frame_buffer, frame);
    bool added = (NULL == frame);
    ov_rtp_frame_free(frame);
    return added;
}

/*----------------------------------------------------------------------------*/

/* Frames of 10, 40 and 60 ms are mixed in pieces of 20 ms each 20 ms: the
 * decode buffer held 20 ms, other frames were silent. */
int check_frames_of_10_40_60_ms(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    // the lengths only: no frame waits
    ov_rtp_frame_buffer_free(core->frame_buffer);
    core->frame_buffer = ov_rtp_frame_buffer_create(
        (ov_rtp_frame_buffer_config){.num_frames_to_buffer_per_stream = 10});

    ov_codec *encoder[3] = {0};
    for (size_t i = 0; i < 3; i++) {
        encoder[i] = ov_codec_factory_get_codec(core->codec.factory,
                                                ov_codec_opus_id(), 1, 0);
        testrun(encoder[i]);
    }

    uint32_t ssrcs[4] = {0};

    // 10 ms (SSRC 1): two each mix, 40 ms (SSRC 2): one each other mix,
    // 60 ms (SSRC 3): one each third mix
    uint16_t seq[3] = {1, 1, 1};

    for (size_t mix = 0; mix < 11; mix++) {

        testrun(to_buffer(core, encoder[0], FRAME_SAMPLES / 2, 1, seq[0]++));
        testrun(to_buffer(core, encoder[0], FRAME_SAMPLES / 2, 1, seq[0]++));

        if (0 == mix % 2)
            testrun(
                to_buffer(core, encoder[1], 2 * FRAME_SAMPLES, 2, seq[1]++));

        if (0 == mix % 3)
            testrun(
                to_buffer(core, encoder[2], 3 * FRAME_SAMPLES, 3, seq[2]++));

        testrun(3 == mix_once(core, ssrcs, 4));

        RtpStream *stream =
            ov_dict_get(core->codec.codecs, (void *)(intptr_t)1);
        testrun(stream && (0 == stream->pending_samples));
    }

    // the rest of the last long frames, without a frame of their streams
    // (SSRC 1 is concealed), and all of them are faded out then
    for (size_t i = 0; i <= CONCEALED_MAX; i++)
        testrun(((i < CONCEALED_MAX) ? 3 : 2) == mix_once(core, ssrcs, 4));

    testrun(0 == mix_once(core, ssrcs, 4));

    // a mix of nothing but pending PCM is no comfort noise
    testrun(to_buffer(core, encoder[1], 2 * FRAME_SAMPLES, 2, seq[1]++));
    testrun(1 == mix_once(core, ssrcs, 4));

    ov_frame_data_list *used = NULL;
    ov_list *none = ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
    testrun(0 == ov_list_count(none));
    ov_buffer *mixed = mix_frames(core, none, &used);
    testrun(mixed);
    mixed = ov_buffer_free(mixed);
    used = ov_frame_data_list_free(used);
    frame_list_free(none);

    for (size_t i = 0; i < 3; i++)
        encoder[i] = ov_codec_free(encoder[i]);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Level of the next mix, < 0 if nothing was mixed. *step is the largest one
 * between two samples, also to the mix before. */
static double mix_level(ov_mixer_core *core, int32_t *last, int32_t *step) {

    ov_frame_data_list *used = NULL;
    ov_list *frames = ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
    ov_buffer *mixed = mix_frames(core, frames, &used);
    ++core->output.sequence_number;

    frame_list_free(frames);
    ov_frame_data_list_free(used);
    if (!mixed) return -1;

    const int32_t *pcm = (const int32_t *)mixed->start;
    double sum = 0;
    *step = 0;

    for (size_t i = 0; i < FRAME_SAMPLES; i++) {
        *step = OV_MAX(*step, abs(pcm[i] - *last));
        *last = pcm[i];
        sum += (double)pcm[i] * pcm[i];
    }

    ov_buffer_free(mixed);
    return sqrt(sum / FRAME_SAMPLES);
}

/* A tone without a step from frame to frame: 400 Hz are 8 periods in 20 ms.
 * The frames of the gap are lost, or there but not to be decoded (corrupt). */
static int conceal_gap(bool fec, size_t lost, bool corrupt) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_value *par = ov_value_json_decode(
        fec ? "{\"inband_fec\":true,\"packet_loss_percent\":30}" : "{}");
    ov_codec *encoder = ov_codec_factory_get_codec(
        core->codec.factory, ov_codec_opus_id(), 1, par);
    testrun(encoder);
    par = ov_value_free(par);

    const uint16_t first = 65530; // the sequence numbers wrap
    const size_t gap = 12;

    int32_t last = 0;
    int32_t step = 0;

    // the first one waits for the second
    testrun(to_buffer(core, encoder, FRAME_SAMPLES, 1, first));
    testrun(0 > mix_level(core, &last, &step));

    double before = 0;

    for (size_t i = 1; i < 30; i++) {

        ov_rtp_frame *frame = received(
            core, opus_frame(encoder, FRAME_SAMPLES, 1,
                             (uint16_t)(first + i), 100));
        testrun(frame);

        const bool in_gap = (i >= gap) && (i < gap + lost);

        if (in_gap && corrupt) {
            // code 3 with no frame: not a packet of Opus (RFC 6716 3.4 R5)
            testrun(2 <= frame->expanded.payload.length);
            frame->expanded.payload.data[0] = 0x03;
            frame->expanded.payload.data[1] = 0x00;
            frame->expanded.payload.length = 2;
        }

        if (!in_gap || corrupt)
            frame = ov_rtp_frame_buffer_add(core->frame_buffer, frame);

        frame = ov_rtp_frame_free(frame);

        double level = mix_level(core, &last, &step);

        /* No mix without the stream. (8000 * 2 * pi * 400 / 48000 = 419 is the
         * step of the tone itself) */
        testrun(0 < level);

        if (i == gap - 1) before = level;

        // i - 1 is played, as the first one waited
        if (i == gap + 1) testrun(level > 0.7 * before);
        if (i >= gap) testrun(step < 1500);

        // the decoder and the delay are the ones of before
        if (i > gap + lost + 4) {
            testrun(level > 0.8 * before);
            RtpStream *stream =
                ov_dict_get(core->codec.codecs, (void *)(intptr_t)1);
            testrun((uint16_t)(first + i - 1) ==
                    stream->pending_sequence_number);
            testrun(0 == stream->pending_samples);
        }
    }

    // the speaker stops: the last one buffered, then faded out
    testrun(0 < mix_level(core, &last, &step));
    double level = before;

    for (size_t i = 0; i < CONCEALED_MAX; i++) {
        double now = mix_level(core, &last, &step);
        testrun((0 <= now) && (now <= 1.1 * level));
        level = now;
    }

    testrun(abs(last) < 50);
    testrun(0 > mix_level(core, &last, &step));

    encoder = ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

int check_lost_frames_are_concealed(void) {

    testrun(0 < conceal_gap(false, 1, false));
    testrun(0 < conceal_gap(false, 2, false));
    testrun(0 < conceal_gap(true, 1, false));
    testrun(0 < conceal_gap(true, 2, false));
    return testrun_log_success();
}

/* A frame which cannot be decoded is concealed as one which is lost */
int check_corrupt_frames_are_concealed(void) {

    testrun(0 < conceal_gap(false, 1, true));
    testrun(0 < conceal_gap(false, 2, true));
    testrun(0 < conceal_gap(true, 1, true));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Fallback concealment must advance the Opus decoder's sequence number so the
 * next frame does not trigger a second walk_through_gap() concealment, and
 * concealing with `next` must not double-count pending_sequence_number +
 * concealed on a subsequent conceal. */
static int check_conceal_advances_codec_seq(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    ov_codec *ref_dec = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 2, 0);
    testrun(encoder && ref_dec);

    ov_rtp_frame *f1 =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 1, 100));
    ov_rtp_frame *f2 =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 2, 100));
    ov_rtp_frame *f3 =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 3, 100));
    ov_rtp_frame *f4 =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 4, 100));
    testrun(f1 && f2 && f3 && f4);

    // Feed reference decoder: frames 1, 2, conceal 3 once, then decode 4
    int16_t ref_pcm[FRAME_SAMPLES] = {0};
    testrun(0 < ov_codec_decode(ref_dec, 1, f1->expanded.payload.data,
                                f1->expanded.payload.length,
                                (uint8_t *)ref_pcm, sizeof(ref_pcm)));
    testrun(0 < ov_codec_decode(ref_dec, 2, f2->expanded.payload.data,
                                f2->expanded.payload.length,
                                (uint8_t *)ref_pcm, sizeof(ref_pcm)));
    testrun(0 < ov_codec_decode(ref_dec, 3, NULL, 0,
                                (uint8_t *)ref_pcm, sizeof(ref_pcm)));
    testrun(0 < ov_codec_decode(ref_dec, 4, f4->expanded.payload.data,
                                f4->expanded.payload.length,
                                (uint8_t *)ref_pcm, sizeof(ref_pcm)));

    // Mixer receives 1, 2 (drop 3), conceals 3 with no `next` in buffer yet
    uint32_t ssrcs[4] = {0};
    testrun(NULL == ov_rtp_frame_buffer_add(core->frame_buffer, f1));
    testrun(NULL == ov_rtp_frame_buffer_add(core->frame_buffer, f2));
    f3 = ov_rtp_frame_free(f3);

    testrun(1 == mix_once(core, ssrcs, 4)); // plays 1
    testrun(1 == mix_once(core, ssrcs, 4)); // plays 2
    testrun(1 == mix_once(core, ssrcs, 4)); // conceals 3 (fallback path)

    RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)(intptr_t)1);
    testrun(stream);
    testrun(1 == stream->concealed);
    testrun(2 == stream->pending_sequence_number);

    // Now frame 4 arrives: must match ref_pcm bit-for-bit (no double PLC)
    testrun(NULL == ov_rtp_frame_buffer_add(core->frame_buffer, f4));
    testrun(1 == mix_once(core, ssrcs, 4)); // plays 4
    testrun(0 == memcmp(core->decoded, ref_pcm, sizeof(ref_pcm)));

    // Verify `next != NULL` path does not bump pending_sequence_number while
    // incrementing concealed (preventing double-counting on next conceal).
    ov_rtp_frame *f5 =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 5, 100));
    ov_rtp_frame *f6 =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 6, 100));
    testrun(f5 && f6);
    f5 = ov_rtp_frame_free(f5);
    testrun(NULL == ov_rtp_frame_buffer_add(core->frame_buffer, f6));

    testrun(1 == mix_once(core, ssrcs, 4)); // conceals 5 using f6
    testrun(1 == stream->concealed);
    testrun(4 == stream->pending_sequence_number);

    testrun(1 == mix_once(core, ssrcs, 4)); // plays 6
    testrun(0 == stream->concealed);
    testrun(6 == stream->pending_sequence_number);

    ref_dec = ov_codec_free(ref_dec);
    encoder = ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Muted and silent streams are not concealed, a late frame is played */
/* Frames of 80 ms and more without voice, which are dropped, and then one which
 * cannot be decoded: the mix was filled up to 20 ms, although more than that
 * was pending, with a negative number of samples (found by the fuzzer) */
int check_corrupt_frame_after_long_silence(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_config config = {.incoming_vad = true,
                              .drop_no_va = true,
                              // nothing is voice
                              .vad.zero_crossings_rate_threshold_hertz = 1,
                              .vad.powerlevel_density_threshold_db = 0};

    ov_mixer_core *core = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop, .mixer = config});
    testrun(core);

    ov_rtp_frame_buffer_free(core->frame_buffer);
    core->frame_buffer = ov_rtp_frame_buffer_create(
        (ov_rtp_frame_buffer_config){.num_frames_to_buffer_per_stream = 10});

    // code 3, 6 frames of 20 ms (CELT, fullband, mono) without data: 120 ms
    uint8_t silence[] = {(31 << 3) | 3, 6};
    // code 3 without its number of frames
    uint8_t corrupt[] = {(31 << 3) | 3};

    ov_rtp_frame_expansion exp = {.version = RTP_VERSION_2,
                                  .payload_type = 100,
                                  .sequence_number = 1,
                                  .timestamp = 1,
                                  .ssrc = 1,
                                  .payload.length = sizeof(silence),
                                  .payload.data = silence};

    uint32_t ssrcs[1] = {0};
    ov_rtp_frame *frame = received(core, ov_rtp_frame_encode(&exp));
    testrun(frame);
    testrun(!ov_rtp_frame_buffer_add(core->frame_buffer, frame));
    testrun(0 == mix_once(core, ssrcs, 1));

    RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)(intptr_t)1);
    testrun(stream && stream->heard);
    testrun(5 * FRAME_SAMPLES == stream->pending_samples);

    // each takes its 20 ms of what is pending, and conceals nothing
    for (size_t i = 4; i > 0; --i) {

        ++exp.sequence_number;
        ++exp.timestamp;
        exp.payload.data = corrupt;
        exp.payload.length = sizeof(corrupt);

        frame = received(core, ov_rtp_frame_encode(&exp));
        testrun(frame);
        testrun(!ov_rtp_frame_buffer_add(core->frame_buffer, frame));
        testrun(0 == mix_once(core, ssrcs, 1));
        testrun(i * FRAME_SAMPLES == stream->pending_samples);
        testrun(0 == stream->concealed);
    }

    testrun(!conceal(core, stream));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_late_and_muted_frames(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    uint32_t ssrcs[4] = {0};

    testrun(to_buffer(core, encoder, FRAME_SAMPLES, 1, 1));
    testrun(to_buffer(core, encoder, FRAME_SAMPLES, 1, 2));
    testrun(1 == mix_once(core, ssrcs, 4));
    testrun(1 == mix_once(core, ssrcs, 4));

    // 3 is late
    testrun(1 == mix_once(core, ssrcs, 4));
    RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)(intptr_t)1);
    testrun(1 == stream->concealed);
    testrun(2 == stream->pending_sequence_number);
    testrun(to_buffer(core, encoder, FRAME_SAMPLES, 1, 3));
    testrun(1 == mix_once(core, ssrcs, 4));
    testrun(0 == stream->concealed);
    testrun(3 == stream->pending_sequence_number);

    // muted
    ov_rtp_frame *frame =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 4, 0));
    testrun(NULL == ov_rtp_frame_buffer_add(core->frame_buffer, frame));
    mix_once(core, ssrcs, 4); // faded out, by the volume
    frame = received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 5, 0));
    testrun(NULL == ov_rtp_frame_buffer_add(core->frame_buffer, frame));
    testrun(0 == mix_once(core, ssrcs, 4));
    testrun(0 == mix_once(core, ssrcs, 4));

    encoder = ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What came faster than it was mixed is dropped: the delay is bounded */
int check_pending_is_bounded(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);

    // a 60 ms frame each mix: never more than one frame and one mix pending
    for (uint16_t seq = 1; seq < 10; seq++) {

        ov_rtp_frame *frame =
            received(core, opus_frame(encoder, 3 * FRAME_SAMPLES, 5, seq, 100));
        ov_frame_data *data = frame_data_extract(core, frame);
        testrun(data);
        data = ov_frame_data_free(data);
        frame = ov_rtp_frame_free(frame);

        RtpStream *stream =
            ov_dict_get(core->codec.codecs, (void *)(intptr_t)5);
        testrun(stream->pending_samples <= 3 * FRAME_SAMPLES);
    }

    // garbage is not decoded, the stream says so once
    uint8_t garbage[] = {0xff, 0xff, 0xff};
    ov_rtp_frame *frame = ov_rtp_frame_encode(&(ov_rtp_frame_expansion){
        .version = RTP_VERSION_2,
        .payload_type = 100,
        .sequence_number = 1,
        .ssrc = 6,
        .payload.data = garbage,
        .payload.length = sizeof(garbage)});
    testrun(received(core, frame));
    testrun(NULL == frame_data_extract(core, frame));
    RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)(intptr_t)6);
    testrun(stream && stream->undecodable_logged);
    frame = ov_rtp_frame_free(frame);

    encoder = ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool set_unused(const void *key, void *value, void *data) {

    UNUSED(key);
    UNUSED(data);

    ((RtpStream *)value)->last_used_secs = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool set_used(const void *key, void *value, void *data) {

    UNUSED(key);
    UNUSED(data);

    ((RtpStream *)value)->last_used_secs = now_secs();
    return true;
}

/*----------------------------------------------------------------------------*/

static sender_id sender_v4(uint32_t address) {

    sender_id id = {.family = 4};
    id.address[0] = (uint8_t)(address >> 24);
    id.address[1] = (uint8_t)(address >> 16);
    id.address[2] = (uint8_t)(address >> 8);
    id.address[3] = (uint8_t)address;
    return id;
}

/*----------------------------------------------------------------------------*/

static size_t streams_of(ov_mixer_core *core, const sender_id *id) {

    core->holders.count = 0;
    ov_dict_for_each(core->codec.codecs, core, count_stream_of_holder);

    for (size_t i = 0; i < core->holders.count; ++i) {
        if (sender_id_equal(id, &core->holders.of[i].id))
            return core->holders.of[i].count;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

int check_stream_limit(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    /* Each SSRC got a decoder, 4 senders fill the table */

    for (uint32_t i = 0; i < OV_MIXER_CORE_MAX_STREAMS; ++i) {
        sender_id id = sender_v4(1 + i % 4);
        testrun(rtp_stream_for_ssrc(core, 1 + i, &id));
    }

    sender_id a = sender_v4(1);
    sender_id e = sender_v4(5);

    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));

    // all in use, a sender holding as many as the others waits
    testrun(NULL == rtp_stream_for_ssrc(core, 100000, &a));
    testrun(rtp_stream_for_ssrc(core, 1, &a));

    // idle streams are replaced

    ov_dict_for_each(core->codec.codecs, NULL, set_unused);

    // ... once the new one is there: one which cannot be created costs none
    g_test_stream_create_fails = true;
    testrun(NULL == rtp_stream_for_ssrc(core, 100000, &e));
    g_test_stream_create_fails = false;
    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));
    for (uint32_t i = 0; i < OV_MIXER_CORE_MAX_STREAMS; ++i)
        testrun(ov_dict_get(core->codec.codecs, (void *)(intptr_t)(1 + i)));

    testrun(rtp_stream_for_ssrc(core, 100000, &e));
    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));

    // all unused streams are collected

    ov_dict_for_each(core->codec.codecs, NULL, set_unused);
    testrun(rtp_stream_for_ssrc(core, 100001, &e));
    codec_gc_run(core);
    testrun(1 == ov_dict_count(core->codec.codecs));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A share configured: one sender holds at most half of the streams */
#define SHARE (OV_MIXER_CORE_MAX_STREAMS / 2)

int check_streams_per_sender(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop, .mixer.limit.streams_per_sender = SHARE});
    testrun(core);
    testrun(SHARE == core->config.mixer.limit.streams_per_sender);

    sender_id flood = sender_v4(0x0a000001);
    sender_id other = sender_v4(0x0a000002);
    sender_id third = sender_v4(0x0a000003);
    sender_id fourth = sender_v4(0x0a000004);

    /* One sender gets no more than its share, even if its streams stay in
     * use (a new SSRC in each frame, the old ones sent again) */

    uint32_t ssrc = 1;
    for (; ssrc <= OV_MIXER_CORE_MAX_STREAMS; ++ssrc)
        rtp_stream_for_ssrc(core, ssrc, &flood);

    testrun(SHARE == streams_of(core, &flood));
    testrun(NULL == rtp_stream_for_ssrc(core, ssrc, &flood));

    // a sender at its share replaces its own idle streams only
    ov_dict_for_each(core->codec.codecs, NULL, set_unused);
    testrun(rtp_stream_for_ssrc(core, ssrc, &flood));
    testrun(SHARE == streams_of(core, &flood));
    testrun(SHARE == ov_dict_count(core->codec.codecs));
    ov_dict_for_each(core->codec.codecs, NULL, set_used);

    // somebody else gets the rest
    for (uint32_t i = 1; i < OV_MIXER_CORE_MAX_STREAMS - SHARE; ++i) {
        testrun(rtp_stream_for_ssrc(core, 10000 + i, &other));
    }

    testrun(rtp_stream_for_ssrc(core, 15000, &fourth));

    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));

    // a third one starts to talk: the sender holding most gives one up
    testrun(rtp_stream_for_ssrc(core, 20000, &third));
    testrun(1 == streams_of(core, &third));
    testrun(SHARE - 1 == streams_of(core, &flood));
    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));

    // the flood does not take it back while all are in use
    testrun(NULL == rtp_stream_for_ssrc(core, 40000, &flood));
    testrun(1 == streams_of(core, &third));

    // a share above all streams is all of them
    testrun(ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.limit.streams_per_sender =
                                    OV_MIXER_CORE_MAX_STREAMS + 1}));
    testrun(OV_MIXER_CORE_MAX_STREAMS ==
            core->config.mixer.limit.streams_per_sender);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Without a share, one sender (the ice proxy) may hold all streams */
int check_streams_per_sender_default(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);
    testrun(OV_MIXER_CORE_MAX_STREAMS ==
            core->config.mixer.limit.streams_per_sender);

    sender_id proxy = sender_v4(0x0a000001);
    sender_id other = sender_v4(0x0a000002);

    uint32_t ssrc = 1;
    for (; ssrc <= OV_MIXER_CORE_MAX_STREAMS; ++ssrc)
        testrun(rtp_stream_for_ssrc(core, ssrc, &proxy));

    testrun(OV_MIXER_CORE_MAX_STREAMS == streams_of(core, &proxy));

    // all in use: the sender holding all waits
    testrun(NULL == rtp_stream_for_ssrc(core, ssrc, &proxy));

    // somebody else is heard: the sender holding all gives one up
    testrun(rtp_stream_for_ssrc(core, 20000, &other));
    testrun(1 == streams_of(core, &other));
    testrun(OV_MIXER_CORE_MAX_STREAMS - 1 == streams_of(core, &proxy));

    // idle streams of its own are replaced
    ov_dict_for_each(core->codec.codecs, NULL, set_unused);
    testrun(rtp_stream_for_ssrc(core, ssrc, &proxy));
    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));

    // 0 is all of them
    testrun(ov_mixer_core_reconfigure(core, (ov_mixer_config){0}));
    testrun(OV_MIXER_CORE_MAX_STREAMS ==
            core->config.mixer.limit.streams_per_sender);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Frames still buffered for a stream which was replaced are dropped: they do
 * not create it again, nor replace other streams for it */
int check_frames_of_replaced_stream(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 99, 0);
    testrun(encoder);

    sender_id other = sender_v4(0x0a000002);

    ov_rtp_frame *frame =
        received(core, opus_frame(encoder, FRAME_SAMPLES, 1, 1, 100));
    testrun(frame);

    for (uint32_t i = 1; i < OV_MIXER_CORE_MAX_STREAMS; ++i) {
        testrun(rtp_stream_for_ssrc(core, 1000 + i, &other));
    }

    testrun(OV_MIXER_CORE_MAX_STREAMS == ov_dict_count(core->codec.codecs));

    // replaced while its frame was buffered
    testrun(ov_dict_del(core->codec.codecs, (void *)(intptr_t)1));

    testrun(NULL == frame_data_extract(core, frame));
    testrun(NULL == ov_dict_get(core->codec.codecs, (void *)(intptr_t)1));
    testrun(OV_MIXER_CORE_MAX_STREAMS - 1 ==
            ov_dict_count(core->codec.codecs));

    frame = ov_rtp_frame_free(frame);
    encoder = ov_codec_free(encoder);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int receive_frame(ov_event_loop *loop, int fd, uint8_t *buffer,
                         size_t size) {

    for (size_t i = 0; i < 100; ++i) {

        run_loop_usecs(loop, 5000);
        ssize_t bytes = recv(fd, buffer, size, 0);

        if (bytes > 0)
            return (int)bytes;
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

int check_forward_addresses(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop, .mixer.rtp_keepalive = true});
    testrun(core);

    /* Names and IPv6 failed for each frame, unlogged */

    testrun(!ov_mixer_core_set_forward(core, forward_to("localhost", 4000)));
    testrun(-1 == core->socket);
    testrun(0 == core->forward.ssrc);
    testrun(!core->codec.encoder);

    ov_socket_configuration receiver = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "::1"});

    int fd = ov_socket_create(receiver, false, NULL);
    testrun(-1 != fd);
    testrun(ov_socket_ensure_nonblocking(fd));

    testrun(
        ov_mixer_core_set_forward(core, forward_to("::1", receiver.port)));

    uint8_t buffer[2000] = {0};

    /* The marker was set each 100 frames, it marks the first one */

    testrun(12 < receive_frame(loop, fd, buffer, sizeof(buffer)));
    testrun(0x80 == (buffer[1] & 0x80));
    testrun(100 == (buffer[1] & 0x7f));

    testrun(12 < receive_frame(loop, fd, buffer, sizeof(buffer)));
    testrun(0 == (buffer[1] & 0x80));

    close(fd);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An RTP frame with ssrc and sequence number seq from the IPv4 address
 * `from` */
static void frame_in_loop(ov_mixer_core *core, uint32_t ssrc, uint16_t seq,
                          uint32_t from, uint8_t volume, uint8_t payload) {

    ov_mc_loop_data data = {.name = "loop", .volume = volume};
    ov_socket_data remote = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&remote.sa;
    in->sin_family = AF_INET;
    in->sin_addr.s_addr = htonl(from);

    uint8_t rtp[] = {0x80,
                     100,
                     (uint8_t)(seq >> 8),
                     (uint8_t)seq,
                     0x00,
                     0x00,
                     0x00,
                     0x01,
                     (uint8_t)(ssrc >> 24),
                     (uint8_t)(ssrc >> 16),
                     (uint8_t)(ssrc >> 8),
                     (uint8_t)ssrc,
                     0xf8,
                     payload};

    cb_io_multicast(core, &data, rtp, sizeof(rtp), &remote);
}

static void frame_of(ov_mixer_core *core, uint32_t ssrc, uint16_t seq,
                     uint32_t from) {

    frame_in_loop(core, ssrc, seq, from, 50, 0);
}

/* An RTP frame with ssrc from the IPv4 address `from` */
static void frame_from(ov_mixer_core *core, uint32_t ssrc, uint32_t from) {

    frame_of(core, ssrc, 1, from);
}

/*----------------------------------------------------------------------------*/

/* A stream is the one of the address its first frame came from */
int check_stream_of_other_sender(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    const uint32_t a = 0x0a000001;
    const uint32_t b = 0x0a000002;

    frame_of(core, 7, 1, a);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 7, 1));

    // the SSRC of somebody else: dropped, the stream is kept as it is
    frame_of(core, 7, 2, b);
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 7, 2));
    testrun(1 == ov_dict_count(core->codec.codecs));

    sender_id id_a = {0};
    struct sockaddr_storage sa = {0};
    struct sockaddr_in *in = (struct sockaddr_in *)&sa;
    in->sin_family = AF_INET;
    in->sin_addr.s_addr = htonl(a);
    sender_id_from_sockaddr(&id_a, &sa);

    const RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)7);
    testrun(stream && sender_id_equal(&stream->sender, &id_a));

    // the sender itself goes on, from any port
    frame_of(core, 7, 3, a);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 7, 3));

    // another SSRC of the other sender is a stream of its own
    frame_of(core, 8, 1, b);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 8, 1));
    testrun(2 == ov_dict_count(core->codec.codecs));

    /* Dropped frames are logged, at most once within the interval: the
     * stream stayed silent without a word for up to 60 s */
    for (uint16_t n = 100; n < 100 + EARLY_COPIES_MAX; n++)
        frame_of(core, 7, n, b);
    testrun(0 != core->foreign_logged_usecs);
    const uint64_t logged = core->foreign_logged_usecs;
    frame_of(core, 7, 4, b);
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 7, 4));
    testrun(logged == core->foreign_logged_usecs);

    /* Unused for long enough, the stream goes to the other address: the
     * sender moved. It is a new stream, counted for the new address. */
    RtpStream *idle = ov_dict_get(core->codec.codecs, (void *)7);
    testrun(idle);
    idle->last_frame_usecs = now_usecs() - STREAM_TAKEOVER_USECS;

    sender_id id_b = {0};
    in->sin_addr.s_addr = htonl(b);
    sender_id_from_sockaddr(&id_b, &sa);

    frame_of(core, 7, 5, b);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 7, 5));
    testrun(2 == ov_dict_count(core->codec.codecs));
    stream = ov_dict_get(core->codec.codecs, (void *)7);
    testrun(stream && sender_id_equal(&stream->sender, &id_b));

    // ... and the first address is the other one now
    frame_of(core, 7, 6, a);
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 7, 6));

    // not idle long enough: kept, whenever it was mixed last
    idle = ov_dict_get(core->codec.codecs, (void *)7);
    idle->last_used_secs = 0;
    idle->last_frame_usecs = now_usecs();
    frame_of(core, 7, 7, a);
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 7, 7));
    stream = ov_dict_get(core->codec.codecs, (void *)7);
    testrun(stream && sender_id_equal(&stream->sender, &id_b));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* (sockaddr_in copied into the storage: written through a cast pointer,
 * gcc -O2 read the storage as not written - strict aliasing) */
static struct sockaddr_storage ipv4_address(uint32_t ipv4) {

    struct sockaddr_in in = {0};
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = htonl(ipv4);

    struct sockaddr_storage sa = {0};
    memcpy(&sa, &in, sizeof(in));
    return sa;
}

static sender_id sender_of(uint32_t ipv4) {

    sender_id id = {0};
    struct sockaddr_storage sa = ipv4_address(ipv4);
    sender_id_from_sockaddr(&id, &sa);
    return id;
}

/*----------------------------------------------------------------------------*/

/* The frame of SSRC 7 buffered with this number: its volume, -1 if there is
 * none or if its payload is another one */
static int volume_of(ov_mixer_core *core, uint16_t seq, uint8_t payload) {

    const ov_rtp_frame *frame =
        ov_rtp_frame_buffer_find(core->frame_buffer, 7, seq);

    if (!frame || (2 != frame->expanded.payload.length) ||
        (payload != frame->expanded.payload.data[1]))
        return -1;

    return frame->expanded.payload_type;
}

/* Two merged loops, the merge service at another host than the talker: he is
 * as loud as in the loudest one, whatever comes first */
/* Copies are read before the frames they are copies of */
int check_volume_of_early_copies(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    const uint32_t talker = 0x0a000001;
    const uint32_t merge = 0x0a000002;
    const uint32_t other = 0x0a000003;

    frame_in_loop(core, 7, 1, talker, 0, 1);

    // several of them, and other frames in between
    frame_in_loop(core, 7, 2, merge, 100, 2);
    frame_in_loop(core, 7, 3, merge, 90, 3);
    frame_in_loop(core, 7, 3, other, 100, 66);
    frame_in_loop(core, 7, 4, merge, 70, 4);
    frame_in_loop(core, 7, 4, other, 80, 4);
    frame_in_loop(core, 7, 4, merge, 60, 4);
    frame_in_loop(core, 7, 2, talker, 0, 2);
    frame_in_loop(core, 7, 3, talker, 0, 3);
    frame_in_loop(core, 7, 4, talker, 0, 4);
    testrun(100 == volume_of(core, 2, 2));
    testrun(90 == volume_of(core, 3, 3));
    testrun(80 == volume_of(core, 4, 4));

    const RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)7);
    testrun(stream && (0 == stream->early.count));

    // any number of them: the last ones count
    for (uint8_t n = 10; n < 11 + EARLY_COPIES_MAX; n++)
        frame_in_loop(core, 7, n, merge, 100, n);
    testrun(EARLY_COPIES_MAX == stream->early.count);

    frame_in_loop(core, 7, 10, talker, 0, 10);
    frame_in_loop(core, 7, 11, talker, 0, 11);
    frame_in_loop(core, 7, 10 + EARLY_COPIES_MAX, talker, 0,
                  10 + EARLY_COPIES_MAX);
    testrun(0 == volume_of(core, 10, 10));
    testrun(100 == volume_of(core, 11, 11));
    testrun(100 == volume_of(core, 10 + EARLY_COPIES_MAX,
                             10 + EARLY_COPIES_MAX));
    testrun(EARLY_COPIES_MAX == stream->early.count + 2);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_volume_of_merged_loops(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    const uint32_t talker = 0x0a000001;
    const uint32_t merge = 0x0a000002;

    // the own loop is muted, or quieter
    frame_in_loop(core, 7, 1, talker, 0, 11);
    frame_in_loop(core, 7, 1, merge, 100, 11);
    testrun(100 == volume_of(core, 1, 11));
    testrun(0 == core->foreign_logged_usecs);

    // or louder
    frame_in_loop(core, 7, 2, talker, 60, 12);
    frame_in_loop(core, 7, 2, merge, 30, 12);
    testrun(60 == volume_of(core, 2, 12));

    // the copy is read first
    frame_in_loop(core, 7, 3, merge, 80, 13);
    testrun(-1 == volume_of(core, 3, 13));
    frame_in_loop(core, 7, 3, talker, 10, 13);
    testrun(80 == volume_of(core, 3, 13));

    // which is no reason to warn of another sender with this SSRC
    testrun(0 == core->foreign_logged_usecs);

    // no other frame gets its volume
    frame_in_loop(core, 7, 4, talker, 10, 14);
    testrun(10 == volume_of(core, 4, 14));

    // a foreign host which has not the audio changes nothing, first or last
    frame_in_loop(core, 7, 5, talker, 0, 15);
    frame_in_loop(core, 7, 5, merge, 100, 66);
    testrun(0 == volume_of(core, 5, 15));
    frame_in_loop(core, 7, 6, merge, 100, 66);
    frame_in_loop(core, 7, 6, talker, 0, 16);
    testrun(0 == volume_of(core, 6, 16));

    // and nobody gets louder than the loop his frame is in
    frame_in_loop(core, 7, 7, talker, 20, 17);
    frame_in_loop(core, 7, 7, merge, 40, 17);
    frame_in_loop(core, 7, 7, 0x0a000003, 40, 17);
    testrun(40 == volume_of(core, 7, 17));

    // the stream is the one of the talker still
    const RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)7);
    const sender_id id = sender_of(talker);
    testrun(stream && sender_id_equal(&stream->sender, &id));
    testrun(1 == ov_dict_count(core->codec.codecs));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Somebody talks in one of two merged loops, heard here from the merge service
 * (at b), and in this loop himself then (his ICE proxy, at a): he is heard
 * again after a moment, not after seconds */
int check_talker_of_merged_loops(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    const uint32_t a = 0x0a000001;
    const uint32_t b = 0x0a000002;

    uint16_t sequence = 1;
    frame_of(core, 7, sequence, b);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 7, sequence));

    const uint64_t start = now_usecs();
    bool heard = false;

    while (!heard && (now_usecs() - start < 10000000)) {
        usleep(20000);
        frame_of(core, 7, ++sequence, a);
        heard = (NULL !=
                 ov_rtp_frame_buffer_find(core->frame_buffer, 7, sequence));
    }

    testrun(heard);
    testrun(now_usecs() - start >= STREAM_TAKEOVER_USECS);

    // (generous: the machine may be busy)
    testrun(now_usecs() - start < 3000000);

    // his copies out of the other loop do not take it back
    frame_of(core, 7, ++sequence, a);
    frame_of(core, 7, sequence, b);
    const RtpStream *stream = ov_dict_get(core->codec.codecs, (void *)7);
    const sender_id id_a = sender_of(a);
    testrun(stream && sender_id_equal(&stream->sender, &id_a));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A takeover gives up the old stream only once the new one is there */
int check_stream_takeover_refused(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop, .mixer.limit.streams_per_sender = 1});
    testrun(core);

    const uint32_t a = 0x0a000001;
    const uint32_t b = 0x0a000002;
    const sender_id id_a = sender_of(a);
    const sender_id id_b = sender_of(b);

    struct sockaddr_storage sa_b = ipv4_address(b);

    frame_of(core, 100, 1, a);
    frame_of(core, 200, 1, b);
    testrun(2 == ov_dict_count(core->codec.codecs));

    // A silent for long enough: SSRC 100 may be taken over
    RtpStream *old = ov_dict_get(core->codec.codecs, (void *)(intptr_t)100);
    testrun(old);
    old->last_frame_usecs = now_usecs() - 2 * STREAM_TAKEOVER_USECS;

    /* B is at its share, its stream in use: no room for a new stream of B,
     * the stream of A is kept (was deleted before the new one was refused) */
    testrun(FRAME_DROPPED == stream_for_frame(core, 100, &sa_b));
    testrun(2 == ov_dict_count(core->codec.codecs));
    const RtpStream *stream =
        ov_dict_get(core->codec.codecs, (void *)(intptr_t)100);
    testrun(stream == old);
    testrun(sender_id_equal(&stream->sender, &id_a));

    // the new stream cannot be created (out of memory): the old one stays
    RtpStream *own = ov_dict_get(core->codec.codecs, (void *)(intptr_t)200);
    testrun(own);
    own->last_used_secs = now_secs() - 2 * STREAM_IDLE_SECS;
    g_test_stream_create_fails = true;
    testrun(FRAME_DROPPED == stream_for_frame(core, 100, &sa_b));
    g_test_stream_create_fails = false;
    testrun(2 == ov_dict_count(core->codec.codecs));
    testrun(old == ov_dict_get(core->codec.codecs, (void *)(intptr_t)100));
    testrun(own == ov_dict_get(core->codec.codecs, (void *)(intptr_t)200));

    /* Own stream idle: B takes SSRC 100 over and gives up its idle stream
     * for it - the stream replaced does not count for room */
    testrun(FRAME_OF_STREAM == stream_for_frame(core, 100, &sa_b));
    stream = ov_dict_get(core->codec.codecs, (void *)(intptr_t)100);
    testrun(stream && sender_id_equal(&stream->sender, &id_b));
    testrun(NULL == ov_dict_get(core->codec.codecs, (void *)(intptr_t)200));
    testrun(1 == ov_dict_count(core->codec.codecs));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_new_streams_per_sender(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    const uint32_t a = 0x0a000001;
    const uint32_t b = 0x0a000002;

    // one sender with a new SSRC in each frame gets its share only
    for (uint32_t ssrc = 1; ssrc <= 2 * MAX_NEW_STREAMS; ++ssrc)
        frame_from(core, ssrc, a);

    testrun(MAX_NEW_STREAMS_PER_SENDER == ov_dict_count(core->codec.codecs));
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer,
                                      MAX_NEW_STREAMS_PER_SENDER + 1, 1));

    // its streams there are still taken
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 1, 1));

    // somebody else is heard
    frame_from(core, 1000, b);
    testrun(ov_dict_get(core->codec.codecs, (void *)(intptr_t)1000));
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 1000, 1));

    // not more than MAX_NEW_STREAMS of all senders within the window
    for (uint32_t i = 0; i < MAX_NEW_STREAMS; ++i)
        frame_from(core, 2000 + i, 0x0b000000 + i);

    testrun(MAX_NEW_STREAMS == ov_dict_count(core->codec.codecs));

    // the next window
    core->new_streams.since_usecs -= NEW_STREAMS_WINDOW_USECS;
    frame_from(core, 3000, a);
    testrun(MAX_NEW_STREAMS + 1 == ov_dict_count(core->codec.codecs));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_new_stream_budget_charged_if_created(void) {

    /* A frame of a new SSRC refused for want of room costs nothing of the
     * new stream budget: once there is room, the sender gets its stream */

    ov_event_loop *loop = test_loop();
    testrun(loop);

    const size_t share = 4;

    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop, .mixer.limit.streams_per_sender = share});
    testrun(core);

    const uint32_t a = 0x0a000001;
    sender_id id_a = sender_v4(a);

    // a holds its share, all streams in use
    for (uint32_t ssrc = 1; ssrc <= share; ++ssrc)
        testrun(rtp_stream_for_ssrc(core, ssrc, &id_a));
    testrun(share == streams_of(core, &id_a));

    // many more new SSRCs than its budget of the window: no room
    for (uint32_t ssrc = 100; ssrc < 100 + 2 * MAX_NEW_STREAMS; ++ssrc)
        frame_from(core, ssrc, a);

    testrun((int64_t)share == ov_dict_count(core->codec.codecs));
    testrun(0 == core->new_streams.count);

    // its streams are idle now: the next new SSRC in the same window gets
    // its stream (before, the budget was used up by the refused ones)
    ov_dict_for_each(core->codec.codecs, NULL, set_unused);
    frame_from(core, 1000, a);
    testrun(ov_dict_get(core->codec.codecs, (void *)(intptr_t)1000));
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 1000, 1));
    testrun(1 == core->new_streams.count);
    testrun(share == streams_of(core, &id_a));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_rtcp_and_short_packets(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_mc_loop_data data = {.name = "loop", .volume = 50};
    ov_socket_data remote = {0};

    uint8_t one = 0x80;
    cb_io_multicast(core, &data, &one, 1, &remote);

    /* An SDES of any sender of the loop set the SSRC dropped */

    core->forward.ssrc = OV_DEFAULT_SSID;

    uint8_t sdes[] = {0x81, 202,  0x00, 0x02, 0x00, 0x00,
                      0x00, 0x07, 0x00, 0x00, 0x00, 0x00};

    cb_io_multicast(core, &data, sdes, sizeof(sdes), &remote);
    testrun(OV_DEFAULT_SSID == core->forward.ssrc);

    /* RFC 5761 multiplexed RTCP range (192..223) is dropped */
    for (uint8_t pt = 192; pt <= 223; ++pt) {
        uint8_t rtcp[16] = {0x80, pt, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                            0x00, 0x00, 0x00, 0x42, 0xaa, 0xbb, 0xcc, 0xdd};
        cb_io_multicast(core, &data, rtcp, sizeof(rtcp), &remote);
        testrun(NULL == ov_rtp_frame_buffer_find(core->frame_buffer, 0x42, 1));
    }

    /* apply_volume clamps extreme products to [INT32_MIN, INT32_MAX] */
    int32_t extreme[4] = {INT32_MAX, INT32_MIN, 1000000000, -1000000000};
    apply_volume(extreme, 4, 10.0, 10.0);
    testrun(INT32_MAX == extreme[0]);
    testrun(INT32_MIN == extreme[1]);
    testrun(INT32_MAX == extreme[2]);
    testrun(INT32_MIN == extreme[3]);

    /* cb_io_forwarding_socket caps datagrams drained per tick (64) */
    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    int rcvbuf = 262144;
    (void)setsockopt(pair[0], SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    testrun(ov_socket_ensure_nonblocking(pair[0]));
    testrun(ov_socket_ensure_nonblocking(pair[1]));
    size_t sent = 0;
    for (size_t i = 0; i < 80; ++i) {
        uint8_t byte = (uint8_t)i;
        if (1 == send(pair[1], &byte, 1, 0)) {
            ++sent;
        } else {
            break;
        }
    }
    testrun(cb_io_forwarding_socket(pair[0], OV_EVENT_IO_IN, core));
    if (sent > 64) {
        /* At least one datagram remains because one tick drains at most 64 */
        uint8_t rem = 0;
        testrun(1 == recv(pair[0], &rem, 1, 0));
    }
    close(pair[0]);
    close(pair[1]);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_applied(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop,
        .mixer.drop_no_va = true,
        .mixer.limit.frame_buffer_max = 5});
    testrun(core);

    // limit and drop were not copied
    testrun(5 == core->config.mixer.limit.frame_buffer_max);
    testrun(core->config.mixer.drop_no_va);

    ov_rtp_frame_buffer *buffer = core->frame_buffer;

    testrun(ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.limit.frame_buffer_max = 1000,
                                 .max_num_frames_to_mix = 2}));

    testrun(FRAME_BUFFER_MAX == core->config.mixer.limit.frame_buffer_max);
    testrun(buffer != core->frame_buffer);
    testrun(2 == core->config.mixer.max_num_frames_to_mix);
    testrun(!core->config.mixer.drop_no_va);
    testrun(OV_TIMER_INVALID != core->mix_timer);

    // the mix of n frames is scaled by 1/sqrt(n)

    ov_frame_data_list *list = ov_frame_data_list_create(4);
    testrun(list);

    for (size_t i = 0; i < 4; ++i) {

        ov_buffer *pcm = ov_buffer_create(FRAME_SAMPLES * sizeof(int32_t));
        int32_t *samples = (int32_t *)pcm->start;

        for (size_t n = 0; n < FRAME_SAMPLES; ++n) {
            samples[n] = 1000;
        }

        pcm->length = FRAME_SAMPLES * sizeof(int32_t);

        ov_rtp_frame_expansion exp = {.ssrc = i + 1};
        testrun(NULL == ov_frame_data_list_push_data(
                            list, frame_data_create(&exp, pcm)));
    }

    ov_buffer *mixed = mix(core, list);
    testrun(4000 == ((int32_t *)mixed->start)[0]);
    mixed = ov_buffer_free(mixed);

    core->config.mixer.normalize_mixing_result_by_square_root = true;
    mixed = mix(core, list);
    testrun(2000 == ((int32_t *)mixed->start)[0]);
    mixed = ov_buffer_free(mixed);

    // one less: faded to the new level within the mix
    list->frames[3] = ov_frame_data_free(list->frames[3]);
    mixed = mix(core, list);
    int32_t *faded = (int32_t *)mixed->start;
    testrun(abs(faded[0] - 1500) < 3);
    testrun(1732 == faded[FRAME_SAMPLES - 1]);
    for (size_t n = 1; n < FRAME_SAMPLES; ++n)
        testrun((faded[n] >= faded[n - 1]) && (2 > faded[n] - faded[n - 1]));
    mixed = ov_buffer_free(mixed);

    list = ov_frame_data_list_free(list);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_join_again(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_mc_loop_data data = {.socket.host = "229.0.0.1",
                            .socket.port = 12345,
                            .socket.type = UDP,
                            .name = "loop1",
                            .volume = 70};

    testrun(ov_mixer_core_join(core, data));
    testrun(70 == ov_mixer_core_get_volume(core, "loop1"));

    // joined muted - it was joined with 50
    data.volume = 0;
    testrun(ov_mixer_core_join(core, data));
    testrun(1 == ov_dict_count(core->loops));
    testrun(0 == ov_mixer_core_get_volume(core, "loop1"));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      AGC, VAD AND VOLUME
 *
 *      ------------------------------------------------------------------------
 */

static double to_dbfs(double rms) { return 20 * log10(rms / 32768.0); }

/*----------------------------------------------------------------------------*/

/* Runs frames of a tone of level_dbfs (RMS), or of noise, through level and
 * volume. @returns the RMS of the last one in dBFS, 0 if it was dropped */
static double run_level(ov_mixer_core *core, RtpStream *stream, bool noise,
                        double level_dbfs, double volume, size_t frames) {

    static uint32_t random = 1;

    double result = 0;
    double rms = 32768.0 * pow(10, level_dbfs / 20);

    for (size_t n = 0; n < frames; ++n) {

        ov_buffer *pcm = ov_buffer_create(FRAME_SAMPLES * sizeof(int16_t));
        int16_t *in = (int16_t *)pcm->start;

        for (size_t i = 0; i < FRAME_SAMPLES; ++i) {

            random = random * 1664525u + 1013904223u;

            // uniform noise has an RMS of 1/sqrt(3), a tone of 1/sqrt(2)
            double v = noise ? sqrt(3) * ((random >> 8) / 8388608.0 - 1)
                             : sqrt(2) * sin(2 * M_PI * 400 * i / 48000.0);
            in[i] = (int16_t)lround(rms * v);
        }

        pcm->length = FRAME_SAMPLES * sizeof(int16_t);

        ov_buffer *out = level_and_volume(core, stream, pcm, volume);
        pcm = ov_buffer_free(pcm);

        if (!out) {
            result = 0;
            continue;
        }

        double sum = 0;
        for (size_t i = 0; i < FRAME_SAMPLES; ++i) {
            double v = ((int32_t *)out->start)[i];
            sum += v * v;
        }

        result = to_dbfs(sqrt(sum / FRAME_SAMPLES));
        out = ov_buffer_free(out);
    }

    return result;
}

#define NEAR(value, expected) (fabs((value) - (expected)) < 0.3)

/*----------------------------------------------------------------------------*/

int check_agc_level(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    // without agc: as sent, scaled by the volume
    RtpStream *stream = rtp_stream_for_ssrc(core, 1, NULL);
    testrun(stream);
    testrun(NEAR(run_level(core, stream, false, -30, 1, 10), -30));
    testrun(NEAR(run_level(core, stream, false, -30, 0.5, 10), -36));
    testrun(!stream->agc);

    /* Quiet and loud speakers are brought to the level configured, whatever
     * it is. 0 is the default of the agc. */

    double targets[] = {-18, -23, -30, 0};

    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i) {

        double target = targets[i] ? targets[i] : OV_PCM_AGC_DEFAULT_TARGET_DBFS;

        testrun(ov_mixer_core_reconfigure(
            core, (ov_mixer_config){.agc.enabled = true,
                                    .agc.target_level_dbfs = targets[i]}));

        // of the former config
        testrun(!stream->agc);

        testrun(NEAR(run_level(core, stream, false, -38, 1, 200), target));
        testrun(stream->agc);
        testrun(NEAR(run_level(core, stream, false, -18, 1, 200), target));
    }

    // the gain is limited as configured
    testrun(ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.agc.enabled = true,
                                .agc.min_gain_db = -3,
                                .agc.max_gain_db = 6}));
    testrun(NEAR(run_level(core, stream, false, -38, 1, 200), -32));
    testrun(NEAR(run_level(core, stream, false, -10, 1, 200), -13));

    // invalid: nothing is changed
    testrun(!ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.agc.enabled = true,
                                .agc.target_level_dbfs = 3}));
    testrun(stream->agc);
    testrun(6 == core->config.mixer.agc.max_gain_db);

    testrun(!ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop,
                               .mixer.agc.enabled = true,
                               .mixer.agc.target_level_dbfs = -61}));

    // not enabled any more
    testrun(ov_mixer_core_reconfigure(core, (ov_mixer_config){0}));
    testrun(NEAR(run_level(core, stream, false, -30, 1, 10), -30));
    testrun(!stream->agc);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_volume_after_agc(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop, .mixer.agc.enabled = true});
    testrun(core);

    RtpStream *stream = rtp_stream_for_ssrc(core, 1, NULL);
    testrun(stream);
    testrun(NEAR(run_level(core, stream, false, -30, 1, 200), -18));
    double gain = ov_pcm_agc_get_gain_db(stream->agc);

    /* The agc does not work against the volume: it stays at the gain, the
     * volume is relative to the level */

    testrun(NEAR(run_level(core, stream, false, -30, 0.5, 200), -24));
    testrun(NEAR(run_level(core, stream, false, -30, 0.1, 200), -38));
    testrun(fabs(ov_pcm_agc_get_gain_db(stream->agc) - gain) < 0.01);

    // muted, and back: at the level at once
    run_level(core, stream, false, -30, 0, 200);
    testrun(0 == stream->volume);
    testrun(fabs(ov_pcm_agc_get_gain_db(stream->agc) - gain) < 0.01);
    testrun(NEAR(run_level(core, stream, false, -30, 1, 2), -18));

    /* A change is faded within the frame */

    int32_t pcm[FRAME_SAMPLES] = {0};
    for (size_t i = 0; i < FRAME_SAMPLES; ++i)
        pcm[i] = 10000;

    apply_volume(pcm, FRAME_SAMPLES, 1, 0.5);
    testrun(pcm[0] > 9990);
    testrun(5000 == pcm[FRAME_SAMPLES - 1]);

    for (size_t i = 1; i < FRAME_SAMPLES; ++i)
        testrun(abs(pcm[i] - pcm[i - 1]) <= 6);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_agc_with_vad(void) {

    ov_event_loop *loop = test_loop();

    /* Noise crosses zero 24000 times a second, the tone 800 times */
    ov_mixer_config config = {.agc.enabled = true,
                              .incoming_vad = true,
                              .vad.zero_crossings_rate_threshold_hertz = 5000,
                              .vad.powerlevel_density_threshold_db = -60};

    ov_mixer_core *core = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop, .mixer = config});
    testrun(core);

    /* A pause with noise keeps the gain - it was raised towards the level of
     * speech otherwise */

    RtpStream *stream = rtp_stream_for_ssrc(core, 1, NULL);
    testrun(stream);
    testrun(NEAR(run_level(core, stream, false, -24, 1, 200), -18));
    testrun(NEAR(run_level(core, stream, true, -45, 1, 200), -39));
    testrun(NEAR(run_level(core, stream, false, -24, 1, 1), -18));

    config.incoming_vad = false;
    testrun(ov_mixer_core_reconfigure(core, config));
    run_level(core, stream, false, -24, 1, 200);
    testrun(run_level(core, stream, true, -45, 1, 200) > -22);

    // without voice dropped
    config.incoming_vad = true;
    config.drop_no_va = true;
    testrun(ov_mixer_core_reconfigure(core, config));
    testrun(NEAR(run_level(core, stream, false, -24, 1, 200), -18));
    testrun(0 == run_level(core, stream, true, -45, 1, 1));
    testrun(NEAR(run_level(core, stream, false, -24, 1, 1), -18));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_mix_rate(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop, .mixer.rtp_keepalive = true});
    testrun(core);
    testrun(ov_mixer_core_set_forward(core, forward_to("127.0.0.1", 40000)));

    uint16_t first = core->output.sequence_number;
    uint64_t start = ov_time_get_current_time_usecs();

    /* The deadline of the next mix: each mix has a deadline of its own, at
     * least MIX_INTERVAL_USECS after the one before, and is not done before
     * it. The upper bound counts these deadlines (a loop which was busy
     * catches up with a burst, which a bound by start was exceeded by). */
    const uint64_t deadline = core->next_mix_usecs;

    /* A busy event loop: each mix was late by this, and the next one by the
     * sum of it. 3 seconds were 117 frames of 150. */

    uint64_t longest = 0;
    uint64_t last = start;

    while (last < start + 3000000) {
        loop->run(loop, 1000);
        usleep(10000);

        const uint64_t round_end = ov_time_get_current_time_usecs();
        if (round_end - last > longest) longest = round_end - last;
        last = round_end;
    }

    uint64_t mixed = (uint16_t)(core->output.sequence_number - first);
    const uint64_t now = ov_time_get_current_time_usecs();
    uint64_t expected = (now - start) / MIX_INTERVAL_USECS;

    // (what is too late is not made up for, see below)
    if (longest < MIX_LATE_MAX_USECS / 2) {
        testrun(mixed + 2 >= expected);
    } else {
        testrun_log("host too slow to count the mixes: a round of %" PRIu64
                    " usec", longest);
    }

    // no more mixes than deadlines passed
    testrun(now >= deadline);
    testrun(mixed <= (now - deadline) / MIX_INTERVAL_USECS + 1);

    // too late: not made up for

    core->next_mix_usecs -= 10 * MIX_LATE_MAX_USECS;
    first = core->output.sequence_number;
    run_loop_usecs(loop, 100000);
    testrun((uint16_t)(core->output.sequence_number - first) <= 7);

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A frame to each of the loops given, as from the network */
static void to_loops(ov_mixer_core *core, ov_codec *encoder, uint32_t ssrc,
                     uint16_t seq, const uint8_t *volume, size_t loops) {

    ov_socket_data remote = {0};
    ov_rtp_frame *frame = opus_frame(encoder, FRAME_SAMPLES, ssrc, seq, 10);

    for (size_t i = 0; i < loops; i++) {
        ov_mc_loop_data data = {.volume = volume[i]};
        cb_io_multicast(core, &data, frame->bytes.data, frame->bytes.length,
                        &remote);
    }

    ov_rtp_frame_free(frame);
}

/* Who talks in two loops is heard as loud as in the loudest one */
int check_talk_in_two_loops(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);

    const uint8_t volumes[][3] = {{0, 100, 30}, {100, 0, 30}, {10, 60, 100}};

    for (uint16_t i = 0; i < 3; i++) {

        to_loops(core, encoder, 1, i + 1, volumes[i], 3);

        ov_rtp_frame *frame =
            ov_rtp_frame_buffer_find(core->frame_buffer, 1, i + 1);
        testrun(frame);
        testrun(100 == frame->expanded.payload_type);
    }

    // each once
    for (int i = 0; i < 3; i++) {
        ov_list *frames =
            ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
        testrun(1 == ov_list_count(frames));
        frame_list_free(frames);
    }

    ov_list *none = ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
    testrun(0 == ov_list_count(none));
    frame_list_free(none);

    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool accept_not(void *userdata, uint32_t ssrc) {

    return *(const uint32_t *)userdata != ssrc;
}

/* Frames of a SSRC which is not accepted are not mixed */
int check_filter(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    const uint8_t volume = 100;
    uint32_t refused = 2;

    testrun(!ov_mixer_core_set_filter(NULL, accept_not, &refused));
    testrun(ov_mixer_core_set_filter(core, accept_not, &refused));

    to_loops(core, encoder, 1, 1, &volume, 1);
    to_loops(core, encoder, 2, 1, &volume, 1);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 1, 1));
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 2, 1));

    // without filter
    testrun(ov_mixer_core_set_filter(core, NULL, NULL));
    to_loops(core, encoder, 2, 2, &volume, 1);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 2, 2));

    // not kept for the next user
    testrun(ov_mixer_core_set_filter(core, accept_not, &refused));
    testrun(ov_mixer_core_release(core));
    testrun(NULL == core->filter.accept);

    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Frames of the SSRCs which are ignored are not mixed */
int check_ignored(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    const uint8_t volume = 100;

    uint32_t ssrcs[OV_MIXER_MSG_IGNORE_MAX + 1] = {0};

    // the same slot for many of them, and any one
    for (uint32_t i = 0; i <= OV_MIXER_MSG_IGNORE_MAX; i++)
        ssrcs[i] = (i < 512) ? (i + 1) << 28 | (i + 1) << 16 : 1000 + i;

    testrun(!is_ignored(core, ssrcs[0]));
    testrun(!ov_mixer_core_set_ignored(NULL, ssrcs, 1));
    testrun(!ov_mixer_core_set_ignored(core, NULL, 1));
    testrun(ov_mixer_core_set_ignored(core, ssrcs, OV_MIXER_MSG_IGNORE_MAX));

    for (size_t i = 0; i < OV_MIXER_MSG_IGNORE_MAX; i++)
        testrun(is_ignored(core, ssrcs[i]));

    testrun(!is_ignored(core, 0));
    testrun(!is_ignored(core, ssrcs[OV_MIXER_MSG_IGNORE_MAX]));
    for (uint32_t i = 1; i < 1000; i++)
        testrun(!is_ignored(core, i));

    // refused: the former ones are kept
    testrun(
        !ov_mixer_core_set_ignored(core, ssrcs, OV_MIXER_MSG_IGNORE_MAX + 1));
    testrun(!ov_mixer_core_set_ignored(core, (uint32_t[]){7, 0}, 2));
    testrun(is_ignored(core, ssrcs[0]));
    testrun(!is_ignored(core, 7));

    // they are replaced, not added
    testrun(ov_mixer_core_set_ignored(core, (uint32_t[]){2, 3, 3}, 3));
    testrun(!is_ignored(core, ssrcs[0]));

    to_loops(core, encoder, 1, 1, &volume, 1);
    to_loops(core, encoder, 2, 1, &volume, 1);
    to_loops(core, encoder, 3, 1, &volume, 1);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 1, 1));
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 2, 1));
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 3, 1));

    // no decoder is made for them
    testrun(!ov_dict_get(core->codec.codecs, (void *)(intptr_t)2));

    // kept with another configuration and forward
    testrun(ov_mixer_core_reconfigure(core, (ov_mixer_config){0}));
    testrun(ov_mixer_core_set_forward(
        core, (ov_mixer_forward){.socket = {.host = "127.0.0.1",
                                            .port = 12345,
                                            .type = UDP},
                                 .ssrc = 4,
                                 .payload_type = 100}));
    testrun(is_ignored(core, 2));

    testrun(ov_mixer_core_set_ignored(core, NULL, 0));
    to_loops(core, encoder, 2, 2, &volume, 1);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 2, 2));

    // not kept for the next user
    testrun(ov_mixer_core_set_ignored(core, (uint32_t[]){2}, 1));
    testrun(ov_mixer_core_release(core));
    testrun(!is_ignored(core, 2));

    // freed with the mixer
    testrun(ov_mixer_core_set_ignored(core, (uint32_t[]){2}, 1));

    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The frames of muted loops take no place of the ones heard */
int check_muted_frames(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop, .mixer.max_num_frames_to_mix = 1});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    const uint8_t muted = 0;
    const uint8_t loud = 100;

    // one ahead: the first of a stream waits for it
    to_loops(core, encoder, 1, 1, &muted, 1);
    to_loops(core, encoder, 2, 1, &loud, 1);

    for (uint16_t seq = 2; seq < 5; seq++) {

        to_loops(core, encoder, 1, seq, &muted, 1);
        to_loops(core, encoder, 2, seq, &loud, 1);

        ov_list *frames =
            ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
        testrun(2 == ov_list_count(frames));

        ov_frame_data_list *list = ov_frame_data_list_create(2);
        extract_frame_data(core, list, frames);

        size_t used = 0;
        for (size_t i = 0; i < list->capacity; i++) {
            if (!list->frames[i]) continue;
            testrun(2 == list->frames[i]->ssid);
            used++;
        }
        testrun(1 == used);

        ov_frame_data_list_free(list);
        frame_list_free(frames);
    }

    // muted while it was heard: the first frame is faded out, not cut
    frame_list_free(ov_rtp_frame_buffer_get_current_frames(core->frame_buffer));
    to_loops(core, encoder, 2, 5, &muted, 1);
    to_loops(core, encoder, 2, 6, &muted, 1);

    for (int i = 0; i < 2; i++) {
        ov_list *frames =
            ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
        ov_frame_data *data = frame_data_extract(core, ov_list_get(frames, 1));
        testrun((0 == i) == (NULL != data));
        ov_frame_data_free(data);
        frame_list_free(frames);
    }

    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* With a limit the loudest are mixed, wherever they are in the list. The noise
 * of a pause is not the same frame again and again. */
int check_loudest_frames(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop, .mixer.max_num_frames_to_mix = 1,
        .mixer.rtp_keepalive = true});
    testrun(core);

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);

    for (uint16_t sent = 1; sent < 13; sent++) {

        // the loud one is the first, the second or the last
        for (uint32_t ssrc = 1; ssrc < 4; ssrc++) {
            const uint8_t volume =
                (ssrc == 1U + (sent > 4) + (sent > 8)) ? 100 : 1;
            to_loops(core, encoder, ssrc, sent, &volume, 1);
        }

        // the first of a stream waits for the second
        if (1 == sent) continue;

        const uint16_t seq = sent - 1;
        const uint32_t loudest = 1 + (seq > 4) + (seq > 8);

        ov_list *frames =
            ov_rtp_frame_buffer_get_current_frames(core->frame_buffer);
        testrun(3 == ov_list_count(frames));

        ov_frame_data_list *list = ov_frame_data_list_create(3);
        extract_frame_data(core, list, frames);

        size_t used = 0;
        for (size_t i = 0; i < list->capacity; i++) {
            if (!list->frames[i]) continue;
            // (with the first ones the codec starts, and volumes are faded)
            if ((3 != seq % 4) && (0 != seq % 4)) continue;
            testrun(loudest == list->frames[i]->ssid);
            used++;
        }
        testrun(used == (size_t)((3 == seq % 4) || (0 == seq % 4)));

        ov_frame_data_list_free(list);
        frame_list_free(frames);
    }

    ov_buffer *first = get_comfort_noise(core);
    testrun(first && (FRAME_SAMPLES * sizeof(int32_t) == first->length));

    // until it starts again, after 1 second
    for (size_t i = 1; i < 50; i++) {
        ov_buffer *next = get_comfort_noise(core);
        testrun(next && (first->length == next->length));
        testrun(0 != memcmp(first->start, next->start, first->length));
        ov_buffer_free(next);
    }
    ov_buffer *again = get_comfort_noise(core);
    testrun(0 == memcmp(first->start, again->start, first->length));
    ov_buffer_free(again);
    ov_buffer_free(first);

    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The time goes on without frames, the first one after it is marked */
int check_pause(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_socket_configuration receiver = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    int fd = ov_socket_create(receiver, false, NULL);
    testrun(-1 != fd);
    testrun(ov_mixer_core_set_forward(
        core, forward_to("127.0.0.1", receiver.port)));

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    const uint8_t loud = 100;
    uint32_t first = 0;

    // the 1st and 2nd frame in a row, 10 mixes without, the 3rd one
    for (uint16_t tick = 1; tick <= 13; tick++) {

        if ((tick < 3) || (tick == 13))
            to_loops(core, encoder, 1, tick, &loud, 1);

        // the first one waits for the second, behind it some are concealed
        bool frame = ((tick > 1) && (tick <= 3 + CONCEALED_MAX)) ||
                     (tick == 13);

        process_frames(core, ov_rtp_frame_buffer_get_current_frames(
                                 core->frame_buffer));

        struct pollfd input = {.fd = fd, .events = POLLIN};
        testrun((frame ? 1 : 0) == poll(&input, 1, frame ? 2000 : 5));
        if (!frame) continue;

        uint8_t buffer[2000] = {0};
        ssize_t bytes = recv(fd, buffer, sizeof(buffer), 0);
        testrun(0 < bytes);

        ov_rtp_frame *out = ov_rtp_frame_decode(buffer, (size_t)bytes);
        testrun(out);
        if (2 == tick) first = out->expanded.timestamp;
        testrun((tick - 2u) * FRAME_SAMPLES ==
                out->expanded.timestamp - first);
        testrun(((2 == tick) || (13 == tick)) == out->expanded.marker_bit);
        ov_rtp_frame_free(out);
    }

    // the same config again: what is buffered stays
    to_loops(core, encoder, 1, 14, &loud, 1);
    testrun(ov_mixer_core_reconfigure(core, (ov_mixer_config){0}));
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 1, 14));
    testrun(ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.max_num_frames_to_mix = 7}));
    testrun(!ov_rtp_frame_buffer_find(core->frame_buffer, 1, 14));

    close(fd);
    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {

    size_t calls;
    size_t marked;
    size_t count; // of the last call
    int peak;     // of all calls

} PcmSink;

static void pcm_sink(void *userdata, const int16_t *samples, size_t count,
                     bool marked) {

    PcmSink *sink = userdata;
    sink->calls++;
    sink->count = count;
    if (marked)
        sink->marked++;

    for (size_t i = 0; i < count; i++)
        if (abs(samples[i]) > sink->peak)
            sink->peak = abs(samples[i]);
}

/* The mix as PCM: without a forward, and next to one */
int check_pcm(void) {

    ov_event_loop *loop = test_loop();
    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    PcmSink sink = {0};
    testrun(!ov_mixer_core_set_pcm(NULL, pcm_sink, &sink));
    testrun(ov_mixer_core_set_pcm(core, pcm_sink, &sink));

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), 1, 0);
    const uint8_t loud = 100;

    // nothing to mix: no call, no comfort noise without rtp_keepalive
    process_frames(core,
                   ov_rtp_frame_buffer_get_current_frames(core->frame_buffer));
    testrun(0 == sink.calls);

    // without a forward: the mix, nothing encoded, the first one marked
    for (uint16_t seq = 1; seq <= 6; seq++) {
        to_loops(core, encoder, 1, seq, &loud, 1);
        process_frames(core, ov_rtp_frame_buffer_get_current_frames(
                                 core->frame_buffer));
    }

    testrun(-1 == core->socket);
    testrun(5 == sink.calls);
    testrun(1 == sink.marked);
    testrun(FRAME_SAMPLES == sink.count);
    testrun(1000 < sink.peak);

    // without a forward there is no SSRC of its own: 0 is one as any other
    to_loops(core, encoder, 0, 1, &loud, 1);
    testrun(ov_rtp_frame_buffer_find(core->frame_buffer, 0, 1));

    // next to a forward: both get the same mix, the forward as before
    ov_socket_configuration receiver = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    int fd = ov_socket_create(receiver, false, NULL);
    testrun(-1 != fd);
    testrun(ov_mixer_core_set_forward(
        core, forward_to("127.0.0.1", receiver.port)));

    to_loops(core, encoder, 1, 7, &loud, 1);
    process_frames(core,
                   ov_rtp_frame_buffer_get_current_frames(core->frame_buffer));
    testrun(6 == sink.calls);

    struct pollfd input = {.fd = fd, .events = POLLIN};
    testrun(1 == poll(&input, 1, 2000));
    uint8_t buffer[2000] = {0};
    testrun(0 < recv(fd, buffer, sizeof(buffer), 0));

    // dropped: the forward alone
    testrun(ov_mixer_core_set_pcm(core, NULL, &sink));
    testrun(NULL == core->sink.userdata);
    to_loops(core, encoder, 1, 8, &loud, 1);
    process_frames(core,
                   ov_rtp_frame_buffer_get_current_frames(core->frame_buffer));
    testrun(6 == sink.calls);
    testrun(1 == poll(&input, 1, 2000));

    // not kept for the next user
    testrun(ov_mixer_core_set_pcm(core, pcm_sink, &sink));
    testrun(ov_mixer_core_release(core));
    testrun(NULL == core->sink.pcm);

    close(fd);
    ov_codec_free(encoder);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Mean amplitude of 400 Hz within the mix received at fd, while frames of
 * ssrc are sent to the loop */
static int compare_double(const void *a, const void *b) {

    double x = *(const double *)a;
    double y = *(const double *)b;
    return (x > y) - (x < y);
}

/* The level of the tone of 400 Hz in the mix forwarded to fd, while a tone
 * is sent from ssrc to the loop of data: the median of the frames measured
 * (a mean took frames of comfort noise or of codecs which settle as well,
 * which made it flaky). -1 if not measured (a socket or sending failed, or
 * too few frames arrived). errno is cleared: an assert of the caller would
 * tell some errno of a non-blocking recv. */
static double mixed_tone(ov_event_loop *loop, ov_mixer_core *core, int fd,
                         const ov_mc_loop_data *data, uint32_t ssrc) {

    double result = -1;
    double levels[256] = {0};
    size_t measured = 0;
    size_t failed = 0;

    ov_codec *encoder = ov_codec_factory_get_codec(core->codec.factory,
                                                   ov_codec_opus_id(), ssrc, 0);
    ov_codec *decoder = ov_codec_factory_get_codec(
        core->codec.factory, ov_codec_opus_id(), core->forward.ssrc, 0);

    struct sockaddr_storage dest = {0};
    ov_socket_fill_sockaddr_storage(&dest, AF_INET, data->socket.host,
                                    data->socket.port);

    int sender = ov_socket_create(
        (ov_socket_configuration){.type = UDP, .host = "0.0.0.0"}, false, NULL);

    if (!encoder || !decoder || (0 > sender))
        goto done;

    // not beyond this host
    unsigned char ttl = 0;
    setsockopt(sender, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));

    uint8_t buffer[2000] = {0};
    while (0 < recv(fd, buffer, sizeof(buffer), 0))
        ;

    /* Measured from the first mixed frame on, not from the first one sent:
     * the first multicast datagrams of a process may be lost (macOS), and
     * the join may take a while on a loaded host. 14 frames after the
     * first one to settle, 36 measured. */
    uint16_t first = 0;

    for (uint16_t seq = 1; seq <= 300; seq++) {

        if ((0 == first) && (seq > 250))
            break;

        if ((0 != first) && (seq >= first + 50))
            break;

        ov_rtp_frame *frame = opus_frame(encoder, FRAME_SAMPLES, ssrc, seq, 10);
        if (!frame)
            goto done;

        ssize_t sent = sendto(sender, frame->bytes.data, frame->bytes.length,
                              0, (struct sockaddr *)&dest,
                              sizeof(struct sockaddr_in));
        bool complete = (sent == (ssize_t)frame->bytes.length);
        frame = ov_rtp_frame_free(frame);

        /* A send may fail once (e.g. the route of the multicast group is
         * not there yet): more than a few, and nothing is measured */
        if (!complete && (++failed > 5))
            goto done;

        run_loop_usecs(loop, MIX_INTERVAL_USECS);

        ssize_t bytes = 0;
        while (0 < (bytes = recv(fd, buffer, sizeof(buffer), 0))) {

            frame = ov_rtp_frame_decode(buffer, (size_t)bytes);
            if (!frame)
                continue;

            int16_t pcm[FRAME_SAMPLES] = {0};

            int32_t got = ov_codec_decode(
                decoder, frame->expanded.sequence_number,
                frame->expanded.payload.data, frame->expanded.payload.length,
                (uint8_t *)pcm, sizeof(pcm));
            frame = ov_rtp_frame_free(frame);

            if ((got == (int32_t)sizeof(pcm)) && (0 == first))
                first = seq;

            // the codecs need some frames to settle (warm-up)
            if ((got != (int32_t)sizeof(pcm)) || (0 == first) ||
                (seq < first + 14) ||
                (measured >= sizeof(levels) / sizeof(levels[0])))
                continue;

            double re = 0;
            double im = 0;
            for (size_t i = 0; i < FRAME_SAMPLES; i++) {
                re += pcm[i] * cos(2 * M_PI * 400 * i / 48000.0);
                im += pcm[i] * sin(2 * M_PI * 400 * i / 48000.0);
            }

            levels[measured++] = 2 * sqrt(re * re + im * im) / FRAME_SAMPLES;
        }
    }

    if (measured > 10) {
        qsort(levels, measured, sizeof(levels[0]), compare_double);
        result = levels[measured / 2];
    }

done:
    if (0 <= sender)
        close(sender);
    ov_codec_free(encoder);
    ov_codec_free(decoder);

    errno = 0;
    return result;
}

/*----------------------------------------------------------------------------*/

/* mixed_tone, measured again (as a new stream, ssrc + 1000 * attempt) if out
 * of (min, max): under CPU load the mix timer may run late and frames miss
 * their mix, which lowers a measurement. The bounds stay as they are: a
 * level wrong by design is out of them in each attempt. */
static double mixed_tone_within(ov_event_loop *loop, ov_mixer_core *core,
                                int fd, const ov_mc_loop_data *data,
                                uint32_t ssrc, double min, double max) {

    double level = -1;

    for (uint32_t attempt = 0; attempt < 3; ++attempt) {

        level = mixed_tone(loop, core, fd, data, ssrc + 1000 * attempt);
        if ((level > min) && (level < max))
            break;

        fprintf(stderr, "tone of %" PRIu32 " at %f, not within %f .. %f%s\n",
                ssrc + 1000 * attempt, level, min, max,
                attempt < 2 ? ": measured again" : "");
    }

    return level;
}

/*----------------------------------------------------------------------------*/

int check_audio_of_loops(void) {

    // nothing to measure where multicast is not delivered
    if (!ov_test_multicast_delivered())
        return testrun_log_success();

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = loop, .mixer.rtp_keepalive = true});
    testrun(core);

    ov_socket_configuration receiver = ov_socket_load_dynamic_port(
        (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    int fd = ov_socket_create(receiver, false, NULL);
    testrun(-1 != fd);
    testrun(ov_socket_ensure_nonblocking(fd));
    testrun(ov_mixer_core_set_forward(
        core, forward_to("127.0.0.1", receiver.port)));

    /* A group and a port of this run: the port of the forward was the one
     * of the loop as well (the mixed frames could go to the socket of the
     * loop, bound with SO_REUSEPORT), and tests run in parallel join
     * groups of 229.0.0.x (a socket of Linux gets the datagrams of each
     * group joined at its port, IP_MULTICAST_ALL) */
    ov_socket_configuration mc = {0};
    for (size_t i = 0;
         (i < 10) && ((0 == mc.port) || (mc.port == receiver.port)); i++)
        mc = ov_socket_load_dynamic_port(
            (ov_socket_configuration){.type = UDP, .host = "127.0.0.1"});
    testrun(0 != mc.port);
    testrun(mc.port != receiver.port);

    unsigned int pid = (unsigned int)getpid();
    ov_mc_loop_data data = {.socket.port = mc.port,
                            .socket.type = UDP,
                            .name = "loop1",
                            .volume = 100};
    snprintf(data.socket.host, sizeof(data.socket.host), "229.%u.%u.%u",
             1 + ((pid >> 16) & 0x7f), (pid >> 8) & 0xff, 1 + (pid & 0xfe));
    testrun(ov_mixer_core_join(core, data));

    // a tone of 8000 from the loop to the forward, scaled by the volume
    double full = mixed_tone_within(loop, core, fd, &data, 1, 7000, 9000);
    testrun(full > 7000);
    testrun(full < 9000);

    testrun(ov_mixer_core_set_volume(core, "loop1", 50));
    double half =
        mixed_tone_within(loop, core, fd, &data, 2, 0.4 * full, 0.6 * full);
    testrun(half > 0.4 * full);
    testrun(half < 0.6 * full);

    /* The same with the agc at -30 dBFS: an amplitude of 1465. The tone of
     * 8000 (-15 dBFS) is lowered by more than 12 dB, its default limit. */
    testrun(ov_mixer_core_reconfigure(
        core, (ov_mixer_config){.rtp_keepalive = true,
                                .agc.enabled = true,
                                .agc.target_level_dbfs = -30,
                                .agc.min_gain_db = -30,
                                .agc.max_gain_db = 20}));
    testrun(ov_mixer_core_set_volume(core, "loop1", 100));
    full = mixed_tone_within(loop, core, fd, &data, 5, 1200, 1700);
    testrun(full > 1200);
    testrun(full < 1700);

    testrun(ov_mixer_core_set_volume(core, "loop1", 50));
    half = mixed_tone_within(loop, core, fd, &data, 6, 0.4 * full, 0.6 * full);
    testrun(half > 0.4 * full);
    testrun(half < 0.6 * full);

    // muted, the own voice, and left: comfort noise only
    testrun(ov_mixer_core_set_volume(core, "loop1", 0));
    double silent = mixed_tone(loop, core, fd, &data, 3);
    testrun((silent >= 0) && (silent < 100));

    testrun(ov_mixer_core_set_volume(core, "loop1", 100));
    silent = mixed_tone(loop, core, fd, &data, core->forward.ssrc);
    testrun((silent >= 0) && (silent < 100));

    testrun(ov_mixer_core_leave(core, "loop1"));
    silent = mixed_tone(loop, core, fd, &data, 4);
    testrun((silent >= 0) && (silent < 100));

    close(fd);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool refuse_set(ov_event_loop *self, int socket, uint8_t events,
                       void *userdata,
                       bool (*callback)(int socket_fd, uint8_t events,
                                        void *userdata)) {

    UNUSED(self);
    UNUSED(socket);
    UNUSED(events);
    UNUSED(userdata);
    UNUSED(callback);
    return false;
}

/*----------------------------------------------------------------------------*/

static uint32_t refuse_timer(ov_event_loop *self, uint64_t relative_usec,
                             void *data,
                             bool (*callback)(uint32_t id, void *data)) {

    UNUSED(self);
    UNUSED(relative_usec);
    UNUSED(data);
    UNUSED(callback);
    return OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

int check_loop_refuses(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);

    ov_mc_loop_data data = {.name = "loop",
                            .volume = 50,
                            .socket.host = "229.0.0.1",
                            .socket.port = 12345,
                            .socket.type = UDP};

    testrun(ov_mixer_core_join(core, data));
    testrun(ov_mixer_core_set_forward(core, forward_to("127.0.0.1", 40000)));

    bool (*set)(ov_event_loop *, int, uint8_t, void *,
                bool (*)(int, uint8_t, void *)) = loop->callback.set;
    loop->callback.set = refuse_set;

    // no half forward is left, neither the old one
    testrun(!ov_mixer_core_set_forward(core, forward_to("127.0.0.1", 40000)));
    testrun(-1 == core->socket);
    testrun(0 == core->forward.ssrc);
    testrun(!core->codec.encoder);

    // a loop which failed to be joined again stays as it was
    void *joined = ov_dict_get(core->loops, "loop");
    data.volume = 70;
    testrun(!ov_mixer_core_join(core, data));
    testrun(1 == ov_dict_count(core->loops));
    testrun(joined == ov_dict_get(core->loops, "loop"));
    testrun(50 == ov_mixer_core_get_volume(core, "loop"));

    loop->callback.set = set;
    testrun(ov_mixer_core_join(core, data));
    testrun(ov_mixer_core_set_forward(core, forward_to("127.0.0.1", 40000)));

    // the mix stops without timer, the mixer stays valid
    uint32_t (*timer)(ov_event_loop *, uint64_t, void *,
                      bool (*)(uint32_t, void *)) = loop->timer.set;
    loop->timer.set = refuse_timer;

    testrun(!ov_mixer_core_create((ov_mixer_core_config){.loop = loop}));

    for (size_t i = 0; (i < 100) && (OV_TIMER_INVALID != core->mix_timer); i++)
        run_loop_usecs(loop, 10000);
    testrun(OV_TIMER_INVALID == core->mix_timer);

    // it is set again with the next frame
    ov_mc_loop_data from = {.name = "loop", .volume = 50};
    ov_socket_data remote = {0};
    const uint8_t some[] = {0x80, 0};
    const uint64_t failed = core->next_mix_usecs;
    for (size_t i = 0; i < 500; i++)
        cb_io_multicast(core, &from, some, sizeof(some), &remote);
    testrun(OV_TIMER_INVALID == core->mix_timer);
    testrun(failed == core->next_mix_usecs);

    loop->timer.set = timer;
    cb_io_multicast(core, &from, some, sizeof(some), &remote);
    testrun(OV_TIMER_INVALID != core->mix_timer);
    const uint64_t next = core->next_mix_usecs;
    run_loop_usecs(loop, 100000);
    testrun(next < core->next_mix_usecs);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_invalid_parameter(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    // a samplerate other than the one of opus is ignored
    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop, .mixer.samplerate_hz = 8000});
    testrun(core);
    testrun(OV_DEFAULT_SAMPLERATE == core->config.mixer.samplerate_hz);

    ov_mc_loop_data data = {.name = "loop",
                            .volume = 200,
                            .socket.host = "229.0.0.1",
                            .socket.port = 12345,
                            .socket.type = UDP};

    testrun(ov_mixer_core_join(core, data));
    testrun(100 == ov_mixer_core_get_volume(core, "loop"));
    testrun(ov_mixer_core_set_volume(core, "loop", 255));
    testrun(100 == ov_mixer_core_get_volume(core, "loop"));

    testrun(!ov_mixer_core_set_volume(core, "other", 1));
    testrun(!ov_mixer_core_set_volume(core, NULL, 1));
    testrun(0 == ov_mixer_core_get_volume(core, "other"));
    testrun(0 == ov_mixer_core_get_volume(NULL, "loop"));
    testrun(ov_mixer_core_leave(core, "other")); // it is not in there
    testrun(!ov_mixer_core_leave(NULL, "loop"));

    // each member a loop needs
    ov_mc_loop_data bad = data;
    bad.name[0] = 0;
    testrun(!ov_mixer_core_join(core, bad));
    bad = data;
    bad.socket.host[0] = 0;
    testrun(!ov_mixer_core_join(core, bad));
    bad = data;
    bad.socket.port = 0;
    testrun(!ov_mixer_core_join(core, bad));
    testrun(!ov_mixer_core_join(NULL, data));
    testrun(1 == ov_dict_count(core->loops));

    testrun(!ov_mixer_core_set_name(core, NULL));
    testrun(!ov_mixer_core_set_name(NULL, "name"));
    testrun(!ov_mixer_core_get_name(NULL));
    testrun(!ov_mixer_core_release(NULL));
    testrun(!ov_mixer_core_reconfigure(NULL, (ov_mixer_config){0}));
    testrun(!ov_mixer_core_state(NULL));
    testrun(0 == ov_mixer_core_get_forward(NULL).ssrc);
    testrun(!ov_mixer_core_set_forward(NULL, forward_to("127.0.0.1", 1)));
    testrun(!ov_mixer_core_create((ov_mixer_core_config){0}));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_input_at_forward_socket(void) {

    ov_event_loop *loop = test_loop();
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);
    testrun(ov_mixer_core_set_forward(core, forward_to("127.0.0.1", 40000)));

    struct sockaddr_storage dest = {0};
    testrun(ov_socket_fill_sockaddr_storage(&dest, AF_INET, "127.0.0.1",
                                            core->local.port));

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(-1 != fd);

    for (size_t i = 0; i < 3; i++)
        testrun(4 == sendto(fd, "data", 4, 0, (struct sockaddr *)&dest,
                            sizeof(struct sockaddr_in)));

    // whatever is sent to the mixer is read and dropped: nothing is left
    char buffer[10] = {0};
    run_loop_usecs(loop, 100000);
    testrun(-1 == recv(core->socket, buffer, sizeof(buffer), MSG_DONTWAIT));

    testrun(cb_io_forwarding_socket(core->socket, OV_EVENT_IO_CLOSE, core));
    testrun(!cb_io_forwarding_socket(core->socket, OV_EVENT_IO_IN, NULL));

    close(fd);
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_loops_are_checked(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);
    testrun(ov_mixer_core_join(core,
                               (ov_mc_loop_data){.socket.host = "229.0.0.1",
                                                 .socket.port = 12345,
                                                 .socket.type = UDP,
                                                 .name = "loop1"}));

    ov_value *value = ov_mixer_loop_to_value(ov_dict_get(core->loops, "loop1"));
    int fd = (int)ov_value_get_number(ov_value_object_get(value, "socket"));
    value = ov_value_free(value);
    testrun(0 < fd);

    // gone, as with an interface which is created again
    testrun(ov_mc_socket_drop_membership(fd));
    core->loops_checked_usecs = 0;

    for (size_t i = 0; (i < 500) && (0 == core->loops_checked_usecs); i++)
        ov_event_loop_run(loop, 20 * 1000);

    testrun(0 != core->loops_checked_usecs);

    value = ov_mixer_loop_to_value(ov_dict_get(core->loops, "loop1"));
    fd = (int)ov_value_get_number(ov_value_object_get(value, "socket"));
    value = ov_value_free(value);
    testrun(0 < fd);
    testrun(!ov_mc_socket_membership_lost(fd));

    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static struct {

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *));
    bool none;
    size_t refuse;
    size_t refused;

} gate;

static uint32_t gate_set(ov_event_loop *l, uint64_t usec, void *data,
                         bool (*callback)(uint32_t, void *)) {

    if (gate.none || (0 < gate.refuse)) {

        if (0 < gate.refuse)
            gate.refuse--;
        gate.refused++;
        return OV_TIMER_INVALID;
    }

    return gate.set(l, usec, data, callback);
}

/* No timer for the next mix, and nobody talks */
static int check_mix_without_timer(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_mixer_core *core =
        ov_mixer_core_create((ov_mixer_core_config){.loop = loop});
    testrun(core);
    ov_event_loop_run(loop, 100 * 1000);

    memset(&gate, 0, sizeof(gate));
    gate.set = loop->timer.set;
    loop->timer.set = gate_set;

    // refused once: another one stands in
    gate.refuse = 1;
    for (size_t i = 0; (i < 500) && (0 == gate.refused); i++)
        ov_event_loop_run(loop, 20 * 1000);
    testrun(1 == gate.refused);
    testrun(OV_TIMER_INVALID != core->mix_timer);
    ov_event_loop_run(loop, 100 * 1000);
    testrun(OV_TIMER_INVALID != core->spare_timer);

    // the spare one finds that there is none
    testrun(ov_event_loop_timer_unset(loop, core->mix_timer, NULL));
    core->mix_timer = OV_TIMER_INVALID;
    for (size_t i = 0; (i < 500) && (OV_TIMER_INVALID == core->mix_timer); i++)
        ov_event_loop_run(loop, 20 * 1000);
    testrun(OV_TIMER_INVALID != core->mix_timer);

    loop->timer.set = gate.set;
    testrun(NULL == ov_mixer_core_free(core));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_mixer_core_create);
    testrun_test(test_ov_mixer_core_free);
    testrun_test(test_ov_mixer_core_cast);

    testrun_test(test_ov_mixer_core_reconfigure);

    testrun_test(test_ov_mixer_core_set_name);
    testrun_test(test_ov_mixer_core_get_name);

    testrun_test(test_ov_mixer_core_forward_data_is_valid);
    testrun_test(test_ov_mixer_core_get_forward);
    testrun_test(test_ov_mixer_core_set_forward);

    testrun_test(test_ov_mixer_core_join);
    testrun_test(test_ov_mixer_core_leave);

    testrun_test(test_ov_mixer_core_release);

    testrun_test(test_ov_mixer_core_set_volume);
    testrun_test(test_ov_mixer_core_get_volume);

    testrun_test(test_ov_mixer_core_state);

    testrun_test(check_free_with_timer_and_forward);
    testrun_test(check_frames_of_other_length);
    testrun_test(check_frames_of_10_40_60_ms);
    testrun_test(check_pending_is_bounded);
    testrun_test(check_lost_frames_are_concealed);
    testrun_test(check_corrupt_frames_are_concealed);
    testrun_test(check_conceal_advances_codec_seq);
    testrun_test(check_corrupt_frame_after_long_silence);
    testrun_test(check_late_and_muted_frames);
    testrun_test(check_stream_limit);
    testrun_test(check_streams_per_sender);
    testrun_test(check_streams_per_sender_default);
    testrun_test(check_frames_of_replaced_stream);
    testrun_test(check_forward_addresses);
    testrun_test(check_stream_of_other_sender);
    testrun_test(check_stream_takeover_refused);
    testrun_test(check_talker_of_merged_loops);
    testrun_test(check_volume_of_merged_loops);
    testrun_test(check_volume_of_early_copies);
    testrun_test(check_new_streams_per_sender);
    testrun_test(check_new_stream_budget_charged_if_created);
    testrun_test(check_rtcp_and_short_packets);
    testrun_test(check_config_applied);
    testrun_test(check_join_again);
    testrun_test(check_mix_rate);
    testrun_test(check_talk_in_two_loops);
    testrun_test(check_filter);
    testrun_test(check_ignored);
    testrun_test(check_muted_frames);
    testrun_test(check_loudest_frames);
    testrun_test(check_pause);
    testrun_test(check_pcm);
    testrun_test(check_audio_of_loops);
    testrun_test(check_agc_level);
    testrun_test(check_volume_after_agc);
    testrun_test(check_agc_with_vad);

    testrun_test(check_loops_are_checked);
    testrun_test(check_mix_without_timer);
    testrun_test(check_loop_refuses);
    testrun_test(check_invalid_parameter);
    testrun_test(check_input_at_forward_socket);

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
