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
        @file           ov_ice_proxy_vocs_app.c
        @author         Markus

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_proxy_vocs_app.h"
#include <ov_app/ov_peer_login.h>
#include <ov_base/ov_utils.h>

#include "../include/ov_ice_proxy_vocs.h"
#include "../include/ov_ice_proxy_vocs_app.h"
#include "../include/ov_ice_proxy_vocs_msg.h"

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_string.h>
#include <ov_value/ov_value.h>

#include <unistd.h>

#include <ov_value/ov_value_api.h>
#include <ov_app/ov_app.h>
#include <ov_loop/ov_mc_loop_data.h>
#include <ov_media/ov_media_definitions.h>

/*----------------------------------------------------------------------------*/

#define ov_ice_proxy_vocs_APP_MAGIC_BYTES 0x1ce8

/*----------------------------------------------------------------------------*/

struct ov_ice_proxy_vocs_app {

    uint16_t magic_bytes;
    ov_id uuid;

    ov_ice_proxy_vocs_app_config config;

    ov_ice_proxy_vocs *proxy;

    int socket;
    ov_socket_data local;
    ov_socket_data remote;

    ov_app *app;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENT FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void cb_event_ice_session_create(void *userdata, const char *name, 
                                        int socket,
                                        const ov_value *input) {

    UNUSED(name);

    ov_ice_proxy_vocs_session_data session = {0};

    uint64_t code = OV_ERROR_CODE;
    const char *desc = OV_ERROR_DESC;

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || socket < 0 || !input)
        goto error;

    ov_value *parameter = ov_value_api_get_parameter(input);
    if (!parameter)
        goto error_response;

    if (OV_MEDIA_OFFER !=
        ov_media_type_from_string(ov_value_api_get_type(parameter)))
        goto error_response;

    code = OV_ERROR_CODE_SESSION_CREATE;
    desc = OV_ERROR_DESC_SESSION_CREATE;

    session = ov_ice_proxy_vocs_create_session(self->proxy);
    if (0 == session.uuid[0])
        goto error_response;

    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);
    if (!res)
        goto error_drop;

    val = ov_ice_proxy_vocs_session_data_description_to_value(&session);
    if (!val)
        goto error_drop;

    if (!ov_value_object_set(res, OV_KEY_SDP, val))
        goto error_drop;
    val = NULL;

    if (!ov_value_api_set_type(res, ov_media_type_to_string(OV_MEDIA_OFFER)))
        goto error_drop;

    val = ov_value_string(session.uuid);
    if (!ov_value_object_set(res, OV_KEY_SESSION, val))
        goto error_drop;
    val = NULL;

    val = ov_ice_proxy_vocs_session_data_to_value(&session);
    if (!ov_value_object_set(res, OV_KEY_PROXY, val))
        goto error_drop;
    val = NULL;

    code = OV_ERROR_CODE_COMMS_ERROR;
    desc = OV_ERROR_DESC_COMMS_ERROR;

    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);

    session = ov_ice_proxy_vocs_session_data_clear(&session);
    return;

error_drop:
    if (0 != session.uuid[0])
        ov_ice_proxy_vocs_drop_session(self->proxy, session.uuid);

error_response:

    val = ov_value_free(val);
    out = ov_value_free(out);
    out = ov_value_api_create_error_response(input, code, desc);
    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);

error:
    val = ov_value_free(val);
    out = ov_value_free(out);
    session = ov_ice_proxy_vocs_session_data_clear(&session);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_event_ice_session_drop(void *userdata, const char *name, 
                                         int socket,
                                        const ov_value *input){

    UNUSED(name);

    uint64_t code = OV_ERROR_CODE;
    const char *desc = OV_ERROR_DESC;

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || socket < 0 || !input)
        goto error;

    code = OV_ERROR_CODE_INPUT_ERROR;
    desc = OV_ERROR_DESC_INPUT_ERROR;

    const char *id = ov_value_get_string(
        ov_value_pointer_get(input, "/" OV_KEY_PARAMETER "/" OV_KEY_SESSION));

    // a message without a session aborted with OV_ASSERT(id)
    if (id) {
        code = OV_ERROR_CODE_PROCESSING_ERROR;
        desc = OV_ERROR_DESC_PROCESSING_ERROR;
    }

    if (!id || !ov_ice_proxy_vocs_drop_session(self->proxy, id)) {

        out = ov_value_api_create_error_response(input, code, desc);

    } else {

        /* The session is dropped already: whatever fails from here on,
         * the manager gets an answer - an error response rather than none */
        out = ov_value_api_create_success_response(input);
        res = ov_value_api_get_response(out);
        val = ov_value_string(id);
        if (!ov_value_object_set(res, OV_KEY_SESSION, val)) {
            val = ov_value_free(val);
            out = ov_value_free(out);
            out = ov_value_api_create_error_response(input, code, desc);
        }
        val = NULL;
    }

    ov_app_send(self->app, socket, out);

