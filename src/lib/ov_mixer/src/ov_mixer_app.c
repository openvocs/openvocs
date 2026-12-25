/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_mixer_app.c
        @author         Markus Töpfer

        @date           2022-11-11


        ------------------------------------------------------------------------
*/
#include "../include/ov_mixer_app.h"

#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>

#include <ov_value/ov_value_api.h>
#include <ov_app/ov_app.h>
#include <ov_app/ov_app_protocol.h>

#include <unistd.h>

#define OV_MIXER_APP_MAGIC_BYTES 0x3103

/* Volume of a loop joined by a message without a volume (0 is muted) */
#define DEFAULT_VOLUME 50

/*----------------------------------------------------------------------------*/

struct ov_mixer_app {

    uint16_t magic_bytes;
    ov_mixer_app_config config;

    ov_id uuid;

    int socket; // the connection to the manager, -1 if there is none

    ov_app *app;
    ov_mixer_core *mixer;
};

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || (socket != self->socket))
        return;

    ov_log_error("connection to the manager closed at %i", socket);
    self->socket = -1;

    // the manager does not know its user once it is connected again
    ov_mixer_core_release(self->mixer);
}

/*----------------------------------------------------------------------------*/

static void cb_connected(void *userdata, int socket) {

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self)
        return;

    ov_socket_data local = {0};
    ov_socket_data remote = {0};

    self->socket = socket;
    ov_socket_get_data(socket, &local, &remote);

    ov_log_info("Mixer %s connected at %i from %s:%i to %s:%i", self->uuid,
                socket, local.host, local.port, remote.host, remote.port);

    ov_value *out = ov_mixer_msg_register(self->uuid, OV_KEY_AUDIO);

    // whoever started us can tell which of its processes we are
    ov_value *pid = ov_value_number((double)getpid());
    if (!ov_value_object_set(ov_value_api_get_parameter(out),
                             OV_MIXER_MSG_KEY_PID, pid))
        ov_value_free(pid);

    // (an optional one)
    (void)ov_app_protocol_set(ov_value_api_get_parameter(out));

    const bool sent = ov_app_send(self->app, socket, out);
    ov_value_free(out);

    if (sent)
        return;

    // the manager would never use this mixer: connect again
    ov_log_error("failed to register at the manager");
    ov_app_close(self->app, socket);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENT FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/* Success if code is 0. response is taken, it may be NULL. */
