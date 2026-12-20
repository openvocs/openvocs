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

#include "../../../src/lib/ov_interconnect/src/ov_interconnect_internal.h"

#include <stdlib.h>
#include <string.h>

static ov_interconnect *g_ic = NULL;
static ov_event_loop *g_loop = NULL;

static void *fuzz_peer_free(void *data) {
    free(data);
    return NULL;
}

static void init_interconnect_fixture(void) {

    if (g_ic)
        return;

    g_loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 64, .max.timers = 64});

    g_ic = calloc(1, sizeof(ov_interconnect));
    if (!g_ic)
        return;

    g_ic->magic_byte = OV_INTERCONNECT_MAGIC_BYTES;
    g_ic->config.loop = g_loop;
    g_ic->config.socket.client = false;
    snprintf(g_ic->config.name, sizeof(g_ic->config.name), "fuzz_ic");
    snprintf(g_ic->config.password, sizeof(g_ic->config.password), "fuzzpass");
    snprintf(g_ic->command_password, sizeof(g_ic->command_password),
             "fuzzpass");

    // one password for everybody, who gets each loop
    g_ic->legacy = calloc(1, sizeof(Identity));
    if (!g_ic->legacy)
        return;

    g_ic->legacy->legacy = true;
    g_ic->legacy->sessions = IMPL_LOOP_LANES_MAX;
    snprintf(g_ic->legacy->password, sizeof(g_ic->legacy->password),
             "fuzzpass");

    ov_dict_config icfg = ov_dict_string_key_config(8);
    icfg.value.data_function.free = ov_interconnect_i_identity_free;
    g_ic->identities = ov_dict_create(icfg);

    g_ic->socket.signaling = -1;
    g_ic->socket.media = -1;
    g_ic->socket.mixer = -1;
    g_ic->socket.cc = -1;
    g_ic->respawn.timer = OV_TIMER_INVALID;

    ov_dict_config scfg = ov_dict_intptr_key_config(64);
    scfg.value.data_function.free = ov_interconnect_session_free;
    g_ic->session.by_signaling = ov_dict_create(scfg);
    g_ic->session.by_media_remote = ov_dict_create(ov_dict_string_key_config(64));

    ov_dict_config lcfg = ov_dict_string_key_config(64);
    lcfg.value.data_function.free = ov_interconnect_loop_free;
    g_ic->loops = ov_dict_create(lcfg);

    ov_dict_config pcfg = ov_dict_intptr_key_config(64);
    pcfg.value.data_function.free = fuzz_peer_free;
    g_ic->peers = ov_dict_create(pcfg);

    g_ic->registered = ov_dict_create(ov_dict_intptr_key_config(64));

    ov_auth_throttle_config tcfg = ov_auth_throttle_config_default();
    tcfg.max_entries_per_bucket = 32;
    g_ic->throttle = ov_auth_throttle_create(tcfg);

    g_ic->mixers = ov_mixer_registry_create((ov_mixer_registry_config){0});
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    init_interconnect_fixture();

    if (!g_ic || size < 2 || size > 4096)
        return 0;

    uint8_t mode = data[0];
    ov_value *msg = ov_value_json_parse((const char *)(data + 1), size - 1,
                                        ov_value_config_default(), NULL);
    if (!msg)
        return 0;

    /* Sanitization invariant on inbound signaling/auth payloads */
    ov_value *sanitized = ov_auth_sanitize_request(msg);
    if (sanitized) {
        FUZZ_CHECK(NULL ==
                   ov_value_pointer_get(sanitized, "/parameter/password"));
        FUZZ_CHECK(NULL ==
                   ov_value_pointer_get(sanitized, "/parameter/session"));
        ov_value_free(sanitized);
    }

    const int sock = 77;
    g_ic->config.socket.client = (0 != (mode & 0x01));

    /* Optionally mark signaling peer / CC socket as already registered so
     * post-auth media/loop/mixer handlers are deeply exercised. */
    if (mode & 0x02) {
        Peer *peer = ov_interconnect_i_peer_create(g_ic, sock);
        if (peer) {
            peer->registered = true;
            peer->identity = g_ic->legacy;
            peer->sent.reg = true;
            peer->sent.media = true;
            peer->sent.loops = true;
        }
        ov_dict_set(g_ic->registered, (void *)(intptr_t)sock, (void *)1, NULL);
    }

    switch ((mode >> 2) & 0x07) {
    case 0:
        ov_interconnect_i_event_signaling_register(g_ic, "register", sock, msg);
        break;
    case 1:
        ov_interconnect_i_event_signaling_connect_media(
            g_ic, "connect_media", sock, msg);
        break;
    case 2:
        ov_interconnect_i_event_signaling_connect_loops(
            g_ic, "connect_loops", sock, msg);
        break;
    case 3:
        ov_interconnect_i_event_cc_register(g_ic, "register", sock, msg);
        break;
    case 4:
        ov_interconnect_i_event_cc_loop(g_ic, "loop", sock, msg);
        break;
    case 5:
        ov_interconnect_i_event_mixer_register(g_ic, "register", sock, msg);
        break;
    case 6:
        ov_interconnect_i_event_mixer_acquire(g_ic, "acquire", sock, msg);
        break;
    default:
        ov_interconnect_i_event_mixer_join(g_ic, "join", sock, msg);
        break;
    }

    /* Clean up per-iteration peer/session/mixer/loop state */
    ov_interconnect_i_cb_signaling_close(g_ic, sock);
    ov_interconnect_i_cb_cc_close(g_ic, sock);
    ov_interconnect_i_cb_mixer_close(g_ic, sock);
    ov_dict_clear(g_ic->loops);

    ov_auth_cleanse_request_secrets(msg);
    FUZZ_CHECK(NULL == ov_value_pointer_get(msg, "/parameter/password"));

    ov_value_free(msg);
    return 0;
}
