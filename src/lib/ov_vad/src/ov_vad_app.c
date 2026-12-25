/***
        ------------------------------------------------------------------------

        Copyright (c) 2025 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_vad_app.c
        @author         Markus Töpfer

        @date           2025-01-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_vad_app.h"
#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_utils.h>
#include "../include/ov_vad_app_msg.h"

#define OV_VAD_APP_MAGIC_BYTES 0xf345

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_string.h>
#include <ov_value/ov_vad_config.h>
#include <ov_value/ov_value_api.h>
#include <ov_app/ov_app.h>

#include <unistd.h>

/*---------------------------------------------------------------------------*/

struct ov_vad_app {

    uint16_t magic_bytes;
    ov_vad_app_config config;

    int socket;

    ov_vad_core *vad;
    ov_app *app;

    /* Loops the manager was told to be on - and not told to be off since.
     * Whatever got lost while we were not connected is told once we are
     * again. */
    ov_dict *told_on;
};

/*---------------------------------------------------------------------------*/

static ov_dict *told_on_create(void) {

    /* A set: The values are not used */
    return ov_dict_create(ov_dict_string_key_config(255));
}

/*---------------------------------------------------------------------------*/

static void told_on_set(ov_dict *told_on, char const *loop) {

    if (ov_dict_is_set(told_on, loop)) {
        return;
    }

    char *key = ov_string_dup(loop);

    if ((0 == key) || !ov_dict_set(told_on, key, (void *)1, NULL)) {
        key = ov_data_pointer_free(key);
    }
}

/*---------------------------------------------------------------------------*/

/**
 * @return true if the message is on its way to the manager
 */
static bool send_vad(ov_vad_app *self, char const *loop, bool on) {

    bool sent = false;

    ov_value *out = ov_value_api_message_create(OV_KEY_VAD, NULL, 0);
    ov_value *par = ov_value_api_set_parameter(out);

    ov_value *name = ov_value_string(loop);
    ov_value *state = on ? ov_value_true() : ov_value_false();

    if (name && ov_value_object_set(par, OV_KEY_LOOP, name))
        name = NULL;

    if (state && ov_value_object_set(par, OV_KEY_ON, state))
        state = NULL;

    /* Whatever could not be set is still ours - and the message incomplete */
    if (out && !name && !state)
        sent = ov_app_send(self->app, self->socket, out);

    name = ov_value_free(name);
    state = ov_value_free(state);
    out = ov_value_free(out);

    return sent;
}

/*---------------------------------------------------------------------------*/

static void cb_socket_close(void *userdata, int socket) {

    ov_vad_app *self = ov_vad_app_cast(userdata);
    if (!self)
        return;

    if (socket == self->socket)
        self->socket = -1;

    ov_log_error("VAD manager socket closed at %i", socket);
    return;
}

/*---------------------------------------------------------------------------*/

/* Closed: the io connects again, and it is tried once more. Without an answer
 * the connection stayed as it was, and no voice was detected. out is freed. */
static void send_request(ov_vad_app *self, int socket, ov_value *out,
                         const char *what) {

    const bool sent = out && ov_app_send(self->app, socket, out);
    out = ov_value_free(out);

    if (sent)
        return;

    ov_log_error("VAD: %s not sent to the manager, trying again", what);
    ov_app_close(self->app, socket);
}

/*---------------------------------------------------------------------------*/

static void cb_socket_connected(void *userdata, int socket) {

    ov_vad_app *self = ov_vad_app_cast(userdata);
    if (!self)
        return;

    self->socket = socket;
    ov_log_info("VAD manager socket connected at %i", socket);

    send_request(self, socket, ov_vad_app_msg_register(), OV_KEY_REGISTER);
    return;
}

/*---------------------------------------------------------------------------*/

