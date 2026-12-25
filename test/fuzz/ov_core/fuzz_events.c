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

#include "../../../src/lib/ov_core/src/ov_core.c"

// the DB for tests is not part of the library
#include "../../../src/lib/ov_vocs_db/src/ov_vocs_test_db.c"

/* Sockets 1 .. 4 are clients of the web page, the others are daemons, see
 * message. 0 and 1 are not logged in. */
static const char *const g_users[] = {NULL,    NULL,    "user1", "user2",
                                      "user3", "user1", "user2", "user3"};

static const struct {

    const char *name;
    void (*callback)(void *, const char *, int, const ov_value *);

} g_web[] = {{"get_daemons", web_get_daemons},
             {"set_configuration", web_set_configuration},
             {"get_configurations", web_get_configurations},
             {"reset_mfa", web_reset_mfa},
             {OV_CORE_EVENT_LICENSE_STATUS, web_license_status},
             {OV_CORE_EVENT_LICENSE_VERIFY, web_license_verify},
             {OV_CORE_EVENT_LICENSE_INSTALL, web_license_install},
             {OV_CORE_EVENT_LICENSE_REJECT, web_license_reject},
             {OV_CORE_EVENT_LICENSE_UNREJECT, web_license_unreject},
             {OV_CORE_EVENT_LICENSE_REMOVE, web_license_remove},
             {OV_CORE_EVENT_LICENSE_RELOAD, web_license_reload}},
  g_daemon[] = {{"register", daemon_register},
                {"get_configuration", daemon_get_configuration},
                {"log", daemon_log},
                {"db_changed", daemon_db_changed}};

static void message(void *userdata, int socket, const char *event,
                    const ov_value *input) {

    if (4 < socket) {
        for (size_t i = 0; i < sizeof(g_daemon) / sizeof(g_daemon[0]); i++)
            if (0 == strcmp(event, g_daemon[i].name))
                g_daemon[i].callback(userdata, event, socket, input);
        return;
    }

    for (size_t i = 0; i < sizeof(g_web) / sizeof(g_web[0]); i++)
        if (0 == strcmp(event, g_web[i].name))
            g_web[i].callback(userdata, event, socket, input);

    const ov_vocs_db_api_event *db = ov_vocs_db_api_find(event);

    // a new password takes time to be hashed, by intention
    if (db && (OV_VOCS_DB_API_OWN != db->kind) &&
        (0 != strcmp(event, OV_VOCS_DB_UPDATE_PASSWORD)))
        web_db_event(userdata, event, socket, input);
}

/* c<socket>: the daemon is gone, t: what the timer does, s: the daemons have
 * certificates from now on */
static void step(void *userdata, const char *line) {

    ov_core *self = userdata;

    if ('c' == line[0]) cb_daemon_app_close(self, line[1] - '0');
    if ('s' == line[0]) self->config.socket.type = TLS;
    if ('t' == line[0]) {
        ov_event_loop_timer_unset(self->config.loop, self->db.timer, NULL);
        cb_check(0, self);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    static ov_event_loop *loop = NULL;
    static ov_value *auth = NULL;

    fuzz_setup();

    if (!loop) {

        loop = ov_event_loop_default(
            (ov_event_loop_config){.max.sockets = 16, .max.timers = 64});

        // each input starts with the same DB
        ov_vocs_db *db = ov_vocs_test_db_create();
        auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
        FUZZ_CHECK(auth && !ov_vocs_db_free(db));
    }

    for (size_t i = 0; i < sizeof(g_users) / sizeof(g_users[0]); i++)
        fuzz_sockets[i].user = g_users[i];

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    FUZZ_CHECK(db && ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH,
                                       ov_value_clone(auth)));

    // (a path nothing can be stored at)
    ov_core *self = ov_core_create((ov_core_config){
        .loop = loop,
        .io = (ov_io *)loop, // not used without connections
        .db = db,
        // the admin of the control (without "admins" there is none)
        .admins = {"user1"},
        .socket = {.host = "127.0.0.1", .port = 1, .type = TCP},
        .path = "/dev/null/none"});
    FUZZ_CHECK(self);

    fuzz_steps(data, size, self, message, step);

    // whatever was changed: a DB which can be read again by each vocs
    ov_value *out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    ov_vocs_db *copy = ov_vocs_db_create((ov_vocs_db_config){0});
    FUZZ_CHECK(out && copy);
    FUZZ_CHECK(ov_vocs_db_inject(copy, OV_VOCS_DB_TYPE_AUTH, out));
    ov_vocs_db_free(copy);

    FUZZ_CHECK(!ov_core_free(self));
    FUZZ_CHECK(!ov_vocs_db_free(db));
    fuzz_app_clear();
    return 0;
}
