/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ice_proxy_generic.c
        @author         Markus

        @date           2024-07-26


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_proxy_generic.h"
#include <ov_base/ov_utils.h>
#include <math.h>

ov_ice_proxy_generic *ov_ice_proxy_generic_free(ov_ice_proxy_generic *self) {

    if (!ov_ice_proxy_generic_cast(self))
        return self;

    return self->free(self);
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_generic *ov_ice_proxy_generic_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_ICE_PROXY_GENERIC_MAGIC_BYTES)
        return NULL;

    return (ov_ice_proxy_generic *)data;
}

/*----------------------------------------------------------------------------*/

const char *ov_ice_proxy_generic_create_session(ov_ice_proxy_generic *self,
                                                ov_sdp_session *sdp) {

    if (!self || !sdp)
        return NULL;
    return self->session.create(self, sdp);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_drop_session(ov_ice_proxy_generic *self,
                                       const char *session_id) {

    if (!self || !session_id)
        return false;
    return self->session.drop(self, session_id);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_update_session(ov_ice_proxy_generic *self,
                                         const char *session_id,
                                         const ov_sdp_session *sdp) {

    if (!self || !sdp || !session_id)
        return false;
    return self->session.update(self, session_id, sdp);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_stream_candidate_in(
    ov_ice_proxy_generic *self, const char *session_id, uint32_t stream_id,
    const ov_ice_candidate *candidate) {

    if (!self || !candidate || !session_id)
        return false;
    return self->stream.candidate_in(self, session_id, stream_id, candidate);
}

/*----------------------------------------------------------------------------*/

bool ov_ice_proxy_generic_stream_end_of_candidates_in(
    ov_ice_proxy_generic *self, const char *session_id, uint32_t stream_id) {

    if (!self || !session_id)
        return false;
    return self->stream.end_of_candidates_in(self, session_id, stream_id);
}

/*----------------------------------------------------------------------------*/

uint32_t ov_ice_proxy_generic_stream_get_ssrc(ov_ice_proxy_generic *self,
                                              const char *session_id,
                                              uint32_t stream_id) {

    if (!self || !session_id)
        return 0;
    return self->stream.get_ssrc(self, session_id, stream_id);
}

/*----------------------------------------------------------------------------*/

ssize_t ov_ice_proxy_generic_stream_send(ov_ice_proxy_generic *self,
                                         const char *session_id,
                                         uint32_t stream_id, uint8_t *buffer,
                                         size_t size) {

    if (!self || !session_id || !buffer || !size)
        return 0;
    return self->stream.send(self, session_id, stream_id, buffer, size);
}

/*----------------------------------------------------------------------------*/

static uint64_t json_number_to_uint(const ov_value *val, uint64_t max) {

    uint64_t out = 0;
    if (ov_value_get_uint64(val, max, &out))
        return out;

    if (val && !ov_value_is_null(val))
        ov_log_warning("ICE proxy config: a limit is no valid number - the "
                       "default is used");
    return 0;
}

/*----------------------------------------------------------------------------*/

/* STUN and TURN are asked by UDP only: with another type there were no
 * candidates of the server, and nothing told why */
static ov_socket_configuration ice_server(const ov_value *value,
                                          const char *name) {

    ov_socket_configuration out =
        ov_socket_configuration_from_value(value, (ov_socket_configuration){0});

    if ((0 != out.host[0]) && (UDP != out.type)) {
        ov_log_warning("ICE proxy config: the %s server %s is used with UDP, "
                       "whatever its type is",
                       name, out.host);
        out.type = UDP;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_generic_config
ov_ice_proxy_generic_config_from_value(const ov_value *input) {

    ov_ice_proxy_generic_config out = {0};

    const ov_value *config = ov_value_object_get(input, OV_KEY_PROXY);
    if (!config)
        config = input;

    out.external = ov_socket_configuration_from_value(
        ov_value_pointer_get(config, "/" OV_KEY_EXTERNAL), (ov_socket_configuration){0});

    out.dynamic.stun.server = ice_server(
        ov_value_pointer_get(config, "/" OV_KEY_DYNAMIC "/" OV_KEY_STUN
                                     "/" OV_KEY_SERVER),
        "STUN");

    out.dynamic.turn.server = ice_server(
        ov_value_pointer_get(config, "/" OV_KEY_DYNAMIC "/" OV_KEY_TURN
                                     "/" OV_KEY_SERVER),
        "TURN");

    const char *turn_user = ov_value_get_string(ov_value_pointer_get(
        config, "/" OV_KEY_DYNAMIC "/" OV_KEY_TURN "/" OV_KEY_USER));

    const char *turn_pass = ov_value_get_string(ov_value_pointer_get(
        config, "/" OV_KEY_DYNAMIC "/" OV_KEY_TURN "/" OV_KEY_PASS));

    /* strncpy with the size of the buffers: credentials of the maximum
     * length were not terminated. Longer ones are not cut, but refused. */

    if (turn_user) {

        if (strlen(turn_user) < OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX) {
            snprintf(out.dynamic.turn.username,
                     sizeof(out.dynamic.turn.username), "%s", turn_user);
        } else {
            ov_log_error("TURN user longer than %i bytes - ignored",
                         OV_ICE_PROXY_GENERIC_TURN_USERNAME_MAX - 1);
        }
    }

    if (turn_pass) {

        if (strlen(turn_pass) < OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX) {
            snprintf(out.dynamic.turn.password,
                     sizeof(out.dynamic.turn.password), "%s", turn_pass);
        } else {
            ov_log_error("TURN password longer than %i bytes - ignored",
                         OV_ICE_PROXY_GENERIC_TURN_PASSWORD_MAX - 1);
        }
    }

    out.dynamic.ports.min = (uint32_t)json_number_to_uint(
        ov_value_pointer_get(config, "/" OV_KEY_DYNAMIC "/" OV_KEY_PORT "/" OV_KEY_MIN),
        UINT16_MAX);
    out.dynamic.ports.max = (uint32_t)json_number_to_uint(
        ov_value_pointer_get(config, "/" OV_KEY_DYNAMIC "/" OV_KEY_PORT "/" OV_KEY_MAX),
        UINT16_MAX);

    out.config.dtls = ov_ice_proxy_generic_dtls_config_from_value(config);

    out.config.limits.transaction_lifetime_usecs = json_number_to_uint(
        ov_value_pointer_get(config, "/" OV_KEY_LIMITS "/" OV_KEY_TRANSACTION_LIFETIME),
        UINT64_MAX);

    out.config.limits.deny_private_candidates = ov_value_is_true(
        ov_value_pointer_get(config, "/" OV_KEY_LIMITS "/" OV_ICE_KEY_DENY_PRIVATE_CANDIDATES));

    out.config.limits.allow_plain_stun = ov_value_is_true(
        ov_value_pointer_get(config, "/" OV_KEY_LIMITS "/" OV_ICE_KEY_ALLOW_PLAIN_STUN));

    out.config.timeouts.stun.connectivity_pace_usecs = json_number_to_uint(
        ov_value_pointer_get(config, "/" OV_KEY_TIMEOUTS "/" OV_KEY_CONNECTIVITY_PACE),
        UINT64_MAX);

    out.config.timeouts.stun.keepalive_usecs = json_number_to_uint(
        ov_value_pointer_get(config, "/" OV_KEY_TIMEOUTS "/" OV_KEY_KEEPALIVE_PACE),
        UINT64_MAX);

    out.config.timeouts.stun.session_timeout_usecs = json_number_to_uint(
        ov_value_pointer_get(config, "/" OV_KEY_TIMEOUTS "/" OV_KEY_SESSION),
        UINT64_MAX);

    return out;
}