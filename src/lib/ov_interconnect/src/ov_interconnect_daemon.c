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
        @file           ov_interconnect_daemon.c
        @author         Markus Töpfer
        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_interconnect_daemon.h"
#include "../include/ov_interconnect.h"

#include <ov_app/ov_peer_login.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_utils.h>
#include <ov_encryption/ov_dtls.h>
#include <ov_io/ov_domain.h>
#include <ov_log/ov_log.h>

#include <openssl/crypto.h>

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OV_INTERCONNECT_DAEMON_MAGIC_BYTES 0x3105

/*----------------------------------------------------------------------------*/

struct ov_interconnect_daemon {

    uint16_t magic_bytes;
    ov_interconnect_daemon_config config;

    ov_core_client *control;

    ov_io *io;                     // of the interconnect, with its domains
    ov_interconnect *interconnect; // NULL if not started
    ov_value *configuration;       // the one it was started with
};

/*----------------------------------------------------------------------------*/

static void cleanse_string_at(ov_value *root, const char *pointer) {

    const char *s = ov_value_get_string(ov_value_pointer_get(root, pointer));
    if (s) ov_arch_explicit_bzero((void *)s, strlen(s));
}

static void cleanse_configuration_secrets(ov_value *conf) {

    if (!conf)
        return;

    cleanse_string_at(conf, "/" OV_KEY_PASSWORD);
    cleanse_string_at(conf, "/" OV_KEY_INTERCONNECT "/" OV_KEY_PASSWORD);
    cleanse_string_at(conf, "/control/" OV_KEY_PASSWORD);
    cleanse_string_at(conf, "/cc/" OV_KEY_PASSWORD);
    cleanse_string_at(conf, "/" OV_KEY_INTERCONNECT "/cc/" OV_KEY_PASSWORD);
}

/*----------------------------------------------------------------------------*/