static void cb_register_response(ov_vad_app *self, int socket,
                                 const ov_value *input) {

    if (!self || !input)
        goto error;

    /* Without being registered, there is nothing to ask for. The
     * connection was kept, the VAD ran without telling anybody anything
     * (e.g. a wrong password): it is closed, the io connects again and we
     * try once more. */
    if (ov_value_api_get_error(input)) {
        ov_log_error("VAD manager refused to register us: %" PRIu64 " %s - "
                     "closing, trying again",
                     ov_value_api_get_error_code(input),
                     ov_string_sanitize(ov_value_api_get_error_desc(input)));
        ov_app_close(self->app, socket);
        goto error;
    }

    ov_log_info("VAD registered at the manager at %i", socket);

    send_request(self, socket, ov_vad_app_msg_loops(), OV_KEY_LOOPS);

    /* A manager which does not tell thresholds leaves us with ours */

    ov_value *par = ov_value_api_get_response(input);

    if (ov_value_pointer_get(par, "/" OV_KEY_VAD))
        ov_vad_core_set_vad(self->vad, ov_vad_config_from_value(par));

error:
    return;
}

/*---------------------------------------------------------------------------*/

static void cb_register(void *userdata, const char *name, int socket,
                        const ov_value *input) {

    ov_vad_app *self = ov_vad_app_cast(userdata);
    if (!self || !name || !input)
        goto error;

    if (ov_value_api_get_response(input) || ov_value_api_get_error(input))
        return cb_register_response(self, socket, input);

    // WE DO NOT EXPECT A NON RESPONSE FOR REGISTER

error:
    return;
}

/*---------------------------------------------------------------------------*/

/* Each loop costs a socket and the decoders of its talkers: whatever the
 * manager sends, we listen to this many loops at most */
#define OV_VAD_APP_MAX_LOOPS 1024

/* The loops are walked through twice: the loops we listen to already first
 * (known), the new ones second. Which loops were kept beyond the limit
 * followed the order of the loops in the message: a loop we listened to
 * for long was dropped for some new one. */
typedef struct {
    ov_vad_app *app;
    bool known;       // this walk takes the loops the core knows, or the others
    size_t loops;     // loops we listen to
    size_t max_loops;
    size_t ignored;   // loops beyond max_loops
} loops_update;

/*---------------------------------------------------------------------------*/

static bool add_loop_vad(const char *key, ov_value *val, void *data) {

    loops_update *update = data;

    if (!key || !update)
        return true;
    ov_vad_app *self = ov_vad_app_cast(update->app);
    if (!self)
        return true;

    const char *id = ov_value_get_string(ov_value_object_get(val, OV_KEY_ID));

    /* A loop we cannot listen to must not keep us from the others */
    if (!id)
        return true;

    // the other walk takes it
    if (update->known != ov_vad_core_has_loop(self->vad, id))
        return true;

    /* There is no end to the loops a manager can send (told once, by
     * cb_loops) */
    if (update->loops >= update->max_loops) {
        ++update->ignored;
        return true;
    }

    ov_socket_configuration socket = ov_socket_configuration_from_value(
        ov_value_object_get(val, OV_KEY_MULTICAST),
        (ov_socket_configuration){0});

    socket.type = UDP;

    if (ov_vad_core_add_loop(self->vad, id, socket)) {
        ++update->loops;
    } else {
        ov_log_error("VAD cannot listen to loop %s", ov_string_sanitize(id));
    }

    return true;
}

/*---------------------------------------------------------------------------*/

static bool tell_off_if_not_on(const void *key, void *val, void *data) {

    UNUSED(val);

    ov_vad_app *self = ov_vad_app_cast(data);

    if (!key || !self || ov_dict_is_set(self->told_on, key))
        return true;

    /* Not lost again: Try once more on the next connect */
    if (!send_vad(self, key, false))
        told_on_set(self->told_on, key);

    return true;
}

/*---------------------------------------------------------------------------*/

/**
 * Tells the manager the loops which are on - and that the ones it was told
 * to be on before are off, unless they are on still.
 */
static void tell_loops(ov_vad_app *self) {

    ov_dict *before = self->told_on;
    ov_dict *now = told_on_create();

    if (!now) {
        /* Better than nothing */
        ov_vad_core_report_active_loops(self->vad);
        return;
    }

    /* Filled anew by io_vad */
    self->told_on = now;

    ov_vad_core_report_active_loops(self->vad);
    ov_dict_for_each(before, self, tell_off_if_not_on);

    before = ov_dict_free(before);
}

