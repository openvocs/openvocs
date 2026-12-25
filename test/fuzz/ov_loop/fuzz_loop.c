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
#include "fuzz.h"

#include <math.h>
#include <ov_loop/ov_mc_loop_data.h>
#include <ov_loop/ov_mixer_msg.h>
#include <ov_loop/ov_mixer_registry.h>
#include <ov_value/ov_value.h>

static void check_mixer_config(const ov_mixer_config *cfg) {
    FUZZ_CHECK(isfinite(cfg->vad.zero_crossings_rate_threshold_hertz));
    FUZZ_CHECK(isfinite(cfg->vad.powerlevel_density_threshold_db));
    FUZZ_CHECK(isfinite(cfg->agc.target_level_dbfs));
    FUZZ_CHECK(isfinite(cfg->agc.min_gain_db));
    FUZZ_CHECK(isfinite(cfg->agc.max_gain_db));
    FUZZ_CHECK(isfinite(cfg->agc.noise_gate_dbfs));
    FUZZ_CHECK(isfinite(cfg->agc.attack_ms));
    FUZZ_CHECK(isfinite(cfg->agc.release_ms));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();

    if (size > 4096)
        return 0;

    /* 1. JSON parsing for ov_mc_loop_data and ov_mixer_msg */
    ov_value *json = ov_value_json_parse((const char *)data, size,
                                         ov_value_config_default(), NULL);
    if (json) {

        /* ov_mc_loop_data roundtrip & invariants */
        ov_mc_loop_data ld = ov_mc_loop_data_from_value(json);
        FUZZ_CHECK(0 != memchr(ld.name, 0, sizeof(ld.name)));
        FUZZ_CHECK(ld.volume <= 100);
        ov_value *rt = ov_mc_loop_data_to_value(ld);
        if (rt) {
            ov_mc_loop_data ld2 = ov_mc_loop_data_from_value(rt);
            FUZZ_CHECK(0 == strcmp(ld.name, ld2.name));
            FUZZ_CHECK(ld.volume == ld2.volume);
            rt = ov_value_free(rt);
        }

        /* ov_mixer_msg parsers & finite double invariants */
        ov_mixer_config cfg1 = ov_mixer_msg_configure_from_value(json);
        check_mixer_config(&cfg1);
        ov_value *mcfg = ov_mixer_msg_configure(cfg1);
        ov_value_free(mcfg);

        ov_mixer_config cfg2 = ov_mixer_config_from_value(json);
        check_mixer_config(&cfg2);

        (void)ov_mixer_msg_acquire_get_username(json);
        ov_mixer_forward fwd = ov_mixer_msg_acquire_get_forward(json);
        ov_value *macq = ov_mixer_msg_acquire("fuzzuser", fwd);
        ov_value_free(macq);
        ov_value *mfwd = ov_mixer_msg_forward("fuzzuser", fwd);
        ov_value_free(mfwd);

        ov_mc_loop_data join = ov_mixer_msg_join_from_value(json);
        FUZZ_CHECK(0 != memchr(join.name, 0, sizeof(join.name)));
        FUZZ_CHECK(join.volume <= 100);
        ov_value *mjoin = ov_mixer_msg_join(join);
        ov_value_free(mjoin);

        (void)ov_mixer_msg_leave_from_value(json);
        (void)ov_mixer_msg_volume_get_name(json);
        (void)ov_mixer_msg_volume_get_volume(json);

        uint32_t ssrcs[OV_MIXER_MSG_IGNORE_MAX];
        size_t ssrcs_count = 0;
        (void)ov_mixer_msg_ignore_get_ssrcs(json, ssrcs, &ssrcs_count);

        json = ov_value_free(json);
    }

    /* 2. Stateful ov_mixer_registry bytecode state machine */
    ov_mixer_registry *reg =
        ov_mixer_registry_create((ov_mixer_registry_config){0});
    FUZZ_CHECK(0 != reg);

    ov_socket_data remote = {.host = "127.0.0.1", .port = 5000};

    /* Invalid sockets (<= 0) must always be rejected */
    FUZZ_CHECK(!ov_mixer_registry_register_mixer(reg, 0, &remote));
    FUZZ_CHECK(!ov_mixer_registry_register_mixer(reg, -1, &remote));

    size_t pos = 0;
    size_t steps = 0;

    while ((pos + 2 <= size) && (steps < 128)) {

        const uint8_t op = data[pos++];
        const uint8_t arg = data[pos++];
        const int sock = (int)(arg % 16) - 2; /* -2..13 exercises invalid <=0 */

        char uuid[32] = {0};
        snprintf(uuid, sizeof(uuid), "u%u", (unsigned)(arg % 12));

        switch (op % 7) {
        case 0:
            remote.port = (uint16_t)(1000 + arg);
            if (sock <= 0) {
                FUZZ_CHECK(
                    !ov_mixer_registry_register_mixer(reg, sock, &remote));
            } else {
                FUZZ_CHECK(
                    ov_mixer_registry_register_mixer(reg, sock, &remote));
            }
            break;
        case 1:
            (void)ov_mixer_registry_unregister_mixer(reg, sock);
            break;
        case 2: {
            ov_mixer_data d = ov_mixer_registry_acquire_user(reg, uuid);
            if (0 != d.user[0]) {
                FUZZ_CHECK(0 == strcmp(d.user, uuid));
                FUZZ_CHECK(d.socket > 0);
            }
            break;
        }
        case 3:
            (void)ov_mixer_registry_get_user(reg, uuid);
            break;
        case 4:
            (void)ov_mixer_registry_get_socket(reg, sock);
            break;
        case 5:
            FUZZ_CHECK(ov_mixer_registry_release_user(reg, uuid));
            break;
        case 6: {
            /* Oversized UUID check */
            char big[OV_HOST_NAME_MAX + 4];
            memset(big, 'x', sizeof(big) - 1);
            big[sizeof(big) - 1] = 0;
            FUZZ_CHECK(!ov_mixer_registry_release_user(reg, big));
            FUZZ_CHECK(0 == ov_mixer_registry_acquire_user(reg, big).socket);
            break;
        }
        }

        ov_mixer_registry_count cnt = ov_mixer_registry_count_mixers(reg);
        FUZZ_CHECK(cnt.used <= cnt.mixers);
        ++steps;
    }

    reg = ov_mixer_registry_free(reg);
    FUZZ_CHECK(0 == reg);

    return 0;
}