static void answer(ov_mixer_app *self, int socket, const ov_value *input,
                   uint64_t code, const char *desc, ov_value *response) {

    ov_value *out =
        (0 == code) ? ov_value_api_create_success_response(input)
                    : ov_value_api_create_error_response(input, code, desc);

    if (response && !ov_value_object_set(out, OV_KEY_RESPONSE, response))
        ov_value_free(response);

    if (!ov_app_send(self->app, socket, out))
        ov_log_error("Mixer failed to answer %s", ov_value_api_get_event(input));

    ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

static void answer_processed(ov_mixer_app *self, int socket,
                             const ov_value *input, bool ok) {

    answer(self, socket, input, ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR,
           OV_ERROR_DESC_PROCESSING_ERROR, NULL);
}

/*----------------------------------------------------------------------------*/

static void answer_parameter_error(ov_mixer_app *self, int socket,
                                   const ov_value *input) {

    answer(self, socket, input, OV_ERROR_CODE_PARAMETER_ERROR,
           OV_ERROR_DESC_PARAMETER_ERROR, NULL);
}

/*----------------------------------------------------------------------------*/

/* The answer of the manager to our register */
static void cb_event_register(void *userdata, const char *name, int socket,
                              const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    uint64_t code = ov_value_api_get_error_code(input);

    if (0 != code) {
        const char *desc = ov_value_api_get_error_desc(input);
        ov_log_error("manager at %i refused to register us: %" PRIu64 " %s",
                     socket, code, ov_string_sanitize(desc));
        // e.g. a wrong password: the connection is opened again later
        ov_app_close(self->app, socket);
        return;
    }

    ov_log_info("registered at the manager at %i", socket);

    ov_io_socket_config cc = ov_io_socket_config_from_value(
        ov_value_pointer_get(input, "/response/cc"));

    if (0 != cc.socket.host[0])
        ov_app_connect_cc(self->app, cc);
}

/*----------------------------------------------------------------------------*/

static void cb_event_configure(void *userdata, const char *name, int socket,
                               const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    // without parameter there is no config, not one of defaults
    if (ov_value_is_object(ov_value_api_get_parameter(input)) &&
        ov_mixer_core_reconfigure(self->mixer,
                                  ov_mixer_msg_configure_from_value(input)))
        return;

    // there is no response to this event: a mixer not configured is of no use
    ov_log_error("Failed to reconfigure mixer.");
    ov_app_close(self->app, socket);
}

/*----------------------------------------------------------------------------*/

/* acquire and forward: the mixer is released, and starts for the user with
 * the new forward. Its loops are to be joined (again) afterwards. */
static void cb_event_acquire(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    const char *user = ov_mixer_msg_acquire_get_username(input);
    ov_mixer_forward forward = ov_mixer_msg_acquire_get_forward(input);

    // the mixer stays as it is with invalid input
    if (!user || !ov_mixer_core_forward_data_is_valid(&forward)) {
        answer_processed(self, socket, input, false);
        return;
    }

    bool ok = ov_mixer_core_release(self->mixer) &&
              ov_mixer_core_set_name(self->mixer, user) &&
              ov_mixer_core_set_forward(self->mixer, forward);

    if (ok)
        ov_log_debug("mixer acquired for %s", user);
    else
        ov_mixer_core_release(self->mixer);

    answer_processed(self, socket, input, ok);
}

/*----------------------------------------------------------------------------*/

static void cb_event_release(void *userdata, const char *name, int socket,
                             const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    answer_processed(self, socket, input, ov_mixer_core_release(self->mixer));
}

/*----------------------------------------------------------------------------*/

static void cb_event_join(void *userdata, const char *name, int socket,
                          const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    // joined by a user only
    if (!ov_mixer_core_get_name(self->mixer)) {
        answer_processed(self, socket, input, false);
        return;
    }

    ov_mc_loop_data data = ov_mixer_msg_join_from_value(input);

    if ((0 == data.socket.host[0]) || (0 == data.name[0])) {
        answer_parameter_error(self, socket, input);
        return;
    }

    if (!ov_value_is_number(ov_value_pointer_get(
            input, "/" OV_KEY_PARAMETER "/" OV_KEY_VOLUME)))
        data.volume = DEFAULT_VOLUME;

    answer_processed(self, socket, input,
                     ov_mixer_core_join(self->mixer, data));
}

/*----------------------------------------------------------------------------*/

static void cb_event_leave(void *userdata, const char *name, int socket,
                           const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    const char *loop = ov_mixer_msg_leave_from_value(input);

    if (!loop)
        answer_parameter_error(self, socket, input);
    else
        answer_processed(self, socket, input,
                         ov_mixer_core_leave(self->mixer, loop));
}

/*----------------------------------------------------------------------------*/

static void cb_event_volume(void *userdata, const char *name, int socket,
                            const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    // a volume not given is no 0: the loop would be muted
    if (!ov_value_is_number(ov_value_pointer_get(
            input, "/" OV_KEY_PARAMETER "/" OV_KEY_VOLUME))) {
        answer_parameter_error(self, socket, input);
        return;
    }

    answer_processed(
        self, socket, input,
        ov_mixer_core_set_volume(self->mixer,
                                 ov_mixer_msg_volume_get_name(input),
                                 ov_mixer_msg_volume_get_volume(input)));
}

/*----------------------------------------------------------------------------*/

/* The SSRCs which are not mixed, all of them each time. There is no response,
 * as for configure: the list may be long, and an answer has its request. */
static void cb_event_ignore(void *userdata, const char *name, int socket,
                            const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    // of a user only: the next one brings its own
    if (!ov_mixer_core_get_name(self->mixer)) {
        ov_log_debug("SSRCs to ignore without a user");
        return;
    }

    uint32_t ssrcs[OV_MIXER_MSG_IGNORE_MAX];
    size_t count = 0;

    if (ov_mixer_msg_ignore_get_ssrcs(input, ssrcs, &count) &&
        ov_mixer_core_set_ignored(self->mixer, ssrcs, count))
        return;

    // the manager acquires the mixer again once it is connected again
    ov_log_error("Failed to set the SSRCs to ignore.");
    ov_app_close(self->app, socket);
}

/*----------------------------------------------------------------------------*/

static void cb_event_shutdown(void *userdata, const char *name, int socket,
                              const ov_value *input) {

    UNUSED(name);
    UNUSED(socket);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    ov_mixer_core_release(self->mixer);

    // closed by the io, which keeps the connection otherwise
    int manager = self->socket;
    self->socket = -1;
    ov_app_close(self->app, manager);

    // no response: the loop stops, and whoever runs it frees all and exits
    if (!ov_event_loop_stop(self->config.loop))
        ov_log_error("Failed to stop the event loop");
}

/*----------------------------------------------------------------------------*/

static void cb_event_state(void *userdata, const char *name, int socket,
                           const ov_value *input) {

    UNUSED(name);

    ov_mixer_app *self = ov_mixer_app_cast(userdata);
    if (!self || !input)
        return;

    ov_value *state = ov_mixer_core_state(self->mixer);

    if (state)
        answer(self, socket, input, 0, NULL, state);
    else
        answer_processed(self, socket, input, false);
}

/*----------------------------------------------------------------------------*/

static bool register_events(ov_mixer_app *self) {

    const struct {

        const char *name;
        void (*callback)(void *, const char *, int, const ov_value *);

    } events[] = {{OV_KEY_REGISTER, cb_event_register},
                  {OV_KEY_CONFIGURE, cb_event_configure},
                  {OV_KEY_ACQUIRE, cb_event_acquire},
                  {OV_KEY_FORWARD, cb_event_acquire},
                  {OV_KEY_RELEASE, cb_event_release},
                  {OV_KEY_JOIN, cb_event_join},
                  {OV_KEY_LEAVE, cb_event_leave},
                  {OV_KEY_VOLUME, cb_event_volume},
                  {OV_MIXER_MSG_IGNORE, cb_event_ignore},
                  {OV_KEY_SHUTDOWN, cb_event_shutdown},
                  {OV_KEY_STATE, cb_event_state}};

    for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {

        if (!ov_app_register(self->app, events[i].name, self,
                                   events[i].callback))
            return false;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_mixer_app *ov_mixer_app_create(ov_mixer_app_config config) {

    ov_mixer_app *self = NULL;

    if (!config.loop || !config.io)
        goto error;

    if (0 == config.manager.host[0]) {
        ov_log_error("Mixer without manager: nobody would ever use it");
        goto error;
    }

    if (!ov_peer_login_socket_allowed(&config.manager, config.plaintext,
                                      "mixer manager"))
        goto error;

    // the manager accepts a mixer which logged in only
    if (0 == config.login.path[0]) {
        ov_log_error("Mixer config without password of the manager "
                     "(login/path)");
        goto error;
    }

    if (0 != access(config.login.path, R_OK)) {
        ov_log_error("Mixer cannot read the password of the manager %s",
                     ov_string_sanitize(config.login.path));
        goto error;
    }

    self = calloc(1, sizeof(ov_mixer_app));
    if (!self)
        goto error;

    self->magic_bytes = OV_MIXER_APP_MAGIC_BYTES;
    self->config = config;
    self->socket = -1;

    if (!ov_id_fill_with_uuid(self->uuid))
        goto error;

    self->mixer = ov_mixer_core_create(
        (ov_mixer_core_config){.loop = config.loop, .mixer = config.mixer});
    if (!self->mixer)
        goto error;

    ov_app_config app_config =
        (ov_app_config){.loop = config.loop,
                        .io = config.io,
                        .events_in_loop = true,
                        .callbacks.userdata = self,
                        .callbacks.connected = cb_connected,
                        .callbacks.close = cb_close};

    snprintf(app_config.name, sizeof(app_config.name), "%s", "MIXER");
    snprintf(app_config.peer.login_path, sizeof(app_config.peer.login_path),
             "%s", config.login.path);

    self->app = ov_app_create(app_config);
    if (!self->app)
        goto error;

    if (!register_events(self))
        goto error;

    /* self->socket is set by cb_connected. The manager does not need to be
     * there yet. */
    ov_app_open_connection(
        self->app,
        (ov_io_socket_config){.auto_reconnect = true, .socket = config.manager});

    return self;
error:
    ov_mixer_app_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mixer_app *ov_mixer_app_cast(const void *data) {

    if (!data || (OV_MIXER_APP_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_mixer_app *)data;
}

/*----------------------------------------------------------------------------*/

ov_mixer_app *ov_mixer_app_free(ov_mixer_app *self) {

    if (!ov_mixer_app_cast(self))
        return self;

    self->app = ov_app_free(self->app);
    self->mixer = ov_mixer_core_free(self->mixer);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mixer_app_config ov_mixer_app_config_from_value(const ov_value *input) {

    ov_mixer_app_config config = {0};

    const ov_value *conf = ov_value_object_get(input, "mixer");
    if (!conf)
        conf = input;

    config.manager = ov_socket_configuration_from_value(
        ov_value_object_get(conf, OV_KEY_MANAGER),
        (ov_socket_configuration){0});
    config.plaintext = ov_value_is_true(ov_value_object_get(conf, "plaintext"));

    config.mixer = ov_mixer_config_from_value(conf);

    const char *path =
        ov_value_get_string(ov_value_pointer_get(conf, "/login/path"));

    // a path cut would be another file
    if (path && (strlen(path) < sizeof(config.login.path)))
        snprintf(config.login.path, sizeof(config.login.path), "%s", path);
    else if (path)
        ov_log_error("Mixer: path of the password is too long");

    return config;
}
