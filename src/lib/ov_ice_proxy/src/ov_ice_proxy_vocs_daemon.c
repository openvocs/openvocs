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
        @file           ov_ice_proxy_vocs_daemon.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_proxy_vocs_daemon.h"
#include "../include/ov_ice_proxy_vocs_app.h"

#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <stdlib.h>

#define OV_ICE_PROXY_VOCS_DAEMON_MAGIC_BYTES 0x1cea

/*----------------------------------------------------------------------------*/

struct ov_ice_proxy_vocs_daemon {

    uint16_t magic_bytes;
    ov_ice_proxy_vocs_daemon_config config;

    ov_core_client *control;

    ov_ice_proxy_vocs_app *proxy; // NULL if not started
    ov_value *proxy_config;       // the one it was started with
};

/*----------------------------------------------------------------------------*/

/* Only a regular file below DIR without symlinks or ".." */
static bool password_path_allowed(const char *path) {

    return ov_peer_login_path_allowed(path,
                                      OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR);
}

/*----------------------------------------------------------------------------*/

static bool proxy_config_valid(const ov_ice_proxy_vocs_app_config *config) {

    if (!config || !config->loop || !config->io) return false;
    if ((0 == config->manager.host[0]) && (0 == config->cc.socket.host[0]))
        return false;
    if (0 == config->login.path[0]) {
        ov_log_error("ICE proxy: config without password of the manager "
                     "(login/path)");
        return false;
    }
    if (!password_path_allowed(config->login.path)) {
        ov_log_error("ICE proxy: password file %s is not allowed below %s",
                     ov_string_sanitize(config->login.path),
                     OV_ICE_PROXY_VOCS_DAEMON_PASSWORD_DIR);
        return false;
    }
    return true;
}

/*----------------------------------------------------------------------------*/

/* Start the proxy with the config assigned by the control
 * @returns false if there is none, or if it cannot be started */
static bool cb_configuration(void *userdata, const ov_value *input) {

    ov_ice_proxy_vocs_daemon *self = ov_ice_proxy_vocs_daemon_cast(userdata);
    if (!self) return false;

    const ov_value *value = ov_value_object_get(input, OV_KEY_PROXY);

    if (!ov_value_is_object(value)) {
        ov_log_info("no ICE proxy assigned by the control");
        return NULL != self->proxy;
    }

    // the same as before: the sessions are kept
    if (self->proxy && ov_value_equals(value, self->proxy_config)) return true;

    ov_ice_proxy_vocs_app_config config =
        ov_ice_proxy_vocs_app_config_from_value(value);
    config.loop = self->config.loop;
    config.io = self->config.io;

    if (!proxy_config_valid(&config)) {
        ov_log_error("invalid ICE proxy config assigned by the control");
        if (!self->proxy) {
            ov_value *copy = NULL;
            if (ov_value_copy((void **)&copy, value)) {
                ov_value_free(self->proxy_config);
                self->proxy_config = copy;
            }
        }
        return false;
    }

    ov_value *copy = NULL;
    if (!ov_value_copy((void **)&copy, value)) return false;

    // its sockets may be the ones of the new proxy
    if (self->proxy)
        ov_log_warning("another config of the ICE proxy assigned: restarted");

    self->proxy = ov_ice_proxy_vocs_app_free(self->proxy);

    ov_value_free(self->proxy_config);
    self->proxy_config = copy;

    self->proxy = ov_ice_proxy_vocs_app_create(config);

    if (self->proxy)
        ov_log_info("ICE proxy started for the manager %s:%i",
                    config.manager.host, config.manager.port);
    else
        ov_log_error("failed to start the ICE proxy assigned by the control");

    return NULL != self->proxy;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_ice_proxy_vocs_daemon *
ov_ice_proxy_vocs_daemon_create(ov_ice_proxy_vocs_daemon_config config) {

    ov_ice_proxy_vocs_daemon *self =
        calloc(1, sizeof(ov_ice_proxy_vocs_daemon));
    if (!self) goto error;

    self->magic_bytes = OV_ICE_PROXY_VOCS_DAEMON_MAGIC_BYTES;

    config.control.loop = config.loop;
    config.control.io = config.io;
    config.control.callback.userdata = self;
    config.control.callback.configuration = cb_configuration;
    snprintf(config.control.type, sizeof(config.control.type), "%s",
             OV_ICE_PROXY_VOCS_DAEMON_TYPE);

    self->config = config;

    self->control = ov_core_client_create(config.control);
    if (!self->control) goto error;

    return self;
error:
    ov_ice_proxy_vocs_daemon_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_daemon *
ov_ice_proxy_vocs_daemon_free(ov_ice_proxy_vocs_daemon *self) {

    if (!ov_ice_proxy_vocs_daemon_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->control = ov_core_client_free(self->control);
    if (self->control) return self;

    self->proxy = ov_ice_proxy_vocs_app_free(self->proxy);
    self->proxy_config = ov_value_free(self->proxy_config);

    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_daemon *ov_ice_proxy_vocs_daemon_cast(const void *data) {

    if (!data || (OV_ICE_PROXY_VOCS_DAEMON_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_ice_proxy_vocs_daemon *)data;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_daemon_config
ov_ice_proxy_vocs_daemon_config_from_value(const ov_value *input) {

    const ov_value *config = ov_value_object_get(input, "control");
    if (!config) config = input;

    return (ov_ice_proxy_vocs_daemon_config){
        .control = ov_core_client_config_from_value(config)};
}