error:
    ov_value_free(val);
    ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_event_ice_session_update(void *userdata, const char *name, 
                                         int socket,
                                        const ov_value *input) {

    UNUSED(name);

    uint64_t code = OV_ERROR_CODE;
    const char *desc = OV_ERROR_DESC;

    ov_sdp_session *sdp = NULL;

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_media_type type = OV_MEDIA_OFFER;

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || socket < 0 || !input)
        goto error;

    code = OV_ERROR_CODE_INPUT_ERROR;
    desc = OV_ERROR_DESC_INPUT_ERROR;

    ov_value *parameter = ov_value_api_get_parameter(input);
    if (!parameter)
        goto error_response;

    type = ov_media_type_from_string(ov_value_api_get_type(parameter));

    sdp = ov_sdp_session_from_value(parameter);
    if (!sdp)
        goto error_response;

    const char *session_id =
        ov_value_get_string(ov_value_pointer_get(parameter, "/" OV_KEY_SESSION));

    if (!session_id)
        goto error_response;

    code = OV_ERROR_CODE_PROCESSING_ERROR;
    desc = OV_ERROR_DESC_PROCESSING_ERROR;

    bool result = false;

    switch (type) {

    case OV_MEDIA_OFFER:

        code = OV_ERROR_CODE_NOT_IMPLEMENTED;
        desc = OV_ERROR_DESC_NOT_IMPLEMENTED;

        goto error_response;
        break;

    case OV_MEDIA_ANSWER:

        result = ov_ice_proxy_vocs_update_answer(self->proxy, session_id, sdp);

        break;

    default:
        // an unknown type aborted with OV_ASSERT(1 == 0)
        code = OV_ERROR_CODE_INPUT_ERROR;
        desc = OV_ERROR_DESC_INPUT_ERROR;
        goto error_response;
    }

    if (false == result)
        goto error_response;

    /* The answer is used already: whatever fails from here on, the manager
     * gets an answer - an error response rather than none */
    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);

    val = ov_value_string(session_id);
    if (!ov_value_object_set(res, OV_KEY_SESSION, val))
        goto error_response;
    val = NULL;

    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);
    sdp = ov_sdp_session_free(sdp);
    return;

error_response:

    out = ov_value_free(out);
    out = ov_value_api_create_error_response(input, code, desc);
    ov_app_send(self->app, socket, out);

error:
    // the SDP and the response leaked on all errors
    val = ov_value_free(val);
    out = ov_value_free(out);
    sdp = ov_sdp_session_free(sdp);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_event_ice_session_state(void *userdata, const char *name, 
                                        int socket,
                                        const ov_value *input) {

    UNUSED(name);

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || (socket < 0) || !input)
        goto error;

    /* The state of a session is not reported on request: the request is
     * answered as such (it got no response at all) */

    ov_value *out = ov_value_api_create_error_response(
        input, OV_ERROR_CODE_NOT_IMPLEMENTED, OV_ERROR_DESC_NOT_IMPLEMENTED);

    if (!ov_app_send(self->app, socket, out))
        ov_log_error("Failed to answer a session state request");

    out = ov_value_free(out);

