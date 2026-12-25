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
*//**
        @file           ov_mixer_interconnect_echo_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        Sites which are connected by real interconnects, with real mixers and
        real merges (ov_merge) of their two loops, all within this process.
        Somebody talks at one of them: he is to be heard where he should, and
        once he is quiet it has to be silent everywhere. The audio went round
        between the sites for ever, if both of them merged the loops.

        ------------------------------------------------------------------------
*/
#include "../../ov_interconnect/src/ov_interconnect_internal.h"
#include "../../ov_interconnect/src/ov_interconnect_session_internal.h"
#include "../../ov_interconnect/src/ov_interconnect_test_helper.h"

#include <math.h>
#include <ov_codec/ov_codec_factory.h>
#include <ov_codec/ov_codec_opus.h>
#include <ov_merge/ov_merge_core.h>
#include <ov_mixer/ov_mixer_app.h>
#include <ov_net/ov_mc_socket.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_test/ov_test_multicast.h>

/*----------------------------------------------------------------------------*/

#define SITES 3
#define LOOPS 2

// each remote of the server has a mixer for each loop
#define MIXERS (LOOPS * (SITES - 1))

#define FRAME_SAMPLES 960
#define FRAME_USEC (20 * 1000)
#define WINDOW_USEC (500 * 1000)

// levels of a window in dBFS: the talk has -15
#define LOUD -30.0
#define SILENT -45.0

#define TALKER 4711

/*----------------------------------------------------------------------------*/

/* Who listens to one loop, by a mixer as the one of a user */
struct listener {

    ov_mixer_core *mixer;
    double energy; // of the window
    double level;  // of the window before
    double loudest; // since all of them hear him (see run_until)
};

struct site {

    ov_io *io;
    ov_interconnect *self;
    ov_mixer_app *mixer[MIXERS];
    ov_merge_core *merge;

    ov_socket_configuration group[LOOPS];
    struct listener listener[LOOPS];
};

struct scenario {

    const char *name;

    // the first one is the server of the others
    size_t sites;
    bool merged[SITES];

    // where he talks, and where he is to be heard
    size_t site;
    size_t loop;
    bool heard[SITES][LOOPS];
};

struct talker {

    ov_codec *encoder;
    int socket;
    uint16_t sequence_number;
    size_t samples;
    uint64_t next_usec;
};

/*----------------------------------------------------------------------------*/

static void cb_pcm(void *userdata, const int16_t *samples, size_t count,
                   bool marked) {

    UNUSED(marked);

    struct listener *listener = userdata;

    for (size_t i = 0; i < count; i++)
        listener->energy += (double)samples[i] * samples[i];
}

/*----------------------------------------------------------------------------*/

static void next_window(struct listener *listener) {

    const double samples = WINDOW_USEC / FRAME_USEC * FRAME_SAMPLES;

    listener->level = 10 * log10(listener->energy / samples / 32768 / 32768 +
                                 1e-12);
    listener->energy = 0;

    if (listener->level > listener->loudest)
        listener->loudest = listener->level;
}

/*----------------------------------------------------------------------------*/

