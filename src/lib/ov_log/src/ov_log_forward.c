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
        @file           ov_log_forward.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "ov_log_forward_internal.h"
#include "ov_log_format.h"

#include <ov_arch/ov_arch.h>

#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// getentropy
#include <sys/random.h>

#define NAME_MAX_BYTES 256

/* U+FFFD, in place of whatever is no UTF-8 */
#define REPLACEMENT "\xef\xbf\xbd"
#define REPLACEMENT_LENGTH 3

/*----------------------------------------------------------------------------*/

/* Messages are created and freed outside the lock, which is held for a few
 * pointers only. It is another one than the lock of ov_log, and nothing is
 * logged while it is held. */
static struct {

    pthread_mutex_t lock;

    char application[NAME_MAX_BYTES];
    char host[NAME_MAX_BYTES];

    ov_log_entry *first;
    ov_log_entry *last;
    size_t entries;
    size_t bytes;

    struct {
        size_t entries;
        size_t bytes;
    } others; // the ones with an origin, part of the above

    uint64_t lost; // since the last ones taken

} g_queue = {.lock = PTHREAD_MUTEX_INITIALIZER};

static atomic_bool g_started = false;
static atomic_int g_level = OV_LOG_DEV; // all
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static _Thread_local bool t_paused = false;

/*----------------------------------------------------------------------------*/

static void lock(void) { pthread_mutex_lock(&g_queue.lock); }

static void unlock(void) { pthread_mutex_unlock(&g_queue.lock); }

/* A fork while another thread logs must not leave the lock locked */
static void init_fork(void) { pthread_atfork(lock, unlock, unlock); }

/*
 *      ------------------------------------------------------------------------
 *
 *      ENTRY
 *
 *      ------------------------------------------------------------------------
 */

