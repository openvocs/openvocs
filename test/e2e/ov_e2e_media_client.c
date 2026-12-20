/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_e2e_media_client.c

        The audio of a voice client, without a browser: what a browser does
        with the offer of ov_cc_ice_proxy. Used by scripts/e2e_test.py, which
        does the signaling (websocket of ov_cc_vocs) and passes offer and
        candidates on.

        It answers the offer with ov_ice (ICE, DTLS as client, SRTP), sends
        a tone as Opus, and decodes what it receives to tell how loud it is.

            ov_e2e_media_client CERTIFICATE KEY

        Commands, one in each line of stdin:

            offer HEX               SDP of the proxy, in hex
            candidate STRING        candidate of the proxy ("candidate:...")
            end_of_candidates
            talk MILLISECONDS       send a tone for that long
            report                  what was received since the last report
            quit                    (as well: end of stdin)

        Answers, one in each line of stdout, all start with "@ ":

            @ answer HEX            SDP of the answer, in hex
            @ candidate UFRAG STRING
            @ end_of_candidates
            @ state completed | failed | dropped
            @ talked PACKETS
            @ heard PACKETS DBFS    RTP packets received, and the level of
                                    their audio in dBFS (-100: none decoded)
            @ error TEXT

        Never part of an installation.

        ------------------------------------------------------------------------
*/
#include <ov_ice/ov_ice.h>
#include <ov_log/ov_log.h>
#include <ov_net/ov_event_loop.h>
#include <ov_sdp/ov_sdp.h>

#include <opus.h>

#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SAMPLE_RATE 48000
#define FRAME_SAMPLES 960 // 20 ms
#define FRAME_USEC (20 * 1000)
#define POLL_USEC (5 * 1000)
#define TONE_HERTZ 440.0
#define TONE_AMPLITUDE 8000.0
#define MAX_FRAME_SAMPLES 5760 // 120 ms, the longest of Opus

struct client {

    ov_event_loop *loop;
    ov_ice *ice;
    char session[40];

    OpusEncoder *encoder;
    OpusDecoder *decoder;

    uint8_t payload_type;
    uint16_t sequence;
    uint32_t timestamp;
    double phase;

    // talk
    uint64_t frames_left;
    uint64_t frames_sent;

    // report
    uint64_t packets;
    uint64_t samples;
    double squares;

    char line[70000];
    size_t used;

    bool quit;
};

/*----------------------------------------------------------------------------*/

