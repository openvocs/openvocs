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

#include <ov_vocs/ov_vocs_backend.h>
#include <ov_vocs/ov_vocs_frontend.h>

/*
 *      Frontend and backend: each request is accepted, and answered by a step
 *      later on (see step).
 */

#define REQUESTS 256

typedef struct Asked {

    bool media; // by the frontend
    int type;   // -1: create a session
    char uuid[128];
    char name[128]; // session or user
    char loop[128];
    uint8_t volume;

} Asked;

static Asked g_asked[REQUESTS];
static size_t g_first = 0;
static size_t g_count = 0;
static size_t g_sessions = 0;
static char g_session[sizeof(ov_id)]; // the last one
static char g_mixer[128];             // user of the last one

static ov_vocs_frontend_config g_frontend;
static ov_vocs_backend_config g_backend;

static bool ask(bool media, int type, const char *uuid, const char *name,
                const char *loop, uint8_t volume) {

    if (!uuid || !name || (REQUESTS == g_count)) return false;

    Asked *asked = &g_asked[g_count++];
    *asked = (Asked){.media = media, .type = type, .volume = volume};
    snprintf(asked->uuid, sizeof(asked->uuid), "%s", uuid);
    snprintf(asked->name, sizeof(asked->name), "%s", name);
    snprintf(asked->loop, sizeof(asked->loop), "%s", loop ? loop : "");
    return true;
}

static ov_vocs_frontend *frontend_create(ov_vocs_frontend_config config) {
    g_frontend = config;
    return (ov_vocs_frontend *)&g_frontend;
}

static ov_vocs_backend *backend_create(ov_vocs_backend_config config) {
    g_backend = config;
    return (ov_vocs_backend *)&g_backend;
}

static ov_mixer_registry_count count_mixers(const ov_vocs_backend *self) {
    (void)self;
    return (ov_mixer_registry_count){.mixers = 2, .used = 1};
}

#define ov_vocs_frontend_create frontend_create
#define ov_vocs_frontend_free(self) NULL
#define ov_vocs_frontend_count_proxies(self) 1
#define ov_vocs_frontend_count_sessions(self) g_sessions
#define ov_vocs_frontend_create_session(self, uuid)                            \
    ask(true, -1, uuid, "", NULL, 0)
#define ov_vocs_frontend_drop_session(self, uuid, id)                          \
    ask(true, OV_VOCS_FRONTEND_DROP_SESSION, uuid, id, NULL, 0)
#define ov_vocs_frontend_update_answer(self, uuid, id, sdp)                    \
    ask(true, OV_VOCS_FRONTEND_UPDATE_ANSWER, uuid, id, sdp, 0)
#define ov_vocs_frontend_candidate_in(self, uuid, id, info)                    \
    ask(true, OV_VOCS_FRONTEND_CANDIDATE, uuid, id, (info)->candidate, 0)
#define ov_vocs_frontend_end_of_candidates_in(self, uuid, id)                  \
    ask(true, OV_VOCS_FRONTEND_END_OF_CANDIDATES, uuid, id, NULL, 0)
#define ov_vocs_frontend_talk(self, uuid, id, on, data)                        \
    ask(true, OV_VOCS_FRONTEND_TALK, uuid, id, (data).name, 0)

#define ov_vocs_backend_create backend_create
#define ov_vocs_backend_free(self) NULL
#define ov_vocs_backend_count_mixers count_mixers
#define ov_vocs_backend_acquire(self, uuid, user, forward)                     \
    ask(false, OV_VOCS_BACKEND_ACQUIRE, uuid, user, NULL, 0)
#define ov_vocs_backend_release(self, uuid, user)                              \
    ask(false, OV_VOCS_BACKEND_RELEASE, uuid, user, NULL, 0)
#define ov_vocs_backend_join(self, uuid, user, data)                           \
    ask(false, OV_VOCS_BACKEND_JOIN, uuid, user, (data).name, (data).volume)
#define ov_vocs_backend_leave(self, uuid, user, loop)                          \
    ask(false, OV_VOCS_BACKEND_LEAVE, uuid, user, loop, 0)
#define ov_vocs_backend_volume(self, uuid, user, loop, percent)                \
    ask(false, OV_VOCS_BACKEND_VOLUME, uuid, user, loop, percent)
#define ov_vocs_backend_state(self, uuid, user)                                \
    ask(false, OV_VOCS_BACKEND_STATE, uuid, user, NULL, 0)

// its files use static functions and the fakes above
#include "../../../src/lib/ov_vocs/src/ov_vocs_api.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_admin.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_conn.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_data.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_events.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_log.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_loops.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_media.c"
#include "../../../src/lib/ov_vocs/src/ov_vocs_api_send.c"

// the DB for tests is not part of the library
#include "../../../src/lib/ov_vocs_db/src/ov_vocs_test_db.c"

/*----------------------------------------------------------------------------*/

