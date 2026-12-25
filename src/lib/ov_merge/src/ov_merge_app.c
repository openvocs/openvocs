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
*//**
        @file           ov_merge_app.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_merge_app.h"

#include <ov_app/ov_app.h>
#include <ov_app/ov_app_protocol.h>
#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value_api.h>

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OV_MERGE_APP_MAGIC_BYTES 0xf348

/*----------------------------------------------------------------------------*/

struct ov_merge_app {

    uint16_t magic_bytes;
    ov_merge_app_config config;

    int socket; // of the manager, -1 without connection

    ov_app *app;
    ov_merge_core *core;
};

/*----------------------------------------------------------------------------*/

static void end_all(ov_merge_app *self) {

    ov_merge_core_update_begin(self->core);
    ov_merge_core_update_end(self->core);
}

/*----------------------------------------------------------------------------*/

static void cb_state(void *userdata, const char *id, bool active) {

    ov_merge_app *self = ov_merge_app_cast(userdata);
    if (!self || (0 > self->socket)) return;

    ov_value *msg = ov_value_api_message_create(OV_KEY_MERGE, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    ov_value *name = ov_value_string(id);
    ov_value *state = active ? ov_value_true() : ov_value_false();

    if (ov_value_object_set(par, OV_KEY_ID, name)) name = NULL;
    if (ov_value_object_set(par, OV_KEY_ACTIVE, state)) state = NULL;

    if (name || state || !ov_app_send(self->app, self->socket, msg))
        ov_log_error("state of merge %s not sent to the manager", id);

    ov_value_free(name);
    ov_value_free(state);
    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_merge_app *self = ov_merge_app_cast(userdata);
    if (!self || (socket != self->socket)) return;

    self->socket = -1;
    ov_log_error("connection to the manager lost, all merges end");
    end_all(self);
}

/*----------------------------------------------------------------------------*/

static void send_request(ov_merge_app *self, int socket, const char *event) {

    ov_value *msg = ov_value_api_message_create(event, NULL, 0);

    // (an optional one)
    if (0 == strcmp(event, OV_KEY_REGISTER))
        (void)ov_app_protocol_set(ov_value_api_set_parameter(msg));

    const bool sent = msg && ov_app_send(self->app, socket, msg);
    ov_value_free(msg);

    if (sent) return;

    /* Closed: the io connects again, and it is tried once more. Without an
     * answer the connection stayed as it was, and nothing was merged. */
    ov_log_error("%s not sent to the manager, trying again", event);
    ov_app_close(self->app, socket);
}

static void cb_connected(void *userdata, int socket) {

    ov_merge_app *self = ov_merge_app_cast(userdata);
    if (!self) return;

    self->socket = socket;
    ov_log_info("connected to the manager at %i", socket);
    send_request(self, socket, OV_KEY_REGISTER);
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);

    ov_merge_app *self = ov_merge_app_cast(userdata);
    if (!self || (socket != self->socket)) return;

    // closed: the io connects again, and it is tried once more
    if (ov_value_api_get_error(input)) {
        ov_log_error("manager refused to register: %" PRIu64 " %s, trying "
                     "again",
                     ov_value_api_get_error_code(input),
                     ov_string_sanitize(ov_value_api_get_error_desc(input)));
        ov_app_close(self->app, socket);
        return;
    }

    if (!ov_value_api_get_response(input)) return;

    ov_log_info("registered at the manager");
    send_request(self, socket, OV_KEY_MERGES);
}

/*----------------------------------------------------------------------------*/

static bool add_merge(const char *id, ov_value *merge, void *userdata) {

    ov_merge_app *self = userdata;
    ov_socket_configuration group[2] = {0};

    const ov_value *loops = ov_value_object_get(merge, OV_KEY_LOOPS);

    if (2 == ov_value_array_count(loops))
        for (size_t i = 0; i < 2; i++)
            group[i] = ov_socket_configuration_from_value(
                ov_value_object_get(ov_value_array_get(loops, i),
                                    OV_KEY_MULTICAST),
                (ov_socket_configuration){0});

    // one which cannot be merged must not keep us from the others
    if (ov_merge_core_add(self->core, id, group[0], group[1])) return true;

    ov_log_error("merge %s is refused: two multicast groups expected, "
                 "and %i merges at most",
                 ov_string_sanitize(id), OV_MERGE_CORE_MAX_MERGES);

    /* It may have been active with other groups, and the manager have taken
     * that message for one about these: it ends with this update */
    cb_state(self, id, false);
    return true;
}