static bool talk(struct talker *talker, ov_socket_configuration to) {

    int16_t pcm[FRAME_SAMPLES] = {0};
    uint8_t payload[1400] = {0};

    for (size_t i = 0; i < FRAME_SAMPLES; i++)
        pcm[i] = (int16_t)(8000 * sin(2 * M_PI * 440 *
                                      (double)talker->samples++ / 48000));

    const int32_t bytes = ov_codec_encode(talker->encoder, (uint8_t *)pcm,
                                          sizeof(pcm), payload, sizeof(payload));
    if (bytes <= 0)
        return false;

    ov_rtp_frame_expansion expanded = {
        .version = RTP_VERSION_2,
        .payload_type = 100,
        .sequence_number = talker->sequence_number++,
        .timestamp = (uint32_t)talker->samples,
        .ssrc = TALKER,
        .payload.data = payload,
        .payload.length = (size_t)bytes};

    ov_rtp_frame *frame = ov_rtp_frame_encode(&expanded);
    struct sockaddr_storage sa = {0};

    /* A send which fails is a frame lost (e.g. the route of the group is
     * just set up) */
    if (frame && ov_socket_fill_sockaddr_storage(&sa, AF_INET, to.host, to.port))
        sendto(talker->socket, frame->bytes.data, frame->bytes.length, 0,
               (struct sockaddr *)&sa, sizeof(struct sockaddr_in));

    ov_rtp_frame_free(frame);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool site_open(struct site *site, size_t number, ov_event_loop *loop,
                      const struct scenario *scenario,
                      const struct site *server) {

    static const char *names[LOOPS] = {"a", "b"};

    ov_io_config io_config = {.loop = loop};
    io_config.limits.reconnect_interval_usec = 100 * 1000;
    strncpy(io_config.domain.path, test_resource_dir, PATH_MAX - 1);

    site->io = ov_io_create(io_config);
    if (!site->io)
        return false;

    for (size_t i = 0; !site->self && (i < 20); i++) {

        ov_interconnect_config config = test_config(loop, site->io);

        if (server) {
            config.socket.client = true;
            config.socket.signaling = server->self->config.socket.signaling;
        }

        /* The groups are the ones of the network, the internal address is
         * the loopback one, as recommended */
        site->self = ov_interconnect_create(config);
    }

    if (!site->self)
        return false;

    ov_value *conf = ov_value_object();
    ov_value *interconnect = ov_value_object();
    ov_value *loops = ov_value_object();
    ov_value_object_set(conf, "interconnect", interconnect);
    ov_value_object_set(interconnect, "loops", loops);

    for (size_t i = 0; i < LOOPS; i++) {

        site->group[i] = test_dynamic_port(UDP, 0);
        snprintf(site->group[i].host, sizeof(site->group[i].host),
                 "239.255.%i.%zu", 1 + (int)getpid() % 250,
                 1 + number * LOOPS + i);

        ov_value_object_set(loops, names[i], generate_loop(site->group[i]));

        struct listener *listener = &site->listener[i];
        listener->level = -120;
        listener->loudest = -120;
        listener->mixer =
            ov_mixer_core_create((ov_mixer_core_config){.loop = loop});

        ov_mc_loop_data data = {.socket = site->group[i], .volume = 100};
        snprintf(data.name, sizeof(data.name), "%s", names[i]);

        if (!ov_mixer_core_set_pcm(listener->mixer, cb_pcm, listener) ||
            !ov_mixer_core_join(listener->mixer, data))
            goto error;
    }

    if (!ov_interconnect_load_loops(site->self, conf))
        goto error;

    conf = ov_value_free(conf);

    if (scenario->merged[number]) {

        site->merge =
            ov_merge_core_create((ov_merge_core_config){.loop = loop});

        if (!ov_merge_core_update_begin(site->merge) ||
            !ov_merge_core_add(site->merge, "ab", site->group[0],
                               site->group[1]) ||
            !ov_merge_core_update_end(site->merge) ||
            !ov_merge_core_is_active(site->merge, "ab"))
            return false;
    }

    const size_t mixers = server ? LOOPS : LOOPS * (scenario->sites - 1);

    for (size_t i = 0; i < mixers; i++) {

        ov_mixer_app_config config = {
            .loop = loop,
            .io = site->io,
            .manager = site->self->config.socket.mixer};

        snprintf(config.login.path, sizeof(config.login.path), "%s",
                 test_mixer_password_path());

        site->mixer[i] = ov_mixer_app_create(config);
        if (!site->mixer[i])
            return false;
    }

    return true;

error:
    ov_value_free(conf);
    return false;
}

/*----------------------------------------------------------------------------*/

static void site_close(struct site *site) {

    for (size_t i = 0; i < MIXERS; i++)
        site->mixer[i] = ov_mixer_app_free(site->mixer[i]);

    for (size_t i = 0; i < LOOPS; i++)
        site->listener[i].mixer = ov_mixer_core_free(site->listener[i].mixer);

    site->merge = ov_merge_core_free(site->merge);
    site->self = ov_interconnect_free(site->self);
    site->io = ov_io_free(site->io);
}

/*----------------------------------------------------------------------------*/

/* Runs until each listener who is to hear him does, and for three windows more,
 * or while he is quiet until it is silent everywhere for two windows. False: not
 * within the deadline.
 *
 * The loudest window counts from the second one after all heard him: a frame may
 * come back while the sites connect, before the mixers know the SSRCs which they
 * leave out (docs/ARCHITECTURE.md). An echo which stays is in each window. */
static bool run_until(ov_event_loop *loop, struct site *sites,
                      const struct scenario *scenario, struct talker *talker,
                      bool talking) {

    const uint64_t start = ov_time_get_current_time_usecs();
    uint64_t window = start;
    size_t silent = 0;
    size_t heard = 0;

    talker->next_usec = start;

    while (ov_time_get_current_time_usecs() - start <
           2 * (uint64_t)TEST_DEADLINE_USECS) {

        loop->run(loop, 2 * 1000);

        const uint64_t now = ov_time_get_current_time_usecs();

        while (talking && (talker->next_usec <= now)) {

            if (!talk(talker, sites[scenario->site].group[scenario->loop]))
                return false;

            talker->next_usec += FRAME_USEC;
        }

        if (now - window < WINDOW_USEC)
            continue;

        window = now;

        bool all_heard = true;
        bool all_silent = true;

        for (size_t i = 0; i < scenario->sites; i++) {
            for (size_t k = 0; k < LOOPS; k++) {

                next_window(&sites[i].listener[k]);
                const double level = sites[i].listener[k].level;

                if (scenario->heard[i][k] && (level < LOUD))
                    all_heard = false;

                if (level > SILENT)
                    all_silent = false;
            }
        }

        silent = all_silent ? silent + 1 : 0;

        if (all_heard || (0 < heard))
            heard++;

        // (the window in which the last one heard him has some of the start)
        for (size_t i = 0; talking && (heard < 3) && (i < scenario->sites); i++)
            for (size_t k = 0; k < LOOPS; k++)
                sites[i].listener[k].loudest = -120;

        if (talking ? (all_heard && (4 < heard)) : (1 < silent))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool run_scenario(const struct scenario *scenario) {

    struct site sites[SITES] = {0};
    bool ok = false;

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 400, .max.timers = 400});

    struct talker talker = {
        .encoder =
            ov_codec_factory_get_codec(NULL, ov_codec_opus_id(), TALKER, 0),
        .socket = ov_mc_socket_sender_any(NULL)};

    if (!loop || !talker.encoder || (-1 == talker.socket))
        goto done;

    for (size_t i = 0; i < scenario->sites; i++) {
        if (!site_open(&sites[i], i, loop, scenario, i ? &sites[0] : NULL))
            goto done;
    }

    const bool heard = run_until(loop, sites, scenario, &talker, true);
    const bool silent = run_until(loop, sites, scenario, &talker, false);

    ok = heard && silent;

    fprintf(stdout, "%s: heard %i, silent %i\n", scenario->name, heard, silent);

    for (size_t i = 0; i < scenario->sites; i++) {
        for (size_t k = 0; k < LOOPS; k++) {

            const struct listener *listener = &sites[i].listener[k];

            fprintf(stdout, "   site %zu loop %zu: %.1f dBFS, then %.1f\n", i, k,
                    listener->loudest, listener->level);

            if (!scenario->heard[i][k] && (listener->loudest > SILENT))
                ok = false;
        }
    }

done:
    for (size_t i = 0; i < SITES; i++)
        site_close(&sites[i]);

    ov_codec_free(talker.encoder);
    if (-1 != talker.socket)
        close(talker.socket);

    ov_event_loop_free(loop);
    return ok;
}

/*----------------------------------------------------------------------------*/

int check_merged_at_both_sites(void) {

    if (!ov_test_multicast_delivered()) {
        fprintf(stdout, "multicast is not delivered - skipped\n");
        return testrun_log_success();
    }

    const struct scenario scenario = {
        .name = "merged at both sites",
        .sites = 2,
        .merged = {true, true},
        .heard = {{true, true}, {true, true}}};

    testrun(run_scenario(&scenario));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Who talks at the other site is heard in both loops here, but not sent back
 * to the other loop there */
int check_merged_at_one_site(void) {

    if (!ov_test_multicast_delivered()) {
        fprintf(stdout, "multicast is not delivered - skipped\n");
        return testrun_log_success();
    }

    const struct scenario here = {.name = "merged at the site of the talker",
                                  .sites = 2,
                                  .merged = {true, false},
                                  .heard = {{true, true}, {true, true}}};

    testrun(run_scenario(&here));

    const struct scenario there = {.name = "merged at the other site",
                                   .sites = 2,
                                   .merged = {false, true},
                                   .heard = {{true, false}, {true, true}}};

    testrun(run_scenario(&there));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Two remotes of one server: each one hears the other one still */
int check_three_sites(void) {

    if (!ov_test_multicast_delivered()) {
        fprintf(stdout, "multicast is not delivered - skipped\n");
        return testrun_log_success();
    }

    const struct scenario apart = {
        .name = "three sites, not merged",
        .sites = 3,
        .site = 1,
        .heard = {{true, false}, {true, false}, {true, false}}};

    testrun(run_scenario(&apart));

    const struct scenario merged = {
        .name = "three sites, all merged",
        .sites = 3,
        .merged = {true, true, true},
        .site = 1,
        .heard = {{true, true}, {true, true}, {true, true}}};

    testrun(run_scenario(&merged));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_mixer_interconnect_echo_test",

            domains_init,

            check_merged_at_both_sites,
            check_merged_at_one_site,
            check_three_sites,

            domains_deinit);
