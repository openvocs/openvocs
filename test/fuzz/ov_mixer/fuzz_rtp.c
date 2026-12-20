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

#include "../../../src/lib/ov_mixer/src/ov_mixer_core.c"

/*
 *      What anybody may send to the multicast group of a loop. A list of
 *
 *          flags (1 byte), length (1 byte), packet
 *
 *      flags & 3: the loop, flags & 4: mix afterwards
 */

static void mix_now(ov_mixer_core *core) {

    ov_event_loop_timer_unset(core->config.loop, core->mix_timer, NULL);
    cb_mix(0, core);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;

    fuzz_setup();
    if (2 > size) return 0;
    if (!loop)
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    ov_mixer_core *core = ov_mixer_core_create((ov_mixer_core_config){
        .loop = loop,
        .mixer = {.agc.enabled = data[0] & 1,
                  .incoming_vad = data[0] & 2,
                  .drop_no_va = data[0] & 4,
                  .rtp_keepalive = data[0] & 8,
                  .normalize_mixing_result_by_square_root = data[0] & 16}});
    FUZZ_CHECK(core);

    // (nobody listens there)
    FUZZ_CHECK(ov_mixer_core_set_forward(
        core, (ov_mixer_forward){
                  .socket = {.host = "127.0.0.1", .port = 9, .type = UDP},
                  .ssrc = 1,
                  .payload_type = 100}));

    size_t pos = 1;

    while (pos + 2 <= size) {

        uint8_t flags = data[pos];
        size_t len = data[pos + 1];
        pos += 2;
        if (len > size - pos) len = size - pos;

        // of its size: a read behind it is found
        uint8_t *packet = malloc(len ? len : 1);
        FUZZ_CHECK(packet);
        memcpy(packet, data + pos, len);
        pos += len;

        ov_mc_loop_data from = {.volume = 25 * (flags & 3)};
        snprintf(from.name, sizeof(from.name), "loop%i", flags & 3);
        ov_socket_data remote = {.host = "127.0.0.1", .port = 1};

        cb_io_multicast(core, &from, packet, len, &remote);
        free(packet);

        FUZZ_CHECK(OV_MIXER_CORE_MAX_STREAMS >=
                   ov_dict_count(core->codec.codecs));

        if (flags & 4) mix_now(core);
    }

    mix_now(core);
    FUZZ_CHECK(!ov_mixer_core_free(core));
    return 0;
}
