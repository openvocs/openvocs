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

#include "../../../src/lib/ov_vocs/src/ov_vocs_frontend.c"

static size_t g_asked = 0;
static size_t g_answered = 0;
static size_t g_created = 0;
static size_t g_closed = 0;
static ov_id g_session; // the last one created

static void on_created(void *userdata, const char *uuid, ov_result result,
                       const ov_vocs_frontend_session *session) {

    (void)userdata;
    FUZZ_CHECK(uuid);
    FUZZ_CHECK((0 == result.error_code) == (NULL != session));
    g_answered++;
    if (!session) return;
    FUZZ_CHECK(session->sdp && ov_id_valid(session->id));
    ov_id_set(g_session, session->id);
    g_created++;
}

static void on_closed(void *userdata, const char *session_id,
                      ov_vocs_frontend_closed reason) {

    (void)userdata;
    (void)reason;
    FUZZ_CHECK(session_id);
    g_closed++;
}

static void on_candidate(void *userdata, const char *session_id,
                         const ov_ice_candidate_info *info) {

    (void)userdata;
    FUZZ_CHECK(session_id && info->candidate && info->ufrag);
}

static void on_response(void *userdata, ov_vocs_frontend_request request,
                        const char *uuid, const char *session_id,
                        ov_result result) {

    (void)userdata;
    (void)request;
    (void)result;
    FUZZ_CHECK(uuid && session_id);
    g_answered++;
}

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    if (0 == strcmp(event, OV_PEER_LOGIN_EVENT))
        cb_login(userdata, event, socket, input);
    else if (0 == strcmp(event, OV_KEY_REGISTER))
        cb_register(userdata, event, socket, input);
    else
        cb_proxy_event(userdata, event, socket, input);
}

static void check(ov_vocs_frontend *self) {

    self->config.loop->timer.unset(self->config.loop, self->timer, NULL);
    cb_check(0, self);
}

static void step(void *userdata, const char *line) {

    ov_vocs_frontend *self = userdata;
    bool ok = false;

    ov_ice_candidate_info info = {
        .candidate = "c", .ufrag = "u", .SDPMlineIndex = 0};
    ov_mc_loop_data data = {
        .name = "loop",
        .socket = {.host = "224.0.0.1", .port = 1, .type = UDP},
        .volume = 50};

    switch (line[0]) {
    case 'n': ok = ov_vocs_frontend_create_session(self, "u"); break;
    case 'd': ok = ov_vocs_frontend_drop_session(self, "u", g_session); break;
    case 'u':
        ok = ov_vocs_frontend_update_answer(self, "u", g_session, "v=0");
        break;
    case 'i':
        ok = ov_vocs_frontend_candidate_in(self, "u", g_session, &info);
        break;
    case 'e':
        ok = ov_vocs_frontend_end_of_candidates_in(self, "u", g_session);
        break;
    case 'k':
        ok = ov_vocs_frontend_talk(self, "u", g_session, '1' == line[1], data);
        break;
    case 'c': fuzz_app_close(self->app, line[1] - '0'); break;
    case 't': check(self); break;
    }

    if (ok) g_asked++;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;

    fuzz_setup();
    if (!loop)
        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});

    g_asked = g_answered = g_created = g_closed = 0;
    g_session[0] = 0;

    ov_vocs_frontend *self = ov_vocs_frontend_create((ov_vocs_frontend_config){
        .loop = loop,
        .io = (ov_io *)loop, // not used without connections
        .listener.socket = {.host = "127.0.0.1", .port = 1, .type = TCP},
        .password.path = "/some/file",
        .callback = {.session.created = on_created,
                     .session.closed = on_closed,
                     .candidate = on_candidate,
                     .response = on_response}});
    FUZZ_CHECK(self);

    fuzz_steps(data, size, self, message, step);

    /* Once all proxies are gone each request was answered, and each session
     * closed, and only once */
    for (int socket = 0; socket < FUZZ_SOCKETS; socket++)
        fuzz_app_close(self->app, socket);
    check(self);
    check(self);

    FUZZ_CHECK(0 == ov_dict_count(self->proxies));
    FUZZ_CHECK(0 == ov_list_count(self->lost));
    FUZZ_CHECK(0 == ov_vocs_frontend_count_sessions(self));
    FUZZ_CHECK(g_asked == g_answered);
    FUZZ_CHECK(g_created == g_closed);

    FUZZ_CHECK(!ov_vocs_frontend_free(self));
    fuzz_app_clear();
    return 0;
}
