/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_cc.c
        @author         Töpfer, Markus

        @date           2026-08-24


        ------------------------------------------------------------------------
*/
#include "../include/ov_event_cc.h"
#include "../include/ov_app_protocol.h"
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_utils.h>

#include <ov_value/ov_value_api.h>

#include <ov_value/ov_value_io_json_buffer.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_string.h>

#include <strings.h>

/*----------------------------------------------------------------------------*/

#define OV_EVENT_CC_MAGIC_BYTES 0xccee

/* Most bytes of one JSON value a connection may send: the same limit as a
 * connection of ov_app. Without it the default of the buffer applies, which
 * is 64 MiB for each socket, also before any login. */
#define OV_EVENT_CC_MAX_JSON_BYTES (1024 * 1024)

/*----------------------------------------------------------------------------*/

struct ov_event_cc {

    uint16_t magic_bytes;
    ov_event_cc_config config;

    ov_id id;
    pid_t pid;

    int socket;

    ov_value_io_json_buffer *buffer;

    ov_dict *events;
};

/*----------------------------------------------------------------------------*/

typedef struct Event {

    void (*callback)(ov_event_cc *self, int socket, const ov_value *msg);

} Event;


/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void cb_io_close(void *userdata, int connection){

    ov_event_cc *self = ov_event_cc_cast(userdata);
    if (!self) return;

    ov_log_error("CC connection closed");

    // nothing of the connection is left for the next one at the socket
    ov_value_io_json_buffer_drop(self->buffer, connection);

    if (connection == self->socket)
        self->socket = -1;

    return;
}

/*----------------------------------------------------------------------------*/