error:
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_event_ice_candidate(void *userdata, const char *name, 
                                        int socket,
                                        const ov_value *input) {

    UNUSED(name);

    uint64_t code = OV_ERROR_CODE;
    const char *desc = OV_ERROR_DESC;

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_ice_candidate *candidate = NULL;

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || socket < 0 || !input)
        goto error;

    code = OV_ERROR_CODE_INPUT_ERROR;
    desc = OV_ERROR_DESC_INPUT_ERROR;

    ov_value *parameter = ov_value_api_get_parameter(input);
    if (!parameter)
        goto error_response;

    const char *session_id =
        ov_value_get_string(ov_value_pointer_get(parameter, "/" OV_KEY_SESSION));

    if (!session_id)
        goto error_response;

    ov_ice_candidate_info info = ov_ice_candidate_info_from_value(parameter);

    if (!info.candidate || !info.ufrag)
        goto error_response;

    candidate = ov_ice_candidate_from_value_string(parameter);

    if (!candidate)
        goto error_response;

    // compared with the one of the session, unless the candidate line has it
    if (!ov_ice_candidate_set_ufrag(candidate, info.ufrag))
        goto error_response;

    code = OV_ERROR_CODE_CANDIDATE_PROCESSING;
    desc = OV_ERROR_DESC_CANDIDATE_PROCESSING;

    /* An index which is none of a stream: cut to 32 bit it was the index
     * of another one */

    if (info.SDPMlineIndex > UINT32_MAX)
        goto error_response;

    if (!ov_ice_proxy_vocs_candidate_in(self->proxy, session_id,
                                        (uint32_t)info.SDPMlineIndex,
                                        candidate))
        goto error_response;

    candidate = ov_ice_candidate_free(candidate);

    /* The candidate is used already: whatever fails from here on, the
     * manager gets an answer - an error response rather than none */
    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);
    val = ov_value_string(session_id);
    if (!ov_value_object_set(res, OV_KEY_SESSION, val))
        goto error_response;
    val = NULL;

    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);
    return;

error_response:

    out = ov_value_free(out);
    out = ov_value_api_create_error_response(input, code, desc);
    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);

error:
    candidate = ov_ice_candidate_free(candidate);
    val = ov_value_free(val);
    out = ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_event_ice_end_of_candidates(void *userdata, const char *name, 
                                        int socket,
                                        const ov_value *input) {

    UNUSED(name);

    uint64_t code = OV_ERROR_CODE;
    const char *desc = OV_ERROR_DESC;

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || socket < 0 || !input)
        goto error;

    code = OV_ERROR_CODE_INPUT_ERROR;
    desc = OV_ERROR_DESC_INPUT_ERROR;

    ov_value *parameter = ov_value_api_get_parameter(input);
    if (!parameter)
        goto error_response;

    const char *session_id =
        ov_value_get_string(ov_value_pointer_get(parameter, "/" OV_KEY_SESSION));

    if (!session_id)
        goto error_response;

    code = OV_ERROR_CODE_CANDIDATE_PROCESSING;
    desc = OV_ERROR_DESC_CANDIDATE_PROCESSING;

    if (!ov_ice_proxy_vocs_end_of_candidates_in(self->proxy, session_id, 0))
        goto error_response;

    /* The end is noted already: whatever fails from here on, the manager
     * gets an answer - an error response rather than none */
    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);
    val = ov_value_string(session_id);
    if (!ov_value_object_set(res, OV_KEY_SESSION, val))
        goto error_response;
    val = NULL;

    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);
    return;

error_response:

    out = ov_value_free(out);
    out = ov_value_api_create_error_response(input, code, desc);
    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);