/* Answer the oldest request */
static void answer_one(ov_vocs_api *self, bool ok) {

    if (g_first == g_count) return;

    const Asked asked = g_asked[g_first++];
    ov_result result = {0};
    if (!ok)
        result = (ov_result){.error_code = OV_ERROR_CODE_COMMS_ERROR,
                             .message = (char *)"failed"};

    if (!asked.media) {

        ov_value *state = ov_value_object();
        const ov_vocs_backend_response response = {
            .request = asked.type,
            .uuid = asked.uuid,
            .user = asked.name,
            .loop = asked.loop[0] ? asked.loop : NULL,
            .volume = asked.volume,
            .state = (ok && (OV_VOCS_BACKEND_STATE == asked.type)) ? state
                                                                   : NULL,
            .result = result};

        if (ok && (OV_VOCS_BACKEND_ACQUIRE == asked.type))
            snprintf(g_mixer, sizeof(g_mixer), "%s", asked.name);

        g_backend.callback.response(self, &response);
        ov_value_free(state);
        return;
    }

    if (-1 != asked.type) {
        g_frontend.callback.response(self, asked.type, asked.uuid, asked.name,
                                     result);
        // as the frontend does with a session which was there
        if (ok && (OV_VOCS_FRONTEND_DROP_SESSION == asked.type))
            g_frontend.callback.session.closed(self, asked.name,
                                               OV_VOCS_FRONTEND_CLOSED_DROPPED);
        return;
    }

    ov_vocs_frontend_session session = {
        .id = g_session,
        .proxy = "proxy",
        .sdp = "v=0",
        .stream = {.id = 0,
                   .ssrc = 1,
                   .socket = {.host = "127.0.0.1", .port = 1, .type = UDP}}};

    if (ok)
        snprintf(g_session, sizeof(g_session), "session-%zu", ++g_sessions);

    g_frontend.callback.session.created(self, asked.uuid, result,
                                        ok ? &session : NULL);
}

/*----------------------------------------------------------------------------*/

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    if (0 == strcmp(event, OV_VALUE_API_LOGOUT))
        cb_logout(userdata, event, socket, input);
    else if (0 == strcmp(event, "is_ldap_enabled"))
        cb_is_ldap_enabled(userdata, event, socket, input);
    else if (ov_vocs_db_api_find(event) &&
             (OV_VOCS_DB_API_CHANGE != ov_vocs_db_api_find(event)->kind))
        cb_db_event(userdata, event, socket, input);
    else
        cb_event(userdata, event, socket, input);
}

static void check(ov_vocs_api *self) {

    self->config.loop->timer.unset(self->config.loop, self->timer, NULL);
    ov_vocs_api_i_cb_check(0, self);
}

static void step(void *userdata, const char *line) {

    ov_vocs_api *self = userdata;
    ov_ice_candidate_info info = {.candidate = "c", .ufrag = "u"};

    switch (line[0]) {
    case '+': answer_one(self, true); break;
    case '-': answer_one(self, false); break;
    case 'c': fuzz_app_close(self->app, line[1] - '0'); break;
    case 'd': ov_vocs_api_drop_user(self, line + 1); break;
    case 'm': g_backend.callback.mixer.lost(self, g_mixer); break;
    case 'o': g_frontend.callback.session.completed(self, g_session); break;
    case 'i': g_frontend.callback.candidate(self, g_session, &info); break;
    case 'e': g_frontend.callback.end_of_candidates(self, g_session); break;
    case 's':
        g_frontend.callback.session.closed(self, g_session,
                                           OV_VOCS_FRONTEND_CLOSED_FAILED);
        break;
    case 't': check(self); break;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;
    static ov_vocs_db *db = NULL;

    fuzz_setup();

    if (!db) {

        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 16});
        db = ov_vocs_test_db_create();
        FUZZ_CHECK(loop && db);

        const char *loops[] = {"loop1", "loop2", "loop3"};
        for (size_t i = 0; i < 3; i++) {
            ov_value *group = ov_value_json_decode(
                "{\"host\":\"224.0.0.1\",\"port\":1,\"type\":\"UDP\"}");
            ov_vocs_db_update_entity_key(db, OV_VOCS_DB_LOOP, loops[i],
                                         OV_KEY_MULTICAST, group);
            ov_value_free(group);
        }

        FUZZ_CHECK(ov_log_forward_start("fuzz"));

        // 1 and 2 are the same user, 0 and the others are not logged in
        fuzz_sockets[1].user = "user1";
        fuzz_sockets[2].user = "user1";
        fuzz_sockets[3].user = "user2";
        fuzz_sockets[4].user = "user3";
    }

    g_first = g_count = g_sessions = 0;
    g_session[0] = g_mixer[0] = 0;

    ov_vocs_api *self = ov_vocs_api_create(
        (ov_vocs_api_config){.loop = loop, .io = (ov_io *)loop, .db = db});
    FUZZ_CHECK(self);

    fuzz_steps(data, size, self, message, step);

    /* Once the clients are gone, and whatever was asked is answered, nothing is
     * left of them */
    for (int socket = 0; socket < FUZZ_SOCKETS; socket++)
        fuzz_app_close(self->app, socket);
    check(self);

    bool all = REQUESTS > g_count;
    while (g_first < g_count) answer_one(self, true);

    if (all && (REQUESTS > g_count)) {
        FUZZ_CHECK(0 == ov_dict_count(self->conns));
        FUZZ_CHECK(0 == ov_dict_count(self->sessions));
        FUZZ_CHECK(0 == ov_dict_count(self->requests));
    }

    // whatever was accepted as log message is one for ov_cc as well
    ov_log_entry *logs = ov_log_forward_take(SIZE_MAX, SIZE_MAX);
    ov_value *values = ov_log_value_from_entries(logs);
    for (size_t i = 0; i < ov_value_array_count(values); i++) {
        ov_value *copy = ov_log_value_check(ov_value_array_get(values, i));
        FUZZ_CHECK(copy);
        ov_value_free(copy);
    }
    ov_value_free(values);
    ov_log_entry_free(logs);

    FUZZ_CHECK(!ov_vocs_api_free(self));
    fuzz_app_clear();
    return 0;
}