static bool stop(ov_interconnect_daemon *self) {

    self->interconnect = ov_interconnect_free(self->interconnect);
    if (self->interconnect) return false;

    self->io = ov_io_free(self->io);
    if (self->io) return false;

    cleanse_configuration_secrets(self->configuration);
    self->configuration = ov_value_free(self->configuration);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Only a regular file below DIR without symlinks or ".." */
static bool password_path_allowed(const char *path) {

    return ov_peer_login_path_allowed(path, OV_INTERCONNECT_DAEMON_PASSWORD_DIR);
}

/*----------------------------------------------------------------------------*/

/* The password file of a peer, which is named by the control as well */
static bool peer_password_allowed(const char *key, ov_value *val, void *data) {

    UNUSED(data);

    if (!key)
        return true;

    const char *path = ov_value_get_string(
        ov_value_pointer_get(val, "/" OV_KEY_PASSWORD "/" OV_KEY_PATH));

    // without a file the peer is refused by the interconnect
    if (!path || password_path_allowed(path))
        return true;

    ov_log_error("interconnect daemon: password file %s of peer |%.255s| is "
                 "not allowed below %s",
                 ov_string_sanitize(path), ov_string_sanitize(key),
                 OV_INTERCONNECT_DAEMON_PASSWORD_DIR);
    return false;
}

/*----------------------------------------------------------------------------*/

/* The config of the interconnect out of the one of the control
 * @returns false if it is not allowed or invalid, without a password in out */
static bool config_get(const ov_interconnect_daemon *self,
                       const ov_value *input, ov_interconnect_config *out) {

    ov_interconnect_config config = ov_interconnect_config_from_value(input);

    if (!password_path_allowed(config.mixer_process.password)) {
        ov_log_error("interconnect daemon: mixer password file %s is not "
                     "allowed below %s",
                     ov_string_sanitize(config.mixer_process.password),
                     OV_INTERCONNECT_DAEMON_PASSWORD_DIR);
        OPENSSL_cleanse(config.password, sizeof(config.password));
        return false;
    }

    if ((0 != config.command.password[0]) &&
        !password_path_allowed(config.command.password)) {
        ov_log_error("interconnect daemon: password file %s of the cc socket "
                     "is not allowed below %s",
                     ov_string_sanitize(config.command.password),
                     OV_INTERCONNECT_DAEMON_PASSWORD_DIR);
        OPENSSL_cleanse(config.password, sizeof(config.password));
        return false;
    }

    if (config.peers &&
        !ov_value_object_for_each(config.peers, NULL, peer_password_allowed)) {
        OPENSSL_cleanse(config.password, sizeof(config.password));
        return false;
    }

    const char *expected = self->config.mixer_process.binary[0]
                               ? self->config.mixer_process.binary
                               : OV_INTERCONNECT_MIXER_BINARY;
    if (config.mixer_process.binary[0] &&
        (0 != strcmp(config.mixer_process.binary, expected))) {
        ov_log_warning("interconnect daemon: remote mixer_process/binary %s "
                       "is ignored, using local setting %s",
                       ov_string_sanitize(config.mixer_process.binary),
                       expected);
    }
    memcpy(config.mixer_process.binary, self->config.mixer_process.binary,
           sizeof(config.mixer_process.binary));

    /* Passwords over TCP at hosts other than loopback ones only if the local
     * config allows it: the control must not make the interconnect send the
     * password of a peer, or the one of its mixers, in the clear to a host
     * of its choice */
    if (config.plaintext && !self->config.plaintext)
        ov_log_warning("interconnect daemon: \"plaintext\" assigned by the "
                       "control is ignored, it is taken from the local config "
                       "only (control/service/plaintext)");
    config.plaintext = self->config.plaintext;

    config.loop = self->config.loop;
    *out = config;
    OPENSSL_cleanse(config.password, sizeof(config.password));
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_io_config io_config_get(const ov_interconnect_daemon *self,
                                  const ov_value *input,
                                  const ov_interconnect_config *config) {

    ov_io_config out = ov_io_config_from_value(input);
    out.loop = self->config.loop;

    // the listener of the signaling uses the certificates of the domains
    if (0 == out.domain.path[0])
        memcpy(out.domain.path, config->tls.domains, sizeof(out.domain.path));

    return out;
}

/*----------------------------------------------------------------------------*/

/* Whether an interconnect may be started with it, as far as this is known
 * without the sockets: before the one which runs is stopped for it */
static bool config_usable(const ov_interconnect_daemon *self,
                          const ov_value *input) {

    ov_interconnect_config config = {0};
    if (!config_get(self, input, &config)) return false;

    OPENSSL_cleanse(config.password, sizeof(config.password));

    if (0 != access(config.mixer_process.password, R_OK)) {
        ov_log_error("interconnect daemon: cannot read the password file of "
                     "the mixers %s",
                     ov_string_sanitize(config.mixer_process.password));
        return false;
    }

    const ov_io_config io_config = io_config_get(self, input, &config);

    if (0 != io_config.domain.path[0]) {

        size_t size = 0;
        ov_domain *domains = NULL;
        const bool ok = ov_domain_load(io_config.domain.path, &size, &domains);
        ov_domain_array_free(size, domains);

        if (!ok) {
            ov_log_error("interconnect daemon: cannot load the domains at %s",
                         ov_string_sanitize(io_config.domain.path));
            return false;
        }
    }

    config.dtls.loop = self->config.loop; // as the interconnect does
    ov_dtls *dtls = ov_dtls_create(config.dtls);

    if (!dtls) {
        ov_log_error("interconnect daemon: cannot use the certificate or key "
                     "of the media (dtls)");
        return false;
    }

    ov_dtls_free(dtls);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Start with a configuration of the control. If this fails something may be
 * started, see stop. */
static bool start(ov_interconnect_daemon *self, const ov_value *input) {

    ov_interconnect_config config = {0};
    if (!config_get(self, input, &config)) return false;

    const ov_io_config io_config = io_config_get(self, input, &config);

    self->io = ov_io_create(io_config);

    if (self->io) {

        config.io = self->io;
        memcpy(config.mixer_process.control, self->config.path,
               sizeof(config.mixer_process.control));

        self->interconnect = ov_interconnect_create(config);

    } else {

        ov_log_error("failed to create the io with the domains at %s",
                     io_config.domain.path);
    }

    OPENSSL_cleanse(config.password, sizeof(config.password));

    return self->interconnect &&
           ov_interconnect_load_loops(self->interconnect, input);
}

/*----------------------------------------------------------------------------*/

/* Start, and keep the configuration */
static bool start_with(ov_interconnect_daemon *self, const ov_value *input) {

    return ov_value_copy((void **)&self->configuration, input) &&
           start(self, input);
}

/*----------------------------------------------------------------------------*/

/* The configuration assigned by the control
 * @returns false if the interconnect is not started */
static bool cb_configuration(void *userdata, const ov_value *input) {

    ov_interconnect_daemon *self = ov_interconnect_daemon_cast(userdata);
    if (!self) return false;

    if (!ov_value_is_object(ov_value_object_get(input, OV_KEY_INTERCONNECT))) {
        ov_log_info("no interconnect assigned by the control");
        return NULL != self->interconnect;
    }

    // the same as before: the sessions are kept
    if (self->interconnect && ov_value_equals(input, self->configuration))
        return true;

    ov_value *former = NULL;

    if (self->interconnect) {

        /* A mistake in it ended all sessions of the site until it was
         * corrected */
        if (!config_usable(self, input)) {
            ov_log_error("invalid config of the interconnect assigned by the "
                         "control: the one before is kept");
            return false;
        }

        // for what is known with the sockets only
        if (!ov_value_copy((void **)&former, self->configuration)) {
            ov_log_error("no memory for a copy of the config of the "
                         "interconnect: the one before is kept");
            ov_value_free(former);
            return false;
        }

        ov_log_warning("another config of the interconnect assigned: "
                       "restarted");
    }

    bool result = false;

    // the sockets may be the ones used before
    if (!stop(self)) {
        ov_log_error("failed to stop the interconnect");
        goto done;
    }

    if (start_with(self, input)) {
        ov_log_info("interconnect started");
        result = true;
        goto done;
    }

    ov_log_error("failed to start the interconnect assigned by the control");
    if (!stop(self) || !former) goto done;

    if (start_with(self, former)) {
        ov_log_warning("interconnect started with the config before");
    } else {
        ov_log_error("failed to start the interconnect with the config before");
        stop(self);
    }

done:
    cleanse_configuration_secrets(former);
    ov_value_free(former);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_interconnect_daemon *
ov_interconnect_daemon_create(ov_interconnect_daemon_config config) {

    ov_interconnect_daemon *self = calloc(1, sizeof(ov_interconnect_daemon));
    if (!self) goto error;

    self->magic_bytes = OV_INTERCONNECT_DAEMON_MAGIC_BYTES;

    config.control.loop = config.loop;
    config.control.io = config.io;
    config.control.callback.userdata = self;
    config.control.callback.configuration = cb_configuration;
    snprintf(config.control.type, sizeof(config.control.type), "%s",
             OV_INTERCONNECT_DAEMON_TYPE);

    self->config = config;

    self->control = ov_core_client_create(config.control);
    if (!self->control) goto error;

    return self;
error:
    ov_interconnect_daemon_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_daemon *
ov_interconnect_daemon_free(ov_interconnect_daemon *self) {

    if (!ov_interconnect_daemon_cast(self)) return self;

    // calls back with self: kept as long as it is there
    self->control = ov_core_client_free(self->control);
    if (self->control) return self;

    if (!stop(self)) return self;

    ov_arch_explicit_bzero(&self->config.control, sizeof(self->config.control));
    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_daemon *ov_interconnect_daemon_cast(const void *data) {

    if (!data || (OV_INTERCONNECT_DAEMON_MAGIC_BYTES != ov_magic_u16(data)))
        return NULL;

    return (ov_interconnect_daemon *)data;
}

/*----------------------------------------------------------------------------*/

ov_interconnect_daemon_config
ov_interconnect_daemon_config_from_value(const ov_value *input) {

    const ov_value *config = ov_value_object_get(input, "control");
    if (!config) config = input;

    ov_interconnect_daemon_config out = {
        .control = ov_core_client_config_from_value(config)};

    const char *binary = ov_value_get_string(
        ov_value_pointer_get(config, "/mixer_process/binary"));
    if (binary && (strlen(binary) < sizeof(out.mixer_process.binary))) {
        snprintf(out.mixer_process.binary, sizeof(out.mixer_process.binary),
                 "%s", binary);
    } else if (binary) {
        ov_log_error("interconnect daemon: mixer_process/binary is too long");
    }

    out.plaintext = ov_value_is_true(
        ov_value_pointer_get(config, "/service/plaintext"));

    return out;
}