error:
    val = ov_value_free(val);
    out = ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_event_talk(void *userdata, const char *name, 
                                        int socket,
                                        const ov_value *input) {

    UNUSED(name);

    uint64_t code = OV_ERROR_CODE;
    const char *desc = OV_ERROR_DESC;

    bool on = false;

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *res = NULL;

    ov_ice_proxy_vocs_app *self = ov_ice_proxy_vocs_app_cast(userdata);
    if (!self || socket < 0 || !input)
        goto error;

    code = OV_ERROR_CODE_INPUT_ERROR;
    desc = OV_ERROR_DESC_INPUT_ERROR;

    ov_value *parameter = ov_value_api_get_parameter(input);
    if (!parameter)
        goto error_response;

    const char *session_id =
        ov_value_get_string(ov_value_pointer_get(parameter, "/" OV_KEY_SESSION));

    ov_mc_loop_data data =
        ov_mc_loop_data_from_value(ov_value_pointer_get(parameter, "/" OV_KEY_LOOP));

    if (ov_value_is_true(ov_value_pointer_get(parameter, "/" OV_KEY_ON))) {
        on = true;
    } else {
        on = false;
    }

    if (!session_id || (0 == data.name[0]) ||
        (on && ((0 == data.socket.host[0]) || (0 == data.socket.port))))
        goto error_response;

    code = OV_ERROR_CODE_PROCESSING_ERROR;
    desc = OV_ERROR_DESC_PROCESSING_ERROR;

    if (!ov_ice_proxy_vocs_talk(self->proxy, session_id, on, data))
        goto error_response;

    /* The talk state is changed already: whatever fails from here on, the
     * manager gets an answer - an error response rather than none */
    out = ov_value_api_create_success_response(input);
    res = ov_value_api_get_response(out);
    val = ov_value_string(session_id);
    if (!ov_value_object_set(res, OV_KEY_SESSION, val))
        goto error_response;
    val = NULL;
    if (on) {
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }
    if (!ov_value_object_set(res, OV_KEY_ON, val))
        goto error_response;
    val = NULL;
    /* Talk off needs the name of the loop only: without its socket there
     * is no JSON of the loop data, and no response was sent at all. */
    val = ov_mc_loop_data_to_value(data);
    if (!val) {
        val = ov_value_object();
        ov_value *loop_name = ov_value_string(data.name);
        if (!ov_value_object_set(val, OV_KEY_NAME, loop_name)) {
            loop_name = ov_value_free(loop_name);
            goto error_response;
        }
    }
    if (!ov_value_object_set(res, OV_KEY_LOOP, val))
        goto error_response;
    val = NULL;

    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);
    return;

error_response:

    out = ov_value_free(out);
    out = ov_value_api_create_error_response(input, code, desc);
    ov_app_send(self->app, socket, out);
    out = ov_value_free(out);

error:
    val = ov_value_free(val);
    out = ov_value_free(out);
    return;
}

/*----------------------------------------------------------------------------*/

/* The answer of the manager to our register */
static void cb_event_register(void *userdata, const char *name, int socket,
                              const ov_value *input) {

    UNUSED(name);

    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_cast(userdata);
    if (!app || !input)
        return;

    if (!ov_value_api_get_response(input) && !ov_value_api_get_error(input)) {
        ov_log_error("register request of %i ignored - we are no manager",
                     socket);
        return;
    }

    uint64_t code = ov_value_api_get_error_code(input);

    if ((0 != code) || ov_value_api_get_error(input)) {

        ov_log_error("manager at %i refused to register us: %" PRIu64 " %s",
                     socket, code,
                     ov_string_sanitize(ov_value_api_get_error_desc(input)));
        // e.g. a wrong password: the connection is opened again later
        ov_app_close(app->app, socket);

    } else {

        ov_log_info("registered at the manager at %i", socket);
    }
}

/*----------------------------------------------------------------------------*/