static void cb_io_connected(void *userdata, int connection){

    ov_event_cc *self = ov_event_cc_cast(userdata);
    if (!self) return;

    ov_log_error("CC connection opened %i", connection);
    self->socket = connection;

    ov_value *msg = ov_value_api_message_create("register", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(msg);
    if (!par) {
        msg = ov_value_free(msg);
        return;
    }

    ov_value *v_name = ov_value_string(self->config.name);
    ov_value *v_uuid = ov_value_string(self->id);
    ov_value *v_pid = ov_value_number(self->pid);
    if (!v_name || !ov_value_object_set(par, "name", v_name)) {
        ov_value_free(v_name);
        ov_value_free(v_uuid);
        ov_value_free(v_pid);
        msg = ov_value_free(msg);
        return;
    }
    if (!v_uuid || !ov_value_object_set(par, "uuid", v_uuid)) {
        ov_value_free(v_uuid);
        ov_value_free(v_pid);
        msg = ov_value_free(msg);
        return;
    }
    if (!v_pid || !ov_value_object_set(par, "pid", v_pid)) {
        ov_value_free(v_pid);
        msg = ov_value_free(msg);
        return;
    }

    // (an optional one)
    (void)ov_app_protocol_set(par);

    char *str = ov_value_json_encode(msg);

    if (str)
        ov_io_send(self->config.io, self->socket, (ov_memory_pointer){
            .start = (uint8_t*) str,
            .length = strlen(str)
        });

    str = ov_data_pointer_free(str);
    msg = ov_value_free(msg);
    return;
}

/*----------------------------------------------------------------------------*/

static bool cb_io(void *userdata, int connection, const char *domain, 
    const ov_memory_pointer buffer){

    UNUSED(domain);

    ov_event_cc *self = ov_event_cc_cast(userdata);
    if (!self) return false;

    return ov_value_io_json_buffer_push(self->buffer, connection, buffer);
}

/*----------------------------------------------------------------------------*/

static void json_io_success(void *userdata, int socket, ov_value *msg){

    ov_event_cc *self = ov_event_cc_cast(userdata);
    if (!self || !msg) goto error;

    const char *name = ov_value_api_get_event(msg);
    Event *event = ov_dict_get(self->events, name);
    if (!event) goto error;

    event->callback(self, socket, msg);

    ov_value_free(msg);
    return;
error:
    ov_value_free(msg);
    return;
}

/*----------------------------------------------------------------------------*/

static void json_io_failure(void *userdata, int socket){

    ov_event_cc *self = ov_event_cc_cast(userdata);
    if (!self) goto error;

    ov_io_close(self->config.io, socket);
error:
    return;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENT FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static void event_register(
    ov_event_cc *self, int socket, const ov_value *msg){

    if (!self || !msg) goto error;

    char *str = ov_value_json_encode(msg);
    ov_log_info("CC register at %i | %s", socket, str ? str : "(null)");
    str = ov_data_pointer_free(str);

error:
    return;
}


/*----------------------------------------------------------------------------*/

static bool register_event(ov_event_cc *self, const char *name, 
    void (*callback)(ov_event_cc *self, int socket, const ov_value *msg)){

    if (!self || !name || !callback) goto error;

    Event *event = calloc(1, sizeof(Event));
    if (!event) goto error;

    event->callback = callback;

    char *key = ov_string_dup(name);

    if (!ov_dict_set(self->events, key, event, NULL)){
        key = ov_data_pointer_free(key);
        event = ov_data_pointer_free(event);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool register_events(ov_event_cc *self){

    if (!self) goto error;

    if (!register_event(self,
        "register", 
        event_register)) goto error;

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

/* The io of the cc was freed (with the socket of the cc closed) */
static void io_freed(void *userdata){

    ov_event_cc *self = ov_event_cc_cast(userdata);
    if (!self) return;

    self->config.io = NULL;
    self->socket = -1;
}

/*----------------------------------------------------------------------------*/

static bool init_config(ov_event_cc_config *config){

    if (!config || !config->loop || !config->io)
        goto error;

    if (0 == config->name[0])
        strncat(config->name, "APP", OV_HOST_NAME_MAX -1);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_event_cc *ov_event_cc_create(ov_event_cc_config config){

    ov_event_cc *self = NULL;
    if (!init_config(&config)) goto error;

    self = calloc(1, sizeof(ov_event_cc));
    if (!self) goto error;

    self->magic_bytes = OV_EVENT_CC_MAGIC_BYTES;
    self->config = config;

    self->socket = -1;
    ov_id_fill_with_uuid(self->id);
    self->pid = getpid();

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    self->buffer = ov_value_io_json_buffer_create((ov_value_io_json_buffer_config){
        .debug = false,
        .objects_only = false,
        .max_bytes = OV_EVENT_CC_MAX_JSON_BYTES,
        .callback.userdata = self,
        .callback.success = json_io_success,
        .callback.failure = json_io_failure
    });

    if (!self->buffer) goto error;

    self->events = ov_dict_create(d_config);
    if (!self->events) goto error;

    if (!register_events(self)) goto error;

    // cc and io may be freed in any order
    if (!ov_io_register_owner(self->config.io, self, io_freed)) goto error;

    return self;
error:
    ov_event_cc_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_event_cc *ov_event_cc_free(ov_event_cc *self){

    if (!ov_event_cc_cast(self)) return self;

    /* The connection is opened with auto reconnect and the cc as userdata.
     * A plain close of the socket queued the reconnect again (as did some
     * connection never established): the io connected again and called
     * back with the freed cc (heap-use-after-free, seen with
     * AddressSanitizer).
     *
     * ov_io_close_userdata closes the socket and forgets the reconnects.
     * The io is 0 if it was freed before the cc (see io_freed). */

    if (self->config.io)
        ov_io_close_userdata(self->config.io, self);

    self->socket = -1;
    self->buffer= ov_value_io_json_buffer_free(self->buffer);
    self->events = ov_dict_free(self->events);
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_event_cc *ov_event_cc_cast(const void *self){

    if (!self)
        goto error;

    if (ov_magic_u16(self) == OV_EVENT_CC_MAGIC_BYTES)
        return (ov_event_cc *)self;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_event_cc_connect(ov_event_cc *self, ov_io_socket_config socket){

    if (!self) goto error;

    if (!self->config.io) goto error;

    /* Some connection opened before, or still to be opened, is one of
     * auto reconnect: closing the socket left its reconnect, which
     * connected again in addition to the new connection. All of it is
     * dropped, the cc stays owner at the io. */

    if (0 > ov_io_close_userdata(self->config.io, self)) goto error;

    self->socket = -1;

    if (!ov_io_register_owner(self->config.io, self, io_freed)) goto error;

    ov_io_socket_config config = socket;

    config.auto_reconnect = true;
    config.callbacks.userdata = self;
    config.callbacks.connected = cb_io_connected;
    config.callbacks.io = cb_io;
    config.callbacks.close = cb_io_close;

    ov_io_open_connection(self->config.io, config);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

#define IMPL_REDACT_MAX_DEPTH 32

static bool redact_value(ov_value *value, size_t depth);

/*----------------------------------------------------------------------------*/

struct container_redact {

    size_t depth;
    ov_value *secrets; // keys to be redacted, as they are written
    bool ok;
};

/*----------------------------------------------------------------------------*/

static bool redact_object_item(const char *key, ov_value *val, void *data){

    if (!key) return true;

    struct container_redact *c = (struct container_redact*) data;

    if ((0 == strcasecmp(key, OV_EVENT_CC_KEY_PASSWORD)) ||
        (0 == strcasecmp(key, "current_password")) ||
        (0 == strcasecmp(key, "new_password")) ||
        (0 == strcasecmp(key, "pass")) ||
        (0 == strcasecmp(key, "session")) ||
        (0 == strcasecmp(key, "secret")) ||
        (0 == strcasecmp(key, "token")) ||
        (0 == strcasecmp(key, "credential")) ||
        (0 == strcasecmp(key, "authorization")) ||
        (0 == strcasecmp(key, "cookie")) ||
        (0 == strcasecmp(key, "totp")) ||
        (0 == strcasecmp(key, "otp")) ||
        (0 == strcasecmp(key, "api_key")) ||
        (0 == strcasecmp(key, "private_key")) ||
        (0 == strcasecmp(key, "ice-pwd")) ||
        (0 == strcasecmp(key, "ice_pwd")) ||
        (0 == strcasecmp(key, "challenge")) ||
        (0 == strcasecmp(key, "signature"))){

        // replaced once the loop is done

        const char *str = ov_value_get_string(val);

        if (!str || (0 != strcmp(str, OV_EVENT_CC_REDACTED))){

            if (!c->secrets) c->secrets = ov_value_array();

            ov_value *name = ov_value_string(key);

            if (!ov_value_array_push(c->secrets, name)){
                name = ov_value_free(name);
                c->ok = false;
                return false;
            }
        }

        return true;
    }

    if (!redact_value(val, c->depth + 1)) c->ok = false;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool redact_array_item(size_t index, ov_value *item, void *data){

    UNUSED(index);
    struct container_redact *c = (struct container_redact*) data;

    if (!redact_value(item, c->depth + 1)) c->ok = false;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Sensitive SDP tokens redacted in place: ICE password ("ice-pwd:...") and
 * RFC 4568 SDES-SRTP keying material ("inline:...", case-insensitive). */
static void redact_sdp_token(char *str, size_t len, const char *token,
                             size_t token_len, const char *delims) {

    if (!str || (len < token_len) || (0 == token_len)) return;

    for (size_t i = 0; i + token_len <= len; ) {
        bool match = true;
        for (size_t j = 0; j < token_len; j++) {
            unsigned char a = (unsigned char)str[i + j];
            unsigned char b = (unsigned char)token[j];
            if ((a >= 'A') && (a <= 'Z')) a = (unsigned char)(a + ('a' - 'A'));
            if ((b >= 'A') && (b <= 'Z')) b = (unsigned char)(b + ('a' - 'A'));
            if (a != b) {
                match = false;
                break;
            }
        }
        if (!match) {
            i++;
            continue;
        }
        i += token_len;
        while ((i < len) && str[i] && !strchr(delims, str[i])) {
            str[i] = '*';
            i++;
        }
    }
}

static void redact_sdp(const ov_value *value){

    static const char ice_key[] = "ice-pwd:";
    static const char sdes_key[] = "inline:";

    char *str = (char *)ov_value_get_string(value);
    if (!str) return;

    size_t len = ov_value_get_string_len(value);
    if (0 == len) return;

    redact_sdp_token(str, len, ice_key, sizeof(ice_key) - 1, " \r\n");
    redact_sdp_token(str, len, sdes_key, sizeof(sdes_key) - 1, "|; \r\n");
}

static void cleanse_value_strings(ov_value *value, size_t depth);

static bool cleanse_obj_cb(const char *key, ov_value *val, void *data) {

    UNUSED(key);
    size_t *depth = data;
    cleanse_value_strings(val, *depth + 1);
    return true;
}

static bool cleanse_arr_cb(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    size_t *depth = data;
    cleanse_value_strings(val, *depth + 1);
    return true;
}

static void cleanse_value_strings(ov_value *value, size_t depth) {

    if (!value || (depth > OV_VALUE_MAX_DEPTH_LIMIT)) return;

    const char *s = ov_value_get_string(value);
    if (s) {
        size_t len = ov_value_get_string_len(value);
        if (len > 0) ov_arch_explicit_bzero((void *)s, len);
        return;
    }

    if (ov_value_is_object(value)) {
        ov_value_object_for_each(value, &depth, cleanse_obj_cb);
    } else if (ov_value_is_array(value)) {
        ov_value_array_for_each(value, &depth, cleanse_arr_cb);
    }
}

/*----------------------------------------------------------------------------*/

static bool redact_value(ov_value *value, size_t depth){

    struct container_redact c = (struct container_redact){
        .depth = depth,
        .ok = true
    };

    if (!value) return true;

    if (depth > IMPL_REDACT_MAX_DEPTH) return false;

    if (ov_value_is_object(value)){

        bool ok = ov_value_object_for_each(value, &c, redact_object_item);

        /* All of them at once, "password" and "Password" may be keys of the
         * same object: with a walk for each one, a message of a client with
         * many of them kept the loop for seconds. */

        const size_t secrets = ov_value_array_count(c.secrets);

        for (size_t i = 0; ok && (i < secrets); i++){

            const char *key =
                ov_value_get_string(ov_value_array_get(c.secrets, i));

            ov_value *old_val = ov_value_object_get(value, key);
            if (old_val)
                cleanse_value_strings(old_val, depth + 1);

            ov_value *val = ov_value_string(OV_EVENT_CC_REDACTED);

            if (!ov_value_object_set(value, key, val)){
                val = ov_value_free(val);
                ok = false;
            }
        }

        c.secrets = ov_value_free(c.secrets);
        if (!ok) return false;

    } else if (ov_value_is_array(value)){

        if (!ov_value_array_for_each(value, &c, redact_array_item))
            return false;

    } else {

        redact_sdp(value);
    }

    return c.ok;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_event_cc_redact(const ov_value *msg){

    ov_value *copy = NULL;

    if (!msg) goto error;

    if (!ov_value_copy((void**)&copy, msg)) goto error;

    if (!redact_value(copy, 0)) goto error;

    return copy;
error:
    if (copy)
        cleanse_value_strings(copy, 0);
    ov_value_free(copy);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_event_cc_log(ov_event_cc *self, int socket, const ov_value *msg){

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!self || !msg) goto error;
    if (-1 == self->socket) goto error;
    if (!self->config.io) goto error;

    /* Each message of an app was copied to the cc connection as it is,
     * the logins with the password of the broker or of a user included
     * (as well as the responses, which contain the request). */

    val = ov_event_cc_redact(msg);
    if (!val) goto error;

    out = ov_value_api_message_create("cc_log", NULL, 0);
    ov_value *par = ov_value_api_set_parameter(out);
    if (!par) goto error;

    if (!ov_value_object_set(par, "message", val)) goto error;
    val = NULL;
    {
        ov_value *v = ov_value_string(self->config.name);
        if (!v || !ov_value_object_set(par, "name", v)) {
            ov_value_free(v);
            goto error;
        }
        v = ov_value_string(self->id);
        if (!v || !ov_value_object_set(par, "uuid", v)) {
            ov_value_free(v);
            goto error;
        }
        v = ov_value_number(self->pid);
        if (!v || !ov_value_object_set(par, "pid", v)) {
            ov_value_free(v);
            goto error;
        }
        v = ov_value_number(socket);
        if (!v || !ov_value_object_set(par, "socket", v)) {
            ov_value_free(v);
            goto error;
        }
    }

    char *str = ov_value_json_encode(out);
    if (!str) goto error;

    ov_io_send(self->config.io, self->socket, (ov_memory_pointer){
        .start = (uint8_t*)str,
        .length = strlen(str)
    });
    str = ov_data_pointer_free(str);
    out = ov_value_free(out);
    return true;
error:
    ov_value_free(val);
    ov_value_free(out);
    return false;
}