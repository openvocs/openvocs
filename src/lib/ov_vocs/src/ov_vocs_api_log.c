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
        @file           ov_vocs_api_log.c
        @author         Markus Töpfer

        @date           2026-12-13

        Log messages of the clients, forwarded to ov_cc.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_api_internal.h"

#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_net/ov_socket.h>
#include <ov_value/ov_log_value.h>

#include <math.h>

/* What a client may send. Its messages share the queue with the ones of this
 * process, and are stored by ov_cc: no client may fill either of them. The bytes
 * are far below what is sent to ov_cc (some 600 KB/s, see ov_core_client),
 * the queue has a share for all clients together, and ov_cc one of its files. */
#define MAX_MESSAGES 100     // of one event
#define MAX_TEXT 8192        // bytes of the message
#define MAX_NAME 255         // bytes of any other string
#define MAX_PER_WINDOW 1000  // messages of a connection within WINDOW_USEC
#define MAX_BYTES_PER_WINDOW (1024 * 1024)
#define WINDOW_USEC (10ULL * 1000 * 1000)
#define LOG_USER_FACTOR 4 // connections of a user which may use all of theirs
#define LOG_USERS_MAX 1024 // beyond, the ones whose window is over are forgotten

/*----------------------------------------------------------------------------*/

static bool is_short(const ov_value *message, const char *key, size_t max) {

    const char *string =
        ov_value_get_string(ov_value_object_get(message, key));

    return string && (max >= strlen(string));
}

/*----------------------------------------------------------------------------*/

/* A connection is the one of a client with one host and pid: it cannot spread
 * its messages over any number of stores of ov_cc. */
static bool is_same_process(Conn *conn, const ov_value *message) {

    const char *host =
        ov_value_get_string(ov_value_object_get(message, "host"));
    double pid = ov_value_get_number(ov_value_object_get(message, "pid"));
    if (!host || !isfinite(pid)) return false;

    if (!conn->log.host) {
        conn->log.host = ov_string_dup(host);
        conn->log.pid = pid;
    }

    return conn->log.host && (0 == strcmp(conn->log.host, host)) &&
           !(conn->log.pid < pid) && !(conn->log.pid > pid);
}

/*----------------------------------------------------------------------------*/

static size_t text_bytes(const ov_value *message) {

    const char *keys[] = {"message", "host", "application", "file",
                          "function"};
    size_t bytes = 0;

    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        bytes += strlen(
            ov_value_get_string(ov_value_object_get(message, keys[i])));

    return bytes;
}

/*----------------------------------------------------------------------------*/

/* Copy of the messages, NULL if one of them is not valid
 *
 * @param bytes  set to the ones of their strings */
static ov_value *check_messages(Conn *conn, const ov_value *messages,
                                size_t *bytes) {

    const size_t count = ov_value_array_count(messages);
    ov_value *out = ov_value_array();

    for (size_t i = 0; out && (i < count); i++) {

        ov_value *message =
            ov_log_value_check(ov_value_array_get(messages, i));

        if (!message || !is_short(message, "message", MAX_TEXT) ||
            !is_short(message, "host", MAX_NAME) ||
            !is_short(message, "application", MAX_NAME) ||
            !is_short(message, "file", MAX_NAME) ||
            !is_short(message, "function", MAX_NAME) ||
            !is_same_process(conn, message) ||
            !ov_value_array_push(out, message)) {

            ov_value_free(message);
            out = ov_value_free(out);

        } else {

            *bytes += text_bytes(message);
        }
    }

    return out;
}

/*----------------------------------------------------------------------------*/

static bool log_window_over(uint64_t start, uint64_t now) {

    // (the clock may be set back)
    return (now < start) || (now - start >= WINDOW_USEC);
}

/*----------------------------------------------------------------------------*/

struct forget_log_windows {
    uint64_t now;
    ov_list *over;
};

static bool add_log_window_over(const void *key, void *value, void *data) {

    struct forget_log_windows *f = data;
    if (!key || !log_window_over(((LogWindow *)value)->start, f->now)) return true;
    return ov_list_push(f->over, (void *)key);
}