static void say(const char *format, ...) {

    va_list args;
    va_start(args, format);
    fputs("@ ", stdout);
    vfprintf(stdout, format, args);
    fputc('\n', stdout);
    fflush(stdout);
    va_end(args);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      ICE
 *
 *      ------------------------------------------------------------------------
 */

static void cb_drop(void *userdata, const char *uuid) {

    struct client *self = userdata;
    UNUSED(uuid);

    self->session[0] = 0;
    say("state dropped");
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *uuid, ov_ice_state state) {

    UNUSED(userdata);
    UNUSED(uuid);

    if (OV_ICE_COMPLETED == state) say("state completed");
    if ((OV_ICE_FAILED == state) || (OV_ICE_ERROR == state))
        say("state failed");
}

/*----------------------------------------------------------------------------*/

/* RTP of the proxy: the mix of the loops joined */
static void cb_io(void *userdata, const char *uuid, int stream_id,
                  uint8_t *buffer, size_t size) {

    struct client *self = userdata;
    UNUSED(uuid);
    UNUSED(stream_id);

    if (size < 12) return;

    size_t header = 12 + 4 * (buffer[0] & 0x0F);

    // header extension
    if (buffer[0] & 0x10) {
        if (size < header + 4) return;
        header += 4 + 4 * (((size_t)buffer[header + 2] << 8) |
                           buffer[header + 3]);
    }

    if (size <= header) return;

    self->packets++;

    opus_int16 pcm[MAX_FRAME_SAMPLES] = {0};

    int samples = opus_decode(self->decoder, buffer + header,
                              (opus_int32)(size - header), pcm,
                              MAX_FRAME_SAMPLES, 0);

    for (int i = 0; i < samples; i++) {
        self->squares += (double)pcm[i] * (double)pcm[i];
        self->samples++;
    }
}

/*----------------------------------------------------------------------------*/

static bool cb_candidate(void *userdata, const char *uuid, const char *ufrag,
                         int stream_id, ov_ice_candidate candidate) {

    UNUSED(userdata);
    UNUSED(uuid);
    UNUSED(stream_id);

    char *allocated = NULL;
    const char *string = candidate.string;

    if (!string) {
        allocated = ov_ice_candidate_to_string(&candidate);
        string = allocated;
    }

    if (string) say("candidate %s candidate:%s", ufrag ? ufrag : "-", string);

    free(allocated);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_end_of_candidates(void *userdata, const char *uuid,
                                 int stream_id) {

    UNUSED(userdata);
    UNUSED(uuid);
    UNUSED(stream_id);

    say("end_of_candidates");
    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      COMMANDS
 *
 *      ------------------------------------------------------------------------
 */

static int hex_value(char c) {

    if ((c >= '0') && (c <= '9')) return c - '0';
    if ((c >= 'a') && (c <= 'f')) return c - 'a' + 10;
    if ((c >= 'A') && (c <= 'F')) return c - 'A' + 10;
    return -1;
}

/*----------------------------------------------------------------------------*/

static void command_offer(struct client *self, const char *hex) {

    size_t length = strlen(hex) / 2;
    char *text = calloc(1, length + 1);
    if (!text) return;

    for (size_t i = 0; i < length; i++) {

        int high = hex_value(hex[2 * i]);
        int low = hex_value(hex[2 * i + 1]);

        if ((high < 0) || (low < 0)) {
            say("error offer is no hex");
            free(text);
            return;
        }

        text[i] = (char)((high << 4) | low);
    }

    // the payload type of Opus is the one of the offer
    const char *rtpmap = strstr(text, " opus/");
    while (rtpmap && (rtpmap > text) && (':' != rtpmap[-1])) rtpmap--;
    if (rtpmap) self->payload_type = (uint8_t)atoi(rtpmap);

    ov_sdp_session *sdp = ov_sdp_parse(text, length);
    free(text);

    if (!sdp) {
        say("error offer is no SDP");
        return;
    }

    // changes the SDP to the answer
    const char *id = ov_ice_create_session_answer(self->ice, sdp);
    char *answer = id ? ov_sdp_stringify(sdp, false) : NULL;

    if (!id || !answer) {
        say("error no answer for the offer");
    } else {

        snprintf(self->session, sizeof(self->session), "%s", id);

        fputs("@ answer ", stdout);
        for (const char *c = answer; *c; c++)
            fprintf(stdout, "%02x", (unsigned char)*c);
        fputc('\n', stdout);
        fflush(stdout);
    }

    free(answer);
    ov_sdp_session_free(sdp);
}

/*----------------------------------------------------------------------------*/

static void command_candidate(struct client *self, const char *string) {

    ov_ice_candidate *candidate =
        ov_ice_candidate_from_string_candidate(string, strlen(string));

    if (!candidate ||
        !ov_ice_add_candidate(self->ice, self->session, 0, candidate))
        say("error candidate not added: %s", string);

    ov_ice_candidate_free(candidate);
}

/*----------------------------------------------------------------------------*/

static bool send_frame(uint32_t id, void *data) {

    struct client *self = data;
    UNUSED(id);

    if (0 == self->frames_left) return true;

    opus_int16 pcm[FRAME_SAMPLES] = {0};

    for (size_t i = 0; i < FRAME_SAMPLES; i++) {
        pcm[i] = (opus_int16)(TONE_AMPLITUDE * sin(self->phase));
        self->phase += 2.0 * M_PI * TONE_HERTZ / SAMPLE_RATE;
    }

    uint8_t rtp[1500] = {0};
    rtp[0] = 0x80;
    rtp[1] = self->payload_type;
    rtp[2] = (uint8_t)(self->sequence >> 8);
    rtp[3] = (uint8_t)(self->sequence);
    rtp[4] = (uint8_t)(self->timestamp >> 24);
    rtp[5] = (uint8_t)(self->timestamp >> 16);
    rtp[6] = (uint8_t)(self->timestamp >> 8);
    rtp[7] = (uint8_t)(self->timestamp);
    // the SSRC is set by ov_ice: the one of the answer

    opus_int32 bytes = opus_encode(self->encoder, pcm, FRAME_SAMPLES, rtp + 12,
                                   sizeof(rtp) - 12 - 100);

    if ((bytes > 0) &&
        (0 < ov_ice_stream_send(self->ice, self->session, 0, rtp,
                                12 + (size_t)bytes)))
        self->frames_sent++;

    self->sequence++;
    self->timestamp += FRAME_SAMPLES;
    self->frames_left--;

    if (0 == self->frames_left) {
        say("talked %llu", (unsigned long long)self->frames_sent);
        return true;
    }

    self->loop->timer.set(self->loop, FRAME_USEC, self, send_frame);
    return true;
}

/*----------------------------------------------------------------------------*/

static void command(struct client *self, char *line) {

    char *arg = strchr(line, ' ');
    if (arg) *arg++ = 0;

    if (0 == strcmp(line, "quit")) {
        self->quit = true;
        self->loop->stop(self->loop);
        return;
    }

    if ((0 == strcmp(line, "offer")) && arg) {
        command_offer(self, arg);
        return;
    }

    if ((0 == strcmp(line, "candidate")) && arg) {
        command_candidate(self, arg);
        return;
    }

    if (0 == strcmp(line, "end_of_candidates")) {
        ov_ice_add_end_of_candidates(self->ice, self->session, 0);
        return;
    }

    if ((0 == strcmp(line, "talk")) && arg) {

        bool running = (0 != self->frames_left);
        self->frames_left = strtoull(arg, NULL, 10) / 20;
        self->frames_sent = 0;

        if (!running && self->frames_left)
            self->loop->timer.set(self->loop, 0, self, send_frame);
        return;
    }

    if (0 == strcmp(line, "report")) {

        double dbfs = -100.0;

        if (self->samples && (self->squares > 0.0))
            dbfs = 20.0 * log10(sqrt(self->squares / (double)self->samples) /
                                32768.0);

        say("heard %llu %.1f", (unsigned long long)self->packets, dbfs);

        self->packets = 0;
        self->samples = 0;
        self->squares = 0.0;
        return;
    }

    say("error unknown command: %s", line);
}

/*----------------------------------------------------------------------------*/

/* stdin is no socket: it is looked at by a timer */
static bool read_commands(uint32_t id, void *data) {

    struct client *self = data;
    UNUSED(id);

    while (!self->quit) {

        if (self->used + 1 >= sizeof(self->line)) self->used = 0;

        ssize_t bytes = read(STDIN_FILENO, self->line + self->used,
                             sizeof(self->line) - self->used - 1);

        // the test is gone
        if (0 == bytes) {
            self->quit = true;
            self->loop->stop(self->loop);
            return true;
        }

        if (bytes < 0) break;

        self->used += (size_t)bytes;
        self->line[self->used] = 0;

        char *end = NULL;

        while ((end = strchr(self->line, '\n'))) {

            *end = 0;
            if ((end > self->line) && ('\r' == end[-1])) end[-1] = 0;

            command(self, self->line);

            size_t rest = self->used - (size_t)(end + 1 - self->line);
            memmove(self->line, end + 1, rest + 1);
            self->used = rest;
        }
    }

    if (!self->quit)
        self->loop->timer.set(self->loop, POLL_USEC, self, read_commands);

    return true;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    if (3 != argc) {
        fprintf(stderr, "usage: %s CERTIFICATE KEY\n", argv[0]);
        return EXIT_FAILURE;
    }

    static struct client self = {0};
    int error = 0;

    // the log of the libraries is no answer
    ov_log_init();
    ov_log_set_output(NULL, NULL, OV_LOG_INFO,
                      (ov_log_output){.use.systemd = false,
                                      .filehandle = STDERR_FILENO});

    self.payload_type = 100;
    self.encoder = opus_encoder_create(SAMPLE_RATE, 1, OPUS_APPLICATION_VOIP,
                                       &error);
    self.decoder = opus_decoder_create(SAMPLE_RATE, 1, &error);

    self.loop = ov_event_loop_default(ov_event_loop_config_default());

    ov_ice_config config = {.loop = self.loop};
    snprintf(config.dtls.cert, sizeof(config.dtls.cert), "%s", argv[1]);
    snprintf(config.dtls.key, sizeof(config.dtls.key), "%s", argv[2]);

    config.callbacks.userdata = &self;
    config.callbacks.session.drop = cb_drop;
    config.callbacks.session.state = cb_state;
    config.callbacks.stream.io = cb_io;
    config.callbacks.candidates.new = cb_candidate;
    config.callbacks.candidates.end_of_candidates = cb_end_of_candidates;

    if (self.loop) self.ice = ov_ice_create(&config);

    if (!self.encoder || !self.decoder || !self.loop || !self.ice ||
        !ov_ice_add_interface(self.ice, "127.0.0.1")) {
        say("error could not be started");
        return EXIT_FAILURE;
    }

    fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
    self.loop->timer.set(self.loop, 0, &self, read_commands);

    while (!self.quit) self.loop->run(self.loop, OV_RUN_MAX);

    if (self.session[0]) ov_ice_drop_session(self.ice, self.session);

    ov_ice_free(self.ice);
    self.loop->free(self.loop);
    opus_encoder_destroy(self.encoder);
    opus_decoder_destroy(self.decoder);

    return EXIT_SUCCESS;
}
