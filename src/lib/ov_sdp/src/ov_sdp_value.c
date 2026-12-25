/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_sdp_value.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        @brief          SDP conversion to and from ov_value (JSON).

        ------------------------------------------------------------------------
*/
#include "ov_sdp_internal.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      #JSON
 *
 *      ------------------------------------------------------------------------
 */

/*----------------------------------------------------------------------------*/

static ov_value *connection_create(const ov_sdp_connection *connection) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!connection) {
        out = ov_value_null();
        return out;
    }

    out = ov_value_object();

    val = ov_value_string(connection->nettype);
    if (!ov_value_object_set(out, OV_KEY_TYPE, val))
        goto error;

    val = ov_value_string(connection->addrtype);
    if (!ov_value_object_set(out, OV_KEY_ADDRESS_TYPE, val))
        goto error;

    val = ov_value_string(connection->address);
    if (!ov_value_object_set(out, OV_KEY_ADDRESS, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* An unsigned number of 64 bit as value.
 *
 * It was written as double: above 2^53 a double has no odd numbers, so
 * an origin id like 9007199254740993 came back as 9007199254740992 and
 * UINT64_MAX not at all. Up to INT64_MAX the number is an exact integer
 * value now, above it (no integer value holds it, and JSON reads such a
 * number as double) a string of its digits. json_unsigned reads both. */
static ov_value *unsigned_create(uint64_t number) {

    if (number <= (uint64_t)INT64_MAX)
        return ov_value_int((int64_t)number);

    char digits[32] = {0};
    int len = snprintf(digits, sizeof(digits), "%" PRIu64, number);

    if ((len < 1) || ((size_t)len >= sizeof(digits)))
        return NULL;

    return ov_value_string(digits);
}

/*----------------------------------------------------------------------------*/

static ov_value *origin_create(const ov_sdp_session *session) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!session)
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    val = ov_value_string(session->origin.name);
    if (!ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;

    val = unsigned_create(session->origin.id);
    if (!ov_value_object_set(out, OV_KEY_ID, val))
        goto error;

    val = unsigned_create(session->origin.version);
    if (!ov_value_object_set(out, OV_KEY_VERSION, val))
        goto error;

    val = connection_create(&session->origin.connection);
    if (!ov_value_object_set(out, OV_KEY_CONNECTION, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *time_create(ov_sdp_time *node) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *obj = NULL;

    ov_value *repeat = NULL;
    ov_value *zone = NULL;

    out = ov_value_array();
    if (!out)
        goto error;

    ov_sdp_list *list = NULL;

    while (node) {

        repeat = NULL;
        zone = NULL;

        obj = ov_value_object();
        if (!obj || !ov_value_array_push(out, obj))
            goto error;
        ov_value *cur = obj;
        obj = NULL;

        val = unsigned_create(node->start);
        if (!ov_value_object_set(cur, OV_KEY_START, val))
            goto error;
        val = NULL;

        val = unsigned_create(node->stop);
        if (!ov_value_object_set(cur, OV_KEY_STOP, val))
            goto error;
        val = NULL;

        if (node->repeat) {
            repeat = ov_value_array();

            if (!ov_value_object_set(cur, OV_KEY_REPEAT, repeat)) {
                repeat = ov_value_free(repeat);
                goto error;
            }
        }

        if (node->zone) {
            zone = ov_value_array();

            if (!ov_value_object_set(cur, OV_KEY_ZONE, zone)) {
                zone = ov_value_free(zone);
                goto error;
            }
        }

        list = node->repeat;
        while (list) {

            if (!list->key || !list->value) {

                list = ov_node_next(list);
                continue;
            }

            obj = ov_value_object();
            val = ov_value_string(list->value);
            if (!ov_value_object_set(obj, list->key, val))
                goto error;

            val = NULL;
            if (!ov_value_array_push(repeat, obj))
                goto error;
            obj = NULL;

            list = ov_node_next(list);
        }

        list = node->zone;
        while (list) {

            if (!list->key || !list->value) {

                list = ov_node_next(list);
                continue;
            }

            obj = ov_value_object();
            val = ov_value_string(list->value);
            if (!ov_value_object_set(obj, list->key, val))
                goto error;

            val = NULL;
            if (!ov_value_array_push(zone, obj))
                goto error;
            obj = NULL;

            list = ov_node_next(list);
        }

        node = ov_node_next(node);
    }

    return out;
error:
    ov_value_free(obj);
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *list_array_create(const ov_sdp_list *list) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!list)
        return ov_value_null();

    out = ov_value_array();
    if (!out)
        goto error;

    ov_sdp_list *node = (ov_sdp_list *)list;

    while (node) {

        val = ov_value_string(node->value);
        if (!ov_value_array_push(out, val))
            goto error;

        node = ov_node_next(node);
    }

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

struct bwd {

    ov_value *object;
};

/*----------------------------------------------------------------------------*/

static bool add_bandwidth_item(const void *key, void *item, void *data) {

    if (!key)
        return true;
    if (!data)
        goto error;

    struct bwd *container = (struct bwd *)data;

    char *k = (char *)key;
    uint64_t nbr = (uint64_t)(uintptr_t)item;

    ov_value *val = unsigned_create(nbr);
    if (!val)
        goto error;

    if (ov_value_object_set(container->object, k, val))
        return true;

    val = ov_value_free(val);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *bandwidth_create(ov_dict *dict) {

    ov_value *out = NULL;

    if (!dict)
        return ov_value_null();

    out = ov_value_object();
    if (!out)
        goto error;

    struct bwd container = (struct bwd){.object = out};

    if (!ov_dict_for_each(dict, &container, add_bandwidth_item))
        goto error;

    return out;
error:
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *attributes_create(const ov_sdp_list *list) {

    /* val and arr are only set while they are not part of out. They used
     * to stay set after they were added to out, so every later error freed
     * them twice, e.g. for the valid a=sendrecv given twice. */

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *arr = NULL;
    ov_value *flags = NULL;

    if (!list)
        return ov_value_null();

    out = ov_value_object();
    if (!out)
        goto error;

    /* Keys which were given as flag. (All values of a key were searched for it
     * with each flag, quadratic for a SDP of many "a=x:1" and "a=x".) */
    flags = ov_value_object();
    if (!flags)
        goto error;

    ov_sdp_list *node = (ov_sdp_list *)list;

    ov_value *exists = NULL;

    for (; node; node = ov_node_next(node)) {

        if (!node->key)
            continue;

        // a flag given again is the same flag
        if (!node->value) {

            if (ov_value_object_get(flags, node->key))
                continue;

            val = ov_value_null();
            if (!ov_value_object_set(flags, node->key, val))
                goto error;

            val = NULL;
        }

        exists = ov_value_object_get(out, node->key);

        if (!exists) {

            val = node->value ? ov_value_string(node->value) : ov_value_null();

            if (!ov_value_object_set(out, node->key, val))
                goto error;

            val = NULL;
            continue;
        }

        /* Flag and value for the same key, "a=x" and "a=x:1": the flag is
         * a null within the array of the key, at its place. (There was no
         * value of such a session at all, although it is parsed and
         * written.) */

        if (ov_value_is_array(exists)) {

            val = node->value ? ov_value_string(node->value)
                              : ov_value_null();
            if (!ov_value_array_push(exists, val))
                goto error;

            val = NULL;
            continue;
        }

        // second value of a key: both in an array

        arr = ov_value_array();
        if (!arr)
            goto error;

        val = node->value ? ov_value_string(node->value) : ov_value_null();
        if (!val)
            goto error;

        exists = ov_value_object_remove(out, node->key);
        if (!exists)
            goto error;

        // unplugged exists

        if (!ov_value_array_push(arr, exists)) {
            exists = ov_value_free(exists);
            goto error;
        }

        if (!ov_value_array_push(arr, val))
            goto error;

        val = NULL;

        if (!ov_value_object_set(out, node->key, arr))
            goto error;

        arr = NULL;
    }

    ov_value_free(flags);
    return out;
error:
    ov_value_free(flags);
    ov_value_free(out);
    ov_value_free(val);
    ov_value_free(arr);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static ov_value *
description_create(const ov_sdp_description *description) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *obj = NULL;
    ov_value *arr = NULL;

    if (!description)
        return ov_value_null();

    ov_sdp_description *desc = (ov_sdp_description *)description;
    ov_sdp_list *node = NULL;

    out = ov_value_array();
    if (!out)
        goto error;

    while (desc) {

        obj = ov_value_object();
        if (!obj)
            goto error;

        val = ov_value_string(desc->media.name);
        if (!ov_value_object_set(obj, OV_KEY_TYPE, val))
            goto error;
        val = NULL;

        val = ov_value_string(desc->media.protocol);
        if (!ov_value_object_set(obj, OV_KEY_PROTOCOL, val))
            goto error;
        val = NULL;

        val = ov_value_number(desc->media.port);
        if (!ov_value_object_set(obj, OV_KEY_PORT, val))
            goto error;
        val = NULL;

        if (0 != desc->media.port2) {

            val = ov_value_number(desc->media.port2);
            if (!ov_value_object_set(obj, OV_KEY_PORT_RTCP, val))
                goto error;
            val = NULL;
        }

        if (!desc->media.formats) {
            val = ov_value_null();
        } else {
            arr = ov_value_array();
            if (!arr)
                goto error;
            node = desc->media.formats;
            while (node) {
                val = ov_value_string(node->value);
                if (!ov_value_array_push(arr, val))
                    goto error;
                val = NULL;
                node = ov_node_next(node);
            }
            val = arr;
            arr = NULL;
        }

        if (!ov_value_object_set(obj, OV_KEY_FORMAT, val))
            goto error;
        val = NULL;

        /*
         *      optional items
         */
        if (desc->info) {

            val = ov_value_string(desc->info);
            if (!ov_value_object_set(obj, OV_KEY_INFO, val))
                goto error;
            val = NULL;
        }

        if (desc->key) {

            val = ov_value_string(desc->key);
            if (!ov_value_object_set(obj, OV_KEY_KEY, val))
                goto error;
            val = NULL;
        }

        if (desc->connection) {

            arr = ov_value_array();
            if (!arr)
                goto error;

            ov_sdp_connection *c = desc->connection;
            while (c) {

                val = connection_create(c);
                if (!ov_value_array_push(arr, val))
                    goto error;
                val = NULL;

                c = ov_node_next(c);
            }

            if (!ov_value_object_set(obj, OV_KEY_CONNECTION, arr))
                goto error;

            arr = NULL;
        }

        if (desc->bandwidth) {

            val = bandwidth_create(desc->bandwidth);
            if (!ov_value_object_set(obj, OV_KEY_BANDWIDTH, val))
                goto error;
            val = NULL;
        }

        if (desc->attributes) {

            val = attributes_create(desc->attributes);
            if (!ov_value_object_set(obj, OV_KEY_ATTRIBUTES, val))
                goto error;
            val = NULL;
        }

        if (!ov_value_array_push(out, obj))
            goto error;
        obj = NULL;
        desc = ov_node_next(desc);
    }

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    ov_value_free(obj);
    ov_value_free(arr);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool sdp_value_node_append(void **head, void **tail, void *item) {

    if (!head || !tail || !item)
        return false;

    ov_node *n = (ov_node *)item;
    n->next = NULL;

    if (!*head || !*tail) {
        n->prev = NULL;
        *head = item;
    } else {
        ov_node *t = (ov_node *)(*tail);
        t->next = n;
        n->prev = t;
    }

    *tail = item;
    return true;
}

/*----------------------------------------------------------------------------*/

struct json_parse_time_container {

    ov_value const *value;
    ov_sdp_time *head;
    ov_sdp_time *tail;
};

/*----------------------------------------------------------------------------*/

struct json_parse_list {

    ov_sdp_list *head;
    ov_sdp_list *tail;
    const char *key;
};

struct json_parse_connection_container {

    ov_sdp_connection *head;
    ov_sdp_connection *tail;
};

struct json_parse_description_container {

    ov_sdp_description *head;
    ov_sdp_description *tail;
};

/*----------------------------------------------------------------------------*/

static bool json_parse_object_array_to_ov_sdp_list(size_t index,
                                                   ov_value *item,
                                                   void *data) {
    UNUSED(index);

    struct json_parse_list *container = NULL;
    ov_sdp_list *node = NULL;

    // null: the key as flag, next to the values of the key
    if (!item || (!ov_value_is_string(item) && !ov_value_is_null(item)))
        return false;

    container = (struct json_parse_list *)data;

    node = ov_sdp_list_create();
    if (!node)
        goto error;

    node->key = container->key;
    node->value = ov_value_is_null(item) ? NULL : ov_value_get_string(item);

    if (sdp_value_node_append((void **)&container->head,
                              (void **)&container->tail, node))
        return true;
error:
    node = ov_sdp_list_free(node);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool sdp_parse_object_to_ov_sdp_list(const char *key, ov_value *item,
                                            void *data) {

    if (!key)
        return true;

    struct json_parse_list *container = NULL;
    ov_sdp_list *node = NULL;

    if (!data || !item)
        goto error;
    container = (struct json_parse_list *)data;

    if (ov_value_is_array(item)) {

        if (ov_value_array_is_empty(item))
            return false;

        container->key = (const char *)key;

        return ov_value_array_for_each(item, container,
                                       json_parse_object_array_to_ov_sdp_list);
    }

    if (!ov_value_is_null(item))
        if (!ov_value_is_string(item))
            goto error;

    node = ov_sdp_list_create();
    if (!node)
        goto error;

    node->key = (char *)key;

    ov_value *value = ov_value_cast(item);

    if (ov_value_is_null(value)) {

        if (!sdp_value_node_append((void **)&container->head,
                                   (void **)&container->tail, node))
            goto error;

        return true;
    }

    if (ov_value_is_string(value)) {

        if (!sdp_value_node_append((void **)&container->head,
                                   (void **)&container->tail, node))
            goto error;

        node->value = ov_value_get_string(value);
        return true;
    }

    ov_log_error("JSON to SDP cannot parse value at %s", node->key);
error:
    node = ov_sdp_list_free(node);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool json_parse_time_list(size_t index, ov_value *item, void *data) {
    UNUSED(index);

    if (!ov_value_is_object(item) || !data)
        goto error;

    return ov_value_object_for_each(item, data,
                                    sdp_parse_object_to_ov_sdp_list);
error:
    return false;
}

/* An unsigned integer of a JSON number, up to max.
 *
 * The numbers of a JSON were converted to the integers of a session as
 * they were: a version of 300 was 44, a port of 70000 was 4464, -1 was
 * 65535 as port and 9223372036854775807 as time, and a string was 0.
 * (The conversion of a double out of the range of an integer is
 * undefined.) */
static bool json_unsigned(const ov_value *value, uint64_t max,
                          uint64_t *out) {

    return ov_value_get_uint64(value, max, out);
}

/* An unsigned integer of 64 bit: a JSON number, or a string of nothing
 * but its digits, which is what unsigned_create writes above INT64_MAX
 * and what a sender uses whose numbers are doubles. */
static bool json_unsigned_or_digits(const ov_value *value, uint64_t *out) {

    if (!ov_value_is_string(value))
        return json_unsigned(value, UINT64_MAX, out);

    const char *digits = ov_value_get_string(value);
    if (!digits)
        return false;

    size_t len = strlen(digits);

    // digits only: no sign, no space, as the numbers of a o= line
    return ov_sdp_is_digit(digits, len) &&
           ov_sdp_parse_number(digits, len, out);
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

static bool json_parse_time(size_t index, ov_value *item, void *data) {
    UNUSED(index);

    ov_sdp_time *time = NULL;
    ov_sdp_list *rlist = NULL;
    ov_sdp_list *zlist = NULL;

    if (!ov_value_is_object(item) || !data)
        goto error;

    struct json_parse_time_container *container =
        (struct json_parse_time_container *)data;

    ov_value *source = (ov_value_cast(item));
    ov_value *start = NULL;
    ov_value *stop = NULL;
    ov_value *repeat = NULL;
    ov_value *zone = NULL;

    struct json_parse_list container2 = (struct json_parse_list){.head = NULL};

    start = ov_value_object_get(source, OV_KEY_START);
    // (a number or its digits, checked by json_unsigned_or_digits)
    if (!ov_value_is_number(start) && !ov_value_is_string(start))
        goto error;

    stop = ov_value_object_get(source, OV_KEY_STOP);
    // (a number or its digits, checked by json_unsigned_or_digits)
    if (!ov_value_is_number(stop) && !ov_value_is_string(stop))
        goto error;

    repeat = ov_value_object_get(source, OV_KEY_REPEAT);
    if (repeat) {

        container2.head = NULL;
        container2.tail = NULL;
        container2.key = NULL;

        if (!ov_value_is_array(repeat))
            goto error;

        if (!ov_value_array_for_each(repeat, &container2,
                                     json_parse_time_list)) {
            // the nodes collected so far
            ov_sdp_list_free(container2.head);
            goto error;
        }

        rlist = container2.head;
        container2.head = NULL;
        container2.tail = NULL;
    }

    zone = ov_value_object_get(source, OV_KEY_ZONE);
    if (zone) {

        container2.head = NULL;
        container2.tail = NULL;
        container2.key = NULL;

        if (!ov_value_is_array(zone)) // used to check repeat
            goto error;

        if (!ov_value_array_for_each(zone, &container2, json_parse_time_list)) {
            ov_sdp_list_free(container2.head);
            goto error;
        }

        zlist = container2.head;
        container2.head = NULL;
        container2.tail = NULL;
    }

    uint64_t time_start = 0;
    uint64_t time_stop = 0;

    if (!json_unsigned_or_digits(start, &time_start) ||
        !json_unsigned_or_digits(stop, &time_stop)) {

        ov_sdp_list_free(rlist);
        ov_sdp_list_free(zlist);
        rlist = NULL;
        zlist = NULL;
        goto error;
    }

    time = ov_sdp_time_create();
    if (!time)
        goto error;

    time->start = time_start;
    time->stop = time_stop;
    time->repeat = rlist;
    time->zone = zlist;

    if (!sdp_value_node_append((void **)&container->head,
                               (void **)&container->tail, time))
        goto error;

    return true;
error:

    /* Whole lists, not only their first node. Once time is created, the
     * lists belong to it. */

    if (time) {
        ov_sdp_time_free(time);
    } else {
        ov_sdp_list_free(rlist);
        ov_sdp_list_free(zlist);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

static bool json_parse_connection(const ov_value *obj,
                                  ov_sdp_connection *connection) {

    if (!obj || !connection)
        goto error;

    ov_value *val = NULL;

    val = ov_value_object_get(obj, OV_KEY_TYPE);
    if (!val)
        goto error;

    connection->nettype = ov_value_get_string(val);

    val = ov_value_object_get(obj, OV_KEY_ADDRESS_TYPE);
    if (!val)
        goto error;

    connection->addrtype = ov_value_get_string(val);

    val = ov_value_object_get(obj, OV_KEY_ADDRESS);
    if (!val)
        goto error;

    connection->address = ov_value_get_string(val);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool json_parse_connection_list(size_t index, ov_value *item,
                                       void *data) {
    UNUSED(index);

    ov_sdp_connection *conn = NULL;
    if (!ov_value_is_object(item) || !data)
        return false;

    conn = ov_sdp_connection_create();
    if (!conn)
        goto error;

    if (!json_parse_connection(item, conn))
        goto error;

    struct json_parse_connection_container *container =
        (struct json_parse_connection_container *)data;

    if (!sdp_value_node_append((void **)&container->head,
                               (void **)&container->tail, conn))
        goto error;

    return true;
error:
    conn = ov_sdp_connection_free(conn);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool json_parse_origin(const ov_value *obj,
                              ov_sdp_session *session) {

    if (!obj || !session)
        goto error;

    ov_value const *val = NULL;

    val = ov_value_pointer_get(obj, "/" OV_KEY_ORIGIN "/" OV_KEY_NAME);
    if (!val)
        goto error;

    session->origin.name = ov_value_get_string(val);

    val = ov_value_pointer_get(obj, "/" OV_KEY_ORIGIN "/" OV_KEY_ID);
    if (!val)
        goto error;

    if (!json_unsigned_or_digits(val, &session->origin.id))
        goto error;

    val = ov_value_pointer_get(obj, "/" OV_KEY_ORIGIN "/" OV_KEY_VERSION);
    if (!val)
        goto error;

    if (!json_unsigned_or_digits(val, &session->origin.version))
        goto error;

    val = ov_value_pointer_get(obj, "/" OV_KEY_ORIGIN "/" OV_KEY_CONNECTION);
    if (!val || ov_value_is_null(val))
        goto error;

    if (!json_parse_connection(val, &session->origin.connection))
        goto error;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool json_parse_string_list(size_t index, ov_value *item, void *data) {
    UNUSED(index);

    if (!ov_value_is_string(item) || !data)
        goto error;
    ov_value *val = ov_value_cast(item);

    const char *string = ov_value_get_string(val);
    if (!string)
        goto error;

    struct json_parse_list *container = (struct json_parse_list *)data;

    ov_sdp_list *node = ov_sdp_list_create();
    if (!node)
        goto error;

    node->value = string;
    if (sdp_value_node_append((void **)&container->head,
                              (void **)&container->tail, node))
        return true;

    node->value = NULL;
    node = ov_sdp_list_free(node);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool json_parse_bandwidth_item(const char *key, ov_value *item,
                                      void *data) {

    if (!key)
        return true;

    ov_dict *dict = ov_dict_cast(data);
    char *k = strdup((char *)key);
    if (!k)
        goto error;

    uint64_t nbr = 0;

    // the value is stored as intptr_t
    if (!json_unsigned(ov_value_cast(item), INTPTR_MAX, &nbr))
        goto error;

    intptr_t val = (intptr_t)nbr;

    if (ov_dict_set(dict, k, (void *)val, NULL))
        return true;

error:
    if (k)
        free(k);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_dict *json_parse_bandwidth(ov_value const *val) {

    ov_dict *dict = NULL;
    if (!ov_value_is_object(val))
        goto error;

    dict = ov_sdp_bandwidth_create();
    if (!dict)
        goto error;

    if (!ov_value_object_for_each(val, dict, json_parse_bandwidth_item))
        goto error;

    return dict;
error:
    ov_sdp_bandwidth_free(dict);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool sdp_parse_description_object(size_t index, ov_value *source,
                                         void *data) {
    UNUSED(index);

    ov_sdp_description *desc = NULL;
    ov_value *val = NULL;

    if (!ov_value_is_object(source) || !data)
        return false;

    struct json_parse_list container1 = (struct json_parse_list){.head = NULL};

    desc = ov_sdp_description_create();
    if (!desc)
        goto error;

    val = ov_value_object_get(source, OV_KEY_TYPE);
    if (!ov_value_is_string(val))
        goto error;
    desc->media.name = ov_value_get_string(val);

    val = ov_value_object_get(source, OV_KEY_PROTOCOL);
    if (!ov_value_is_string(val))
        goto error;
    desc->media.protocol = ov_value_get_string(val);

    val = ov_value_object_get(source, OV_KEY_PORT);
    uint64_t port = 0;

    if (!json_unsigned(val, UINT16_MAX, &port))
        goto error;
    desc->media.port = (uint16_t)port;

    val = ov_value_object_get(source, OV_KEY_PORT_RTCP);
    if (val) {
        if (!json_unsigned(val, UINT16_MAX, &port))
            goto error;
        desc->media.port2 = (uint16_t)port;
    }

    val = ov_value_object_get(source, OV_KEY_FORMAT);
    if (!ov_value_is_array(val) || ov_value_array_is_empty(val))
        goto error;

    container1.head = NULL;
    container1.tail = NULL;

    if (!ov_value_array_for_each(val, &container1, json_parse_string_list)) {
        ov_sdp_list_free(container1.head);
        goto error;
    }

    desc->media.formats = container1.head;
    container1.head = NULL;
    container1.tail = NULL;

    /*
     *      optional items
     */

    val = ov_value_object_get(source, OV_KEY_INFO);
    if (val) {
        if (!ov_value_is_string(val))
            goto error;
        desc->info = ov_value_get_string(val);
    }

    val = ov_value_object_get(source, OV_KEY_KEY);
    if (val) {
        if (!ov_value_is_string(val))
            goto error;
        desc->key = ov_value_get_string(val);
    }

    val = ov_value_object_get(source, OV_KEY_CONNECTION);

    if (val) {

        if (!ov_value_is_array(val) || ov_value_array_is_empty(val))
            goto error;

        struct json_parse_connection_container conn_container = {0};
        if (!ov_value_array_for_each(val, &conn_container,
                                     json_parse_connection_list)) {
            ov_sdp_connection_free(conn_container.head);
            goto error;
        }
        desc->connection = conn_container.head;
    }

    val = ov_value_object_get(source, OV_KEY_BANDWIDTH);
    if (val) {

        desc->bandwidth = json_parse_bandwidth(val);

        if (!desc->bandwidth)
            goto error;
    }

    val = ov_value_object_get(source, OV_KEY_ATTRIBUTES);
    if (val) {

        container1.head = NULL;
        container1.tail = NULL;
        container1.key = NULL;

        if (!ov_value_object_for_each(val, &container1,
                                      sdp_parse_object_to_ov_sdp_list)) {
            ov_sdp_list_free(container1.head);
            goto error;
        }

        desc->attributes = container1.head;
        container1.head = NULL;
        container1.tail = NULL;
    }

    struct json_parse_description_container *desc_container =
        (struct json_parse_description_container *)data;
    if (!sdp_value_node_append((void **)&desc_container->head,
                               (void **)&desc_container->tail, desc))
        goto error;

    return true;

error:
    ov_sdp_description_free(desc);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_sdp_description *sdp_parse_description(ov_value const *val) {

    if (!ov_value_is_array(val))
        return NULL;

    struct json_parse_description_container desc_container = {0};

    if (ov_value_array_for_each(val, &desc_container,
                                sdp_parse_description_object))
        return desc_container.head;

    ov_sdp_description_free(desc_container.head);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_sdp_to_value(const ov_sdp_session *session) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (!session)
        goto error;

    out = ov_value_object();
    if (!out)
        goto error;

    /*
     *      set mandatory items, even if null
     */

    val = ov_value_number(session->version);
    if (!ov_value_object_set(out, OV_KEY_VERSION, val))
        goto error;

    val = ov_value_string(session->name);
    if (!ov_value_object_set(out, OV_KEY_NAME, val))
        goto error;

    val = origin_create(session);
    if (!ov_value_object_set(out, OV_KEY_ORIGIN, val))
        goto error;

    val = time_create(session->time);
    if (!ov_value_object_set(out, OV_KEY_TIME, val))
        goto error;

    /*
     *      optional items
     */

    if (session->info) {

        val = ov_value_string(session->info);
        if (!ov_value_object_set(out, OV_KEY_INFO, val))
            goto error;
    }

    if (session->uri) {

        val = ov_value_string(session->uri);
        if (!ov_value_object_set(out, OV_KEY_URI, val))
            goto error;
    }

    if (session->key) {

        val = ov_value_string(session->key);
        if (!ov_value_object_set(out, OV_KEY_KEY, val))
            goto error;
    }

    if (session->connection) {

        val = connection_create(session->connection);
        if (!ov_value_object_set(out, OV_KEY_CONNECTION, val))
            goto error;
    }

    if (session->email) {

        val = list_array_create(session->email);
        if (!ov_value_object_set(out, OV_KEY_EMAIL, val))
            goto error;
    }

    if (session->phone) {

        val = list_array_create(session->phone);
        if (!ov_value_object_set(out, OV_KEY_PHONE, val))
            goto error;
    }

    if (session->bandwidth) {

        val = bandwidth_create(session->bandwidth);
        if (!ov_value_object_set(out, OV_KEY_BANDWIDTH, val))
            goto error;
    }

    if (session->attributes) {

        val = attributes_create(session->attributes);
        if (!ov_value_object_set(out, OV_KEY_ATTRIBUTES, val))
            goto error;
    }

    if (session->description) {

        val = description_create(session->description);
        if (!ov_value_object_set(out, OV_KEY_DESCRIPTION, val))
            goto error;
    }

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sdp_session *ov_sdp_from_value(const ov_value *obj) {

    ov_sdp_session *session = NULL;
    char *valid = NULL;

    struct json_parse_list container = (struct json_parse_list){0};

    /*
     *      mandatory items
     */

    if (!ov_value_is_object(obj))
        goto error;

    session = ov_sdp_session_create();
    if (!session)
        goto error;

    ov_value const *val = NULL;

    val = ov_value_pointer_get(obj, "/" OV_KEY_VERSION);
    if (val) {

        uint64_t version = 0;

        if (!json_unsigned(val, UINT8_MAX, &version))
            goto error;

        session->version = (uint8_t)version;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_NAME);
    if (!val)
        goto error;

    session->name = ov_value_get_string(val);

    if (!json_parse_origin(obj, session))
        goto error;

    val = ov_value_pointer_get(obj, "/" OV_KEY_TIME);
    if (!ov_value_is_array(val))
        goto error;

    struct json_parse_time_container container1 =
        (struct json_parse_time_container){

            .value = val, .head = NULL};

    if (!ov_value_array_for_each(val, &container1, json_parse_time)) {
        // the entries parsed so far
        ov_sdp_time_free(container1.head);
        goto error;
    }

    session->time = container1.head;
    container1.head = NULL;

    /*
     *      optional items
     */

    val = ov_value_pointer_get(obj, "/" OV_KEY_INFO);
    if (val) {
        session->info = ov_value_get_string(val);
        if (!session->info)
            goto error;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_URI);
    if (val) {
        session->uri = ov_value_get_string(val);
        if (!session->uri)
            goto error;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_KEY);
    if (val) {
        session->key = ov_value_get_string(val);
        if (!session->key)
            goto error;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_CONNECTION);
    if (val) {

        session->connection = ov_sdp_connection_create();
        if (!session->connection)
            goto error;

        if (!json_parse_connection(val, session->connection))
            goto error;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_EMAIL);
    if (val) {

        container.head = NULL;
        container.tail = NULL;

        if (!ov_value_array_for_each(val, &container,
                                     json_parse_string_list)) {
            ov_sdp_list_free(container.head);
            goto error;
        }

        session->email = container.head;
        container.head = NULL;
        container.tail = NULL;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_PHONE);
    if (val) {

        container.head = NULL;
        container.tail = NULL;

        if (!ov_value_array_for_each(val, &container,
                                     json_parse_string_list)) {
            ov_sdp_list_free(container.head);
            goto error;
        }

        session->phone = container.head;
        container.head = NULL;
        container.tail = NULL;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_BANDWIDTH);
    if (val) {

        session->bandwidth = json_parse_bandwidth(val);
        if (!session->bandwidth)
            goto error;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_ATTRIBUTES);
    if (val) {

        container.head = NULL;
        container.tail = NULL;
        container.key = NULL;

        if (!ov_value_object_for_each(val, &container,
                                      sdp_parse_object_to_ov_sdp_list)) {
            ov_sdp_list_free(container.head);
            goto error;
        }

        session->attributes = container.head;
        container.head = NULL;
        container.tail = NULL;
    }

    val = ov_value_pointer_get(obj, "/" OV_KEY_DESCRIPTION);
    if (val) {

        session->description = sdp_parse_description(val);
        if (!session->description)
            goto error;
    }

    /*
     *      We use a volatile functionality to create the
     *      session out of JSON.
     *
     *      To validate the session and persist the values
     *      of the session we stringify and reparse.
     */

    valid = ov_sdp_stringify(session, false);
    if (!valid)
        goto error;

    size_t valid_length = strlen(valid);
    session = ov_sdp_session_free(session);
    session = ov_sdp_parse(valid, valid_length);
    valid = ov_sdp_string_free_wiped(valid, 0);

    if (session)
        return session;
error:
    valid = ov_sdp_string_free_wiped(valid, 0);
    session = ov_sdp_session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_sdp_session *ov_sdp_session_from_value(const ov_value *value) {

    char *sdp_string = NULL;
    size_t sdp_string_len = 0;

    ov_sdp_session *session = NULL;

    if (!value)
        goto error;

    const ov_value *src = ov_value_object_get(value, OV_KEY_SDP);
    if (!src)
        src = value;

    const char *src_string = ov_value_get_string(src);
    if (!src_string)
        goto error;

    /* The JSON parser unescapes strings, the line ends are CRLF already.
     * Escaped line ends are still accepted. A last line end is added if there
     * is none. A bare LF is a line end too, as ov_sdp_parse takes it as one:
     * a CRLF behind it would be an empty line. */

    size_t src_len = strlen(src_string);
    bool has_end = (src_len >= 1) && ('\n' == src_string[src_len - 1]);
    bool has_escaped_end =
        (src_len >= 4) && (0 == strcmp(src_string + src_len - 4, "\\r\\n"));

    if (!has_end || strstr(src_string, "\\r\\n")) {
        if (!ov_string_replace_all(&sdp_string, &sdp_string_len, src_string,
                                   src_len, "\\r\\n", 4, "\r\n", 2,
                                   !(has_end || has_escaped_end)))
            goto error;
        // sdp_string_len is the allocated size, not the length of the string
        session = ov_sdp_parse(sdp_string, strlen(sdp_string));
    } else {
        session = ov_sdp_parse(src_string, src_len);
    }
    if (!session)
        goto error;

    sdp_string = ov_sdp_string_free_wiped(sdp_string, sdp_string_len);
    return session;

error:
    sdp_string = ov_sdp_string_free_wiped(sdp_string, sdp_string_len);
    session = ov_sdp_session_free(session);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_sdp_session_to_value(const ov_sdp_session *session) {

    ov_value *out = NULL;

    if (!session)
        goto error;

    // not escaped here, the JSON encoder escapes the string
    char *string = ov_sdp_stringify(session, false);
    if (!string)
        goto error;

    out = ov_value_string(string);
    string = ov_sdp_string_free_wiped(string, 0);
    return out;
error:
    ov_value_free(out);
    return NULL;
}