static void forget_log_users(ov_vocs_api *self, uint64_t now) {

    struct forget_log_windows f = {
        .now = now, .over = ov_linked_list_create((ov_list_config){0})};
    if (!f.over) return;

    ov_dict_for_each(self->logs, &f, add_log_window_over);

    // (the keys are of the dict: deleted by a copy)
    void *key = NULL;
    while (NULL != (key = ov_list_pop(f.over))) {
        char *copy = ov_string_dup(key);
        if (copy) ov_dict_del(self->logs, copy);
        free(copy);
    }

    ov_list_free(f.over);
}

/*----------------------------------------------------------------------------*/

/* The window of the user of a connection, NULL without memory, or if there are
 * LOG_USERS_MAX of others which are not over */
static LogWindow *log_window_of_user(ov_vocs_api *self, const Conn *conn,
                                 uint64_t now) {

    LogWindow *window = ov_dict_get(self->logs, conn->user);

    if (!window) {

        if (ov_dict_count(self->logs) >= LOG_USERS_MAX) forget_log_users(self, now);
        if (ov_dict_count(self->logs) >= LOG_USERS_MAX) return NULL;

        window = calloc(1, sizeof(LogWindow));
        if (!window) return NULL;

        window->start = now;
        if (!ov_vocs_api_i_set_by_string(self->logs, conn->user, window)) {
            free(window);
            return NULL;
        }
    }

    if (log_window_over(window->start, now)) *window = (LogWindow){.start = now};
    return window;
}

/*----------------------------------------------------------------------------*/

/* A connection has its limit, and all of a user together theirs: with many of
 * them, or a new one each time, a user could fill the share of the clients */
static bool is_allowed(ov_vocs_api *self, Conn *conn, size_t count,
                       size_t bytes) {

    const uint64_t now = ov_time_get_current_time_usecs();

    if (log_window_over(conn->log.start, now)) {
        conn->log.start = now;
        conn->log.count = 0;
        conn->log.bytes = 0;
    }

    LogWindow *user = log_window_of_user(self, conn, now);
    if (!user) return false;

    if ((MAX_PER_WINDOW < conn->log.count + count) ||
        (MAX_BYTES_PER_WINDOW < conn->log.bytes + bytes) ||
        (LOG_USER_FACTOR * MAX_PER_WINDOW < user->count + count) ||
        (LOG_USER_FACTOR * MAX_BYTES_PER_WINDOW < user->bytes + bytes))
        return false;

    conn->log.count += count;
    conn->log.bytes += bytes;
    user->count += count;
    user->bytes += bytes;
    return true;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_vocs_api_i_event_log(ov_vocs_api *self, Conn *conn,
                                 const ov_value *input, ov_value **out) {

    UNUSED(out);

    const ov_value *list =
        ov_value_object_get(ov_value_api_get_parameter(input), "messages");
    const size_t count = ov_value_array_count(list);

    if (!ov_value_is_array(list) || (MAX_MESSAGES < count))
        return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!ov_log_forward_is_started()) return OV_ERROR_CODE_NOT_ENABLED_ERROR;

    // all of them or none: the client may send them again
    size_t bytes = 0;
    ov_value *messages = check_messages(conn, list, &bytes);
    if (!messages) return OV_ERROR_CODE_PARAMETER_ERROR;

    if (!is_allowed(self, conn, count, bytes)) {
        ov_value_free(messages);
        return OV_ERROR_CODE_MAX_ERROR;
    }

    /* Host and pid are what the client claims: who it is, and where it is
     * connected from, is told by us. */
    ov_socket_data remote = {0};
    char address[OV_HOST_NAME_MAX + 10] = {0};
    char origin[OV_HOST_NAME_MAX + 300] = {0};

    ov_socket_get_data(conn->socket, NULL, &remote);
    ov_socket_data_to_string(address, sizeof(address), &remote);
    snprintf(origin, sizeof(origin), "%s@%s", conn->user, address);

    /* Fails if the clients have their share of the queue already.
     * After an error the client may send all of them again: the ones taken
     * arrive twice then, with the same uuid (as after a lost connection) */
    bool ok = true;
    for (size_t i = 0; ok && (i < count); i++)
        ok = ov_log_value_forward(ov_value_array_get(messages, i), origin);

    ov_value_free(messages);
    return ok ? 0 : OV_ERROR_CODE_PROCESSING_ERROR;
}