static bool set_uuid(char out[37]) {

    uint8_t b[16] = {0};

    if (0 != getentropy(b, sizeof(b))) {
        return false;
    }

    // RFC 9562: version 4, variant 10
    b[6] = (uint8_t)((b[6] & 0x0f) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);

    snprintf(out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
             "%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10],
             b[11], b[12], b[13], b[14], b[15]);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool set_time(char out[32]) {

    struct timespec now = {0};
    struct tm utc = {0};
    char seconds[24] = {0};

    if (0 != clock_gettime(CLOCK_REALTIME, &now)) {
        return false;
    }

    if ((0 == gmtime_r(&now.tv_sec, &utc)) ||
        (0 == strftime(seconds, sizeof(seconds), "%Y-%m-%dT%H:%M:%S", &utc))) {
        return false;
    }

    int written = snprintf(out, 32, "%s.%06uZ", seconds,
                           (unsigned)(now.tv_nsec / 1000) % 1000000);
    return (0 < written) && ((size_t)written < 32);
}

/*----------------------------------------------------------------------------*/

static bool is_control_seq(unsigned char const *s, size_t length) {

    if (1 == length) {
        return (s[0] < 0x20) || (0x7f == s[0]);
    }

    /* UTF-8 C1 control characters U+0080..U+009F (0xC2 0x80..0x9F) */
    if (2 == length) {
        return (0xc2 == s[0]) && (s[1] <= 0x9f);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Bytes of str as valid UTF-8, with the terminating 0. When sanitize_ctrl is
 * true, ASCII C0/DEL and UTF-8 C1 control sequences are replaced with U+FFFD.
 * Returns 0 on size_t overflow. */
static size_t utf8_size(char const *str, bool sanitize_ctrl) {

    size_t size = 1;

    while (0 != *str) {

        unsigned char const *us = (unsigned char const *)str;
        size_t length = ov_log_utf8_sequence_length(us);
        bool replace = (0 == length) ||
                       (sanitize_ctrl && is_control_seq(us, length));
        size_t add = replace ? REPLACEMENT_LENGTH : length;
        if (add > SIZE_MAX - size) {
            return 0;
        }
        size += add;
        str += (0 == length) ? 1 : length;
    }

    return size;
}

/*----------------------------------------------------------------------------*/

static bool add_size_checked(size_t *acc, size_t add) {

    if (add > SIZE_MAX - *acc) {
        return false;
    }

    *acc += add;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Validate fixed-size caller-provided header fields (uuid, time): must be
 * non-empty, NUL-terminated within max_size, valid UTF-8, and free of ASCII
 * C0/DEL and C1 control characters so remote callers cannot inject log lines. */
static bool is_safe_header_field(char const *field, size_t max_size) {

    if ((0 == field) || (0 == max_size) || (0 == field[0])) {
        return false;
    }

    size_t len = strnlen(field, max_size);
    if (len >= max_size) {
        return false;
    }

    for (size_t i = 0; i < len;) {
        unsigned char c = (unsigned char)field[i];
        if ((c < 0x20) || (0x7f == c)) {
            return false;
        }

        size_t seq = ov_log_utf8_sequence_length(
            (unsigned char const *)(field + i));
        if ((0 == seq) || (seq > len - i)) {
            return false;
        }

        /* Reject C1 control characters U+0080..U+009F (0xC2 0x80..0x9F) */
        if ((2 == seq) && (0xc2 == c) && ((unsigned char)field[i + 1] <= 0x9f)) {
            return false;
        }

        i += seq;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Copy str to *to, which is moved behind the copy */
static char const *utf8_copy(char **to, char const *str, bool sanitize_ctrl) {

    char const *copy = *to;
    char *out = *to;

    while (0 != *str) {

        unsigned char const *us = (unsigned char const *)str;
        size_t length = ov_log_utf8_sequence_length(us);

        if (0 == length) {
            memcpy(out, REPLACEMENT, REPLACEMENT_LENGTH);
            out += REPLACEMENT_LENGTH;
            ++str;
        } else if (sanitize_ctrl && is_control_seq(us, length)) {
            memcpy(out, REPLACEMENT, REPLACEMENT_LENGTH);
            out += REPLACEMENT_LENGTH;
            str += length;
        } else {
            memcpy(out, str, length);
            out += length;
            str += length;
        }
    }

    *out = 0;
    *to = out + 1;
    return copy;
}

/*----------------------------------------------------------------------------*/

static char const *or_empty(char const *str) { return (0 != str) ? str : ""; }

/*----------------------------------------------------------------------------*/

/* Copy from, with a new uuid and the current time unless it has both. The entry
 * and its strings are one allocation. */
static ov_log_entry *entry_create(ov_log_entry const *from) {

    if (((int)from->level < 0) || (OV_LOG_INVALID <= from->level)) {
        return 0;
    }

    char const *application = or_empty(from->application);
    char const *host = or_empty(from->host);
    char const *file = or_empty(from->file);
    char const *function = or_empty(from->function);
    char const *message = or_empty(from->message);
    char const *origin = or_empty(from->origin);

    size_t parts[6] = {
        utf8_size(application, true), utf8_size(host, true),
        utf8_size(file, true),        utf8_size(function, true),
        utf8_size(message, false),    utf8_size(origin, true),
    };

    size_t bytes = sizeof(ov_log_entry);
    for (size_t i = 0; i < 6; ++i) {
        if ((0 == parts[i]) || !add_size_checked(&bytes, parts[i])) {
            return 0;
        }
    }

    ov_log_entry *entry = calloc(1, bytes);

    if (0 == entry) {
        return 0;
    }

    memcpy(entry->uuid, from->uuid, sizeof(entry->uuid) - 1);
    memcpy(entry->time, from->time, sizeof(entry->time) - 1);

    if ((0 == entry->uuid[0]) && !set_uuid(entry->uuid)) {
        free(entry);
        return 0;
    }

    if ((0 == entry->time[0]) && !set_time(entry->time)) {
        free(entry);
        return 0;
    }

    char *strings = (char *)(entry + 1);

    entry->pid = from->pid;
    entry->application = utf8_copy(&strings, application, true);
    entry->host = utf8_copy(&strings, host, true);
    entry->level = from->level;
    entry->file = utf8_copy(&strings, file, true);
    entry->function = utf8_copy(&strings, function, true);
    entry->line = from->line;
    entry->message = utf8_copy(&strings, message, false);
    entry->origin = utf8_copy(&strings, origin, true);
    entry->bytes = bytes;

    return entry;
}

/*----------------------------------------------------------------------------*/

ov_log_entry *ov_log_entry_free(ov_log_entry *list) {

    while (0 != list) {

        ov_log_entry *next = list->next;
        free(list);
        list = next;
    }

    return 0;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      QUEUE
 *
 *      ------------------------------------------------------------------------
 */

static bool is_of_others(ov_log_entry const *entry) {

    return 0 != entry->origin[0];
}

/*----------------------------------------------------------------------------*/

static ov_log_entry *pop_nolock(void) {

    ov_log_entry *entry = g_queue.first;

    if (0 == entry) {
        return 0;
    }

    g_queue.first = entry->next;

    if (0 == g_queue.first) {
        g_queue.last = 0;
    }

    --g_queue.entries;
    g_queue.bytes -= entry->bytes;

    if (is_of_others(entry)) {
        --g_queue.others.entries;
        g_queue.others.bytes -= entry->bytes;
    }

    entry->next = 0;

    return entry;
}

/*----------------------------------------------------------------------------*/

/* @param entry  taken, NULL: there was no memory for it
 * @return       false if it is one of others, and there is no room for it */
static bool push(ov_log_entry *entry) {

    ov_log_entry *dropped = 0;
    bool ok = true;

    lock();

    if (!atomic_load(&g_started)) {

        // stopped meanwhile
        dropped = entry;

    } else if (0 == entry) {

        ++g_queue.lost;

    } else if (is_of_others(entry) &&
               ((OV_LOG_FORWARD_MAX_ENTRIES / OV_LOG_FORWARD_OTHERS_SHARE <=
                 g_queue.others.entries) ||
                (g_queue.others.bytes >
                 OV_LOG_FORWARD_MAX_BYTES / OV_LOG_FORWARD_OTHERS_SHARE) ||
                (entry->bytes >
                 (OV_LOG_FORWARD_MAX_BYTES / OV_LOG_FORWARD_OTHERS_SHARE) -
                     g_queue.others.bytes))) {

        // not lost: who sent it is told
        dropped = entry;
        ok = false;

    } else if ((entry->bytes > OV_LOG_FORWARD_MAX_BYTES) ||
               (entry->bytes > SIZE_MAX - g_queue.bytes)) {

        dropped = entry;
        ++g_queue.lost;
        if (is_of_others(entry)) {
            ok = false;
        }

    } else {

        if (0 == g_queue.last) {
            g_queue.first = entry;
        } else {
            g_queue.last->next = entry;
        }

        g_queue.last = entry;
        ++g_queue.entries;
        g_queue.bytes += entry->bytes;

        if (is_of_others(entry)) {
            ++g_queue.others.entries;
            g_queue.others.bytes += entry->bytes;
        }

        while ((OV_LOG_FORWARD_MAX_ENTRIES < g_queue.entries) ||
               (OV_LOG_FORWARD_MAX_BYTES < g_queue.bytes)) {

            ov_log_entry *oldest = pop_nolock();
            oldest->next = dropped;
            dropped = oldest;
            ++g_queue.lost;
        }
    }

    unlock();

    ov_log_entry_free(dropped);
    return ok;
}

/*----------------------------------------------------------------------------*/

void ov_log_i_forward(ov_log_level level, char const *file,
                      char const *function, size_t line, char const *text) {

    char application[NAME_MAX_BYTES] = {0};
    char host[NAME_MAX_BYTES] = {0};

    lock();
    memcpy(application, g_queue.application, sizeof(application));
    memcpy(host, g_queue.host, sizeof(host));
    unlock();

    push(entry_create(&(ov_log_entry){.pid = (int64_t)getpid(),
                                      .application = application,
                                      .host = host,
                                      .level = level,
                                      .file = file,
                                      .function = function,
                                      .line = line,
                                      .message = text}));
}

/*----------------------------------------------------------------------------*/

bool ov_log_i_forward_wanted(ov_log_level level) {

    return atomic_load_explicit(&g_started, memory_order_acquire) &&
           !t_paused &&
           ((int)level <= atomic_load_explicit(&g_level, memory_order_relaxed));
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_log_forward_start(char const *application) {

    if ((0 == application) || (0 == application[0])) {
        return false;
    }

    char const *slash = strrchr(application, '/');

    if (0 != slash) {
        application = slash + 1;
    }

    if (0 == application[0]) {
        return false;
    }

    char host[NAME_MAX_BYTES] = {0};

    // not terminated if it is too long
    if ((0 != gethostname(host, sizeof(host) - 1)) || (0 == host[0])) {
        snprintf(host, sizeof(host), "%s", "unknown");
    }

    pthread_once(&g_once, init_fork);

    lock();
    snprintf(g_queue.application, sizeof(g_queue.application), "%s",
             application);
    memcpy(g_queue.host, host, sizeof(host));
    atomic_store(&g_started, true);
    unlock();

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_log_forward_set_level(ov_log_level level) {

    if (((int)level < 0) || (OV_LOG_INVALID <= level)) {
        return false;
    }

    atomic_store(&g_level, (int)level);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_log_forward_add(ov_log_entry const *entry) {

    /* The origin tells it from a message of this process: without one it
     * took the share of this process */
    if ((0 == entry) || (0 == entry->origin) || (0 == entry->origin[0]) ||
        !is_safe_header_field(entry->uuid, sizeof(entry->uuid)) ||
        !is_safe_header_field(entry->time, sizeof(entry->time)) ||
        ((int)entry->level < 0) || (OV_LOG_INVALID <= entry->level) ||
        !ov_log_forward_is_started()) {
        return false;
    }

    ov_log_entry *copy = entry_create(entry);

    if (0 == copy) {
        return false;
    }

    return push(copy);
}

/*----------------------------------------------------------------------------*/

void ov_log_forward_stop(void) {

    lock();

    atomic_store(&g_started, false);

    ov_log_entry *list = g_queue.first;
    g_queue.first = 0;
    g_queue.last = 0;
    g_queue.entries = 0;
    g_queue.bytes = 0;
    g_queue.others.entries = 0;
    g_queue.others.bytes = 0;
    g_queue.lost = 0;

    unlock();

    ov_log_entry_free(list);
}

/*----------------------------------------------------------------------------*/

bool ov_log_forward_is_started(void) { return atomic_load(&g_started); }

/*----------------------------------------------------------------------------*/

size_t ov_log_forward_waiting(void) {

    lock();
    size_t entries = g_queue.entries;
    unlock();
    return entries;
}

/*----------------------------------------------------------------------------*/

void ov_log_forward_pause(bool pause) { t_paused = pause; }

/*----------------------------------------------------------------------------*/

ov_log_entry *ov_log_forward_take(size_t max_entries, size_t max_bytes) {

    ov_log_entry *list = 0;
    ov_log_entry *last = 0;
    size_t entries = 0;
    size_t bytes = 0;

    if (0 == max_entries) {
        return 0;
    }

    char application[NAME_MAX_BYTES] = {0};
    char host[NAME_MAX_BYTES] = {0};

    lock();

    while ((0 != g_queue.first) && (entries < max_entries) &&
           ((0 == entries) ||
            ((bytes <= max_bytes) &&
             (g_queue.first->bytes <= max_bytes - bytes)))) {

        ov_log_entry *entry = pop_nolock();

        bytes += entry->bytes;
        ++entries;

        if (0 == last) {
            list = entry;
        } else {
            last->next = entry;
        }

        last = entry;
    }

    uint64_t lost = g_queue.lost;
    g_queue.lost = 0;
    memcpy(application, g_queue.application, sizeof(application));
    memcpy(host, g_queue.host, sizeof(host));

    unlock();

    if (0 < lost) {

        // the ones lost are the ones before the oldest one left
        char text[128] = {0};
        snprintf(text, sizeof(text),
                 "%" PRIu64 " log messages lost: not taken in time", lost);

        ov_log_entry *told =
            entry_create(&(ov_log_entry){.pid = (int64_t)getpid(),
                                         .application = application,
                                         .host = host,
                                         .level = OV_LOG_WARNING,
                                         .file = __FILE__,
                                         .function = __func__,
                                         .line = __LINE__,
                                         .message = text});

        if (0 != told) {
            told->next = list;
            list = told;
        }
    }

    return list;
}