/*---------------------------------------------------------------------------*/

static void cb_loops(void *userdata, const char *name, int socket,
                     const ov_value *input) {

    ov_vad_app *self = ov_vad_app_cast(userdata);
    if (!self || !name || !input)
        goto error;

    if (ov_value_api_get_error(input)) {
        // as with register: we would never ask again
        ov_log_error("VAD manager refused to tell its loops: %" PRIu64 " %s - "
                     "closing, trying again",
                     ov_value_api_get_error_code(input),
                     ov_string_sanitize(ov_value_api_get_error_desc(input)));
        ov_app_close(self->app, socket);
        goto error;
    }

    // the manager tells the loops on its own as well, once they are changed
    ov_value *res = ov_value_api_get_response(input);
    if (!res)
        res = ov_value_api_get_parameter(input);
    if (!res)
        goto error;

    ov_value *loops = ov_value_object_get(res, OV_KEY_LOOPS);
    if (!ov_value_is_object(loops))
        goto error;

    /* The manager tells its loops whenever we connect: Loops we know keep
     * their sockets and their state, loops which are gone are dropped. */

    loops_update update = {
        .app = self, .known = true, .max_loops = OV_VAD_APP_MAX_LOOPS};

    ov_vad_core_update_loops_begin(self->vad);
    ov_value_object_for_each(loops, &update, add_loop_vad);
    update.known = false;
    ov_value_object_for_each(loops, &update, add_loop_vad);
    ov_vad_core_update_loops_end(self->vad);

    if (0 < update.ignored) {
        ov_log_error("VAD listens to %zu loops at most - ignoring %zu of "
                     "them",
                     update.max_loops, update.ignored);
    }

    /* The manager might have missed what happened while we were not
     * connected */
    tell_loops(self);

error:
    return;
}

/*---------------------------------------------------------------------------*/

static bool register_callbacks(ov_vad_app *self) {

    if (!self)
        goto error;

    if (!ov_app_register(self->app, OV_KEY_REGISTER, self, cb_register))
        goto error;

    if (!ov_app_register(self->app, OV_KEY_LOOPS, self, cb_loops))
        goto error;

    return true;
error:
    return false;
}

/*---------------------------------------------------------------------------*/

static void io_vad(void *userdata, const char *loop, bool on) {

    ov_vad_app *self = ov_vad_app_cast(userdata);

    /* Without manager, there is nobody to tell - once it is back, it is
     * told what it missed (tell_loops) */
    if (!self || !loop || (0 > self->socket))
        return;

    if (!send_vad(self, loop, on))
        return;

    if (on) {
        told_on_set(self->told_on, loop);
    } else {
        ov_dict_del(self->told_on, loop);
    }

    return;
}

/*---------------------------------------------------------------------------*/

/* All but the core, which is gone already */
static void app_release(ov_vad_app *self) {

    self->app = ov_app_free(self->app);
    self->told_on = ov_dict_free(self->told_on);

    self->magic_bytes = 0;

    free(self);
}

/*---------------------------------------------------------------------------*/

