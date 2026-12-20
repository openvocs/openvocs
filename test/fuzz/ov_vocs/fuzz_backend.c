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

#include "../../../src/lib/ov_vocs/src/ov_vocs_backend.c"

static size_t g_asked = 0;
static size_t g_answered = 0;

static void on_response(void *userdata, const ov_vocs_backend_response *res) {

    (void)userdata;
    FUZZ_CHECK(res->uuid && res->user);
    g_answered++;
}

static void on_lost(void *userdata, const char *user) {

    (void)userdata;
    FUZZ_CHECK(user && user[0]);
}

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    if (0 == strcmp(event, OV_PEER_LOGIN_EVENT))
        cb_login(userdata, event, socket, input);
    else if (0 == strcmp(event, OV_KEY_REGISTER))
        cb_register(userdata, event, socket, input);
    else
        cb_answer(userdata, event, socket, input);
}

/* <what><user or socket>[<loop>] */
static void step(void *userdata, const char *line) {

    ov_vocs_backend *self = userdata;
    char user[2] = {line[1], 0};
    const char *loop = line[1] ? line + 2 : "";
    int socket = line[1] - '0';
    bool ok = false;

    ov_mixer_forward forward = {
        .socket = {.host = "127.0.0.1", .port = 1, .type = UDP},
        .ssrc = 1,
        .payload_type = 100};

    ov_mc_loop_data data = {
        .socket = {.host = "224.0.0.1", .port = 1, .type = UDP}, .volume = 50};
    snprintf(data.name, sizeof(data.name), "%s", loop);

    switch (line[0]) {
    case 'a': ok = ov_vocs_backend_acquire(self, "u", user, forward); break;
    case 'f': ok = ov_vocs_backend_forward(self, "u", user, forward); break;
    case 'r': ok = ov_vocs_backend_release(self, "u", user); break;
    case 'j': ok = ov_vocs_backend_join(self, "u", user, data); break;
    case 'l': ok = ov_vocs_backend_leave(self, "u", user, loop); break;
    case 'v': ok = ov_vocs_backend_volume(self, "u", user, loop, 10); break;
    case 's': ok = ov_vocs_backend_state(self, "u", user); break;
    case 'c': fuzz_app_close(self->app, socket); break;
    case 't': timer_set(self, 1); self->config.loop->timer.unset(
                  self->config.loop, self->timer, NULL);
              cb_check(0, self);
              break;
    }

    if (ok) g_asked++;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;

    fuzz_setup();
    if (!loop)
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    g_asked = 0;
    g_answered = 0;

    ov_vocs_backend *self = ov_vocs_backend_create((ov_vocs_backend_config){
        .loop = loop,
        .io = (ov_io *)loop, // not used without connections
        .listener.socket = {.host = "127.0.0.1", .port = 1, .type = TCP},
        .password.path = "/some/file",
        .mixer.configure = (0 < size) && (data[0] & 1),
        .callback = {.mixer.lost = on_lost, .response = on_response}});
    FUZZ_CHECK(self);

    fuzz_steps(data, size, self, message, step);

    // once all mixers are gone each request was answered, and only once
    for (int socket = 0; socket < FUZZ_SOCKETS; socket++)
        fuzz_app_close(self->app, socket);
    step(self, "t");
    step(self, "t");

    FUZZ_CHECK(0 == ov_dict_count(self->mixers));
    FUZZ_CHECK(0 == ov_list_count(self->lost));
    FUZZ_CHECK(g_asked == g_answered);

    FUZZ_CHECK(!ov_vocs_backend_free(self));
    fuzz_app_clear();
    return 0;
}
