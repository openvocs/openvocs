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
        @file           ov_log_value.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_log_value.h"

#include <stdio.h>
#include <string.h>

/* Numbers up to here are exact in JSON */
#define NUMBER_MAX ((uint64_t)1 << 53)

/* Keys of a message, in the order they are written */
static const struct {

    const char *key;
    bool number;

} g_keys[] = {{"uuid", false},        {"time", false},     {"host", false},
              {"application", false}, {"pid", true},       {"level", false},
              {"file", false},        {"function", false}, {"line", true},
              {"message", false}};

#define KEYS (sizeof(g_keys) / sizeof(g_keys[0]))

/*----------------------------------------------------------------------------*/

static bool set(ov_value *object, const char *key, ov_value *val) {

    if (val && ov_value_object_set(object, key, val)) return true;

    ov_value_free(val);
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *from_entry(const ov_log_entry *entry) {

    ov_value *out = ov_value_object();

    if (out && set(out, "uuid", ov_value_string(entry->uuid)) &&
        set(out, "time", ov_value_string(entry->time)) &&
        set(out, "host", ov_value_string(entry->host)) &&
        set(out, "application", ov_value_string(entry->application)) &&
        set(out, "pid", ov_value_number((double)entry->pid)) &&
        set(out, "level",
            ov_value_string(ov_log_level_to_string(entry->level))) &&
        set(out, "file", ov_value_string(entry->file)) &&
        set(out, "function", ov_value_string(entry->function)) &&
        set(out, "line", ov_value_number((double)entry->line)) &&
        set(out, "message", ov_value_string(entry->message)) &&
        ((0 == entry->origin[0]) ||
         set(out, "origin", ov_value_string(entry->origin))))
        return out;

    return ov_value_free(out);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_log_value_from_entries(const ov_log_entry *list) {

    ov_value *out = ov_value_array();

    for (; out && list; list = list->next) {

        ov_value *entry = from_entry(list);

        if (!entry || !ov_value_array_push(out, entry)) {
            ov_value_free(entry);
            out = ov_value_free(out);
        }
    }

    return out;
}

/*----------------------------------------------------------------------------*/

/* 8-4-4-4-12 hexadecimal digits */
static bool is_uuid(const char *string) {

    if (!string || (36 != strlen(string))) return false;

    for (size_t i = 0; i < 36; i++) {

        bool dash = (8 == i) || (13 == i) || (18 == i) || (23 == i);
        const char *valid = dash ? "-" : "0123456789abcdefABCDEF";
        if (!strchr(valid, string[i])) return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static const char *string_of(const ov_value *message, const char *key) {

    return ov_value_get_string(ov_value_object_get(message, key));
}

/*----------------------------------------------------------------------------*/

ov_value *ov_log_value_check(const ov_value *value) {

    const char *host = string_of(value, "host");
    const char *time = string_of(value, "time");
    const char *origin = string_of(value, "origin");

    if (!is_uuid(string_of(value, "uuid")) ||
        (OV_LOG_INVALID ==
         ov_log_level_from_string(string_of(value, "level"))) ||
        !host || (0 == host[0]) || !time || (0 == time[0]) ||
        (sizeof(((ov_log_entry *)0)->time) <= strlen(time)) ||
        !(0 < ov_value_get_number(ov_value_object_get(value, "pid"))))
        return NULL;

    ov_value *out = ov_value_object();

    for (size_t i = 0; out && (i < KEYS); i++) {

        const ov_value *from = ov_value_object_get(value, g_keys[i].key);
        uint64_t number = 0;
        bool ok = false;

        const char *string = ov_value_get_string(from);

        if (!g_keys[i].number)
            ok = string && set(out, g_keys[i].key, ov_value_string(string));
        else if (ov_value_get_uint64(from, NUMBER_MAX, &number))
            ok = set(out, g_keys[i].key, ov_value_number((double)number));

        if (!ok) out = ov_value_free(out);
    }

    if (out && origin && !set(out, "origin", ov_value_string(origin)))
        out = ov_value_free(out);

    return out;
}

/*----------------------------------------------------------------------------*/

/* 0 for what is no integer up to NUMBER_MAX: a cast of it is not defined */
static uint64_t number_of(const ov_value *message, const char *key) {

    uint64_t number = 0;

    return ov_value_get_uint64(ov_value_object_get(message, key), NUMBER_MAX,
                               &number)
               ? number
               : 0;
}

/*----------------------------------------------------------------------------*/

bool ov_log_value_forward(const ov_value *message, const char *origin) {

    const char *uuid = string_of(message, "uuid");
    const char *time = string_of(message, "time");

    if (!uuid || !time) return false;

    ov_log_entry entry = {
        .pid = (int64_t)number_of(message, "pid"),
        .application = string_of(message, "application"),
        .host = string_of(message, "host"),
        .level = ov_log_level_from_string(string_of(message, "level")),
        .file = string_of(message, "file"),
        .function = string_of(message, "function"),
        .line = (size_t)number_of(message, "line"),
        .message = string_of(message, "message"),
        .origin = origin};

    snprintf(entry.uuid, sizeof(entry.uuid), "%s", uuid);
    snprintf(entry.time, sizeof(entry.time), "%s", time);

    return ov_log_forward_add(&entry);
}