static bool register_event_callbacks(ov_ice_proxy_vocs_app *app) {

    OV_ASSERT(app);
    if (!app)
        goto error;

    if (!ov_app_register(app->app, OV_KEY_ICE_SESSION_CREATE, app,
                                  cb_event_ice_session_create))
        goto error;

    if (!ov_app_register(app->app, OV_KEY_ICE_SESSION_DROP, app,
                                  cb_event_ice_session_drop))
        goto error;

    if (!ov_app_register(app->app, OV_KEY_ICE_SESSION_UPDATE, app,
                                  cb_event_ice_session_update))
        goto error;

    if (!ov_app_register(app->app, OV_KEY_ICE_SESSION_STATE, app,
                                  cb_event_ice_session_state))
        goto error;

    if (!ov_app_register(app->app, OV_ICE_STRING_CANDIDATE, app,
                                  cb_event_ice_candidate))
        goto error;

    if (!ov_app_register(app->app, OV_ICE_STRING_END_OF_CANDIDATES,
                                  app, cb_event_ice_end_of_candidates))
        goto error;

    if (!ov_app_register(app->app, OV_KEY_TALK, app, cb_event_talk))
        goto error;

    if (!ov_app_register(app->app, OV_KEY_REGISTER, app,
                               cb_event_register))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static void cb_close(void *userdata, int socket) {

    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_cast(userdata);
    if (!app)
        goto error;

    ov_log_error("proxy socket closed %i", socket);

    if (socket != app->socket)
        goto error;

    app->socket = -1;

    /* The sessions were created by the manager, which is gone: once
     * reconnected it does not know them, they would forward on to the
     * loops unchecked. */

    size_t sessions = ov_ice_proxy_vocs_count_sessions(app->proxy);

    if (sessions > 0) {
        ov_log_info("connection to the manager lost - dropping %zu sessions",
                    sessions);
        ov_ice_proxy_vocs_drop_sessions(app->proxy);
    }

error:
    return;
}

/*----------------------------------------------------------------------------*/

static void cb_connected(void *userdata, int socket) {

    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_cast(userdata);
    if (!app)
        return;

    app->socket = socket;
    ov_socket_get_data(socket, &app->local, &app->remote);
    ov_log_info("Proxy %s connected at %i from %s:%i to %s:%i", app->uuid,
                socket, app->local.host, app->local.port, app->remote.host,
                app->remote.port);
    ov_value *out = ov_ice_proxy_vocs_msg_register(app->uuid);
    ov_app_send(app->app, socket, out);
    out = ov_value_free(out);

    return;
}

/*----------------------------------------------------------------------------*/

static bool send_candidate(void *userdata, ov_value *out) {

    bool sent = false;

    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_cast(userdata);
    if (!app || !out)
        goto error;

    // no connection to the manager (lost): nothing is sent, reported
    if (app->socket < 0)
        goto error;

    sent = ov_app_send(app->app, app->socket, out);

error:
    ov_value_free(out);
    return sent;
}

/*----------------------------------------------------------------------------*/

static bool send_end_of_candidates(void *userdata, const char *session_id) {

    ov_value *out = NULL;

    bool sent = false;

    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_cast(userdata);
    if (!app || !session_id)
        goto error;

    // no connection to the manager (lost): nothing is sent, reported
    if (app->socket < 0)
        goto error;

    out = ov_ice_proxy_vocs_msg_end_of_candidates(session_id);
    sent = ov_app_send(app->app, app->socket, out);

error:
    ov_value_free(out);
    return sent;
}

/*----------------------------------------------------------------------------*/

static bool session_completed(void *userdata, const char *uuid,
                              ov_ice_state state) {

    ov_value *out = NULL;

    ov_ice_proxy_vocs_app *app = ov_ice_proxy_vocs_app_cast(userdata);
    if (!app || !uuid)
        goto error;

    ov_id uuid_copy = {0};
    strncpy(uuid_copy, uuid, sizeof(uuid_copy) - 1);

    ov_log_debug("ICE Session %s %s", uuid_copy,
                 ov_ice_state_to_string(state));

    switch (state) {
    case OV_ICE_COMPLETED:
        break;
    default:
        ov_ice_proxy_vocs_drop_session(app->proxy, uuid_copy);
    }

    out = ov_ice_proxy_vocs_msg_session_completed(uuid_copy, state);
    if (!ov_app_send(app->app, app->socket, out))
        ov_log_error("Failed to forward session state");
    out = ov_value_free(out);

    return true;

error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_ice_proxy_vocs_app *
ov_ice_proxy_vocs_app_create(ov_ice_proxy_vocs_app_config config) {

    ov_ice_proxy_vocs_app *app = NULL;

    if (!config.loop)
        goto error;

    if (!config.io)
        goto error;

    /* Without a manager nobody would ever use us */
    if ((0 == config.manager.host[0]) && (0 == config.cc.socket.host[0])) {
        ov_log_error("ICE proxy app: no manager configured");
        goto error;
    }

    if ((0 != config.manager.host[0]) &&
        !ov_peer_login_socket_allowed(&config.manager, config.plaintext,
                                      "ICE proxy manager"))
        goto error;

    if ((0 != config.cc.socket.host[0]) &&
        !ov_peer_login_socket_allowed(&config.cc.socket, config.plaintext,
                                      "ICE proxy cc socket"))
        goto error;

    // the manager accepts a proxy which logged in only
    if (0 == config.login.path[0]) {
        ov_log_error("ICE proxy app: config without password of the manager "
                     "(login/path)");
        goto error;
    }

    if (0 != access(config.login.path, R_OK)) {
        ov_log_error("ICE proxy app: cannot read the password of the manager %s",
                     ov_string_sanitize(config.login.path));
        goto error;
    }

    config.proxy.loop = config.loop;

    app = calloc(1, sizeof(ov_ice_proxy_vocs_app));
    if (!app)
        goto error;

    app->magic_bytes = ov_ice_proxy_vocs_APP_MAGIC_BYTES;
    ov_id_fill_with_uuid(app->uuid);

    config.proxy.callback.userdata = app;
    config.proxy.callback.send_candidate = send_candidate;
    config.proxy.callback.send_end_of_candidates = send_end_of_candidates;
    config.proxy.callback.session_completed = session_completed;

    /* Without the proxy we would register as one at the manager, and
     * fail each session it gives us */
    app->proxy = ov_ice_proxy_vocs_create(config.proxy);
    if (!app->proxy) {
        ov_log_error("ICE proxy app: cannot create the ICE proxy");
        goto error;
    }

    ov_app_config app_config = (ov_app_config){
        .loop = config.loop,
        .io = config.io,
        .events_in_loop = true,
        .callbacks.userdata = app,
        .callbacks.close = cb_close,
        .callbacks.connected = cb_connected
    };

    snprintf(app_config.peer.login_path, sizeof(app_config.peer.login_path),
             "%s", config.login.path);
    snprintf(app_config.name, sizeof(app_config.name), "%s", "ICE PROXY");

    app->app = ov_app_create(app_config);
    if (!app->app) goto error;

    ov_io_socket_config socket_config = (ov_io_socket_config){
        .auto_reconnect = true,
        .socket = config.manager
    };

    app->socket = ov_app_open_connection(app->app, socket_config);

    if (!register_event_callbacks(app))
        goto error;

    ov_app_connect_cc(app->app, config.cc);

    return app;
error:
    ov_ice_proxy_vocs_app_free(app);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_app *ov_ice_proxy_vocs_app_free(ov_ice_proxy_vocs_app *self) {

    if (!ov_ice_proxy_vocs_app_cast(self))
        goto error;

    self->proxy = ov_ice_proxy_vocs_free(self->proxy);

    self->app = ov_app_free(self->app);

    self->magic_bytes = 0;
    self = ov_data_pointer_free(self);

error:
    return self;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_app *ov_ice_proxy_vocs_app_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != ov_ice_proxy_vocs_APP_MAGIC_BYTES)
        return NULL;

    return (ov_ice_proxy_vocs_app *)data;
}

/*----------------------------------------------------------------------------*/

ov_ice_proxy_vocs_app_config
ov_ice_proxy_vocs_app_config_from_value(const ov_value *v) {

    ov_ice_proxy_vocs_app_config config = {0};

    if (!ov_ptr_valid(v, "No configuration given"))
        goto error;

    const ov_value *conf = ov_value_object_get(v, OV_KEY_PROXY);
    if (!conf)
        conf = v;

    config.proxy = ov_ice_proxy_vocs_config_from_value(v);

    /* "cc" is the config of config.cc below, it replaced the manager,
     * with nothing if not set */

    config.manager = ov_socket_configuration_from_value(
        ov_value_pointer_get(conf, "/" OV_KEY_MANAGER), (ov_socket_configuration){0});
    config.plaintext = ov_value_is_true(ov_value_object_get(conf, "plaintext"));

    const char *login_path =
        ov_value_get_string(ov_value_pointer_get(conf, "/login/path"));

    // a path cut would be another file
    if (login_path && (strlen(login_path) < sizeof(config.login.path)))
        snprintf(config.login.path, sizeof(config.login.path), "%s",
                 login_path);
    else if (login_path)
        ov_log_error("ICE proxy: path of the password is too long");

    const ov_value *cc = ov_value_object_get(conf, "cc");
    if (cc)
        config.cc = ov_io_socket_config_from_value(cc);

    return config;
error:
    return (ov_ice_proxy_vocs_app_config){0};
}
