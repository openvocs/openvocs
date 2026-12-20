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
        @file           ov_value_io_json_buffer.c
        @author         Markus Töpfer

        @date           2026-12-09

        ------------------------------------------------------------------------
*/
#include "../include/ov_value_io_json_buffer.h"
#include <ov_base/ov_utils.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_dict.h>
#include <ov_log/ov_log.h>

#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define OV_VALUE_IO_JSON_BUFFER_MAGIC_BYTES 0x7642

/* A node is not expected to be shorter, e.g. "role1":true, */
#define BYTES_PER_NODE 8
#define STREAM_MAX_AUTO_NODES 1000000u

struct ov_value_io_json_buffer {

    uint16_t magic_bytes;
    ov_value_io_json_buffer_config config;
    ov_dict *dict;
};

/*----------------------------------------------------------------------------*/

struct ov_value_json_stream {

    ov_value_json_stream_config config;

    uint8_t *data;
    size_t len;
    size_t cap;

    size_t scan_pos;
    size_t start_pos;
    bool in_value;
    ov_value_json_framer framer;

    bool in_push;
    bool freed;
};

/*----------------------------------------------------------------------------*/

static void stream_free_now(ov_value_json_stream *self) {

    if (!self)
        return;

    if (self->data) {
        if (self->config.wipe_on_clear && (self->cap > 0))
            ov_arch_explicit_bzero(self->data, self->cap);
        free(self->data);
        self->data = NULL;
    }

    free(self);
}

/*----------------------------------------------------------------------------*/

ov_value_json_stream *
ov_value_json_stream_create(ov_value_json_stream_config config) {

    ov_value_json_stream *self = calloc(1, sizeof(ov_value_json_stream));
    if (!self)
        return NULL;

    self->config = config;
    if (0 == self->config.max_bytes)
        self->config.max_bytes = OV_VALUE_IO_JSON_BUFFER_DEFAULT_MAX_BYTES;

    return self;
}

/*----------------------------------------------------------------------------*/

