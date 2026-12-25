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
 *      flags & 3: the loop, flags & 4: mix afterwards,
 *      (flags >> 3) & 3: the sender (one of 4 IPv4 addresses),
 *      flags & 0x20: the streams age (idle, may be taken over) before,
 *      flags & 0x40: they age beyond their lifetime (collected),
 *      flags & 0x80: a new window of the budget of new streams
 *
 *      data[0] >> 5: limit.streams_per_sender (0: the default)
 */

static void mix_now(ov_mixer_core *core) {

    ov_event_loop_timer_unset(core->config.loop, core->mix_timer, NULL);
    cb_mix(0, core);
}

/*----------------------------------------------------------------------------*/

static bool age_stream(const void *key, void *value, void *data) {

    (void)key;
    RtpStream *stream = value;
    uint64_t by = *(uint64_t *)data;

    if (stream) {
        stream->last_used_secs =
            (stream->last_used_secs > by) ? stream->last_used_secs - by : 0;
        stream->last_frame_usecs = 0;
    }

    return true;
}

/* As if time went by: share, eviction, takeover and the collection of the
 * streams are reached, which the seconds of a run of the fuzzer never do */
static void age_streams(ov_mixer_core *core, uint8_t flags) {

    if (flags & 0x20) {
        uint64_t by = 5 + STREAM_IDLE_SECS;
        ov_dict_for_each(core->codec.codecs, &by, age_stream);
    }

    if (flags & 0x40) {
        uint64_t by = STREAM_LIFETIME_SECS;
        ov_dict_for_each(core->codec.codecs, &by, age_stream);
        codec_gc_run(core);
    }

    if (flags & 0x80) {
        core->new_streams.since_usecs =
            (core->new_streams.since_usecs > NEW_STREAMS_WINDOW_USECS)
                ? core->new_streams.since_usecs - NEW_STREAMS_WINDOW_USECS
                : 0;
    }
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
                  .normalize_mixing_result_by_square_root = data[0] & 16,
                  .limit.streams_per_sender = data[0] >> 5}});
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
        // the sender: its address is what the streams are counted for
        ov_socket_data remote = {.port = 1};
        snprintf(remote.host, sizeof(remote.host), "10.0.0.%i",
                 1 + ((flags >> 3) & 3));
        FUZZ_CHECK(ov_socket_fill_sockaddr_storage(&remote.sa, AF_INET,
                                                   remote.host, remote.port));

        age_streams(core, flags);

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
