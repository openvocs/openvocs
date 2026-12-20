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
#include "fuzz_app.h"

#include <ov_mixer/ov_mixer_core.h>

/* Other hosts are not joined by a fuzzer, and not looked up */
static bool join(ov_mixer_core *core, ov_mc_loop_data data) {

    if (0 != strcmp(data.socket.host, "224.0.0.1")) return false;
    data.socket.type = UDP;
    return ov_mixer_core_join(core, data);
}

#define ov_mixer_core_join join

#include "../../../src/lib/ov_mixer/src/ov_mixer_app.c"

static const struct {

    const char *name;
    void (*callback)(void *, const char *, int, const ov_value *);

} g_events[] = {{OV_KEY_REGISTER, cb_event_register},
                {OV_KEY_CONFIGURE, cb_event_configure},
                {OV_KEY_ACQUIRE, cb_event_acquire},
                {OV_KEY_FORWARD, cb_event_acquire},
                {OV_KEY_RELEASE, cb_event_release},
                {OV_KEY_JOIN, cb_event_join},
                {OV_KEY_LEAVE, cb_event_leave},
                {OV_KEY_VOLUME, cb_event_volume},
                {OV_KEY_SHUTDOWN, cb_event_shutdown},
                {OV_KEY_STATE, cb_event_state}};

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    for (size_t i = 0; i < sizeof(g_events) / sizeof(g_events[0]); i++)
        if (0 == strcmp(event, g_events[i].name))
            g_events[i].callback(userdata, event, socket, input);
}

/* c: the connection to the manager is lost, o: there is a new one */
static void step(void *userdata, const char *line) {

    ov_mixer_app *self = userdata;

    if ('c' == line[0]) fuzz_app_close(self->app, self->socket);
    if ('o' == line[0]) fuzz_config.callbacks.connected(self, 1);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;

    fuzz_setup();
    if (!loop)
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 1024, .max.timers = 64});

    ov_mixer_app *self = ov_mixer_app_create((ov_mixer_app_config){
        .loop = loop,
        .io = (ov_io *)loop, // not used without connections
        .manager = {.host = "127.0.0.1", .port = 1, .type = TCP},
        // a login is required, only readability is checked here
        .login.path = "/dev/null"});
    FUZZ_CHECK(self);
    step(self, "o");

    fuzz_steps(data, size, self, message, step);

    // released: free for the next user
    cb_event_release(self, OV_KEY_RELEASE, 1, NULL);
    FUZZ_CHECK(ov_mixer_core_release(self->mixer));
    FUZZ_CHECK(!ov_mixer_core_get_name(self->mixer));
    FUZZ_CHECK(0 == ov_mixer_core_get_forward(self->mixer).ssrc);

    FUZZ_CHECK(!ov_mixer_app_free(self));
    fuzz_app_clear();
    return 0;
}
