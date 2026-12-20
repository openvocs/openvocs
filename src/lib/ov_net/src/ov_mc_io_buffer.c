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
        @file           ov_mc_io_buffer.c
        @author         Töpfer, Markus

        @date           2026-03-10


        ------------------------------------------------------------------------
*/
#include "../include/ov_mc_io_buffer.h"

#include <ov_base/ov_dict.h>
#include <ov_base/ov_string.h>

#include <ov_base/ov_utils.h>
#include <ov_value/ov_value_io_json_buffer.h>

// not the one of ov_value_io_json_buffer, whose cast accepted these objects
#define OV_MC_IO_BUFFER_MAGIC_BYTE 0x7533

/*----------------------------------------------------------------------------*/

typedef struct McEntry McEntry;

struct ov_mc_io_buffer {

    uint16_t magic_byte;
    ov_mc_io_buffer_config config;
    ov_dict *dict;

    /* Doubly-linked LRU of active sender entries (head = newest, tail = oldest) */
    McEntry *lru_head;
    McEntry *lru_tail;
    size_t entry_count;
};

/*----------------------------------------------------------------------------*/

/* Buffered input of one remote via ov_value_json_stream */
struct McEntry {

    ov_mc_io_buffer *owner;
    char *key;

    ov_value_json_stream *stream;

    McEntry *lru_prev;
    McEntry *lru_next;

    /* A success callback may drop the remote: the entry is then only
     * marked and freed by the push which called the callback */
    bool in_callback;
    bool dropped;
};

static void lru_unlink(ov_mc_io_buffer *self, McEntry *entry) {

    if (!self || !entry)
        return;

    if (entry->lru_prev)
        entry->lru_prev->lru_next = entry->lru_next;
    else if (self->lru_head == entry)
        self->lru_head = entry->lru_next;

    if (entry->lru_next)
        entry->lru_next->lru_prev = entry->lru_prev;
    else if (self->lru_tail == entry)
        self->lru_tail = entry->lru_prev;

    entry->lru_prev = NULL;
    entry->lru_next = NULL;
}

static void lru_push_front(ov_mc_io_buffer *self, McEntry *entry) {

    if (!self || !entry)
        return;

    entry->lru_prev = NULL;
    entry->lru_next = self->lru_head;

    if (self->lru_head)
        self->lru_head->lru_prev = entry;
    else
        self->lru_tail = entry;

    self->lru_head = entry;
}

static void lru_touch(ov_mc_io_buffer *self, McEntry *entry) {

    if (!self || !entry || self->lru_head == entry)
        return;

    lru_unlink(self, entry);
    lru_push_front(self, entry);
}

static void *mc_entry_free(void *data) {

    McEntry *entry = data;
    if (!entry)
        return NULL;

    if (entry->owner) {
        lru_unlink(entry->owner, entry);
        if (entry->owner->entry_count > 0)
            entry->owner->entry_count--;
        entry->owner = NULL;
    }

    if (entry->in_callback) {
        entry->dropped = true;
        entry->stream = ov_value_json_stream_free(entry->stream);
        return NULL;
    }

    entry->key = ov_free(entry->key);
    entry->stream = ov_value_json_stream_free(entry->stream);
    free(entry);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mc_io_buffer *ov_mc_io_buffer_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) == OV_MC_IO_BUFFER_MAGIC_BYTE)
        return (ov_mc_io_buffer *)data;

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mc_io_buffer *ov_mc_io_buffer_create(ov_mc_io_buffer_config config) {

    if (!config.callback.success)
        return NULL;

    ov_mc_io_buffer *self = calloc(1, sizeof(ov_mc_io_buffer));
    if (!self)
        goto error;

    self->magic_byte = OV_MC_IO_BUFFER_MAGIC_BYTE;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = mc_entry_free;

    self->dict = ov_dict_create(d_config);
    self->config = config;

    if (!self->dict)
        goto error;

    return self;
error:
    return ov_mc_io_buffer_free(self);
};

/*----------------------------------------------------------------------------*/

