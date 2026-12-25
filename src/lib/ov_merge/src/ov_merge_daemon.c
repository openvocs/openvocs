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
        @file           ov_merge_daemon.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_merge_daemon.h"
#include "../include/ov_merge_app.h"

#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OV_MERGE_DAEMON_MAGIC_BYTES 0xf349

/*----------------------------------------------------------------------------*/

struct ov_merge_daemon {

    uint16_t magic_bytes;
    ov_merge_daemon_config config;

    ov_core_client *control;

    ov_merge_app *merge;    // NULL if not started
    ov_value *merge_config; // the one it was started with
};

/*----------------------------------------------------------------------------*/

static bool merge_config_valid(const ov_merge_app_config *config) {

    if (!config || !config->loop || !config->io) return false;
    if (0 == config->manager.host[0]) return false;
    if (0 == config->login.path[0]) return false;
    if (0 != access(config->login.path, R_OK)) return false;
    // as ov_merge_app_create: the app which runs is stopped before that
    return ov_peer_login_socket_allowed(&config->manager, config->plaintext,
                                        "manager of the merges");
}

/*----------------------------------------------------------------------------*/

/* Start the app with the config assigned by the control
 * @returns false if there is none, or if it cannot be started */
static bool cb_configuration(void *userdata, const ov_value *input) {

    ov_merge_daemon *self = ov_merge_daemon_cast(userdata);
    if (!self) return false;

    const ov_value *value = ov_value_object_get(input, "merge");

    if (!ov_value_is_object(value)) {
        ov_log_info("no merges assigned by the control");
        return NULL != self->merge;
    }

    // the same as before: the merges go on
    if (self->merge && ov_value_equals(value, self->merge_config)) return true;

    ov_merge_app_config config = ov_merge_app_config_from_value(value);
    config.loop = self->config.loop;
    config.io = self->config.io;

    /* The password and whether it may be sent in the clear are the ones of
     * the local config: the control must not send the password to a host of
     * its choice. */
    ov_peer_login_local local = {.plaintext = self->config.plaintext};
    memcpy(local.path, self->config.login.path, sizeof(local.path));

    if (!ov_peer_login_local_apply(&local, config.login.path,
                                   sizeof(config.login.path), &config.plaintext,
                                   "merge"))
        config.login.path[0] = 0;

    if (!merge_config_valid(&config)) {
        ov_log_error("invalid config of the merges assigned by the control");
        return false;
    }

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, value)) return false;

    if (self->merge)
        ov_log_warning("another config of the merges assigned: restarted");

    self->merge = ov_merge_app_free(self->merge);
    if (0 != self->merge) {
        ov_value_free(copy);
        ov_log_error("failed to stop the running merges");
        return false;
    }

    ov_value_free(self->merge_config);
    self->merge_config = copy;

    self->merge = ov_merge_app_create(config);

    if (self->merge)
        ov_log_info("merges started for the manager %s:%i",
                    config.manager.host, config.manager.port);
    else
        ov_log_error("failed to start the merges assigned by the control");

    return NULL != self->merge;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_merge_daemon *
ov_merge_daemon_create(ov_merge_daemon_config config) {

    ov_merge_daemon *self =
        calloc(1, sizeof(ov_merge_daemon));
    if (!self) goto error;

    self->magic_bytes = OV_MERGE_DAEMON_MAGIC_BYTES;

    // the password file of the services, if none is configured
    if (0 == config.login.path[0]) {
        ov_peer_login_local local =
            ov_peer_login_local_from_value(NULL, OV_MERGE_DAEMON_PASSWORD_DIR);
        memcpy(config.login.path, local.path, sizeof(config.login.path));
    }

    config.control.loop = config.loop;
    config.control.io = config.io;
    config.control.callback.userdata = self;
    config.control.callback.configuration = cb_configuration;
    snprintf(config.control.type, sizeof(config.control.type), "%s",
             OV_MERGE_DAEMON_TYPE);

    self->config = config;

    self->control = ov_core_client_create(config.control);
    if (!self->control) goto error;

    return self;
error:
    ov_merge_daemon_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_merge_daemon *
ov_merge_daemon_free(ov_merge_daemon *self) {

    if (!ov_merge_daemon_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->control = ov_core_client_free(self->control);
    if (self->control) return self;

    self->merge = ov_merge_app_free(self->merge);
    if (0 != self->merge) return self;

    self->merge_config = ov_value_free(self->merge_config);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_merge_daemon *ov_merge_daemon_cast(const void *data) {

    if (!data || (OV_MERGE_DAEMON_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_merge_daemon *)data;
}

/*----------------------------------------------------------------------------*/

ov_merge_daemon_config
ov_merge_daemon_config_from_value(const ov_value *input) {

    const ov_value *config = ov_value_object_get(input, "control");
    if (!config) config = input;

    ov_merge_daemon_config out = {
        .control = ov_core_client_config_from_value(config)};

    // the login at the manager is never the one of the control
    ov_peer_login_local local =
        ov_peer_login_local_from_value(config, OV_MERGE_DAEMON_PASSWORD_DIR);

    out.plaintext = local.plaintext;
    memcpy(out.login.path, local.path, sizeof(out.login.path));

    return out;
}
