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
        @file           ov_mixer_daemon.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_mixer_daemon.h"
#include "../include/ov_mixer_app.h"

#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OV_MIXER_DAEMON_MAGIC_BYTES 0x3104

#define WAIT_USEC 3000000

/*----------------------------------------------------------------------------*/

struct ov_mixer_daemon {

    uint16_t magic_bytes;
    ov_mixer_daemon_config config;

    ov_core_client *control;

    ov_mixer_app *mixer;    // NULL if not started
    ov_value *mixer_config; // the one it was started with

    uint32_t timer; // waits for the config if there is a manager
};

/*----------------------------------------------------------------------------*/

static void unset_timer(ov_mixer_daemon *self) {

    if (OV_TIMER_INVALID != self->timer)
        ov_event_loop_timer_unset(self->config.loop, self->timer, NULL);

    self->timer = OV_TIMER_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool set(ov_value *object, const char *key, ov_value *value) {

    if (value && ov_value_object_set(object, key, value)) return true;

    ov_value_free(value);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The config to start with: value (may be NULL) with our manager, if any
 * @returns NULL on error */
static ov_value *create_config(const ov_mixer_daemon *self,
                               const ov_value *value) {

    ov_value *out = NULL;

    if (!value)
        out = ov_value_object();
    else if (!ov_value_copy((void **)&out, value))
        return NULL;

    if (0 == self->config.manager.host[0]) return out;

    // without login there is none, also not the one of another manager
    ov_value *login = ov_value_object();
    bool ok = (0 == self->config.login.path[0]) ||
              set(login, OV_KEY_PATH, ov_value_string(self->config.login.path));

    ok = set(out, "login", login) && ok;

    ov_value *manager = NULL;
    ok = ov_socket_configuration_to_value(self->config.manager, &manager) && ok;
    ok = set(out, OV_KEY_MANAGER, manager) && ok;

    return ok ? out : ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

static bool mixer_config_valid(const ov_mixer_app_config *config) {

    if (!config || !config->loop || !config->io) return false;
    if (0 == config->manager.host[0]) return false;
    // the manager accepts a mixer which logged in only
    if (0 == config->login.path[0]) {
        ov_log_error("mixer config without password of the manager "
                     "(control/service/login/path of the local config)");
        return false;
    }
    if (config->mixer.agc.enabled &&
        !ov_pcm_agc_config_valid(config->mixer.agc))
        return false;
    // as ov_mixer_app_create: the mixer which runs is stopped before that
    if (!ov_peer_login_socket_allowed(&config->manager, config->plaintext,
                                      "mixer manager"))
        return false;
    if (0 < config->mixer.comfort_noise_max_amplitude) {
        ov_log_error("mixer config with a noise above 0 dB");
        return false;
    }
    if (0 != access(config->login.path, R_OK)) {
        ov_log_error("mixer cannot read the password at %s",
                     config->login.path);
        return false;
    }
    return true;
}

/*----------------------------------------------------------------------------*/

/* Start the mixer, or keep it if the config is the one it has
 * @returns false if there is no mixer */
static bool start(ov_mixer_daemon *self, const ov_value *input) {

    ov_value *value = create_config(self, input);
    if (!value) {
        ov_log_error("failed to create the config of the mixer");
        return NULL != self->mixer;
    }

    // the same as before: the user is kept
    if (self->mixer && ov_value_equals(value, self->mixer_config)) {
        ov_value_free(value);
        return true;
    }

    ov_mixer_app_config config = ov_mixer_app_config_from_value(value);
    config.loop = self->config.loop;
    config.io = self->config.io;

    /* The password and whether it may be sent in the clear are the ones of
     * the local config, whoever assigned the manager: the control must not
     * send the password to a host of its choice. */
    ov_peer_login_local local = {.plaintext = self->config.plaintext};
    memcpy(local.path, self->config.login.path, sizeof(local.path));

    if (!ov_peer_login_local_apply(&local, config.login.path,
                                   sizeof(config.login.path), &config.plaintext,
                                   "mixer"))
        config.login.path[0] = 0;

    if (!mixer_config_valid(&config)) {
        ov_log_error("invalid config of the mixer assigned");
        if (!self->mixer) {
            ov_value_free(self->mixer_config);
            self->mixer_config = value;
        } else {
            ov_value_free(value);
        }
        return false;
    }

    if (self->mixer)
        ov_log_warning("another config of the mixer assigned: restarted");

    self->mixer = ov_mixer_app_free(self->mixer);

    ov_value_free(self->mixer_config);
    self->mixer_config = value;

    self->mixer = ov_mixer_app_create(config);

    if (self->mixer)
        ov_log_info("mixer started for the manager %s:%i", config.manager.host,
                    config.manager.port);
    else
        ov_log_error("failed to start the mixer");

    return NULL != self->mixer;
}

/*----------------------------------------------------------------------------*/

/* The control is not there: the manager needs its mixer */
static bool cb_wait(uint32_t timer, void *userdata) {

    UNUSED(timer);

    ov_mixer_daemon *self = ov_mixer_daemon_cast(userdata);
    if (!self) return false;

    self->timer = OV_TIMER_INVALID;

    if (!self->mixer) {
        ov_log_warning("no configuration of the control (yet): mixer started "
                       "with the default settings");
        start(self, NULL);
    }
    return true;
}

/*----------------------------------------------------------------------------*/

/* The configuration assigned by the control
 * @returns false if there is none, or if the mixer cannot be started */
static bool cb_configuration(void *userdata, const ov_value *input) {

    ov_mixer_daemon *self = ov_mixer_daemon_cast(userdata);
    if (!self) return false;

    unset_timer(self);

    const ov_value *value = ov_value_object_get(input, "mixer");

    if (ov_value_is_object(value)) return start(self, value);

    ov_log_info("no mixer assigned by the control");

    if (self->mixer || (0 == self->config.manager.host[0]))
        return NULL != self->mixer;

    return start(self, NULL);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_mixer_daemon *
ov_mixer_daemon_create(ov_mixer_daemon_config config) {

    ov_mixer_daemon *self =
        calloc(1, sizeof(ov_mixer_daemon));
    if (!self) goto error;

    self->magic_bytes = OV_MIXER_DAEMON_MAGIC_BYTES;
    self->timer = OV_TIMER_INVALID;

    // the password file of the services, if none is configured
    if (0 == config.login.path[0]) {
        ov_peer_login_local local =
            ov_peer_login_local_from_value(NULL, OV_MIXER_DAEMON_PASSWORD_DIR);
        memcpy(config.login.path, local.path, sizeof(config.login.path));
    }

    config.control.loop = config.loop;
    config.control.io = config.io;
    config.control.callback.userdata = self;
    config.control.callback.configuration = cb_configuration;
    snprintf(config.control.type, sizeof(config.control.type), "%s",
             OV_MIXER_DAEMON_TYPE);

    self->config = config;

    self->control = ov_core_client_create(config.control);
    if (!self->control) goto error;

    if (0 != config.manager.host[0]) {

        self->timer = ov_event_loop_timer_set(
            config.loop,
            config.limits.wait_usec ? config.limits.wait_usec : WAIT_USEC,
            self, cb_wait);

        if (OV_TIMER_INVALID == self->timer) goto error;
    }

    return self;
error:
    ov_mixer_daemon_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mixer_daemon *
ov_mixer_daemon_free(ov_mixer_daemon *self) {

    if (!ov_mixer_daemon_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->control = ov_core_client_free(self->control);
    if (self->control) return self;

    unset_timer(self);

    self->mixer = ov_mixer_app_free(self->mixer);
    self->mixer_config = ov_value_free(self->mixer_config);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mixer_daemon *ov_mixer_daemon_cast(const void *data) {

    if (!data || (OV_MIXER_DAEMON_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_mixer_daemon *)data;
}

/*----------------------------------------------------------------------------*/

ov_mixer_daemon_config
ov_mixer_daemon_config_from_value(const ov_value *input) {

    const ov_value *config = ov_value_object_get(input, "control");
    if (!config) config = input;

    ov_mixer_daemon_config out = {
        .control = ov_core_client_config_from_value(config)};

    // the login at the manager is never the one of the control
    ov_peer_login_local local =
        ov_peer_login_local_from_value(config, OV_MIXER_DAEMON_PASSWORD_DIR);

    out.plaintext = local.plaintext;
    memcpy(out.login.path, local.path, sizeof(out.login.path));

    return out;
}
