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
        @file           ov_sdp_stringify.c
        @author         Markus Töpfer

        @ingroup        ov_sdp

        @brief          SDP serializer with inline pointer validation.

        ------------------------------------------------------------------------
*/
#include "ov_sdp_internal.h"

/*
 *      ------------------------------------------------------------------------
 *
 *      #WRITE #SERIALIZE #STRINGIY
 *
 *      ------------------------------------------------------------------------
 */

/* A write which does not fit sets no_space: the buffer is to be larger.
 * Any other failure is one which no larger buffer changes. */
static bool fits(int written, size_t size, bool *no_space) {

    if (written <= 0)
        return false;

    if ((size_t)written >= size) {

        if (no_space)
            *no_space = true;

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool validate_connection_pointers(ov_sdp_connection *connection) {

    OV_ASSERT(connection);

    while (connection) {

        if (!connection->nettype)
            goto error;
        if (!connection->addrtype)
            goto error;
        if (!connection->address)
            goto error;

        if (!ov_sdp_is_token(connection->nettype,
                             strlen(connection->nettype))) {
            ov_log_error("SDP connection nettype %s"
                         "- NOT an SDP token",
                         connection->nettype);
            goto error;
        }

        if (!ov_sdp_is_token(connection->addrtype,
                             strlen(connection->addrtype))) {
            ov_log_error("SDP connection addrtype %s"
                         "- NOT an SDP token",
                         connection->addrtype);
            goto error;
        }

        if (!ov_sdp_is_address(connection->address,
                               strlen(connection->address))) {
            ov_log_error("SDP connection address %s"
                         "- NOT an SDP address",
                         connection->address);
            goto error;
        }

        connection = ov_node_next(connection);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_vos(const ov_sdp_session *session) {

    if (!session)
        goto error;

    if (!session->origin.name || !session->origin.connection.nettype ||
        !session->origin.connection.addrtype ||
        !session->origin.connection.address || !session->name)
        goto error;

    /* The version of SDP is 0, there is no other (RFC 8866 5.1).
     * ov_sdp_parse and ov_sdp_validate refuse any other: a "v=1"
     * written here was a string nobody reads, and a session of it
     * could be neither persisted nor copied. */

    if (0 != session->version) {
        ov_log_error("SDP version %" PRIu8 " - NOT an SDP version",
                     session->version);
        goto error;
    }

    if (!ov_sdp_is_text(session->name, strlen(session->name))) {
        ov_log_error("SDP session name %s"
                     "- NOT an SDP text",
                     session->name);
        goto error;
    }

    if (!validate_connection_pointers(
            (ov_sdp_connection *)&session->origin.connection))
        goto error;

    if (!ov_sdp_is_username(session->origin.name,
                            strlen(session->origin.name))) {
        ov_log_error("SDP origin name %s"
                     "- NOT an SDP username",
                     session->origin.name);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_vos(const ov_sdp_session *session, char *start, size_t size,
                      bool escaped, char **next, bool *no_space) {

    OV_ASSERT(session);
    OV_ASSERT(start);
    OV_ASSERT(next);

    if (!session || !start || !next)
        goto error;

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    int written = snprintf(
        start, size,
        "v=%i%s"
        "o=%s %" PRIu64 " %" PRIu64 " %s %s %s%s"
        "s=%s%s",
        session->version, lineend, session->origin.name, session->origin.id,
        session->origin.version, session->origin.connection.nettype,
        session->origin.connection.addrtype, session->origin.connection.address,
        lineend, session->name, lineend);

    if (!fits(written, size, no_space))
        goto error;
    size_t len = (size_t)written;

    *next = start + len;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_line(char *start, size_t size, bool escaped, char **next,
                       char intro, const char *content, bool *no_space) {

    if (!start || !next || !content)
        goto error;

    if (size < 5) {
        if (no_space)
            *no_space = true;
        goto error;
    }

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    char *ptr = start;

    start[0] = intro;
    ptr++;
    size--;

    int written = snprintf(ptr, size, "=%s%s", content, lineend);

    if (!fits(written, size, no_space))
        goto error;

    size_t len = (size_t)written;

    *next = ptr + len;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_node_lines(char *start, size_t size, bool escaped,
                             char **next, char intro, ov_sdp_list *node,
                             bool *no_space) {

    OV_ASSERT(start);
    OV_ASSERT(next);
    OV_ASSERT(node);

    char *ptr = start;

    while (node) {

        if (!node->value)
            goto error;

        if (!write_line(ptr, size - ((size_t)(ptr - start)), escaped, &ptr,
                        intro, node->value, no_space))
            goto error;

        node = ov_node_next(node);
    }

    *next = ptr;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_pointer_list(ov_sdp_list *node, const char *name,
                                  bool (*match)(const char *, uint64_t)) {

    if (!node)
        goto error;

    while (node) {

        if (!node->value)
            goto error;

        if (!match(node->value, strlen(node->value))) {
            ov_log_error("SDP %s invalid content %s", name, node->value);
            goto error;
        }

        node = ov_node_next(node);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_connections(ov_sdp_connection *connection, char *start,
                              size_t size, bool escaped, char **next,
                              bool *no_space) {

    OV_ASSERT(start);
    OV_ASSERT(next);
    OV_ASSERT(connection);

    char *ptr = start;

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    /* The length of each line was compared with the size of the whole
     * buffer instead of what is left of it: with more than one c= line the
     * second one could be written behind the end of the buffer. */

    while (connection) {

        size_t open = size - ((size_t)(ptr - start));

        int len = snprintf(ptr, open, "c=%s %s %s%s", connection->nettype,
                           connection->addrtype, connection->address, lineend);

        if (!fits(len, open, no_space))
            goto error;

        ptr += len;
        connection = ov_node_next(connection);
    }

    *next = ptr;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_bandwith_entry(const void *key, void *value, void *data) {

    if (!key)
        return true;

    char *string = (char *)key;

    if (!ov_sdp_is_token(string, strlen(string))) {
        ov_log_error("SDP bandwidth key %s"
                     "- NOT an SDP token",
                     string);
        return false;
    }

    /* ov_sdp_parse refuses a bandwidth above INTPTR_MAX (the value is
     * kept as intptr_t): written here it was a string the parser does not
     * read, and the session was emptied when it was persisted. */

    if ((uint64_t)(uintptr_t)value > (uint64_t)INTPTR_MAX) {
        ov_log_error("SDP bandwidth %s value out of range", string);
        return false;
    }

    if (data) { /* unused */
    }
    return true;
}

/*----------------------------------------------------------------------------*/

static bool validate_bandwith(ov_dict *dict) {

    if (!dict)
        goto error;
    if (ov_dict_is_empty(dict))
        return true;

    return ov_dict_for_each(dict, NULL, validate_bandwith_entry);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container_bandwidth_write {

    const char *lineend;
    size_t size;
    char *ptr;
    bool no_space;
};

/*----------------------------------------------------------------------------*/

static bool write_bandwith_entry(const void *key, void *value, void *data) {

    if (!key)
        return true;
    if (!data)
        return false;

    uint64_t val = (uint64_t)(uintptr_t)value;
    char *name = (char *)key;

    struct container_bandwidth_write *container =
        (struct container_bandwidth_write *)data;

    int written = snprintf(container->ptr, container->size, "b=%s:%" PRIu64 "%s",
                           name, val, container->lineend);

    if (!fits(written, container->size, &container->no_space))
        goto error;

    size_t len = (size_t)written;

    container->ptr += len;
    container->size -= len;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container_bandwidth_entry {

    const char *key;
    void *value;
};

struct container_bandwidth_collect {

    struct container_bandwidth_entry *entries;
    size_t count;
    size_t capacity;
};

static bool collect_bandwith_entry(const void *key, void *value, void *data) {

    if (!key)
        return true;
    if (!data)
        return false;

    struct container_bandwidth_collect *c =
        (struct container_bandwidth_collect *)data;

    if (c->count >= c->capacity)
        return false;

    c->entries[c->count].key = (const char *)key;
    c->entries[c->count].value = value;
    c->count++;
    return true;
}

static int compare_bandwidth_entries(const void *a, const void *b) {

    const struct container_bandwidth_entry *ea =
        (const struct container_bandwidth_entry *)a;
    const struct container_bandwidth_entry *eb =
        (const struct container_bandwidth_entry *)b;

    return strcmp(ea->key, eb->key);
}

/*----------------------------------------------------------------------------*/

static bool write_bandwith(ov_dict *bandwidth, char *start, size_t size,
                           bool escaped, char **next, bool *no_space) {

    OV_ASSERT(start);
    OV_ASSERT(next);
    OV_ASSERT(bandwidth);

    if (ov_dict_is_empty(bandwidth)) {
        *next = start;
        return true;
    }

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    size_t n = (size_t)ov_dict_count(bandwidth);
    struct container_bandwidth_entry stack_entries[16];
    struct container_bandwidth_entry *entries = stack_entries;
    struct container_bandwidth_entry *heap_entries = NULL;

    if (n > sizeof(stack_entries) / sizeof(stack_entries[0])) {
        heap_entries = calloc(n, sizeof(struct container_bandwidth_entry));
        if (!heap_entries)
            goto error;
        entries = heap_entries;
    }

    struct container_bandwidth_collect collect = {
        .entries = entries, .count = 0, .capacity = n};

    if (!ov_dict_for_each(bandwidth, &collect, collect_bandwith_entry))
        goto error;

    if (collect.count > 1)
        qsort(entries, collect.count, sizeof(entries[0]),
              compare_bandwidth_entries);

    struct container_bandwidth_write container =
        (struct container_bandwidth_write){
            .lineend = lineend, .ptr = start, .size = size};

    for (size_t i = 0; i < collect.count; i++) {
        if (!write_bandwith_entry(entries[i].key, entries[i].value,
                                  &container)) {

            if (no_space && container.no_space)
                *no_space = true;

            goto error;
        }
    }

    free(heap_entries);
    *next = container.ptr;
    return true;
error:
    free(heap_entries);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_time_write(const ov_sdp_session *session) {

    if (!session)
        goto error;

    if (!session->time)
        goto error;

    ov_sdp_time *time_node = (ov_sdp_time *)session->time;
    ov_sdp_list *node = NULL;

    while (time_node) {

        if (0 != time_node->start)
            if (time_node->start < 1000000000) {
                ov_log_error("SDP time start NOT 0 "
                             "but less than 10 digits");
                goto error;
            }

        if (0 != time_node->stop)
            if (time_node->stop < 1000000000) {
                ov_log_error("SDP time stop NOT 0 "
                             "but less than 10 digits");
                goto error;
            }

        node = time_node->repeat; // used to check the first block only

        while (node) {

            if (!node->key) {
                ov_log_error("SDP time repeat "
                             "missing key");
                goto error;
            }

            if (!ov_sdp_is_typed_time(node->key, strlen(node->key), false)) {
                ov_log_error("SDP time repeat key %s "
                             "NOT typed time clean",
                             node->key);
                goto error;
            }

            if (!node->value) {
                ov_log_error("SDP time repeat "
                             "missing value");
                goto error;
            }

            size_t len = strlen(node->value);
            char *ptr = (char *)node->value;
            char *space = memchr(ptr, ' ', len);
            if (!space) {
                ov_log_error("SDP time repeat %s "
                             "missing offset",
                             node->value);
                goto error;
            }

            while (space) {

                if (!ov_sdp_is_typed_time(ptr, ((size_t)(space - ptr)), false)) {
                    ov_log_error("SDP time repeat %s "
                                 "NOT typed time clean",
                                 node->value);
                    goto error;
                }

                ptr = space + 1;
                space = memchr(ptr, ' ', len - ((size_t)(ptr - node->value)));
            }

            if (!ov_sdp_is_typed_time(ptr, len - ((size_t)(ptr - node->value)), false)) {
                ov_log_error("SDP time repeat %s "
                             "NOT typed time clean",
                             node->value);
                goto error;
            }

            node = ov_node_next(node);
        }

        node = time_node->zone;

        if (node && ov_node_next(time_node)) {
            ov_log_error("SDP time zone only allowed after the last t= block");
            goto error;
        }

        while (node) {

            if (!node->key) {
                ov_log_error("SDP time zone "
                             "missing key");
                goto error;
            }

            if (!node->value) {
                ov_log_error("SDP time zone "
                             "missing value");
                goto error;
            }

            if (!ov_sdp_is_adjustment_time(node->key, strlen(node->key))) {
                ov_log_error("SDP time zone adjustment time %s "
                             "NOT 10 digits",
                             node->key);
                goto error;
            }

            if (!ov_sdp_is_typed_time(node->value, strlen(node->value), true)) {
                ov_log_error("SDP time zone %s "
                             "NOT typed time clean",
                             node->value);
                goto error;
            }

            node = ov_node_next(node);
        }

        time_node = ov_node_next(time_node);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_time_entries(ov_sdp_list *node, char *start, size_t size,
                               char intro, char *end, char **next,
                               bool *no_space) {

    if (!node || !start || !end || !next)
        goto error;

    char *ptr = start;
    size_t len = 0;
    int written = 0;

    /* Each r= entry is a line of its own, while all z= adjustment / offset
     * pairs belong to a single line (RFC 8866 5.11). */
    bool one_line = ('z' == intro);
    bool first = true;

    while (node) {

        if (size < 5) {
            if (no_space)
                *no_space = true;
            goto error;
        }

        OV_ASSERT(node->key);
        if (!node->key)
            goto error;

        OV_ASSERT(node->value);
        if (!node->value)
            goto error;

        if (one_line) {

            bool last = (NULL == ov_node_next(node));

            written = (snprintf(ptr, size, "%s%s %s%s", first ? "z=" : " ",
                                node->key, node->value, last ? end : ""));

        } else {

            written = (snprintf(ptr, size, "%c=%s %s%s", intro, node->key,
                                node->value, end));
        }

        first = false;

        if (!fits(written, size, no_space))
            goto error;

        len = (size_t)written;

        ptr += len;
        size -= len;

        node = ov_node_next(node);
    }

    *next = ptr;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_time(const ov_sdp_session *session, char *start, size_t size,
                       bool escaped, char **next, bool *no_space) {

    OV_ASSERT(session);
    OV_ASSERT(start);
    OV_ASSERT(next);

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    size_t len = 0;
    int written = 0;
    char *ptr = start;
    size_t orig = size;

    ov_sdp_time *node = session->time;

    while (node) {

        written = (snprintf(ptr, size, "t=%" PRIu64 " %" PRIu64 "%s",
                            node->start, node->stop, lineend));

        if (!fits(written, size, no_space))
            goto error;

        len = (size_t)written;

        ptr += len;
        size -= len;

        if (node->repeat) {

            if (!write_time_entries(node->repeat, ptr, size, 'r', lineend, &ptr,
                                    no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        if (node->zone) {

            if (!write_time_entries(node->zone, ptr, size, 'z', lineend, &ptr,
                                    no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        node = ov_node_next(node);
    }

    *next = ptr;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_attributes_write(const ov_sdp_list *attributes) {

    if (!attributes)
        goto error;

    ov_sdp_list *attr = (ov_sdp_list *)attributes;

    while (attr) {

        if (!attr->key) {

            ov_log_error("SDP attribute "
                         "missing key");
            goto error;
        }

        if (!ov_sdp_is_token(attr->key, strlen(attr->key))) {

            ov_log_error("SDP attribute key %s "
                         "NOT a valid sdp token",
                         attr->key);
            goto error;
        }

        if (attr->value) {

            if (0 != strlen(attr->value))
                if (!ov_sdp_is_byte_string(attr->value, strlen(attr->value))) {

                    ov_log_error("SDP attribute key %s "
                                 "value NOT a valid "
                                 "byte string",
                                 attr->key);
                    goto error;
                }
        }

        attr = ov_node_next(attr);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_attributes(const ov_sdp_list *attributes, char *start,
                             size_t size, bool escaped, char **next,
                             bool *no_space) {

    if (!attributes || !start || !next)
        goto error;

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    size_t len = 0;
    int written = 0;

    char *ptr = start;

    ov_sdp_list *attr = (ov_sdp_list *)attributes;

    while (attr) {

        if (attr->value && strlen(attr->value) > 0) {

            written = (snprintf(ptr, size, "a=%s:%s%s", attr->key, attr->value,
                                lineend));

        } else {

            written = snprintf(ptr, size, "a=%s%s", attr->key, lineend);
        }

        if (!fits(written, size, no_space))
            goto error;

        len = (size_t)written;

        ptr += len;
        size -= len;

        attr = ov_node_next(attr);
    }

    *next = ptr;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool validate_description_write(const ov_sdp_description *description) {

    if (!description)
        goto error;

    ov_sdp_description *desc = (ov_sdp_description *)description;
    ov_sdp_list *node = NULL;

    while (desc) {

        if (!desc->media.name || !desc->media.protocol || !desc->media.formats)
            goto error;

        if (!ov_sdp_is_token(desc->media.name, strlen(desc->media.name))) {

            ov_log_error("SDP media description name "
                         "%s NOT a valid SDP token",
                         desc->media.name);

            goto error;
        }

        if (!ov_sdp_is_proto(desc->media.protocol,
                             strlen(desc->media.protocol))) {

            ov_log_error("SDP media description protocol "
                         "%s NOT a valid SDP protocol",
                         desc->media.protocol);

            goto error;
        }

        node = desc->media.formats;
        while (node) {

            if (!node->value) {

                ov_log_error("SDP media description "
                             "format empty");
                goto error;
            }

            if (!ov_sdp_is_token(node->value, strlen(node->value))) {

                ov_log_error("SDP media description "
                             "format %s NOT a valid SDP token",
                             node->value);

                goto error;
            }

            node = ov_node_next(node);
        }

        if (desc->info) {

            if (!ov_sdp_is_text(desc->info, strlen(desc->info))) {
                ov_log_error("SDP media description "
                             "info %s - NOT an SDP text",
                             desc->info);
                goto error;
            }
        }

        if (desc->connection) {

            if (!validate_connection_pointers(desc->connection))
                goto error;
        }

        if (desc->bandwidth) {

            if (!validate_bandwith(desc->bandwidth))
                goto error;
        }

        if (desc->key) {

            if (!ov_sdp_is_key(desc->key, strlen(desc->key))) {
                ov_log_error("SDP media description "
                             "key - NOT an SDP key");
                goto error;
            }
        }

        if (desc->attributes) {

            if (!validate_attributes_write(desc->attributes))
                goto error;
        }

        desc = ov_node_next(desc);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool write_description(const ov_sdp_description *description,
                              char *start, size_t size, bool escaped,
                              char **next, bool *no_space) {

    if (!description || !start || !next)
        goto error;

    char *lineend = "\r\n";
    if (escaped)
        lineend = "\\r\\n";

    size_t len = 0;
    int written = 0;

    char *ptr = start;
    size_t orig = size;

    ov_sdp_description *desc = (ov_sdp_description *)description;
    ov_sdp_list *node = NULL;

    while (desc) {

        if (0 != desc->media.port2) {

            written = (snprintf(ptr, size, "m=%s %i/%i %s", desc->media.name,
                                desc->media.port, desc->media.port2,
                                desc->media.protocol));

        } else {

            written = (snprintf(ptr, size, "m=%s %i %s", desc->media.name,
                                desc->media.port, desc->media.protocol));
        }

        if (!fits(written, size, no_space))
            goto error;

        len = (size_t)written;

        ptr += len;
        size -= len;

        node = desc->media.formats;
        while (node) {

            written = snprintf(ptr, size, " %s", node->value);

            if (!fits(written, size, no_space))
                goto error;

            len = (size_t)written;

            ptr += len;
            size -= len;

            node = ov_node_next(node);
        }

        written = snprintf(ptr, size, "%s", lineend);

        if (!fits(written, size, no_space))
            goto error;

        len = (size_t)written;

        ptr += len;
        size -= len;

        if (desc->info) {

            if (!write_line(ptr, size, escaped, &ptr, 'i', desc->info,
                            no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        if (desc->connection) {

            if (!write_connections(desc->connection, ptr, size, escaped, &ptr,
                                   no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        if (desc->bandwidth) {

            if (!write_bandwith(desc->bandwidth, ptr, size, escaped, &ptr,
                                no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        if (desc->key) {

            if (!write_line(ptr, size, escaped, &ptr, 'k', desc->key, no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        if (desc->attributes) {

            if (!write_attributes(desc->attributes, ptr, size, escaped, &ptr,
                                  no_space))
                goto error;

            size = orig - ((size_t)(ptr - start));
        }

        desc = ov_node_next(desc);
    }

    *next = ptr;
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

char *ov_sdp_stringify(const ov_sdp_session *session, bool escaped) {

    size_t size = IMPL_DEFAULT_BUFFER_SIZE;
    char *string = NULL;
    char *ptr = NULL;

    if (!session)
        goto error;

    string = calloc(size, sizeof(char));
    if (!string)
        goto error;

    /*
     *      Verify minimum required valid input
     */

    if (!validate_vos(session))
        goto error;

    if (!validate_time_write(session))
        goto error;

    bool no_space = false;

    while (true) {

        ptr = string;
        no_space = false;

        if (!write_vos(session, ptr, size - ((size_t)(ptr - string)), escaped,
                       &ptr, &no_space))
            goto reallocate;

        if (session->info) {

            if (!ov_sdp_is_text(session->info, strlen(session->info))) {
                ov_log_error("SDP session info %s"
                             "- NOT an SDP text",
                             session->info);
                goto error;
            }

            if (!write_line(ptr, size - ((size_t)(ptr - string)), escaped, &ptr,
                            'i', session->info, &no_space))
                goto reallocate;
        }

        if (session->uri) {

            /* At least nothing which ends the line: an uri with a line
             * break was written as further lines of the SDP. */

            if (!ov_sdp_is_byte_string(session->uri, strlen(session->uri)) ||
                (0 != strchr(session->uri, ' '))) {

                ov_log_error("SDP session uri - NOT an uri");
                goto error;
            }

            if (!write_line(ptr, size - ((size_t)(ptr - string)), escaped, &ptr,
                            'u', session->uri, &no_space))
                goto reallocate;
        }

        if (session->email) {

            if (!validate_pointer_list(session->email, "email",
                                       ov_sdp_is_email))
                goto error;

            if (!write_node_lines(ptr, size - ((size_t)(ptr - string)), escaped,
                                  &ptr, 'e', session->email, &no_space))
                goto reallocate;
        }

        if (session->phone) {

            if (!validate_pointer_list(session->phone, "phone",
                                       ov_sdp_is_phone))
                goto error;

            if (!write_node_lines(ptr, size - ((size_t)(ptr - string)), escaped,
                                  &ptr, 'p', session->phone, &no_space))
                goto reallocate;
        }

        if (session->connection) {

            if (1 != ov_node_count(session->connection)) {

                ov_log_error("SDP session connection "
                             "MUST be one if set");
                goto error;
            }

            if (!validate_connection_pointers(session->connection))
                goto error;

            if (!write_connections(session->connection, ptr,
                                   size - ((size_t)(ptr - string)), escaped,
                                   &ptr, &no_space))
                goto reallocate;
        }

        if (session->bandwidth) {

            if (!validate_bandwith(session->bandwidth))
                goto error;

            if (!write_bandwith(session->bandwidth, ptr,
                                size - ((size_t)(ptr - string)), escaped, &ptr,
                                &no_space))
                goto reallocate;
        }

        if (!write_time(session, ptr, size - ((size_t)(ptr - string)), escaped,
                        &ptr, &no_space))
            goto reallocate;

        if (session->key) {

            if (!ov_sdp_is_key(session->key, strlen(session->key))) {
                ov_log_error("SDP session key - NOT an SDP key");
                goto error;
            }

            if (!write_line(ptr, size - ((size_t)(ptr - string)), escaped, &ptr,
                            'k', session->key, &no_space))
                goto reallocate;
        }

        if (session->attributes) {

            if (!validate_attributes_write(session->attributes))
                goto error;

            if (!write_attributes(session->attributes, ptr,
                                  size - ((size_t)(ptr - string)), escaped,
                                  &ptr, &no_space))
                goto reallocate;
        }

        if (session->description) {

            if (!validate_description_write(session->description))
                goto error;

            if (!write_description(session->description, ptr,
                                   size - ((size_t)(ptr - string)), escaped,
                                   &ptr, &no_space))
                goto reallocate;
        }

        break;
    reallocate:
        /* The buffer is doubled up to IMPL_MAX_STRING_SIZE. It grew by
         * 1024 bytes at most 100 times: a session of more than about
         * 100 KiB was parsed, but not written (nor copied). Only a write
         * which did not fit gets a larger buffer, anything else would
         * fail with any size. */

        if (!no_space) {
            ov_log_error("SDP session - write failed, not for its size");
            goto error;
        }

        if (size >= IMPL_MAX_STRING_SIZE)
            goto error;

        string = ov_sdp_string_free_wiped(string, size);
        size = size * 2;
        string = calloc(size, sizeof(char));
        if (!string)
            goto error;
    }

    return string;
error:
    string = ov_sdp_string_free_wiped(string, size);
    return NULL;
}