ov_mc_io_buffer *ov_mc_io_buffer_free(ov_mc_io_buffer *self) {

    if (!self)
        return NULL;

    self->dict = ov_dict_free(self->dict);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_mc_io_buffer_drop(ov_mc_io_buffer *self, ov_socket_data remote) {

    if (!self || !self->dict)
        return false;

    char buffer[1024] = {0};
    snprintf(buffer, 1024, "%s:%i", remote.host, remote.port);

    return ov_dict_del(self->dict, (void *)buffer);
}

/*----------------------------------------------------------------------------*/

typedef struct mc_stream_dispatch {
    ov_mc_io_buffer *self;
    McEntry *entry;
    ov_socket_data remote;
} mc_stream_dispatch;

static bool mc_on_value(void *userdata, ov_value *value) {

    mc_stream_dispatch *d = userdata;
    d->self->config.callback.success(d->self->config.callback.userdata,
                                     d->remote, value);
    return !d->entry->dropped;
}

/*----------------------------------------------------------------------------*/

bool ov_mc_io_buffer_push(ov_mc_io_buffer *self, ov_socket_data remote,
                            const ov_memory_pointer input) {

    char key[1024] = {0};
    snprintf(key, 1024, "%s:%i", remote.host, remote.port);

    if (!self || !self->dict || !input.start || (input.length == 0))
        goto error;

    McEntry *entry = ov_dict_get(self->dict, (void *)key);

    // its stream is parsed by the push which called the callback
    if (entry && entry->in_callback) {
        ov_log_error("input of %s pushed within its own callback - ignored",
                     key);
        return false;
    }

    if (!entry) {

        size_t max_entries = self->config.max_entries;
        if (0 == max_entries)
            max_entries = OV_MC_IO_BUFFER_DEFAULT_MAX_ENTRIES;

        while (self->entry_count >= max_entries && self->lru_tail) {
            McEntry *victim = self->lru_tail;
            if (!victim->key || !ov_dict_del(self->dict, victim->key))
                break;
        }

        size_t max_bytes = self->config.max_bytes;
        if (0 == max_bytes)
            max_bytes = OV_MC_IO_BUFFER_DEFAULT_MAX_BYTES;

        entry = calloc(1, sizeof(McEntry));
        char *dict_key = ov_string_dup(key);

        if (entry) {
            entry->stream = ov_value_json_stream_create(
                (ov_value_json_stream_config){
                    .max_bytes = max_bytes,
                    .mode = self->config.objects_only
                                ? OV_VALUE_JSON_STREAM_OBJECTS
                                : OV_VALUE_JSON_STREAM_ANY,
                    .wipe_on_clear = false,
                });
            entry->key = ov_string_dup(key);
        }

        if (!entry || !entry->stream || !entry->key || !dict_key ||
            !ov_dict_set(self->dict, dict_key, entry, NULL)) {
            entry = mc_entry_free(entry);
            dict_key = ov_free(dict_key);
            goto error;
        }

        entry->owner = self;
        lru_push_front(self, entry);
        self->entry_count++;

    } else {
        lru_touch(self, entry);
    }

    mc_stream_dispatch dispatch = {
        .self = self,
        .entry = entry,
        .remote = remote,
    };

    entry->in_callback = true;
    ov_value_json_stream_status st = ov_value_json_stream_push(
        entry->stream, input.start, input.length, mc_on_value, &dispatch);
    entry->in_callback = false;

    if (entry->dropped) {
        mc_entry_free(entry);
        return false;
    }

    if (OV_VALUE_JSON_STREAM_OK != st)
        goto mismatch;

    /* Nothing left of this remote: its entry is removed. Each remote
     * (host and port, the port of a sender changes) kept its key and an
     * empty buffer until the io buffer was freed. */
    if (0 == ov_value_json_stream_pending(entry->stream))
        ov_dict_del(self->dict, (void *)key);

    return true;

mismatch:

    // was the address of the function socket() as %i
    if (self->config.debug)
        ov_log_debug("Input not matching JSON at %s", key);

error:

    if (self) {
        void (*failure)(void *, ov_socket_data) = self->config.callback.failure;
        void *userdata = self->config.callback.userdata;

        ov_mc_io_buffer_drop(self, remote);

        if (failure)
            failure(userdata, remote);
    }

    return false;
}
