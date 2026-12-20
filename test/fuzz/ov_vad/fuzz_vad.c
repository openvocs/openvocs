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
        @file           fuzz_vad.c

        Deep stateful fuzzer for ov_vad_core and PCM16 VAD signal analysis:
        - JSON config parsing (ov_vad_config & ov_vad_core_config)
        - Live ov_vad_core instance lifecycle, threshold mutation (finite/NaN/Inf),
          loop-set transactional updates, removal, and active-loop reporting
        - Direct RTP/RTCP/talker/Opus ingress through handle_loop_io(),
          talker eviction, idle timeout checks, and garbage collection
        - PCM16 VAD parameter & amplitude extraction invariants across fuzzed
          audio slices and scale/fade paths.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

#include "../../../src/lib/ov_vad/src/ov_vad_core.c"

#include <arpa/inet.h>
#include <math.h>
#include <ov_net/ov_event_loop.h>
#include <ov_pcm16s/ov_pcm16_mod.h>
#include <ov_rtp/ov_rtp_frame.h>
#include <ov_value/ov_vad_config.h>
#include <ov_value/ov_value.h>

static void fuzz_vad_cb(void *userdata, const char *loop, bool on) {

    size_t *events = userdata;
    FUZZ_CHECK(NULL != loop);
    (void)on;
    if (events)
        (*events)++;
}

