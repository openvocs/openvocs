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
        @file           ov_ice_candidate.c
        @author         Markus

        @date           2024-09-18


        ------------------------------------------------------------------------
*/
#include "../include/ov_ice_candidate.h"

#define IMPL_DEFAULT_BUFFER_SIZE 512

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_utils.h>

#include <ov_base/ov_constants.h>

#include <ov_base/ov_cache.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_convert.h>
#include <ov_base/ov_string.h>

#include "ov_ice_string.h"

#include <arpa/inet.h>
#include <limits.h>
#include <openssl/crypto.h>
#include <stdarg.h>

/* What a candidate of a peer may carry */
#define IMPL_EXTENSIONS_MAX 32
#define IMPL_STRING_MAX 65536

static bool add_extension(ov_ice_candidate *candidate, const char *key,
                          size_t key_len, const char *val, size_t val_len);

/*----------------------------------------------------------------------------*/

ov_ice_candidate *ov_ice_candidate_create(ov_ice_stream *stream) {

    ov_ice_candidate *c = calloc(1, sizeof(ov_ice_candidate));
    if (!c)
        return NULL;

    c->node.type = OV_ICE_CANDIDATE_MAGIC_BYTES;
    c->stream = stream;

    return c;
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate *ov_ice_candidate_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_ICE_CANDIDATE_MAGIC_BYTES)
        return (ov_ice_candidate *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Frees it without the magic-bytes check, used by create and free (the
 * analyzer cannot follow the magic bytes through ov_magic_u16 and would
 * report the partly created instance as leaked) */
static void *candidate_destroy(ov_ice_candidate *candidate) {

    if (!candidate)
        return NULL;

    /* Transactions which wait for an answer point to the candidate */

    if (candidate->stream && candidate->stream->session) {

        ov_ice_transaction_drop(candidate->stream->session->ice, candidate);

    } else if (candidate->base && candidate->base->stream &&
               candidate->base->stream->session) {

        ov_ice_transaction_drop(candidate->base->stream->session->ice,
                                candidate);
    }

    if (candidate->stream) {

        ov_ice_pair *pair = candidate->stream->pairs;
        ov_ice_pair *drop = NULL;

        while (pair) {

            drop = NULL;

            if (pair->local == candidate)
                drop = pair;

            if (pair->remote == candidate)
                drop = pair;

            pair = ov_node_next(pair);
            drop = ov_ice_pair_free(drop);
        }

        ov_list_remove_if_included(candidate->stream->valid, candidate);
        ov_list_remove_if_included(candidate->stream->trigger, candidate);

        ov_node_remove_if_included(
            (void **)&candidate->stream->candidates.local, candidate);
        ov_node_remove_if_included(
            (void **)&candidate->stream->candidates.remote, candidate);
    }

    candidate->string = ov_data_pointer_free(candidate->string);

    ov_ice_candidate_extension *ext = NULL;

    while (candidate->ext) {

        ext = ov_node_pop((void **)&candidate->ext);
        if (ext) {
            ext->key = ov_buffer_free(ext->key);
            ext->val = ov_buffer_free(ext->val);
            ext = ov_data_pointer_free(ext);
        }
    }

    if (candidate->base) {

        ov_event_loop *loop =
            (candidate->base->stream && candidate->base->stream->session)
                ? ov_ice_get_event_loop(candidate->base->stream->session->ice)
                : NULL;

        if (OV_TIMER_INVALID != candidate->server.timer.keepalive) {

            if (loop)
                ov_event_loop_timer_unset(
                    loop, candidate->server.timer.keepalive, NULL);

            candidate->server.timer.keepalive = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != candidate->gather.timer) {

            if (loop)
                ov_event_loop_timer_unset(loop, candidate->gather.timer, NULL);

            candidate->gather.timer = OV_TIMER_INVALID;
        }

        if (OV_TIMER_INVALID != candidate->turn.timer_refresh) {

            if (loop)
                ov_event_loop_timer_unset(
                    loop, candidate->turn.timer_refresh, NULL);

            candidate->turn.timer_refresh = OV_TIMER_INVALID;
        }

        if (candidate->base->relay == candidate)
            candidate->base->relay = NULL;

        ov_list_remove_if_included(candidate->base->candidates, candidate);
    }

    OPENSSL_cleanse(candidate->turn.key, sizeof(candidate->turn.key));
    ov_arch_explicit_bzero(candidate->server.auth.pass,
                           sizeof(candidate->server.auth.pass));

    candidate->turn.realm = ov_data_pointer_free(candidate->turn.realm);
    candidate->turn.nonce = ov_data_pointer_free(candidate->turn.nonce);

    candidate->node.type = 0;
    candidate = ov_data_pointer_free(candidate);
    return NULL;
}

/*----------------------------------------------------------------------------*/

void *ov_ice_candidate_free(void *self) {

    ov_ice_candidate *candidate = ov_ice_candidate_cast(self);
    if (!candidate)
        return self;

    return candidate_destroy(candidate);
}
/*----------------------------------------------------------------------------*/

ov_ice_candidate *ov_ice_candidate_copy(const ov_ice_candidate *source,
                                        ov_ice_stream *stream) {

    ov_ice_candidate *copy = NULL;

    if (!source)
        goto error;

    copy = ov_ice_candidate_create(stream);
    if (!copy)
        goto error;

    /* What describes the candidate. What the source owns (extensions,
     * string, TURN data) or is part of (lists, base, timers, transaction)
     * stays with the source: the copy outlives it. */

    copy->type = source->type;
    copy->transport = source->transport;
    copy->component_id = source->component_id;
    copy->priority = source->priority;
    copy->priority_prflx = source->priority_prflx;
    copy->port = source->port;
    copy->rport = source->rport;
    copy->gathering = source->gathering;

    memcpy(copy->foundation, source->foundation, sizeof(copy->foundation));
    copy->foundation[sizeof(copy->foundation) - 1] = 0;

    memcpy(copy->addr, source->addr, OV_HOST_NAME_MAX);
    copy->addr[OV_HOST_NAME_MAX - 1] = 0;

    memcpy(copy->raddr, source->raddr, OV_HOST_NAME_MAX);
    copy->raddr[OV_HOST_NAME_MAX - 1] = 0;

    ov_ice_candidate_extension *ext = source->ext;

    while (ext) {

        if (!ext->key || !ext->val || !ext->key->start || !ext->val->start)
            goto error;

        if (!add_extension(copy, (char *)ext->key->start, ext->key->length,
                           (char *)ext->val->start, ext->val->length))
            goto error;

        ext = ov_node_next(ext);
    }

    return copy;
error:
    candidate_destroy(copy);
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_ice_candidate_type_to_string(ov_ice_candidate_type type) {

    switch (type) {

    case OV_ICE_HOST:
        return ICE_STRING_HOST;

    case OV_ICE_SERVER_REFLEXIVE:
        return ICE_STRING_SERVER_REFLEXIVE;

    case OV_ICE_PEER_REFLEXIVE:
        return ICE_STRING_PEER_REFLEXIVE;

    case OV_ICE_RELAYED:
        return ICE_STRING_RELAYED;

    default:
        break;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate_type ov_ice_candidate_type_from_string(const char *string,
                                                        size_t length) {

    /* All of the name: "h" is no host, and neither is the empty string */

    static const struct {
        const char *name;
        ov_ice_candidate_type type;
    } types[] = {{ICE_STRING_HOST, OV_ICE_HOST},
                 {ICE_STRING_PEER_REFLEXIVE, OV_ICE_PEER_REFLEXIVE},
                 {ICE_STRING_SERVER_REFLEXIVE, OV_ICE_SERVER_REFLEXIVE},
                 {ICE_STRING_RELAYED, OV_ICE_RELAYED}};

    if (!string)
        goto error;

    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {

        if ((strlen(types[i].name) == length) &&
            (0 == memcmp(types[i].name, string, length)))
            return types[i].type;
    }

error:
    return OV_ICE_INVALID;
}

/*----------------------------------------------------------------------------*/

static bool append(char **string, size_t *size, size_t *used, const char *fmt,
                   ...) __attribute__((format(printf, 4, 5)));

static bool append(char **string, size_t *size, size_t *used, const char *fmt,
                   ...) {

    /* Write behind what is used, with a buffer which grows as required.
     * What is left of the buffer is what snprintf may use: a string which
     * does not fit is written again, never behind the buffer. */

    for (int attempt = 0; attempt < 2; attempt++) {

        va_list args;
        va_start(args, fmt);
        int len = vsnprintf(*string + *used, *size - *used, fmt, args);
        va_end(args);

        if (len < 0)
            return false;

        if ((size_t)len < *size - *used) {
            *used += (size_t)len;
            return true;
        }

        size_t required = *used + (size_t)len + 1;
        if (required > IMPL_STRING_MAX)
            return false;

        char *ptr = realloc(*string, required);
        if (!ptr)
            return false;

        *string = ptr;
        *size = required;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

char *ov_ice_candidate_to_string(const ov_ice_candidate *candidate) {

    char *string = NULL;

    if (!candidate)
        goto error;

    size_t size = IMPL_DEFAULT_BUFFER_SIZE;
    size_t used = 0;

    const char *type = ov_ice_candidate_type_to_string(candidate->type);
    if (!type)
        goto error;

    const char *transport = "udp";

    switch (candidate->transport) {

    case UDP:
    case DTLS:
        transport = "udp";
        break;

    case TCP:
    case TLS:
        transport = "tcp";
        break;

    default:
        goto error;
    }

    string = calloc(size, sizeof(char));
    if (!string)
        goto error;

    if (!append(&string, &size, &used, "%.32s %i %s %" PRIu32 " %s %i %s %s",
                (const char *)candidate->foundation, candidate->component_id,
                transport, candidate->priority, candidate->addr,
                candidate->port, ICE_STRING_TYPE, type))
        goto error;

    if (0 != candidate->raddr[0]) {

        if (!append(&string, &size, &used, " raddr %s rport %i",
                    candidate->raddr, candidate->rport))
            goto error;
    }

    ov_ice_candidate_extension *ext = candidate->ext;

    while (ext) {

        if (!ext->key || !ext->key->start || !ext->val || !ext->val->start)
            goto error;

        if ((ext->key->length > INT_MAX) || (ext->val->length > INT_MAX))
            goto error;

        if (!append(&string, &size, &used, " %.*s %.*s", (int)ext->key->length,
                    (char *)ext->key->start, (int)ext->val->length,
                    (char *)ext->val->start))
            goto error;

        ext = ov_node_next(ext);
    }

    return string;
error:
    ov_data_pointer_free(string);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool next_token(const char **ptr, const char *end, const char **token,
                       size_t *length) {

    /* The next item up to the next space or the end of the string. Nothing
     * is read behind `end`: the string need not be terminated. */

    if (*ptr >= end)
        return false;

    const char *space = memchr(*ptr, ' ', (size_t)(end - *ptr));

    *token = *ptr;

    if (space) {

        *length = (size_t)(space - *ptr);
        *ptr = space + 1;

        // a space is followed by an item
        if (*ptr == end)
            return false;

    } else {

        *length = (size_t)(end - *ptr);
        *ptr = end;
    }

    return (0 != *length);
}

/*----------------------------------------------------------------------------*/

static bool token_is(const char *token, size_t length, const char *expect) {

    return (strlen(expect) == length) && (0 == memcmp(token, expect, length));
}

/*----------------------------------------------------------------------------*/

static bool parse_number(const char *token, size_t length, uint64_t max,
                         uint64_t *out) {

    /* Digits only, and within the range of the field the number is for */

    if ((0 == length) || (length > 10))
        return false;

    uint64_t number = 0;

    for (size_t i = 0; i < length; i++) {

        if ((token[i] < '0') || (token[i] > '9'))
            return false;

        number = number * 10 + (uint64_t)(token[i] - '0');
    }

    if (number > max)
        return false;

    *out = number;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool add_extension(ov_ice_candidate *candidate, const char *key,
                          size_t key_len, const char *val, size_t val_len) {

    ov_ice_candidate_extension *ext =
        calloc(1, sizeof(ov_ice_candidate_extension));

    if (!ext)
        goto error;

    ext->key = ov_buffer_create(key_len);
    ext->val = ov_buffer_create(val_len);

    if (!ov_buffer_set(ext->key, key, key_len))
        goto error;

    if (!ov_buffer_set(ext->val, val, val_len))
        goto error;

    if (!ov_node_push((void **)&candidate->ext, ext))
        goto error;

    return true;
error:
    if (ext) {
        ext->key = ov_buffer_free(ext->key);
        ext->val = ov_buffer_free(ext->val);
        free(ext);
    }
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_candidate_parse(ov_ice_candidate *candidate, const char *string,
                            size_t length) {

    char transport[16] = {0};

    if (!candidate || !string || length < 1)
        goto error;

    /* No octet of a candidate is 0, CR or LF (byte-string of RFC 4566).
     * With a 0 a candidate is another one as string: cut where it is. */

    for (size_t i = 0; i < length; i++) {

        if ((0 == string[i]) || ('\r' == string[i]) || ('\n' == string[i]))
            goto error;
    }

    const char *ptr = string;
    const char *end = string + length;
    const char *token = NULL;
    size_t len = 0;
    uint64_t number = 0;

    /* foundation */

    if (!next_token(&ptr, end, &token, &len) ||
        !ov_ice_string_is_foundation(token, len))
        goto error;

    memset(candidate->foundation, 0, sizeof(candidate->foundation));
    memcpy(candidate->foundation, token, len);

    /* component id */

    if (!next_token(&ptr, end, &token, &len) ||
        !ov_ice_string_is_component_id(token, len) ||
        !parse_number(token, len, UINT16_MAX, &number))
        goto error;

    candidate->component_id = (uint16_t)number;

    /* transport */

    if (!next_token(&ptr, end, &token, &len) || (len >= sizeof(transport)) ||
        !ov_ice_string_is_transport(token, len) ||
        !ov_ice_string_is_transport_extension(token, len))
        goto error;

    memcpy(transport, token, len);
    candidate->transport = ov_socket_transport_from_string(transport);

    /* priority */

    if (!next_token(&ptr, end, &token, &len) ||
        !ov_ice_string_is_priority(token, len) ||
        !parse_number(token, len, UINT32_MAX, &number))
        goto error;

    candidate->priority = (uint32_t)number;

    /* connection address */

    if (!next_token(&ptr, end, &token, &len) || (len >= OV_HOST_NAME_MAX) ||
        !ov_ice_string_is_connection_address(token, len))
        goto error;

    memset(candidate->addr, 0, OV_HOST_NAME_MAX);
    memcpy(candidate->addr, token, len);

    /* port */

    if (!next_token(&ptr, end, &token, &len) ||
        !ov_ice_string_is_connection_port(token, len) ||
        !parse_number(token, len, UINT16_MAX, &number))
        goto error;

    candidate->port = (uint16_t)number;

    /* typ <type> */

    if (!next_token(&ptr, end, &token, &len) ||
        !token_is(token, len, ICE_STRING_TYPE))
        goto error;

    if (!next_token(&ptr, end, &token, &len))
        goto error;

    candidate->type = ov_ice_candidate_type_from_string(token, len);

    if (OV_ICE_INVALID == candidate->type)
        goto error;

    /* Whatever follows comes in pairs of name and value: raddr and rport
     * first, if they are there, then the extensions. */

    bool first = true;
    size_t extensions = 0;

    while (ptr < end) {

        const char *key = NULL;
        size_t key_len = 0;
        const char *val = NULL;
        size_t val_len = 0;

        if (!next_token(&ptr, end, &key, &key_len))
            goto error;

        // a name without a value
        if (!next_token(&ptr, end, &val, &val_len))
            goto error;

        if (first && token_is(key, key_len, ICE_STRING_RADDR)) {

            first = false;

            if ((val_len >= OV_HOST_NAME_MAX) ||
                !ov_ice_string_is_connection_address(val, val_len))
                goto error;

            memset(candidate->raddr, 0, OV_HOST_NAME_MAX);
            memcpy(candidate->raddr, val, val_len);

            if (!next_token(&ptr, end, &key, &key_len) ||
                !token_is(key, key_len, ICE_STRING_RPORT))
                goto error;

            // rport MAY be 0: "raddr 0.0.0.0 rport 0"
            if (!next_token(&ptr, end, &val, &val_len) ||
                !parse_number(val, val_len, UINT16_MAX, &number))
                goto error;

            candidate->rport = (uint16_t)number;
            continue;
        }

        first = false;

        if (++extensions > IMPL_EXTENSIONS_MAX)
            goto error;

        if (!add_extension(candidate, key, key_len, val, val_len))
            goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate *ov_ice_candidate_from_string(const char *string,
                                               size_t length) {

    ov_ice_candidate *candidate = ov_ice_candidate_create(NULL);
    if (!candidate)
        goto error;

    if (!ov_ice_candidate_parse(candidate, string, length))
        goto error;

    return candidate;
error:
    candidate_destroy(candidate);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate *ov_ice_candidate_from_string_candidate(const char *string,
                                                         size_t length) {

    const char *pre = "candidate:";
    size_t pre_len = strlen(pre);

    if (!string)
        goto error;

    if (length < pre_len + 5)
        goto error;

    if (0 != strncmp(string, pre, pre_len))
        goto error;

    return ov_ice_candidate_from_string(string + pre_len, length - pre_len);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *
create_candidate_extensions(ov_ice_candidate_extension *ext) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    char *key = NULL;
    char *value = NULL;

    if (!ext)
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    while (ext) {

        if (!ext->val || !ext->key || !ext->val->start || !ext->key->start)
            goto error;

        /* The content of the buffers, which is not terminated */

        key = strndup((char *)ext->key->start, ext->key->length);
        value = strndup((char *)ext->val->start, ext->val->length);

        if (!key || !value)
            goto error;

        val = ov_value_string(value);
        if (!ov_value_object_set(out, key, val))
            goto error;

        val = NULL;
        key = ov_data_pointer_free(key);
        value = ov_data_pointer_free(value);

        ext = ov_node_next(ext);
    }

    return out;
error:
    ov_data_pointer_free(key);
    ov_data_pointer_free(value);
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_ice_candidate_to_value(const ov_ice_candidate *candidate) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!candidate)
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    const char *str = ov_ice_candidate_type_to_string(candidate->type);
    if (str) {
        val = ov_value_string(str);
    } else {
        val = ov_value_null();
    }
    if (!ov_value_object_set(out, OV_KEY_TYPE, val))
        goto error;

    str = ov_socket_transport_to_string(candidate->transport);
    if (str) {
        val = ov_value_string(str);
    } else {
        val = ov_value_null();
    }
    if (!ov_value_object_set(out, OV_KEY_TRANSPORT, val))
        goto error;

    if (0 != candidate->foundation[0]) {
        val = ov_value_string((char *)candidate->foundation);
    } else {
        val = ov_value_null();
    }
    if (!ov_value_object_set(out, OV_KEY_FOUNDATION, val))
        goto error;

    val = ov_value_number(candidate->component_id);
    if (!ov_value_object_set(out, OV_KEY_COMPONENT, val))
        goto error;

    val = ov_value_number(candidate->priority);
    if (!ov_value_object_set(out, OV_KEY_PRIORITY, val))
        goto error;

    if (!candidate->addr[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(candidate->addr);
    }
    if (!ov_value_object_set(out, OV_KEY_ADDR, val))
        goto error;

    val = ov_value_number(candidate->port);
    if (!ov_value_object_set(out, OV_KEY_PORT, val))
        goto error;

    if (!candidate->raddr[0]) {
        val = ov_value_null();
    } else {
        val = ov_value_string(candidate->raddr);
    }
    if (!ov_value_object_set(out, OV_KEY_RADDR, val))
        goto error;

    val = ov_value_number(candidate->rport);
    if (!ov_value_object_set(out, OV_KEY_RPORT, val))
        goto error;

    if (!candidate->ext) {
        val = ov_value_null();
    } else {
        val = create_candidate_extensions(candidate->ext);
    }

    if (!ov_value_object_set(out, OV_KEY_EXTENTIONS, val))
        goto error;

    if (0 != candidate->server.socket.host[0]) {

        val = NULL;
        if (!ov_socket_configuration_to_value(candidate->server.socket, &val))
            goto error;

        if (!ov_value_object_set(out, OV_KEY_SERVER, val))
            goto error;
    }

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool json_number_within(const ov_value *value, double max) {

    /* A number outside of the range of the field it is for is no number
     * of a candidate (and to convert it is undefined) */

    if (!ov_value_is_number(value))
        return false;

    double number = ov_value_get_number(value);

    return (number >= 0) && (number <= max);
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate ov_ice_candidate_from_value(const ov_value *candidate) {

    if (!ov_value_is_object(candidate))
        goto error;

    ov_ice_candidate out =
        (ov_ice_candidate){.node.type = OV_ICE_CANDIDATE_MAGIC_BYTES};

    ov_value const *value = NULL;
    const char *string = NULL;

    value = ov_value_pointer_get(candidate, "/" OV_KEY_TYPE);
    if (ov_value_is_string(value)) {

        string = ov_value_get_string(value);
        if (!string)
            goto error;

        out.type = ov_ice_candidate_type_from_string(string, strlen(string));
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_TRANSPORT);
    if (ov_value_is_string(value)) {

        string = ov_value_get_string(value);
        if (!string)
            goto error;

        out.transport = ov_socket_transport_from_string(string);
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_FOUNDATION);
    if (ov_value_is_string(value)) {

        string = ov_value_get_string(value);
        if (!string)
            goto error;
        if (!ov_ice_string_is_foundation(string, strlen(string)))
            goto error;

        memcpy(out.foundation, string, strlen(string));
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_COMPONENT);
    if (value) {
        if (!json_number_within(value, UINT16_MAX))
            goto error;

        out.component_id = (uint16_t)ov_value_get_number(value);
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_PRIORITY);
    if (value) {
        if (!json_number_within(value, UINT32_MAX))
            goto error;

        out.priority = (uint32_t)ov_value_get_number(value);
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_ADDR);
    if (ov_value_is_string(value)) {
        string = ov_value_get_string(value);
        if (!string)
            goto error;
        if (strlen(string) >= OV_HOST_NAME_MAX)
            goto error;

        strncpy(out.addr, string, OV_HOST_NAME_MAX - 1);
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_PORT);
    if (value) {
        if (!json_number_within(value, UINT16_MAX))
            goto error;

        out.port = (uint16_t)ov_value_get_number(value);
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_RADDR);
    if (ov_value_is_string(value)) {
        string = ov_value_get_string(value);
        if (!string)
            goto error;
        if (strlen(string) >= OV_HOST_NAME_MAX)
            goto error;

        strncpy(out.raddr, string, OV_HOST_NAME_MAX - 1);
    }

    value = ov_value_pointer_get(candidate, "/" OV_KEY_RPORT);
    if (value) {
        if (!json_number_within(value, UINT16_MAX))
            goto error;

        out.rport = (uint16_t)ov_value_get_number(value);
    }

    return out;
error:
    return (ov_ice_candidate){};
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate_info
ov_ice_candidate_info_from_value(const ov_value *input) {

    ov_ice_candidate_info info = (ov_ice_candidate_info){0};
    if (!input)
        goto error;

    info.candidate =
        ov_value_get_string(ov_value_object_get(input, OV_KEY_CANDIDATE));

    /* Whole numbers within range only: a negative or a huge number of the
     * peer was converted from double, which is undefined. What is no
     * index stays 0. */

    if (!ov_value_get_uint64(
            ov_value_object_get(input, OV_ICE_STRING_SDP_MLINEINDEX),
            UINT64_MAX, &info.SDPMlineIndex))
        info.SDPMlineIndex = 0;

    if (!ov_value_get_uint64(
            ov_value_object_get(input, OV_ICE_STRING_SDP_MID), UINT64_MAX,
            &info.SDPMid))
        info.SDPMid = 0;

    info.ufrag =
        ov_value_get_string(ov_value_object_get(input, OV_ICE_STRING_UFRAG));

    if (!info.ufrag)
        info.ufrag = ov_value_get_string(ov_value_object_get(input, OV_KEY_USER));

    return info;
error:
    return (ov_ice_candidate_info){0};
}

/*----------------------------------------------------------------------------*/

ov_value *ov_ice_candidate_info_to_value(ov_ice_candidate_info info) {

    ov_value *val = NULL;
    ov_value *out = NULL;

    if (!info.ufrag)
        goto error;

    out = ov_value_object();

    if (info.candidate) {
        val = ov_value_string(info.candidate);
        if (!ov_value_object_set(out, OV_KEY_CANDIDATE, val))
            goto error;
    }

    val = ov_value_string(info.ufrag);
    if (!ov_value_object_set(out, OV_ICE_STRING_UFRAG, val))
        goto error;

    val = ov_value_number((double)info.SDPMlineIndex);
    if (!ov_value_object_set(out, OV_ICE_STRING_SDP_MLINEINDEX, val))
        goto error;

    val = ov_value_number((double)info.SDPMid);
    if (!ov_value_object_set(out, OV_ICE_STRING_SDP_MID, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ice_candidate *
ov_ice_candidate_from_value_string(const ov_value *input) {

    const char *pre = "candidate:";
    size_t pre_len = strlen(pre);

    if (!input)
        goto error;

    const ov_value *in = ov_value_object_get(input, OV_KEY_CANDIDATE);
    if (!in)
        in = input;

    const char *src = ov_value_get_string(in);
    if (!src)
        goto error;

    size_t src_len = strlen(src);

    if (src_len < pre_len + 5)
        goto error;

    if (0 != strncmp(src, pre, pre_len))
        goto error;

    return ov_ice_candidate_from_string(src + pre_len, src_len - pre_len);
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static const ov_ice_candidate_extension *
extension_ufrag(const ov_ice_candidate *candidate) {

    const size_t len = strlen(OV_ICE_STRING_UFRAG);

    for (ov_ice_candidate_extension *ext = candidate->ext; ext;
         ext = ov_node_next(ext)) {

        if (ext->key && ext->key->start && ext->val && ext->val->start &&
            (len == ext->key->length) &&
            (0 == memcmp(ext->key->start, OV_ICE_STRING_UFRAG, len)))
            return ext;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_candidate_set_ufrag(ov_ice_candidate *candidate,
                                const char *ufrag) {

    if (!candidate || !ufrag || (0 == ufrag[0]))
        return false;

    if (extension_ufrag(candidate))
        return true;

    // one token of the candidate line
    for (const char *c = ufrag; 0 != *c; c++) {
        if ((*c <= ' ') || (*c > '~'))
            return false;
    }

    return add_extension(candidate, OV_ICE_STRING_UFRAG,
                         strlen(OV_ICE_STRING_UFRAG), ufrag, strlen(ufrag));
}

/*----------------------------------------------------------------------------*/

bool ov_ice_candidate_is_of_ufrag(const ov_ice_candidate *candidate,
                                  const char *ufrag) {

    if (!candidate)
        return false;

    if (!ufrag || (0 == ufrag[0]))
        return true;

    const ov_ice_candidate_extension *ext = extension_ufrag(candidate);
    if (!ext)
        return true;

    return (strlen(ufrag) == ext->val->length) &&
           (0 == memcmp(ext->val->start, ufrag, ext->val->length));
}

/*----------------------------------------------------------------------------*/

int ov_ice_candidate_address_family(const ov_ice_candidate *candidate) {

    struct in_addr v4 = {0};
    struct in6_addr v6 = {0};

    if (!candidate || (0 == candidate->addr[0]))
        return AF_UNSPEC;

    if (1 == inet_pton(AF_INET, candidate->addr, &v4))
        return AF_INET;

    if (1 == inet_pton(AF_INET6, candidate->addr, &v6))
        return AF_INET6;

    // a name: of no use without resolving it
    return AF_UNSPEC;
}

/*----------------------------------------------------------------------------*/

static uint32_t type_preference(ov_ice_candidate_type type) {

    uint32_t preference = 0;

    // 0 (lowest) - 126 (MAX)

    switch (type) {

    case OV_ICE_HOST:

        preference = 126;
        break;

    case OV_ICE_SERVER_REFLEXIVE:

        preference = 100;
        break;

    case OV_ICE_PEER_REFLEXIVE:

        // MUST be higher than ICE_SERVER_REFLEXIVE
        preference = 110;
        break;

    case OV_ICE_RELAYED:

        preference = 0;
        break;

    default:
        preference = 0;
        break;
    }

    return preference;
}

/*----------------------------------------------------------------------------*/

static uint32_t local_preference(ov_ice_candidate *candidate,
                                 uint32_t interfaces) {

    uint32_t preference = 0;

    OV_ASSERT(candidate);
    OV_ASSERT(candidate->base);
    OV_ASSERT(candidate->base->stream);

    if (!candidate || !candidate->base)
        goto error;

    ov_ice_base *base = candidate->base;
    ov_ice_stream *stream = base->stream;

    // 0 (lowest) - 65535 (MAX)
    if (1 == interfaces)
        return 65535;

    switch (base->local.data.sa.ss_family) {

    case AF_INET:

        preference = 40000;
        break;

    case AF_INET6:

        preference = 50000;
        break;

    default:
        goto error;
    }

    /*
     *      We need to check if type and component id are the same,
     *      to reduce the preference of similar sockets.
     */

    ov_ice_candidate *test = stream->candidates.local;
    uint64_t pos = 0;
    uint64_t slot = 0;
    bool same = false;

    while (test) {

        if (test == candidate)
            slot = pos;

        pos++;

        if ((test != candidate) &&
            (test->base->local.data.sa.ss_family ==
             candidate->base->local.data.sa.ss_family) &&
            (test->type == candidate->type)) {

            same = true;
        }

        test = ov_node_next(test);
    }

    if (same)
        preference = (uint32_t)(preference - slot);

    return preference;
error:
    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_candidate_calculate_priority(ov_ice_candidate *cand,
                                         uint32_t interfaces) {

    OV_ASSERT(cand);
    OV_ASSERT(interfaces > 0);

    if (!cand)
        return false;

    /*
     *      This is an implementation of RFC 8445 5.1.2.1,
     *      using
     *
     *      RFC 8421 Guidelines for Multihomed and IPv4/IPv6 Dual-Stack
     *               Interactive Connectivity Establishment (ICE)
     *
     */

    cand->priority = (1 << 24) * type_preference(cand->type) +
                     (1 << 8) * local_preference(cand, interfaces) +
                     (1) * (256 - cand->component_id);

    // as ov_ice_pair sends it: the same one but for the type
    cand->priority_prflx =
        (1u << 24) * type_preference(OV_ICE_PEER_REFLEXIVE) +
        (cand->priority & 0x00FFFFFF);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_candidate_address_canonical(const char *addr, char *out,
                                        size_t size) {

    if (!addr || !out)
        return false;

    char text[INET6_ADDRSTRLEN] = {0};
    struct in_addr v4 = {0};
    struct in6_addr v6 = {0};

    /* (inet_pton of macOS takes a scope, and puts it into the address) */
    if (!strchr(addr, '%')) {

        if (1 == inet_pton(AF_INET, addr, &v4)) {
            if (inet_ntop(AF_INET, &v4, text, sizeof(text)))
                addr = text;
        } else if (1 == inet_pton(AF_INET6, addr, &v6)) {
            if (inet_ntop(AF_INET6, &v6, text, sizeof(text)))
                addr = text;
        }
    }

    size_t length = strlen(addr);
    if (length >= size)
        return false;

    memmove(out, addr, length + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

/* The IPv4 address at offset of an IPv6 address, xor mask */
static uint32_t embedded_ipv4(const uint8_t *bytes, size_t offset,
                              uint32_t mask) {

    uint32_t ip = ((uint32_t)bytes[offset] << 24) |
                  ((uint32_t)bytes[offset + 1] << 16) |
                  ((uint32_t)bytes[offset + 2] << 8) |
                  ((uint32_t)bytes[offset + 3]);
    return ip ^ mask;
}

/*----------------------------------------------------------------------------*/

static bool ipv4_is_allowed(uint32_t ip, bool deny_private) {

    uint8_t a = (uint8_t)(ip >> 24);
    uint8_t b = (uint8_t)(ip >> 16);
    uint8_t c = (uint8_t)(ip >> 8);

    /* Always reject non-unicast / unroutable targets:
     * 0.0.0.0/8 (this network / unspecified)
     * 224.0.0.0/4 (multicast)
     * 240.0.0.0/4 (reserved + 255.255.255.255 broadcast) */
    if ((0 == a) || (a >= 224))
        return false;

    if (!deny_private)
        return true;

    /* 10.0.0.0/8 (RFC 1918) */
    if (10 == a)
        return false;

    /* 100.64.0.0/10 (RFC 6598 CGNAT / shared address space) */
    if ((100 == a) && ((b & 0xC0) == 64))
        return false;

    /* 127.0.0.0/8 (loopback) */
    if (127 == a)
        return false;

    /* 169.254.0.0/16 (link-local & cloud metadata) */
    if ((169 == a) && (254 == b))
        return false;

    /* 172.16.0.0/12 (RFC 1918) */
    if ((172 == a) && ((b & 0xF0) == 16))
        return false;

    /* 192.0.0.0/24 (IETF protocol assignments) & 192.0.2.0/24 (TEST-NET-1) */
    if ((192 == a) && (0 == b) && ((0 == c) || (2 == c)))
        return false;

    /* 192.168.0.0/16 (RFC 1918) */
    if ((192 == a) && (168 == b))
        return false;

    /* 198.18.0.0/15 (benchmarking) */
    if ((198 == a) && ((b & 0xFE) == 18))
        return false;

    /* 198.51.100.0/24 (TEST-NET-2) */
    if ((198 == a) && (51 == b) && (100 == c))
        return false;

    /* 203.0.113.0/24 (TEST-NET-3) */
    if ((203 == a) && (0 == b) && (113 == c))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_ice_candidate_ip_is_allowed(const char *addr, bool deny_private) {

    if (!addr || (0 == addr[0]))
        return false;

    struct in_addr v4 = {0};
    if (1 == inet_pton(AF_INET, addr, &v4))
        return ipv4_is_allowed(ntohl(v4.s_addr), deny_private);

    struct in6_addr v6 = {0};
    if (1 != inet_pton(AF_INET6, addr, &v6))
        return false;

    /* IPv4-mapped IPv6 (::ffff:0:0/96): apply IPv4 rules to embedded address */
    if (IN6_IS_ADDR_V4MAPPED(&v6)) {
        uint32_t ip = ((uint32_t)v6.s6_addr[12] << 24) |
                      ((uint32_t)v6.s6_addr[13] << 16) |
                      ((uint32_t)v6.s6_addr[14] << 8) |
                      ((uint32_t)v6.s6_addr[15]);
        return ipv4_is_allowed(ip, deny_private);
    }

    /* Always reject unspecified (::) and multicast (ff00::/8) */
    if (IN6_IS_ADDR_UNSPECIFIED(&v6) || IN6_IS_ADDR_MULTICAST(&v6))
        return false;

    if (!deny_private)
        return true;

    /* Loopback (::1) */
    if (IN6_IS_ADDR_LOOPBACK(&v6))
        return false;

    /* Link-local (fe80::/10) and deprecated site-local (fec0::/10) */
    if (IN6_IS_ADDR_LINKLOCAL(&v6) || IN6_IS_ADDR_SITELOCAL(&v6))
        return false;

    /* Unique Local Addresses (fc00::/7) */
    if ((v6.s6_addr[0] & 0xFE) == 0xFC)
        return false;

    /* Documentation prefix (2001:db8::/32) */
    if ((0x20 == v6.s6_addr[0]) && (0x01 == v6.s6_addr[1]) &&
        (0x0D == v6.s6_addr[2]) && (0xB8 == v6.s6_addr[3]))
        return false;

    /* NAT64 well-known prefix (64:ff9b::/96) embedding private/non-unicast IPv4 */
    if ((0x00 == v6.s6_addr[0]) && (0x64 == v6.s6_addr[1]) &&
        (0xFF == v6.s6_addr[2]) && (0x9B == v6.s6_addr[3]) &&
        (0x00 == v6.s6_addr[4]) && (0x00 == v6.s6_addr[5]) &&
        (0x00 == v6.s6_addr[6]) && (0x00 == v6.s6_addr[7]) &&
        (0x00 == v6.s6_addr[8]) && (0x00 == v6.s6_addr[9]) &&
        (0x00 == v6.s6_addr[10]) && (0x00 == v6.s6_addr[11])) {
        uint32_t ip = ((uint32_t)v6.s6_addr[12] << 24) |
                      ((uint32_t)v6.s6_addr[13] << 16) |
                      ((uint32_t)v6.s6_addr[14] << 8) |
                      ((uint32_t)v6.s6_addr[15]);
        return ipv4_is_allowed(ip, true);
    }

    /* Prefixes which carry an IPv4 address a relay or translator of the
     * host may route to: checked as that address */

    // IPv4-compatible (::a.b.c.d, deprecated): the first 96 bits zero
    bool compatible = true;
    for (size_t i = 0; i < 12; i++)
        compatible = compatible && (0 == v6.s6_addr[i]);
    if (compatible)
        return ipv4_is_allowed(embedded_ipv4(v6.s6_addr, 12, 0), true);

    // 6to4 (2002::/16): 2002:AABB:CCDD::/48
    if ((0x20 == v6.s6_addr[0]) && (0x02 == v6.s6_addr[1]))
        return ipv4_is_allowed(embedded_ipv4(v6.s6_addr, 2, 0), true);

    // Teredo (2001:0::/32): the server, and the client (inverted bits)
    if ((0x20 == v6.s6_addr[0]) && (0x01 == v6.s6_addr[1]) &&
        (0x00 == v6.s6_addr[2]) && (0x00 == v6.s6_addr[3]))
        return ipv4_is_allowed(embedded_ipv4(v6.s6_addr, 4, 0), true) &&
               ipv4_is_allowed(embedded_ipv4(v6.s6_addr, 12, 0xFFFFFFFF),
                               true);

    /* NAT64 local-use prefix (64:ff9b:1::/48, RFC 8215): a translator of
     * the site, the place of the IPv4 address depends on its prefix length */
    if ((0x00 == v6.s6_addr[0]) && (0x64 == v6.s6_addr[1]) &&
        (0xFF == v6.s6_addr[2]) && (0x9B == v6.s6_addr[3]) &&
        (0x00 == v6.s6_addr[4]) && (0x01 == v6.s6_addr[5]))
        return false;

    return true;
}