ov_vad_app *ov_vad_app_create(ov_vad_app_config config) {

    ov_vad_app *self = NULL;

    if (!config.loop)
        goto error;
    if (!config.io)
        goto error;

    /* Without them, the VAD ran without ever telling anybody anything */

    if (0 == config.manager.host[0]) {
        ov_log_error("VAD config without manager socket.");
        goto error;
    }

    if (!ov_peer_login_socket_allowed(&config.manager, config.plaintext,
                                      "VAD manager"))
        goto error;

    if (0 == config.login.path[0]) {
        ov_log_error("VAD config without password of the manager "
                     "(login/path).");
        goto error;
    }

    if (0 != access(config.login.path, R_OK)) {
        ov_log_error("VAD cannot read the password of the manager %s",
                     config.login.path);
        goto error;
    }

    self = calloc(1, sizeof(ov_vad_app));
    if (!self)
        goto error;

    self->magic_bytes = OV_VAD_APP_MAGIC_BYTES;
    self->config = config;
    self->socket = -1;

    self->told_on = told_on_create();
    if (!self->told_on)
        goto error;

    config.core.callbacks.userdata = self;
    config.core.callbacks.vad = io_vad;
    config.core.loop = config.loop;

    self->vad = ov_vad_core_create(config.core);
    if (!self->vad)
        goto error;

    ov_app_config app_config =
        (ov_app_config){.loop = config.loop,
                        .io = config.io,
                        .events_in_loop = true,
                        .callbacks.userdata = self,
                        .callbacks.close = cb_socket_close,
                        .callbacks.connected = cb_socket_connected};

    /* The manager accepts us once we logged in */
    snprintf(app_config.peer.login_path, sizeof(app_config.peer.login_path),
             "%s", config.login.path);

    self->app = ov_app_create(app_config);

    if (!self->app)
        goto error;

    /* Before we connect: The answers of the manager need them */
    if (!register_callbacks(self))
        goto error;

    /* Optional */
    ov_app_connect_cc(self->app, self->config.cc);

    /* The manager might not be there yet - we keep on trying */
    ov_app_open_connection(
        self->app, (ov_io_socket_config){.auto_reconnect = true,
                                         .socket = config.manager});

    return self;
error:
    /* Not from within the callback of the core: it never called us */
    if (0 != self) {
        self->vad = ov_vad_core_free(self->vad);
        app_release(self);
    }
    return NULL;
}

/*---------------------------------------------------------------------------*/

/* ov_vad_core_free. A test defines one which refuses (the core refuses to
 * be freed from within its callback, the test cannot get there): chosen
 * when compiled, there is no pointer to change in the library. */
#ifndef OV_VAD_APP_CORE_FREE
#define OV_VAD_APP_CORE_FREE ov_vad_core_free
#endif

/*---------------------------------------------------------------------------*/

ov_vad_app *ov_vad_app_free(ov_vad_app *self) {

    if (!ov_vad_app_cast(self))
        return self;

    /* The core first: it refuses to be freed from within its callback
     * (io_vad), and then nothing is freed - the app was freed anyway, the
     * core leaked and called back into the app which was gone. Without
     * the core, the callbacks of the app find none (NULL): each function
     * of the core refuses it. */
    self->vad = OV_VAD_APP_CORE_FREE(self->vad);

    if (0 != self->vad) {
        ov_log_error("VAD app cannot be freed from within the VAD callback");
        return self;
    }

    app_release(self);
    return NULL;
}

/*---------------------------------------------------------------------------*/

ov_vad_app *ov_vad_app_cast(const void *data) {

    if (!data)
        return NULL;

    /* Only the magic bytes are read: data may be any object, smaller than
     * an ov_vad_app (a member access through ov_vad_app is undefined then) */
    if (ov_magic_u16(data) != OV_VAD_APP_MAGIC_BYTES)
        return NULL;

    return (ov_vad_app *)data;
}

/*---------------------------------------------------------------------------*/

ov_vad_app_config ov_vad_app_config_from_value(const ov_value *v) {

    ov_vad_app_config config = {0};
    /* Our config is either `v` itself or its "vad". As our config contains
     * a "vad" (the thresholds) as well, the socket of the manager tells
     * them apart. */
    const ov_value *conf = v;

    if (!ov_value_object_get(v, OV_KEY_SOCKET) &&
        ov_value_object_get(v, OV_KEY_VAD))
        conf = ov_value_object_get(v, OV_KEY_VAD);

    config.manager = ov_socket_configuration_from_value(
        ov_value_pointer_get(conf, "/" OV_KEY_SOCKET), (ov_socket_configuration){0});
    config.plaintext = ov_value_is_true(ov_value_object_get(conf, "plaintext"));

    config.cc = ov_io_socket_config_from_value(ov_value_pointer_get(conf, "/cc"));

    const char *login = ov_value_get_string(ov_value_pointer_get(conf, "/login/path"));

    // a path cut would be another file
    if (login && (strlen(login) < sizeof(config.login.path)))
        snprintf(config.login.path, sizeof(config.login.path), "%s", login);
    else if (login)
        ov_log_error("VAD: path of the password is too long");

    config.core = ov_vad_core_config_from_value(conf);

    return config;
}