static vad_loop *create_fuzz_loop(ov_vad_core *core, const char *name) {

    vad_loop *loop = calloc(1, sizeof(vad_loop));
    if (!loop)
        return NULL;

    loop->magic_bytes = OV_VAD_LOOP_MAGIC_BYTES;
    loop->core = core;
    loop->socket = -1;
    loop->name = ov_string_dup(name);
    if (!loop->name || !ov_dict_set(core->loops, ov_string_dup(name), loop, 0)) {
        loop_release(loop);
        return NULL;
    }
    return loop;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    if (size < 8 || size > 4096)
        return 0;

    /* 1. Exercise VAD JSON configuration parsing */
    ov_vad_core_config core_cfg = {0};
    ov_value *json = ov_value_json_parse((const char *)data, size,
                                         ov_value_config_default(), NULL);
    if (json) {
        (void)ov_vad_config_from_value(json);
        core_cfg = ov_vad_core_config_from_value(json);
        json = ov_value_free(json);
    }

    /* 2. Stateful ov_vad_core lifecycle, threshold/loop-set & RTP/Opus ingress */
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
    if (loop) {
        size_t cb_events = 0;
        core_cfg.loop = loop;
        core_cfg.callbacks.userdata = &cb_events;
        core_cfg.callbacks.vad = fuzz_vad_cb;

        ov_vad_core *vad = ov_vad_core_create(core_cfg);
        if (vad) {
            FUZZ_CHECK(vad == ov_vad_core_cast(vad));
            FUZZ_CHECK(0 == ov_vad_core_count_loops(vad));

            /* Threshold mutation: NaN/Inf MUST be refused, finite values accepted */
            ov_vad_config bad_nan = {.zero_crossings_rate_threshold_hertz = NAN,
                                     .powerlevel_density_threshold_db = -50.0};
            FUZZ_CHECK(!ov_vad_core_set_vad(vad, bad_nan));
            ov_vad_config bad_inf = {
                .zero_crossings_rate_threshold_hertz = 1000.0,
                .powerlevel_density_threshold_db = INFINITY};
            FUZZ_CHECK(!ov_vad_core_set_vad(vad, bad_inf));

            double zcr = (double)(data[0] * 100);
            double pwr = -((double)(data[1] % 120));
            ov_vad_config good = {.zero_crossings_rate_threshold_hertz = zcr,
                                  .powerlevel_density_threshold_db = pwr};
            FUZZ_CHECK(ov_vad_core_set_vad(vad, good));

            ov_vad_config cur = ov_vad_core_get_vad(vad);
            FUZZ_CHECK(isfinite(cur.zero_crossings_rate_threshold_hertz));
            FUZZ_CHECK(isfinite(cur.powerlevel_density_threshold_db));

            /* Exercise transactional loop update & invalid socket/name handling */
            FUZZ_CHECK(ov_vad_core_update_loops_begin(vad));
            char lname[32] = {0};
            size_t nlen = (size > 18) ? 16 : (size - 2);
            memcpy(lname, data + 2, nlen);
            ov_socket_configuration bad_sock = {.type = UDP};
            FUZZ_CHECK(!ov_vad_core_add_loop(vad, lname, bad_sock));
            ov_socket_configuration group = {.host = "224.0.0.1", .type = UDP};
            FUZZ_CHECK(ov_vad_core_add_loop(vad, lname, group));
            FUZZ_CHECK(1 == ov_vad_core_count_loops(vad));
            FUZZ_CHECK(ov_vad_core_update_loops_end(vad));
            FUZZ_CHECK(ov_vad_core_remove_loop(vad, lname));
            (void)ov_vad_core_report_active_loops(vad);
            FUZZ_CHECK(0 == ov_vad_core_count_loops(vad));

            /* 2b. RTP/RTCP/talker/Opus ingress via handle_loop_io() */
            vad_loop *vloop = create_fuzz_loop(vad, "fuzz_ingress");
            if (vloop) {
                uint64_t now = 1000000;

                /* Feed raw input directly as datagram (tests malformed RTP &
                 * RFC 5761 RTCP range 192..223) */
                struct sockaddr_storage from = {0};
                struct sockaddr_in *in = (struct sockaddr_in *)&from;
                in->sin_family = AF_INET;
                in->sin_addr.s_addr = htonl(0x0a000001u);
                in->sin_port = htons(12345);

                (void)handle_loop_io(vad, vloop, data, size, &from, now);

                /* Verify RFC 5761 RTCP packet type is always dropped */
                uint8_t rtcp[24] = {0x80, (uint8_t)(192 + (data[0] % 32)),
                                    0, 5, 0, 0, 0, 1};
                FUZZ_CHECK(!handle_loop_io(vad, vloop, rtcp, sizeof(rtcp),
                                           &from, now));

                /* Slice input into multiple RTP-framed Opus packets across
                 * different SSRCs to fuzz talker creation, Opus decode, VAD
                 * hysteresis, idle timeout, and GC */
                size_t pos = 0;
                uint16_t seq = 0;
                for (size_t pkt = 0; (pkt < 12) && (pos + 2 < size); ++pkt) {
                    uint8_t tag = data[pos++];
                    size_t plen = 1 + (data[pos++] % 64);
                    if (plen > size - pos) {
                        plen = size - pos;
                    }

                    uint32_t ssrc = (uint32_t)(tag % 6);
                    in->sin_addr.s_addr = htonl(0x0a000000u | ssrc);

                    uint8_t rtp[12 + 64] = {0};
                    rtp[0] = 0x80; /* V=2 */
                    rtp[1] = 100;  /* PT=100 (Opus) */
                    rtp[2] = (uint8_t)(seq >> 8);
                    rtp[3] = (uint8_t)(seq & 0xff);
                    seq += (uint16_t)(1 + (tag >> 6));
                    uint32_t ts = (uint32_t)(pkt * 960);
                    rtp[4] = (uint8_t)(ts >> 24);
                    rtp[5] = (uint8_t)(ts >> 16);
                    rtp[6] = (uint8_t)(ts >> 8);
                    rtp[7] = (uint8_t)(ts & 0xff);
                    rtp[8] = (uint8_t)(ssrc >> 24);
                    rtp[9] = (uint8_t)(ssrc >> 16);
                    rtp[10] = (uint8_t)(ssrc >> 8);
                    rtp[11] = (uint8_t)(ssrc & 0xff);
                    memcpy(rtp + 12, data + pos, plen);
                    pos += plen;

                    now += 20000;
                    (void)handle_loop_io(vad, vloop, rtp, 12 + plen, &from,
                                         now);
                }

                /* Exercise idle timeout & talker GC paths */
                now += TALKER_SILENT_USECS + 1;
                (void)check_idle(vloop->name, vloop, &now);
                now += TALKER_OUTDATED_USECS + 1;
                (void)gc_loop(vloop->name, vloop, &now);
                (void)ov_vad_core_report_active_loops(vad);
            }

            vad = ov_vad_core_free(vad);
        }
        loop = ov_event_loop_free(loop);
    }

    /* 3. PCM16 VAD feature extraction, audio params & scaling invariants */
    size_t num_samples = size / sizeof(int16_t);
    if (num_samples > 0) {
        int16_t *samples = malloc(num_samples * sizeof(int16_t));
        int32_t *scaled = malloc(num_samples * sizeof(int32_t));
        FUZZ_CHECK(samples && scaled);

        memcpy(samples, data, num_samples * sizeof(int16_t));

        ov_vad_parameters params = {0};
        int16_t max_amp = 0;
        FUZZ_CHECK(ov_pcm_16_get_audio_params(num_samples, samples, &params,
                                              &max_amp));
        FUZZ_CHECK(isfinite(params.zero_crossings_per_sample));
        FUZZ_CHECK(isfinite(params.powerlevel_density_per_sample));
        FUZZ_CHECK(params.zero_crossings_per_sample >= 0.0);
        FUZZ_CHECK(params.powerlevel_density_per_sample >= 0.0);
        FUZZ_CHECK(max_amp >= 0);

        double scale = ((double)((int8_t)data[0])) / 16.0;
        double scale_end = ((double)((int8_t)data[1])) / 16.0;
        FUZZ_CHECK(
            ov_pcm_16_scale_to_32_bare(num_samples, samples, scaled, scale));
        FUZZ_CHECK(ov_pcm_16_fade_to_32(num_samples, samples, scaled, scale,
                                        scale_end));

        free(scaled);
        free(samples);
    }

    return 0;
}
