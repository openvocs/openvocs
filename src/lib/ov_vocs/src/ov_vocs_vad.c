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
        @file           ov_vocs_vad.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_vocs_vad.h"

#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ov_app/ov_app.h>
#include <ov_app/ov_app_protocol.h>
#include <ov_value/ov_value_api.h>

#include <stdlib.h>
#include <string.h>

#define OV_VOCS_VAD_MAGIC_BYTES 0x70ca

/*----------------------------------------------------------------------------*/

struct ov_vocs_vad {

    uint16_t magic_bytes;
    ov_vocs_vad_config config;

    ov_app *app;
    int socket;      // of the voice detection registered, -1: none
    ov_dict *active; // names of the loops which are active
};

/*
 *      ------------------------------------------------------------------------
 *
 *      LOOPS
 *
 *      ------------------------------------------------------------------------
 */

/* @returns false if loop could not be kept as active (no memory) */
static bool set_active(ov_vocs_vad *self, const char *loop, bool on) {

    // told again after each connect
    if (on == ov_dict_is_set(self->active, loop)) return true;

    if (on) {

        char *key = ov_string_dup(loop);
        if (!key || !ov_dict_set(self->active, key, (void *)1, NULL)) {
            free(key);
            return false;
        }

    } else {

        // loop may be the key itself, see get_one
        ov_dict_del(self->active, loop);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void tell(ov_vocs_vad *self, const char *loop, bool on) {

    if (self->config.callback.active)
        self->config.callback.active(self->config.callback.userdata, loop, on);
}

/*----------------------------------------------------------------------------*/

static bool get_one(const void *key, void *value, void *data) {

    UNUSED(value);

    if (!key) return true;

    *(const char **)data = key;
    return false;
}

/* Nobody knows any more who talks */
static void set_all_inactive(ov_vocs_vad *self) {

    const char *loop = NULL;
    ov_dict_for_each(self->active, &loop, get_one);

    while (loop) {

        tell(self, loop, false);
        set_active(self, loop, false);

        loop = NULL;
        ov_dict_for_each(self->active, &loop, get_one);
    }
}

/*----------------------------------------------------------------------------*/

/* {"loops":{"<id>":{"id":"<id>","multicast":{...}}}} */
static bool set_loops(ov_vocs_vad *self, ov_value *object) {

    ov_value *loops = ov_vocs_db_get_loops(self->config.db);

    if (loops && ov_value_object_set(object, OV_KEY_LOOPS, loops)) return true;

    ov_value_free(loops);
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS (logged in, see ov_app_config.peer)
 *
 *      ------------------------------------------------------------------------
 */

/* @param out  response, taken, may be NULL */
static void answer(ov_vocs_vad *self, int socket, const ov_value *input,
                   uint64_t code, const char *desc, ov_value *out) {

    ov_value *msg =
        code ? ov_value_api_create_error_response(input, code, desc)
             : ov_value_api_create_success_response(input);

    if (out && !ov_value_object_set(msg, OV_VALUE_API_KEY_RESPONSE, out))
        ov_value_free(out);

    if (!ov_app_send(self->app, socket, msg))
        ov_log_error("failed to answer the voice detection at %i", socket);

    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    UNUSED(name);

    ov_vocs_vad *self = ov_vocs_vad_cast(userdata);
    if (!self) return;

    if ((-1 != self->socket) && (socket != self->socket)) {

        // it closes the connection, and tries again later on
        ov_log_error("voice detection at %i refused: there is one at %i",
                     socket, self->socket);
        answer(self, socket, input, OV_ERROR_CODE_ALREADY_SET,
               "another voice detection is registered", NULL);
        return;
    }

    if (socket != self->socket) {
        ov_app_protocol_check(input, "voice detection", socket);
        ov_log_info("voice detection registered at socket %i", socket);
    }

    self->socket = socket;

    answer(self, socket, input, 0, NULL,
           self->config.vad.configure
               ? ov_vad_config_to_value(self->config.vad.config, NULL)
               : NULL);
}

/*----------------------------------------------------------------------------*/

static void cb_loops(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    UNUSED(name);

    ov_vocs_vad *self = ov_vocs_vad_cast(userdata);
    if (!self) return;

    ov_value *out = ov_value_object();

    if ((socket != self->socket) || !set_loops(self, out)) {
        ov_value_free(out);
        answer(self, socket, input, OV_ERROR_CODE_PROCESSING_ERROR,
               "not registered, or no loops", NULL);
        return;
    }

    answer(self, socket, input, 0, NULL, out);
}

/*----------------------------------------------------------------------------*/

static void cb_vad(void *userdata, const char *name, int socket,
                   const ov_value *input) {

    UNUSED(name);

    ov_vocs_vad *self = ov_vocs_vad_cast(userdata);
    if (!self || (socket != self->socket)) return;

    const ov_value *par = ov_value_api_get_parameter(input);
    const char *loop =
        ov_value_get_string(ov_value_object_get(par, OV_KEY_LOOP));
    const ov_value *state = ov_value_object_get(par, OV_KEY_ON);
    bool on = ov_value_is_true(state);

    if (!loop || (!on && !ov_value_is_false(state))) {
        ov_log_error("voice detection sent an invalid event");
        return;
    }

    if (on == ov_dict_is_set(self->active, loop)) return;

    // a loop may be gone meanwhile: only the end is told then
    if (on &&
        !ov_vocs_db_entity_exists(self->config.db, OV_VOCS_DB_LOOP, loop)) {
        ov_log_warning("voice detected in a loop which is not known: %s",
                       ov_string_sanitize(loop));
        return;
    }

    /* The end is told for loops which are kept only: a voice told without
     * would never end */
    if (!set_active(self, loop, on)) {
        ov_log_error("no memory, voice not told in loop %s",
                     ov_string_sanitize(loop));
        return;
    }

    tell(self, loop, on);
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_vocs_vad *self = ov_vocs_vad_cast(userdata);
    if (!self || (socket != self->socket)) return;

    ov_log_error("voice detection at socket %i is gone", socket);
    self->socket = -1;
    set_all_inactive(self);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_vocs_vad *ov_vocs_vad_create(ov_vocs_vad_config config) {

    ov_vocs_vad *self = NULL;

    if (!config.loop || !config.io || !config.db) goto error;

    if (0 == config.listener.socket.host[0]) {
        ov_log_error("vad config without socket for the voice detection");
        goto error;
    }

    if (!ov_peer_login_socket_allowed(&config.listener.socket,
                                      config.plaintext,
                                      "socket for the voice detection"))
        goto error;

    if (0 == config.password.path[0]) {
        ov_log_error("vad config without password of the voice detection");
        goto error;
    }

    self = calloc(1, sizeof(ov_vocs_vad));
    if (!self) goto error;

    self->magic_bytes = OV_VOCS_VAD_MAGIC_BYTES;
    self->config = config;
    self->socket = -1;

    self->active = ov_dict_create(ov_dict_string_key_config(255));
    if (!self->active) goto error;

    ov_app_config app = {.loop = config.loop,
                         .io = config.io,
                         .name = "vocs_vad",
                         .events_in_loop = true,
                         .callbacks.userdata = self,
                         .callbacks.close = cb_close};

    memcpy(app.peer.password_path, config.password.path,
           sizeof(app.peer.password_path));

    self->app = ov_app_create(app);

    if (!self->app ||
        !ov_app_register(self->app, OV_KEY_REGISTER, self, cb_register) ||
        !ov_app_register(self->app, OV_KEY_LOOPS, self, cb_loops) ||
        !ov_app_register(self->app, OV_KEY_VAD, self, cb_vad))
        goto error;

    if (-1 == ov_app_open_listener(self->app, config.listener)) {
        ov_log_error("failed to open the socket for the voice detection %s:%i",
                     config.listener.socket.host, config.listener.socket.port);
        goto error;
    }

    return self;
error:
    // outside of a callback the app is always freed, and self with it
    // NOLINTBEGIN(clang-analyzer-unix.Malloc)
    ov_vocs_vad_free(self);
    return NULL;
    // NOLINTEND(clang-analyzer-unix.Malloc)
}

/*----------------------------------------------------------------------------*/

ov_vocs_vad *ov_vocs_vad_free(ov_vocs_vad *self) {

    if (!ov_vocs_vad_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->app = ov_app_free(self->app);
    if (self->app) return self;

    self->active = ov_dict_free(self->active);
    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_vocs_vad *ov_vocs_vad_cast(const void *data) {

    if (!data || (OV_VOCS_VAD_MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_vocs_vad *)data;
}

/*----------------------------------------------------------------------------*/

ov_vocs_vad_config ov_vocs_vad_config_from_value(const ov_value *input) {

    ov_vocs_vad_config out = {0};

    out.listener = ov_io_socket_config_from_value(input);
    out.plaintext = ov_value_is_true(ov_value_object_get(input, "plaintext"));

    const char *path = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PASSWORD "/" OV_KEY_PATH));

    // not cut if it is too long: some other file was used
    if (path && (strlen(path) < sizeof(out.password.path)))
        memcpy(out.password.path, path, strlen(path) + 1);
    else if (path)
        ov_log_error("vad config: password path is too long, ignored");

    if (ov_value_is_object(ov_value_object_get(input, OV_KEY_VAD))) {
        out.vad.configure = true;
        out.vad.config = ov_vad_config_from_value(input);
    }

    return out;
}

/*----------------------------------------------------------------------------*/

void ov_vocs_vad_update_loops(ov_vocs_vad *self) {

    if (!ov_vocs_vad_is_connected(self)) return;

    ov_value *msg = ov_value_api_message_create(OV_KEY_LOOPS, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);

    if (!par || !set_loops(self, par) ||
        !ov_app_send(self->app, self->socket, msg))
        ov_log_error("failed to tell the voice detection the loops");

    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_vad_is_connected(const ov_vocs_vad *self) {

    return ov_vocs_vad_cast(self) && (-1 != self->socket);
}