ov_value_json_stream *ov_value_json_stream_free(ov_value_json_stream *self) {

    if (!self)
        return NULL;

    if (self->in_push) {
        self->freed = true;
        return NULL;
    }

    stream_free_now(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* What a stream keeps allocated between messages. One large message grew
 * the buffer of its connection for good: up to max_bytes (64 MiB by default)
 * for each connection which ever sent one. */
#define STREAM_KEEP_BYTES ((size_t)64 * 1024)

static void stream_shrink(ov_value_json_stream *self) {

    if (!self->data || (self->cap <= STREAM_KEEP_BYTES) ||
        (self->len > STREAM_KEEP_BYTES / 2))
        return;

    uint8_t *small = NULL;

    if (self->len > 0) {

        // the start of the next message is kept
        small = malloc(STREAM_KEEP_BYTES);
        if (!small)
            return;

        memcpy(small, self->data, self->len);
    }

    if (self->config.wipe_on_clear)
        ov_arch_explicit_bzero(self->data, self->cap);

    free(self->data);

    self->data = small;
    self->cap = small ? STREAM_KEEP_BYTES : 0;
}

/*----------------------------------------------------------------------------*/

void ov_value_json_stream_reset(ov_value_json_stream *self) {

    if (!self)
        return;

    if (self->data && self->config.wipe_on_clear && (self->len > 0))
        ov_arch_explicit_bzero(self->data, self->len);

    self->len = 0;
    self->scan_pos = 0;
    self->start_pos = 0;
    self->in_value = false;
    self->framer = (ov_value_json_framer){0};

    /* Not within a push: its loop still reads the buffer, and it shrinks
     * the buffer itself when it is done. */
    if (!self->in_push)
        stream_shrink(self);
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

size_t ov_value_json_stream_pending(const ov_value_json_stream *self) {

    return self ? self->len : 0;
}

/*----------------------------------------------------------------------------*/

const ov_value_json_framer *
ov_value_json_stream_framer(const ov_value_json_stream *self) {

    return self ? &self->framer : NULL;
}

/*----------------------------------------------------------------------------*/

static bool is_json_ws(uint8_t c);

ov_value_json_stream_status
ov_value_json_stream_push(ov_value_json_stream *self, const uint8_t *data,
                          size_t len, ov_value_json_stream_cb on_value,
                          void *userdata) {

    if (!self || !on_value || (!data && (len > 0)) || self->in_push)
        return OV_VALUE_JSON_STREAM_ERROR;

    if (0 == len)
        return OV_VALUE_JSON_STREAM_OK;

    if ((len > self->config.max_bytes) ||
        (self->len > self->config.max_bytes - len)) {
        ov_value_json_stream_reset(self);
        return OV_VALUE_JSON_STREAM_OVERFLOW;
    }

    size_t needed = self->len + len;
    if (needed > self->cap) {
        size_t new_cap = self->cap ? self->cap : 4096;
        while (new_cap < needed) {
            if (new_cap > self->config.max_bytes / 2) {
                new_cap = self->config.max_bytes;
                break;
            }
            new_cap *= 2;
        }
        if (new_cap < needed)
            new_cap = needed;

        uint8_t *new_data = malloc(new_cap);
        if (!new_data) {
            ov_value_json_stream_reset(self);
            return OV_VALUE_JSON_STREAM_ERROR;
        }
        if (self->data) {
            if (self->len > 0)
                memcpy(new_data, self->data, self->len);
            if (self->config.wipe_on_clear && (self->cap > 0))
                ov_arch_explicit_bzero(self->data, self->cap);
            free(self->data);
        }
        self->data = new_data;
        self->cap = new_cap;
    }

    memcpy(self->data + self->len, data, len);
    self->len += len;

    ov_value_config vcfg = ov_value_config_default();
    vcfg.limits.max_input_size = self->config.max_bytes;

    /* Who accepts large messages gets them: with the default number of nodes
     * a message of 2 MB (1000 roles and loops) was refused, whatever
     * max_bytes was. Cap auto-scaling to STREAM_MAX_AUTO_NODES so huge
     * max_bytes values cannot induce multi-million-node allocations. */
    size_t scaled_nodes = self->config.max_bytes / BYTES_PER_NODE;
    if (scaled_nodes > STREAM_MAX_AUTO_NODES)
        scaled_nodes = STREAM_MAX_AUTO_NODES;
    if (vcfg.limits.max_nodes < scaled_nodes)
        vcfg.limits.max_nodes = scaled_nodes;

    bool objects_only = (OV_VALUE_JSON_STREAM_OBJECTS == self->config.mode);
    ov_value_json_stream_status result = OV_VALUE_JSON_STREAM_OK;

    self->in_push = true;

    while (self->scan_pos < self->len) {

        if (!self->in_value) {

            uint8_t c = self->data[self->scan_pos];

            if (is_json_ws(c)) {
                self->scan_pos++;
                continue;
            }

            if ((OV_VALUE_JSON_STREAM_OBJECTS == self->config.mode) &&
                ('{' != c)) {
                result = OV_VALUE_JSON_STREAM_INVALID;
                break;
            }

            if ((OV_VALUE_JSON_STREAM_CONTAINERS == self->config.mode) &&
                ('{' != c) && ('[' != c)) {
                result = OV_VALUE_JSON_STREAM_INVALID;
                break;
            }

            self->in_value = true;
            self->start_pos = self->scan_pos;
            self->framer = (ov_value_json_framer){0};
        }

        size_t vlen = 0;
        ov_value_json_frame_status st = ov_value_json_frame_resume(
            &self->framer, self->data + self->start_pos,
            self->len - self->start_pos, objects_only, &vlen);

        if (OV_VALUE_JSON_FRAME_INCOMPLETE == st) {
            self->scan_pos = self->len;
            break;
        }

        if (OV_VALUE_JSON_FRAME_INVALID == st) {
            result = OV_VALUE_JSON_STREAM_INVALID;
            break;
        }

        ov_value *val = ov_value_json_parse(
            (const char *)(self->data + self->start_pos), vlen, vcfg, NULL);
        if (!val) {
            result = OV_VALUE_JSON_STREAM_INVALID;
            break;
        }

        if ((OV_VALUE_JSON_STREAM_OBJECTS == self->config.mode) &&
            !ov_value_is_object(val)) {
            ov_value_free(val);
            result = OV_VALUE_JSON_STREAM_INVALID;
            break;
        }

        if ((OV_VALUE_JSON_STREAM_CONTAINERS == self->config.mode) &&
            !ov_value_is_object(val) && !ov_value_is_array(val)) {
            ov_value_free(val);
            result = OV_VALUE_JSON_STREAM_INVALID;
            break;
        }

        self->in_value = false;
        self->scan_pos = self->start_pos + vlen;
        self->start_pos = self->scan_pos;

        bool cont = on_value(userdata, val);

        if (self->freed) {
            self->in_push = false;
            stream_free_now(self);
            return OV_VALUE_JSON_STREAM_STOPPED;
        }

        if (!cont) {
            result = OV_VALUE_JSON_STREAM_STOPPED;
            break;
        }
    }

    self->in_push = false;

    if (OV_VALUE_JSON_STREAM_OK != result) {
        ov_value_json_stream_reset(self);
        return result;
    }

    size_t consumed = self->in_value ? self->start_pos : self->scan_pos;
    if (consumed > 0) {
        size_t rem = self->len - consumed;
        if (rem > 0)
            memmove(self->data, self->data + consumed, rem);
        if (self->config.wipe_on_clear)
            ov_arch_explicit_bzero(self->data + rem, consumed);
        self->len = rem;
        self->scan_pos -= consumed;
        self->start_pos = 0;
    }

    stream_shrink(self);

    return OV_VALUE_JSON_STREAM_OK;
}

/*----------------------------------------------------------------------------*/

typedef struct BufferEntry {

    ov_value_json_stream *stream;

} BufferEntry;

/*----------------------------------------------------------------------------*/

static void *buffer_entry_free(void *ptr) {

    BufferEntry *entry = ptr;
    if (!entry)
        return NULL;

    entry->stream = ov_value_json_stream_free(entry->stream);
    free(entry);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value_io_json_buffer *ov_value_io_json_buffer_cast(const void *self) {

    if (!self)
        return NULL;

    if (ov_magic_u16(self) == OV_VALUE_IO_JSON_BUFFER_MAGIC_BYTES)
        return (ov_value_io_json_buffer *)self;

    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value_io_json_buffer *
ov_value_io_json_buffer_create(ov_value_io_json_buffer_config config) {

    if (!config.callback.success) {
        ov_log_error("ov_value_io_json_buffer requires a success callback");
        return NULL;
    }

    ov_value_io_json_buffer *self = calloc(1, sizeof(ov_value_io_json_buffer));
    if (!self)
        return NULL;

    self->magic_bytes = OV_VALUE_IO_JSON_BUFFER_MAGIC_BYTES;
    self->config = config;

    if (0 == self->config.max_bytes)
        self->config.max_bytes = OV_VALUE_IO_JSON_BUFFER_DEFAULT_MAX_BYTES;

    ov_dict_config dcfg = ov_dict_intptr_key_config(255);
    dcfg.value.data_function.free = buffer_entry_free;

    self->dict = ov_dict_create(dcfg);
    if (!self->dict) {
        free(self);
        return NULL;
    }

    return self;
}

/*----------------------------------------------------------------------------*/

ov_value_io_json_buffer *ov_value_io_json_buffer_free(ov_value_io_json_buffer *self) {

    if (!ov_value_io_json_buffer_cast(self))
        return self;

    self->dict = ov_dict_free(self->dict);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool is_json_ws(uint8_t c) {
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n');
}

/*----------------------------------------------------------------------------*/

static ov_value_json_frame_status frame_literal(const uint8_t *data, size_t len,
                                                const char *lit,
                                                size_t *out_end) {

    size_t n = strlen(lit);
    for (size_t i = 0; i < len && i < n; i++) {
        if (data[i] != (uint8_t)lit[i])
            return OV_VALUE_JSON_FRAME_INVALID;
    }
    if (len < n)
        return OV_VALUE_JSON_FRAME_INCOMPLETE;
    *out_end = n;
    return OV_VALUE_JSON_FRAME_COMPLETE;
}

/*----------------------------------------------------------------------------*/

static ov_value_json_frame_status frame_done(ov_value_json_framer *state,
                                             ov_value_json_frame_status st) {

    if (OV_VALUE_JSON_FRAME_INCOMPLETE != st)
        *state = (ov_value_json_framer){0};
    return st;
}

/*----------------------------------------------------------------------------*/

ov_value_json_frame_status
ov_value_json_frame_resume(ov_value_json_framer *state, const uint8_t *data,
                           size_t len, bool objects_only, size_t *out_end) {

    if (!state || !data || len == 0 || !out_end)
        return OV_VALUE_JSON_FRAME_INCOMPLETE;

    /* data shrank: not the value scanned before, start over */
    if (state->pos > len)
        *state = (ov_value_json_framer){0};

    uint8_t first = data[0];

    if (objects_only && first != '{')
        return frame_done(state, OV_VALUE_JSON_FRAME_INVALID);

    if (first == '{' || first == '[') {

        for (size_t i = state->pos; i < len; i++) {
            uint8_t c = data[i];

            if (state->in_string) {
                if (state->escape) {
                    state->escape = false;
                } else if (c == '\\') {
                    state->escape = true;
                } else if (c == '"') {
                    state->in_string = false;
                } else if (c < 0x20) {
                    return frame_done(state, OV_VALUE_JSON_FRAME_INVALID);
                }
                continue;
            }

            if (c == '"') {
                state->in_string = true;
            } else if (c == '{' || c == '[') {
                state->depth++;
                if (state->depth > OV_VALUE_DEFAULT_MAX_DEPTH)
                    return frame_done(state, OV_VALUE_JSON_FRAME_INVALID);
            } else if (c == '}' || c == ']') {
                if (state->depth == 0)
                    return frame_done(state, OV_VALUE_JSON_FRAME_INVALID);
                state->depth--;
                if (state->depth == 0) {
                    *out_end = i + 1;
                    return frame_done(state, OV_VALUE_JSON_FRAME_COMPLETE);
                }
            }
        }

        state->pos = len;
        return OV_VALUE_JSON_FRAME_INCOMPLETE;
    }

    if (first == '"') {
        size_t i = state->pos > 1 ? state->pos : 1;
        for (; i < len; i++) {
            uint8_t c = data[i];
            if (state->escape) {
                state->escape = false;
            } else if (c == '\\') {
                state->escape = true;
            } else if (c == '"') {
                *out_end = i + 1;
                return frame_done(state, OV_VALUE_JSON_FRAME_COMPLETE);
            } else if (c < 0x20) {
                return frame_done(state, OV_VALUE_JSON_FRAME_INVALID);
            }
        }
        state->pos = len;
        return OV_VALUE_JSON_FRAME_INCOMPLETE;
    }

    /* literals are at most 5 bytes: scanned from the start */
    if (first == 't')
        return frame_done(state, frame_literal(data, len, "true", out_end));
    if (first == 'f')
        return frame_done(state, frame_literal(data, len, "false", out_end));
    if (first == 'n')
        return frame_done(state, frame_literal(data, len, "null", out_end));

    if (first == '-' || (first >= '0' && first <= '9')) {
        for (size_t i = state->pos; i < len; i++) {
            uint8_t c = data[i];
            if (!((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' ||
                  c == 'e' || c == 'E')) {
                *out_end = i;
                return frame_done(state, OV_VALUE_JSON_FRAME_COMPLETE);
            }
        }
        /* Number continues to end of chunk: wait for a delimiter */
        state->pos = len;
        return OV_VALUE_JSON_FRAME_INCOMPLETE;
    }

    return frame_done(state, OV_VALUE_JSON_FRAME_INVALID);
}

/*----------------------------------------------------------------------------*/

ov_value_json_frame_status ov_value_json_frame(const uint8_t *data, size_t len,
                                               bool objects_only,
                                               size_t *out_end) {

    ov_value_json_framer state = {0};
    return ov_value_json_frame_resume(&state, data, len, objects_only,
                                      out_end);
}

/*----------------------------------------------------------------------------*/

bool ov_value_io_json_buffer_drop(ov_value_io_json_buffer *self, int socket) {

    if (!ov_value_io_json_buffer_cast(self) || socket < 0)
        return false;

    intptr_t key = socket;
    return ov_dict_del(self->dict, (void *)key);
}

/*----------------------------------------------------------------------------*/

typedef struct io_buf_dispatch {
    ov_value_io_json_buffer *self;
    int socket;
} io_buf_dispatch;

static bool io_buf_on_value(void *userdata, ov_value *val) {

    io_buf_dispatch *d = userdata;
    d->self->config.callback.success(d->self->config.callback.userdata,
                                     d->socket, val);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_value_io_json_buffer_push(ov_value_io_json_buffer *self, int socket,
                             const ov_memory_pointer content) {

    if (!ov_value_io_json_buffer_cast(self) || socket < 0)
        return false;

    if (!content.start || content.length == 0)
        return false;

    intptr_t key = socket;
    BufferEntry *entry = ov_dict_get(self->dict, (void *)key);

    if (!entry) {
        entry = calloc(1, sizeof(BufferEntry));
        if (!entry)
            return false;

        entry->stream = ov_value_json_stream_create(
            (ov_value_json_stream_config){
                .max_bytes = self->config.max_bytes,
                .mode = self->config.objects_only
                            ? OV_VALUE_JSON_STREAM_OBJECTS
                            : OV_VALUE_JSON_STREAM_ANY,
                .wipe_on_clear = true,
            });
        if (!entry->stream) {
            free(entry);
            return false;
        }

        if (!ov_dict_set(self->dict, (void *)key, entry, NULL)) {
            buffer_entry_free(entry);
            return false;
        }
    }

    io_buf_dispatch dispatch = {.self = self, .socket = socket};
    ov_value_json_stream_status st = ov_value_json_stream_push(
        entry->stream, content.start, content.length, io_buf_on_value,
        &dispatch);

    if (OV_VALUE_JSON_STREAM_OK == st || OV_VALUE_JSON_STREAM_STOPPED == st)
        return true;

    if (self->config.debug) {
        if (OV_VALUE_JSON_STREAM_OVERFLOW == st)
            ov_log_debug("ov_value_io_json_buffer max_bytes exceeded at socket %i",
                         socket);
        else
            ov_log_debug("ov_value_io_json_buffer invalid JSON at socket %i",
                         socket);
    }

    ov_dict_del(self->dict, (void *)key);
    if (self->config.callback.failure)
        self->config.callback.failure(self->config.callback.userdata, socket);
    return false;
}