static void cb_merges(void *userdata, const char *name, int socket,
                      const ov_value *input) {

    UNUSED(name);

    ov_merge_app *self = ov_merge_app_cast(userdata);
    if (!self || (socket != self->socket)) return;

    if (ov_value_api_get_error(input)) {
        // as with register: we would never ask again
        ov_log_error("manager refused to tell the merges: %" PRIu64 " %s, "
                     "trying again",
                     ov_value_api_get_error_code(input),
                     ov_string_sanitize(ov_value_api_get_error_desc(input)));
        ov_app_close(self->app, socket);
        return;
    }

    // the answer, or the manager tells them on its own
    const ov_value *data = ov_value_api_get_response(input);
    if (!data) data = ov_value_api_get_parameter(input);

    const ov_value *merges = ov_value_object_get(data, OV_KEY_MERGES);
    if (!ov_value_is_object(merges)) return;

    ov_merge_core_update_begin(self->core);
    ov_value_object_for_each((ov_value *)merges, self, add_merge);
    ov_merge_core_update_end(self->core);

    // all of them: the manager may be another one than before
    ov_merge_core_report(self->core);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool config_valid(const ov_merge_app_config *config) {

    if (!config->loop || !config->io) return false;

    if (0 == config->manager.host[0]) {
        ov_log_error("merge config without socket of the manager");
        return false;
    }

    if (!ov_peer_login_socket_allowed(&config->manager, config->plaintext,
                                      "manager of the merges"))
        return false;

    if ((0 == config->login.path[0]) ||
        (0 != access(config->login.path, R_OK))) {
        ov_log_error("merge: cannot read the password of the manager '%s'",
                     config->login.path);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_merge_app *ov_merge_app_create(ov_merge_app_config config) {

    if (!config_valid(&config)) return NULL;

    ov_merge_app *self = calloc(1, sizeof(ov_merge_app));
    if (!self) return NULL;

    self->magic_bytes = OV_MERGE_APP_MAGIC_BYTES;
    self->config = config;
    self->socket = -1;

    self->core = ov_merge_core_create(
        (ov_merge_core_config){.loop = config.loop,
                               .callbacks.userdata = self,
                               .callbacks.state = cb_state});
    if (!self->core) goto error;

    ov_app_config app = {.loop = config.loop,
                         .io = config.io,
                         .events_in_loop = true,
                         .callbacks.userdata = self,
                         .callbacks.close = cb_close,
                         .callbacks.connected = cb_connected};

    snprintf(app.peer.login_path, sizeof(app.peer.login_path), "%s",
             config.login.path);

    self->app = ov_app_create(app);

    // before it is connected: the answers need them
    if (!self->app ||
        !ov_app_register(self->app, OV_KEY_REGISTER, self, cb_register) ||
        !ov_app_register(self->app, OV_KEY_MERGES, self, cb_merges))
        goto error;

    // optional
    ov_app_connect_cc(self->app, config.cc);

    // the manager may not be there yet
    ov_app_open_connection(self->app,
                           (ov_io_socket_config){.auto_reconnect = true,
                                                 .socket = config.manager});
    return self;

error:
    return ov_merge_app_free(self);
}

/*----------------------------------------------------------------------------*/

ov_merge_app *ov_merge_app_free(ov_merge_app *self) {

    if (!ov_merge_app_cast(self)) return self;

    // nothing is told, nor ended, by the callbacks of the closing connection
    self->socket = -1;

    self->app = ov_app_free(self->app);
    self->core = ov_merge_core_free(self->core);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_merge_app *ov_merge_app_cast(const void *data) {

    if (!data || (OV_MERGE_APP_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_merge_app *)data;
}

/*----------------------------------------------------------------------------*/

ov_merge_app_config ov_merge_app_config_from_value(const ov_value *value) {

    ov_merge_app_config config = {0};

    const ov_value *conf = ov_value_object_get(value, OV_KEY_MERGE);
    if (!conf) conf = value;

    config.manager = ov_socket_configuration_from_value(
        ov_value_object_get(conf, OV_KEY_SOCKET), (ov_socket_configuration){0});
    config.plaintext = ov_value_is_true(ov_value_object_get(conf, "plaintext"));
    config.cc = ov_io_socket_config_from_value(ov_value_object_get(conf, "cc"));

    const char *path =
        ov_value_get_string(ov_value_pointer_get(conf, "/login/path"));

    // a path which is cut would be another file
    if (path && (strlen(path) < sizeof(config.login.path)))
        snprintf(config.login.path, sizeof(config.login.path), "%s", path);
    else if (path)
        ov_log_error("merge: path of the password is too long");

    return config;
}
