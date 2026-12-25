/***
        ------------------------------------------------------------------------

        Copyright 2017 German Aerospace Center DLR e.V. (GSOC)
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

        This file is part of the openvocs project. http://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_log.c
        @author         Michael Beer
        @date           2021-09-10

        ------------------------------------------------------------------------
*/
#include "../include/ov_log.h"
#include "../include/ov_log_rotate.h"

#include "log_assert.h"
#include "log_hashtable.h"
#include "ov_log_format.h"
#include "ov_log_forward_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <ov_arch/ov_arch.h>
#include <ov_arch/ov_arch_compile.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

#define MESSAGE_MAX_CHARS OV_LOG_MESSAGE_MAX_CHARS
#define TRUNCATED_MARK OV_LOG_TRUNCATED_MARK

/*----------------------------------------------------------------------------*/

static char const *level_strings[] = {

    "emergency", "alert", "critical", "error",   "warning", "notice",
    "info",      "debug", "dev",      "invalid", 0

};

/*----------------------------------------------------------------------------*/

/* strdup, a variable for the tests only (a failing allocation) */
static char *(*g_strdup)(char const *str) = strdup;

static char *strdup_if_not_empty(char const *str) {

    if ((0 == str) || (0 == str[0])) {
        return 0;
    }

    return g_strdup(str);
}

/*----------------------------------------------------------------------------*/

ov_log_level ov_log_level_from_string(char const *level) {

    if (0 == level) {
        return OV_LOG_INVALID;
    }

    for (size_t i = 0; 0 != level_strings[i]; ++i) {

        if (0 == strcmp(level_strings[i], level)) {
            return (ov_log_level)i;
        }
    }

    return OV_LOG_INVALID;
}

/*----------------------------------------------------------------------------*/

char const *ov_log_level_to_string(ov_log_level level) {

    if (((int)level < 0) || (level > OV_LOG_INVALID)) {
        return 0;
    }

    return level_strings[level];
}

/*****************************************************************************
                                      LOCK
 ****************************************************************************/

/* ov_log_ng / ov_log_vng may be called by any thread. Output routing,
 * message counters, file handles and rotation are serialized under g_lock
 * while message formatting happens outside g_lock in stack-backed buffers.
 *
 * The write itself happens outside g_lock as well, under a lock of the
 * descriptor written to (fd_writer): an output which takes nothing more (a
 * pipe nobody reads, a slow disk) stops the threads which log to it, not
 * every thread which logs. */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_lock_once = PTHREAD_ONCE_INIT;

/*----------------------------------------------------------------------------*/

/* Serializes the writes to one descriptor number, so that the lines of
 * several threads do not mix where a write is partial. Exists as long as a
 * thread writes to the descriptor, in g_writers, under g_lock.
 *
 * Lock order: the mutex of an fd_writer before g_lock, never waited for
 * under g_lock. */
typedef struct fd_writer {

    struct fd_writer *next;
    int fd;
    size_t users;
    pthread_mutex_t mutex;

} fd_writer;

static fd_writer *g_writers = 0;

/* A rotation runs without g_lock (see struct rotation): the threads which
 * log to the descriptor rotated wait for its end (g_rotated), the others
 * go on. */
static bool g_rotating = false;
static int g_rotation_fd = -1;
static pthread_cond_t g_rotated = PTHREAD_COND_INITIALIZER;

/*----------------------------------------------------------------------------*/

static void atfork_prepare(void) { pthread_mutex_lock(&g_lock); }

static void atfork_release(void) { pthread_mutex_unlock(&g_lock); }

static void atfork_child(void) {

    /* The threads which wrote in the parent do not exist in the child: a
     * lock of a descriptor they held stays locked for good. Their records
     * are left (not freed, a lock held must not be destroyed), the child
     * starts without any. */
    g_writers = 0;

    // a rotation of the parent has no thread to end it in the child
    g_rotating = false;
    g_rotation_fd = -1;
    pthread_cond_init(&g_rotated, 0);

    pthread_mutex_unlock(&g_lock);
}

/*----------------------------------------------------------------------------*/

static void lock_init(void) {

    /* Ensure a fork() while another thread is logging never leaves g_lock
     * permanently locked in the child process. */
    pthread_atfork(atfork_prepare, atfork_release, atfork_child);
}

/*----------------------------------------------------------------------------*/

/* A thread cancelled (pthread_cancel) while it held a lock left it locked for
 * all others: there are points of it on the way (write, poll, open, close, the
 * wait for a rotation). So it is not cancelled while it logs or holds g_lock,
 * but at its next point behind. */
static int cancel_disable(void) {

    int state = PTHREAD_CANCEL_ENABLE;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state);
    return state;
}

static void cancel_restore(int state) { pthread_setcancelstate(state, &state); }

/*----------------------------------------------------------------------------*/

/* Of this thread, before it took g_lock. (Not one for all: the wait for a
 * rotation gives g_lock to others meanwhile.) */
static _Thread_local int g_lock_cancel = PTHREAD_CANCEL_ENABLE;

static void lock(void) {

    const int cancel = cancel_disable();

    pthread_once(&g_lock_once, lock_init);
    pthread_mutex_lock(&g_lock);
    g_lock_cancel = cancel;
}

/*----------------------------------------------------------------------------*/

static void unlock(void) {

    const int cancel = g_lock_cancel;

    pthread_mutex_unlock(&g_lock);
    cancel_restore(cancel);
}

/*****************************************************************************
                                    DEFAULTS
 ****************************************************************************/

/* FH 1 is stdout */
#define DEFAULT_FILEHANDLE 1
#define DEFAULT_LEVEL OV_LOG_DEBUG

/*****************************************************************************
                                  DATA STRUCTS
 ****************************************************************************/

#define GLOBAL_MAGIC_NUMBER 0xef010101
#define MODULE_MAGIC_NUMBER 0xab5c3dff
#define FUNC_MAGIC_NUMBER 0xcd6d4e00

typedef struct {

    uint32_t magic_number;
    ov_log_output output;
    ov_log_level level;

    size_t message_counter;

    /* True when filehandle was opened by log rotation and is closed on
     * replacement rather than returned to the caller. */
    bool filehandle_owned;

    /* True once explicitly configured via set_module_output(); an auto-created
     * module container holding only per-function overrides stays false so
     * sibling functions inherit g_default_output. */
    bool configured;

    log_hashtable *func_outputs;

} module_output;

static module_output g_default_output = {
    .magic_number = GLOBAL_MAGIC_NUMBER,
    .level = DEFAULT_LEVEL,
    .output.filehandle = DEFAULT_FILEHANDLE,
    .output.format = OV_LOG_TEXT,
    .configured = true,
};

static atomic_bool g_muted = false;

/* Highest severity threshold configured anywhere (global, module, or function).
 * Enables a lock-free fast-path rejection for filtered-out levels. */
static atomic_int g_max_level = DEFAULT_LEVEL;

/*----------------------------------------------------------------------------*/

static bool scan_max_level(void const *key, void const *value, void *arg) {

    UNUSED(key);

    if (0 == value)
        return true;

    const module_output *out = (const module_output *)value;
    int *max_lvl = (int *)arg;

    if (out->configured && ((int)out->level > *max_lvl)) {
        *max_lvl = (int)out->level;
    }

    if ((MODULE_MAGIC_NUMBER == out->magic_number) && (0 != out->func_outputs)) {
        log_hashtable_for_each(out->func_outputs, scan_max_level, max_lvl);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void recompute_max_level_nolock(void) {

    int max_lvl = (int)g_default_output.level;

    if (0 != g_default_output.func_outputs) {
        log_hashtable_for_each(g_default_output.func_outputs, scan_max_level,
                               &max_lvl);
    }

    atomic_store_explicit(&g_max_level, max_lvl, memory_order_release);
}

/*****************************************************************************
                                     CREATE
 ****************************************************************************/

static module_output *func_output_create(void) {

    module_output *out = calloc(1, sizeof(module_output));

    if (0 == out) {
        return 0;
    }

    out->magic_number = FUNC_MAGIC_NUMBER;
    out->level = DEFAULT_LEVEL;
    out->output.filehandle = DEFAULT_FILEHANDLE;
    out->output.format = OV_LOG_TEXT;
    return out;
}

/*----------------------------------------------------------------------------*/

static module_output *module_output_create(void) {

    module_output *mout = func_output_create();

    if (0 == mout) {
        return 0;
    }

    mout->magic_number = MODULE_MAGIC_NUMBER;

    /* Number of buckets in the order of functions per module on average */
    mout->func_outputs = log_hashtable_create(16);

    if (0 == mout->func_outputs) {
        free(mout);
        return 0;
    }

    return mout;
}

/*----------------------------------------------------------------------------*/

static bool init_nolock(void) {

    if (0 == g_default_output.func_outputs) {

        /* Number of buckets in the order of active modules */
        g_default_output.func_outputs = log_hashtable_create(128);
    }

    return 0 != g_default_output.func_outputs;
}

/*----------------------------------------------------------------------------*/

bool ov_log_init(void) {

    lock();
    bool result = init_nolock();
    unlock();

    return result;
}

/*****************************************************************************
                            SHARED FILE DESCRIPTORS
 ****************************************************************************/

struct fd_users {
    int fd;
    size_t count;
};

/*----------------------------------------------------------------------------*/

static bool count_fd_user(void const *key, void const *value, void *arg) {

    UNUSED(key);

    if (0 == value)
        return true;

    const module_output *out = (const module_output *)value;
    struct fd_users *users = arg;

    if (out->output.filehandle == users->fd) {
        ++users->count;
    }

    if ((MODULE_MAGIC_NUMBER == out->magic_number) && (0 != out->func_outputs)) {
        log_hashtable_for_each(out->func_outputs, count_fd_user, users);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Number of scopes (global, modules, functions) writing to fd.
 *
 * The same file descriptor may be set for several scopes. It must not be
 * closed by the log as long as another scope writes to it: that one would
 * write to a closed descriptor, or to whatever the process opens next
 * under the same number. */
static size_t fd_users_nolock(int fd) {

    struct fd_users users = {.fd = fd};

    if (0 > fd)
        return 0;

    if (g_default_output.output.filehandle == fd) {
        ++users.count;
    }

    if (0 != g_default_output.func_outputs) {
        log_hashtable_for_each(g_default_output.func_outputs, count_fd_user,
                               &users);
    }

    return users.count;
}

/*----------------------------------------------------------------------------*/

static bool same_file(struct stat const *a, struct stat const *b) {

    return (a->st_dev == b->st_dev) && (a->st_ino == b->st_ino);
}

/*----------------------------------------------------------------------------*/

struct file_user {
    struct stat file;
    module_output const *found;
};

/*----------------------------------------------------------------------------*/

static bool find_file_user(void const *key, void const *value, void *arg) {

    UNUSED(key);

    if (0 == value)
        return true;

    const module_output *out = (const module_output *)value;
    struct file_user *user = arg;
    struct stat file = {0};

    if ((2 < out->output.filehandle) &&
        (0 == fstat(out->output.filehandle, &file)) &&
        same_file(&file, &user->file)) {

        user->found = out;
        return false;
    }

    if ((MODULE_MAGIC_NUMBER == out->magic_number) && (0 != out->func_outputs)) {
        log_hashtable_for_each(out->func_outputs, find_file_user, user);
    }

    return 0 == user->found;
}

/*----------------------------------------------------------------------------*/

/* A scope (global, module, function) writing to the file fd is open for,
 * whatever descriptor and path it uses. 0 if there is none. */
static module_output const *file_user_nolock(int fd) {

    struct file_user user = {0};

    if ((3 > fd) || (0 != fstat(fd, &user.file)))
        return 0;

    if (find_file_user(0, &g_default_output, &user) &&
        (0 != g_default_output.func_outputs)) {
        log_hashtable_for_each(g_default_output.func_outputs, find_file_user,
                               &user);
    }

    return user.found;
}

/*****************************************************************************
                                   TEAR DOWN
 ****************************************************************************/

static bool close_output_nocheck(ov_log_output *out) {

    LOG_ASSERT(0 != out);

    /* Never close stdin (0), stdout (1), or stderr (2) */
    if (2 < out->filehandle) {
        close(out->filehandle);
        out->filehandle = -1;
    }

    if (0 != out->log_rotation.path) {
        free(out->log_rotation.path);
        out->log_rotation.path = 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static log_hashtable *free_outputs(log_hashtable *table);

static bool free_output(void const *key, void const *value, void *arg) {

    UNUSED(key);
    UNUSED(arg);

    if (0 == value)
        return true;

    module_output *out = (module_output *)value;

    LOG_ASSERT((MODULE_MAGIC_NUMBER == out->magic_number) ||
               (FUNC_MAGIC_NUMBER == out->magic_number));

    close_output_nocheck(&out->output);

    if (MODULE_MAGIC_NUMBER == out->magic_number) {
        out->func_outputs = free_outputs(out->func_outputs);
    } else {
        LOG_ASSERT(FUNC_MAGIC_NUMBER == out->magic_number);
    }

    LOG_ASSERT(0 == out->func_outputs);

    out->magic_number = 0;
    free(out);

    return true;
}

/*----------------------------------------------------------------------------*/

static log_hashtable *free_outputs(log_hashtable *table) {

    log_hashtable_for_each(table, free_output, 0);
    return log_hashtable_free(table);
}

/*----------------------------------------------------------------------------*/

/* Closes the file descriptor of a scope, if no other scope has it. Done
 * for all scopes before any of them is freed: a descriptor set for
 * several scopes was closed once for each of them. */
static bool release_filehandle(void const *key, void const *value, void *arg) {

    UNUSED(key);
    UNUSED(arg);

    if (0 == value)
        return true;

    module_output *out = (module_output *)value;

    int fd = out->output.filehandle;

    if (2 < fd) {

        out->output.filehandle = -1;

        if (0 == fd_users_nolock(fd)) {
            close(fd);
        }
    }

    if ((MODULE_MAGIC_NUMBER == out->magic_number) && (0 != out->func_outputs)) {
        log_hashtable_for_each(out->func_outputs, release_filehandle, 0);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool module_output_close(module_output *mout) {

    if (0 == mout) {
        return false;
    }

    release_filehandle(0, mout, 0);

    if (0 != mout->func_outputs) {
        log_hashtable_for_each(mout->func_outputs, release_filehandle, 0);
    }

    close_output_nocheck(&mout->output);

    mout->func_outputs = free_outputs(mout->func_outputs);
    LOG_ASSERT(0 == mout->func_outputs);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_log_close(void) {

    lock();

    bool retval = module_output_close(&g_default_output);

    /* Continue logging to stdout after closure */
    g_default_output = (module_output){
        .magic_number = GLOBAL_MAGIC_NUMBER,
        .level = DEFAULT_LEVEL,
        .output.filehandle = DEFAULT_FILEHANDLE,
        .output.format = OV_LOG_TEXT,
        .configured = true,
    };

    atomic_store_explicit(&g_max_level, DEFAULT_LEVEL, memory_order_release);

    unlock();

    return retval;
}

/*----------------------------------------------------------------------------*/

static ov_log_format normalize_format(ov_log_format fmt) {

    return (OV_LOG_JSON == fmt) ? OV_LOG_JSON : OV_LOG_TEXT;
}

/*----------------------------------------------------------------------------*/

/* If the log has to own output.filehandle, the caller sets filehandle_owned
 * of mout afterwards (see ov_log_set_output_file). */
static int set_module_output(module_output *mout, const ov_log_output output,
                             ov_log_level level) {

    LOG_ASSERT(0 != mout);

    /* The copy of the rotation path is made before anything is changed:
     * without memory for it the rotation was off without a word and the
     * call reported success. Now the output is not set (ENOMEM). */

    char *rotation_path = 0;

    if ((0 != output.log_rotation.path) &&
        (0 != output.log_rotation.path[0]) &&
        (0 != output.log_rotation.messages_per_file)) {

        rotation_path = strdup_if_not_empty(output.log_rotation.path);

        if (0 == rotation_path) {
            errno = ENOMEM;
            return -1;
        }
    }

    int old = mout->output.filehandle;
    bool keep_owned = mout->filehandle_owned && (old == output.filehandle);

    if (mout->filehandle_owned) {

        /* Owned by rotation: close if replaced and never hand back to caller.
         * Not closed if another scope writes to it as well (mout itself is
         * one user), ov_log_close closes it then. */
        if ((2 < old) && (old != output.filehandle) &&
            (1 >= fd_users_nolock(old))) {
            close(old);
        }

        old = -1;
    } else if (old == output.filehandle) {

        /* Same FD kept active: never hand it back for the caller to close */
        old = -1;

    } else if ((2 < old) && (1 < fd_users_nolock(old))) {

        /* Another scope writes to it as well (mout itself is one user): the
         * caller closes what is handed back, and the other scope wrote to a
         * closed descriptor. The last scope which gives it up hands it
         * back. */
        old = -1;
    }

    if (0 != mout->output.log_rotation.path) {
        free(mout->output.log_rotation.path);
        mout->output.log_rotation.path = 0;
    }

    if (((int)level < OV_LOG_EMERG) || (level >= OV_LOG_INVALID)) {
        level = DEFAULT_LEVEL;
    }

    mout->output = output;
    mout->output.format = normalize_format(output.format);
    mout->level = level;
    mout->filehandle_owned = keep_owned;
    mout->configured = true;
    mout->message_counter = 0;

    mout->output.log_rotation.path = rotation_path;

    if (0 != rotation_path) {

        if (0 == mout->output.log_rotation.max_num_files) {
            mout->output.log_rotation.max_num_files = 1;
        }

        if (OV_LOG_ROTATE_MAX_FILES < mout->output.log_rotation.max_num_files) {
            mout->output.log_rotation.max_num_files = OV_LOG_ROTATE_MAX_FILES;
        }
    }

    mout->output.log_rotation.use = (0 != mout->output.log_rotation.path);

    recompute_max_level_nolock();

    errno = 0;
    return old;
}

/*----------------------------------------------------------------------------*/

static void rollback_module_nolock(char const *module_name,
                                   module_output *mout) {

    log_hashtable_remove(g_default_output.func_outputs, module_name);
    mout->func_outputs = free_outputs(mout->func_outputs);
    mout->magic_number = 0;
    free(mout);
}

/*----------------------------------------------------------------------------*/

static int set_output_nolock(char const *module_name,
                             char const *function_name, ov_log_level level,
                             const ov_log_output output,
                             module_output **scope) {

    if (0 == module_name) {
        int old = set_module_output(&g_default_output, output, level);
        if (0 == errno) {
            *scope = &g_default_output;
        }
        return old;
    }

    if (!init_nolock()) {
        errno = ENOMEM;
        return -1;
    }

    bool created_mod = false;
    module_output *mout =
        log_hashtable_get(g_default_output.func_outputs, module_name);

    if (0 == mout) {

        mout = module_output_create();

        if (0 == mout) {
            errno = ENOMEM;
            return -1;
        }

        if (!log_hashtable_put(g_default_output.func_outputs, module_name, mout,
                               0)) {
            mout->func_outputs = free_outputs(mout->func_outputs);
            mout->magic_number = 0;
            free(mout);
            errno = ENOMEM;
            return -1;
        }

        created_mod = true;
    }

    LOG_ASSERT(MODULE_MAGIC_NUMBER == mout->magic_number);
    LOG_ASSERT(0 != mout->func_outputs);

    if (0 == function_name) {

        int old = set_module_output(mout, output, level);

        if (0 != errno) {
            int saved = errno;
            if (created_mod) {
                rollback_module_nolock(module_name, mout);
            }
            errno = saved;
            return -1;
        }

        *scope = mout;
        return old;
    }

    bool created_func = false;
    module_output *fout = log_hashtable_get(mout->func_outputs, function_name);

    if (0 == fout) {

        fout = func_output_create();

        if (0 == fout) {
            if (created_mod) {
                rollback_module_nolock(module_name, mout);
            }
            errno = ENOMEM;
            return -1;
        }

        if (!log_hashtable_put(mout->func_outputs, function_name, fout, 0)) {
            free(fout);
            if (created_mod) {
                rollback_module_nolock(module_name, mout);
            }
            errno = ENOMEM;
            return -1;
        }

        created_func = true;
    }

    LOG_ASSERT(0 != fout);
    LOG_ASSERT(FUNC_MAGIC_NUMBER == fout->magic_number);

    int old = set_module_output(fout, output, level);

    if (0 != errno) {
        int saved = errno;
        if (created_func) {
            log_hashtable_remove(mout->func_outputs, function_name);
            fout->magic_number = 0;
            free(fout);
        }
        if (created_mod) {
            rollback_module_nolock(module_name, mout);
        }
        errno = saved;
        return -1;
    }

    *scope = fout;
    return old;
}

/*----------------------------------------------------------------------------*/

/* The octets of a log file which are read to count its messages, the number of
 * a larger one is estimated by them. A variable for the tests only */
static size_t g_count_max_bytes = 64 * 1024 * 1024;

/* The messages which are in the file of output already, if it is one to be
 * rotated: the counter began with 0 at each start, and a service which was
 * started again before it had written messages_per_file of them never rotated
 * its file. No more than that number is counted.
 *
 * Not to be called with g_lock: the file is read. */
static size_t messages_in_file(ov_log_output const *output) {

    char const *path = output->log_rotation.path;
    const size_t max = output->log_rotation.messages_per_file;

    if ((0 == path) || (0 == path[0]) || (0 == max) ||
        (0 >= output->filehandle)) {
        return 0;
    }

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (0 > fd) {
        return 0;
    }

    struct stat file = {0};
    struct stat written = {0};

    if ((0 != fstat(fd, &file)) || (!S_ISREG(file.st_mode)) ||
        (0 != fstat(output->filehandle, &written)) ||
        (!same_file(&file, &written))) {
        close(fd);
        return 0;
    }

    /* A line each, whose first character is none of those of the other lines
     * of a message: a tab where a message of the text format goes on, and
     * all but the "{" in the JSON format */
    char buffer[16384];
    size_t count = 0;
    size_t bytes = 0;
    bool at_start = true;

    while ((count < max) && (bytes < g_count_max_bytes)) {

        ssize_t got = read(fd, buffer, sizeof(buffer));

        if ((0 > got) && (EINTR == errno)) {
            continue;
        }
        if (0 >= got) {
            break;
        }

        for (ssize_t i = 0; i < got; ++i) {
            if (at_start && (0 == strchr("\t \n}", buffer[i]))) {
                ++count;
            }
            at_start = ('\n' == buffer[i]);
        }

        bytes += (size_t)got;
    }

    close(fd);

    if ((count < max) && (0 < bytes) && ((uintmax_t)file.st_size > bytes)) {
        const double all =
            (double)count * ((double)file.st_size / (double)bytes);
        count = (all < (double)max) ? (size_t)all : max;
    }

    return (count < max) ? count : max;
}

/*----------------------------------------------------------------------------*/

int ov_log_set_output(char const *module_name, char const *function_name,
                      ov_log_level level, const ov_log_output output) {

    module_output *scope = 0;
    const size_t messages = messages_in_file(&output);

    lock();
    int old =
        set_output_nolock(module_name, function_name, level, output, &scope);
    int error = errno;
    if (0 == error) {
        scope->message_counter = messages;
    }
    unlock();

    errno = error;
    return old;
}

/*----------------------------------------------------------------------------*/

int ov_log_set_output_file(char const *module_name, char const *function_name,
                           ov_log_level level, const ov_log_output output) {

    const int given = output.filehandle;

    ov_log_output shared = output;
    bool owned = (2 < given);
    module_output *scope = 0;
    const size_t messages = messages_in_file(&output);

    lock();

    /* One descriptor for each file: a scope which rotates the file takes
     * along all scopes which use its descriptor (follows_rotation). */
    module_output const *user = file_user_nolock(given);

    if (0 != user) {
        shared.filehandle = user->output.filehandle;
        owned = user->filehandle_owned;
    }

    int old =
        set_output_nolock(module_name, function_name, level, shared, &scope);
    int error = errno;

    if (0 == error) {

        scope->filehandle_owned = owned;
        scope->message_counter = messages;

        if (given != shared.filehandle) {
            close(given);
        }
    }

    unlock();

    errno = error;
    return old;
}

/*----------------------------------------------------------------------------*/

static char const *filename(char const *path) {

    char const *fname = path;

    for (char const *p = path; *p != 0; ++p) {

        if ('/' == *p) {
            fname = p + 1;
        }
    }

    return fname;
}

/*----------------------------------------------------------------------------*/

static module_output *output_for(char const *module, char const *func) {

    if (0 == g_default_output.func_outputs) {
        return &g_default_output;
    }

    char const *fname = filename(module);

    module_output *mout =
        log_hashtable_get(g_default_output.func_outputs, fname);

    if (0 == mout) {
        return &g_default_output;
    }

    if (0 == func) {
        return mout->configured ? mout : &g_default_output;
    }

    module_output *fout = log_hashtable_get(mout->func_outputs, func);

    // also a scope which could not be set when it was created
    if ((0 == fout) || (!fout->configured)) {
        return mout->configured ? mout : &g_default_output;
    }

    return fout;
}

/*----------------------------------------------------------------------------*/

/* Outputs whose last record was cut (no space left, nobody read): the next one
 * starts a new line, else it is appended to the part. By file, not by
 * descriptor: a record is written to a copy of it. Atomic instead of a lock,
 * which a fork had to care for; with more of them the oldest is forgotten. */
#define CUT_MAX 8
static atomic_uint_fast64_t g_cut[CUT_MAX];
static atomic_size_t g_cut_count = 0; // used: 0, and nothing is looked up
static atomic_size_t g_cut_next = 0;

/* 0: unknown */
static uint_fast64_t cut_key(int fh) {

    struct stat st = {0};
    if (0 != fstat(fh, &st)) return 0;

    const uint_fast64_t key =
        ((uint_fast64_t)st.st_dev * 0x9E3779B97F4A7C15ULL) ^
        (uint_fast64_t)st.st_ino;
    return key ? key : 1;
}

/*----------------------------------------------------------------------------*/

static void cut_note(int fh) {

    const uint_fast64_t key = cut_key(fh);
    if (0 == key) return;

    for (size_t i = 0; i < CUT_MAX; i++)
        if (key == atomic_load(&g_cut[i])) return;

    // (counted before it is there: never less than there are)
    atomic_fetch_add(&g_cut_count, 1);
    if (0 != atomic_exchange(
                 &g_cut[atomic_fetch_add(&g_cut_next, 1) % CUT_MAX], key))
        atomic_fetch_sub(&g_cut_count, 1);
}

/*----------------------------------------------------------------------------*/

/* Time a descriptor which does not block gets to take the rest of a record */
#define WRITE_REST_MSEC 100

/* Who reads our log and hangs (journald) is waited for this long, then not at
 * all for a while: the thread which logs may be the one of the audio. */
#define OUTPUT_WAIT_MSEC 100
#define OUTPUT_HOLD_OFF_MSEC 10000

typedef atomic_uint_fast64_t hold_off; // msec it began, 0: never

static uint_fast64_t now_msec(void) {

    struct timespec now = {0};
    if (0 != clock_gettime(CLOCK_MONOTONIC, &now)) return 1;
    return (uint_fast64_t)now.tv_sec * 1000 +
           (uint_fast64_t)now.tv_nsec / 1000000 + 1;
}

static void hold_off_start(hold_off *self) { atomic_store(self, now_msec()); }

static bool hold_off_is_on(hold_off *self) {

    const uint_fast64_t begun = atomic_load(self);
    return (0 != begun) && (now_msec() - begun < OUTPUT_HOLD_OFF_MSEC);
}

/*----------------------------------------------------------------------------*/

/* stdout of a service of systemd is a socket to journald: never waited for
 * within the system call. (A pipe or terminal is, see ov_log_set_output.) */
static hold_off g_socket_hold = 0;

static bool is_socket(int fh) {

#if OV_ARCH == OV_LINUX
    struct stat st = {0};
    return (0 == fstat(fh, &st)) && S_ISSOCK(st.st_mode);
#else
    // no journald, and send() of macOS blocks with MSG_DONTWAIT as well
    UNUSED(fh);
    return false;
#endif
}

static ssize_t output(int fh, bool to_socket, char const *data, size_t length) {

    int flags = MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif

    return to_socket ? send(fh, data, length, flags) : write(fh, data, length);
}

/*----------------------------------------------------------------------------*/

/* @returns false if the line which was cut cannot be ended yet */
static bool cut_end(int fh, bool to_socket) {

    if (0 == atomic_load(&g_cut_count)) return true;

    const uint_fast64_t key = cut_key(fh);
    if (0 == key) return true;

    for (size_t i = 0; i < CUT_MAX; i++) {

        if (key != atomic_load(&g_cut[i])) continue;

        ssize_t written = -1;
        do {
            written = output(fh, to_socket, "\n", 1);
        } while ((0 > written) && (EINTR == errno));

        if (1 != written) return false;

        uint_fast64_t expected = key;
        if (atomic_compare_exchange_strong(&g_cut[i], &expected, 0))
            atomic_fetch_sub(&g_cut_count, 1);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool write_all(int fh, char const *data, size_t length) {

    bool begun = false;
    uint_fast64_t until = 0; // of all waits for this message
    const size_t size = length;

    const bool to_socket = is_socket(fh);
    const bool wait_for_socket =
        to_socket && (0 == (O_NONBLOCK & fcntl(fh, F_GETFL)));

    if (!cut_end(fh, to_socket)) return false;

    while (0 < length) {

        ssize_t written = output(fh, to_socket, data, length);

        if (0 > written) {

            if (EINTR == errno) {
                continue;
            }

            /* Nobody reads fast enough. A record which was not begun is
             * dropped; one which was is finished, else the next one is
             * appended to half a line. All waits together are bounded. */
            const bool full = (EAGAIN == errno) || (EWOULDBLOCK == errno);

            if (full && (begun || (wait_for_socket &&
                                   !hold_off_is_on(&g_socket_hold)))) {

                const uint_fast64_t now = now_msec();
                if (0 == until) until = now + WRITE_REST_MSEC;

                struct pollfd wait = {.fd = fh, .events = POLLOUT};

                if (now < until) {

                    const int ready = poll(&wait, 1, (int)(until - now));

                    // a signal (as of a child which ended) is no timeout
                    if ((0 < ready) || ((0 > ready) && (EINTR == errno)))
                        continue;
                }

                if (wait_for_socket) hold_off_start(&g_socket_hold);
            }

            if (length < size) cut_note(fh);
            return false;
        }

        if (0 == written) {
            if (length < size) cut_note(fh);
            return false;
        }

        begun = true;
        data += written;
        length -= (size_t)written;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Under g_lock: the lock of the writes to fd, 0 without memory */
static fd_writer *writer_acquire_nolock(int fd) {

    for (fd_writer *w = g_writers; 0 != w; w = w->next) {

        if (fd == w->fd) {
            ++w->users;
            return w;
        }
    }

    fd_writer *w = calloc(1, sizeof(fd_writer));

    if (0 == w) {
        return 0;
    }

    if (0 != pthread_mutex_init(&w->mutex, 0)) {
        free(w);
        return 0;
    }

    w->fd = fd;
    w->users = 1;
    w->next = g_writers;
    g_writers = w;

    return w;
}

/*----------------------------------------------------------------------------*/

/* Under g_lock: freed with its last user */
static void writer_release_nolock(fd_writer *writer) {

    LOG_ASSERT(0 != writer);
    LOG_ASSERT(0 < writer->users);

    if (0 < --writer->users) {
        return;
    }

    for (fd_writer **w = &g_writers; 0 != *w; w = &(*w)->next) {

        if (writer == *w) {
            *w = writer->next;
            pthread_mutex_destroy(&writer->mutex);
            free(writer);
            return;
        }
    }

    // not listed: left behind by a fork, not ours to destroy
}

/*----------------------------------------------------------------------------*/

/* A descriptor to write to outside g_lock. The descriptor of the output
 * may be closed meanwhile (rotation, set_output hands it back to the
 * caller, ov_log_close), and its number given to another file: a copy
 * keeps writing to the file the output had when the message was counted.
 * stdin, stdout and stderr are never closed by the log, no copy of them.
 *
 * A copy is never 0, 1 or 2: with one of them closed it took that number,
 * was not told from them and so not closed again, and the standard stream
 * stayed the log file for good.
 *
 * -1 if there is no copy, the write stays under g_lock then. */
static int writer_fd_nolock(int fd) {

    if (2 >= fd) {
        return fd;
    }

#ifdef OV_LOG_TEST_COPY_FAILS
    // the test of a process without a descriptor left
    if (OV_LOG_TEST_COPY_FAILS) {
        errno = EMFILE;
        return -1;
    }
#endif

    return fcntl(fd, F_DUPFD_CLOEXEC, 3);
}

/*----------------------------------------------------------------------------*/

/* True if write_fd is a copy made by writer_fd_nolock for fd */
static bool writer_fd_is_copy(int write_fd, int fd) {

    return (0 <= write_fd) && (write_fd != fd);
}

/*****************************************************************************
                               SYSTEMD SPECIFICS
 ****************************************************************************/

/* sd_journal_send() waits without a limit until journald takes the message. One
 * which hangs (its disk) stopped every thread which logs, the event loops as
 * well: no audio, and the watchdog of systemd ended the service. So the records
 * are sent here, in the native protocol of the journal
 * (https://systemd.io/JOURNAL_NATIVE_PROTOCOL): waited for a moment, then
 * dropped and counted. */

#if OV_ARCH == OV_LINUX

#include <stdint.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>

extern char *program_invocation_short_name; // glibc and musl

static char const *g_journal_path = "/run/systemd/journal/socket";
static atomic_int g_journal_fd = -1; // shared with a child after fork
static hold_off g_journal_hold = 0;
static atomic_uint_fast64_t g_journal_dropped = 0;

/*----------------------------------------------------------------------------*/

static int journal_socket(void) {

    int fd = atomic_load(&g_journal_fd);
    if (0 <= fd) return fd;

    fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (0 > fd) return -1;

    // how long sendmsg waits at most, without MSG_DONTWAIT
    struct timeval wait = {.tv_usec = OUTPUT_WAIT_MSEC * 1000};

    if (0 != setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait))) {
        close(fd);
        return -1;
    }

    int expected = -1;
    if (atomic_compare_exchange_strong(&g_journal_fd, &expected, fd)) return fd;

    // another thread was faster
    close(fd);
    return expected;
}

/*----------------------------------------------------------------------------*/

#define JOURNAL_FIELDS 6

/* A field KEY=value whose value may have any content */
static size_t journal_field(struct iovec *iov, char const *key,
                            uint64_t *size_le, char const *value) {

    const uint64_t size = strlen(value);
    uint8_t *le = (uint8_t *)size_le;
    for (size_t i = 0; i < 8; i++) le[i] = (uint8_t)(size >> (8 * i));

    iov[0] = (struct iovec){(void *)(uintptr_t)key, strlen(key)};
    iov[1] = (struct iovec){(void *)(uintptr_t)"\n", 1};
    iov[2] = (struct iovec){size_le, 8};
    iov[3] = (struct iovec){(void *)(uintptr_t)value, (size_t)size};
    iov[4] = (struct iovec){(void *)(uintptr_t)"\n", 1};
    return 5;
}

/*----------------------------------------------------------------------------*/

static bool journal_send(int level, char const *file, char const *func,
                         size_t line, char const *message) {

    char priority[16] = {0};
    char code_line[32] = {0};
    snprintf(priority, sizeof(priority), "%i", level);
    snprintf(code_line, sizeof(code_line), "%zu", line);

    struct iovec iov[5 * JOURNAL_FIELDS];
    uint64_t size[JOURNAL_FIELDS];
    size_t n = 0;

    n += journal_field(iov + n, "MESSAGE", size + 0, message);
    n += journal_field(iov + n, "PRIORITY", size + 1, priority);
    n += journal_field(iov + n, "CODE_FILE", size + 2, file);
    n += journal_field(iov + n, "CODE_LINE", size + 3, code_line);
    n += journal_field(iov + n, "CODE_FUNC", size + 4, func);
    n += journal_field(iov + n, "SYSLOG_IDENTIFIER", size + 5,
                       program_invocation_short_name
                           ? program_invocation_short_name
                           : "openvocs");

    struct sockaddr_un to = {.sun_family = AF_UNIX};
    snprintf(to.sun_path, sizeof(to.sun_path), "%s", g_journal_path);

    struct msghdr msg = {.msg_name = &to,
                         .msg_namelen = sizeof(to),
                         .msg_iov = iov,
                         .msg_iovlen = n};

    // of all waits together: each signal began another one
    const uint_fast64_t until = now_msec() + OUTPUT_WAIT_MSEC;

    for (int attempt = 0; attempt < 2; attempt++) {

        int fd = journal_socket();
        if (0 > fd) return false;

        ssize_t sent = -1;
        do {
            sent = sendmsg(fd, &msg,
                           MSG_NOSIGNAL | ((hold_off_is_on(&g_journal_hold) ||
                                            (now_msec() >= until))
                                               ? MSG_DONTWAIT
                                               : 0));
        } while ((0 > sent) && (EINTR == errno));

        if (0 <= sent) return true;

        if ((EAGAIN == errno) || (EWOULDBLOCK == errno)) {
            hold_off_start(&g_journal_hold);
            return false;
        }

        // no journal at this system: nothing to tell
        if ((ENOENT == errno) || (ECONNREFUSED == errno)) return true;

        // somebody closed all descriptors: another socket is opened, once
        if ((EBADF != errno) && (ENOTSOCK != errno)) return false;
        atomic_compare_exchange_strong(&g_journal_fd, &fd, -1);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* Whether what is written to fd gets to the journal anyway: systemd tells the
 * stream it gave to a service as stdout and stderr (systemd.exec(5)) */
static bool is_journal_stream(int fd) {

    char const *stream = getenv("JOURNAL_STREAM");
    if ((0 == stream) || (0 > fd)) return false;

    // device:inode
    char *end = 0;
    const unsigned long long device = strtoull(stream, &end, 10);
    if ((end == stream) || (':' != *end)) return false;

    char const *const second = end + 1;
    const unsigned long long inode = strtoull(second, &end, 10);
    if ((end == second) || (0 != *end)) return false;

    struct stat st = {0};

    return (0 == fstat(fd, &st)) && (device == (unsigned long long)st.st_dev) &&
           (inode == (unsigned long long)st.st_ino);
}

#else

static bool is_journal_stream(int fd) {
    UNUSED(fd);
    return false;
}

#endif

/*----------------------------------------------------------------------------*/

static bool log_to_systemd(int level, char const *file, char const *func,
                           size_t line, char const *const text) {

#if OV_ARCH == OV_LINUX

    /* Journal priorities match syslog (0..7) */
    if (level > OV_LOG_DEBUG) {
        level = OV_LOG_DEBUG;
    }

    // (the text has a limit, OV_LOG_MESSAGE_MAX_CHARS)
    char message[OV_LOG_MESSAGE_MAX_CHARS + 512] = {0};
    snprintf(message, sizeof(message), "%s:%zu (%s): %s", file, line, func,
             text);

    if (!journal_send(level, file, func, line, message)) {
        atomic_fetch_add(&g_journal_dropped, 1);
        return false;
    }

    const uint_fast64_t dropped = atomic_exchange(&g_journal_dropped, 0);

    if (0 != dropped) {

        snprintf(message, sizeof(message),
                 "%" PRIuFAST64 " messages are missing before this one: the "
                 "journal did not take them",
                 dropped);

        if (!journal_send(OV_LOG_WARNING, file, func, line, message))
            atomic_fetch_add(&g_journal_dropped, dropped);
    }

    return true;

#else

    UNUSED(level);
    UNUSED(text);
    UNUSED(file);
    UNUSED(func);
    UNUSED(line);

#endif

    return true;
}

/*****************************************************************************
                               LOG FILE ROTATION
 ****************************************************************************/

/* What went wrong under g_lock, for stderr: written once g_lock is released, as
 * a stderr nobody reads blocked every thread which logs */
typedef struct {
    char text[PATH_MAX + 200];
} complaint;

static void complain(complaint const *out) {

    if (0 != out->text[0]) {
        fputs(out->text, stderr);
    }
}

/*----------------------------------------------------------------------------*/

/* @param tmpl  modifiable mkstemp template ending in "XXXXXX"; replaced with
 *              the unique filename created, empty and 0640 afterwards */
static int create_log_file(char *tmpl, complaint *out) {

    if ((0 == tmpl) || (0 == tmpl[0]))
        return -1;

    /* Unique file via mkstemp (O_CREAT|O_EXCL, never follows symlinks),
     * then enforce FD_CLOEXEC, O_APPEND, and 0640 permissions. */
    int fh = mkstemp(tmpl);

    if (0 <= fh) {

        int fl = fcntl(fh, F_GETFL, 0);
        if ((0 != fcntl(fh, F_SETFD, FD_CLOEXEC)) || (0 > fl) ||
            (0 != fcntl(fh, F_SETFL, fl | O_APPEND)) ||
            (0 != fchmod(fh, S_IRUSR | S_IWUSR | S_IRGRP))) {

            int err = errno;
            close(fh);
            unlink(tmpl);
            errno = err;
            fh = -1;
        }
    }

    if (0 > fh) {
        char errbuf[128] = {0};
        snprintf(out->text, sizeof(out->text),
                 "Could not open log file %s: %s\n", tmpl,
                 ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
    }

    return fh;
}

/*----------------------------------------------------------------------------*/

struct fd_move {
    int from;
    int to;
    char const *path;
};

/*----------------------------------------------------------------------------*/

/* True for two paths of the same file, which may be spelled differently */
static bool same_path(char const *a, char const *b) {

    struct stat file_a = {0};
    struct stat file_b = {0};

    if (0 == strcmp(a, b))
        return true;

    return (0 == stat(a, &file_a)) && (0 == stat(b, &file_b)) &&
           same_file(&file_a, &file_b);
}

/*----------------------------------------------------------------------------*/

/* True for a scope which writes to the descriptor fd and has to write to
 * the new file once the file at path was rotated: a scope without a
 * rotation of its own (it writes wherever the descriptor goes), or one
 * which rotates the same file. */
static bool follows_rotation(const module_output *out, int fd,
                             char const *path) {

    if ((0 == out) || (0 == path) || (out->output.filehandle != fd))
        return false;

    char const *own = out->output.log_rotation.path;

    return (0 == own) || same_path(own, path);
}

/*----------------------------------------------------------------------------*/

static bool move_fd_user(void const *key, void const *value, void *arg) {

    UNUSED(key);

    if (0 == value)
        return true;

    module_output *out = (module_output *)value;
    struct fd_move *move = arg;

    if (follows_rotation(out, move->from, move->path)) {

        out->output.filehandle = move->to;
        out->filehandle_owned = true;

        // a new file: a rotation of its own counts from here
        out->message_counter = 0;
    }

    if ((MODULE_MAGIC_NUMBER == out->magic_number) && (0 != out->func_outputs)) {
        log_hashtable_for_each(out->func_outputs, move_fd_user, move);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

struct files_kept {
    int fd;
    char const *path;
    size_t max_num_files;
};

/*----------------------------------------------------------------------------*/

static bool max_files_kept(void const *key, void const *value, void *arg) {

    UNUSED(key);

    if (0 == value)
        return true;

    const module_output *out = (const module_output *)value;
    struct files_kept *kept = arg;

    if ((out->output.log_rotation.max_num_files > kept->max_num_files) &&
        (0 != out->output.log_rotation.path) &&
        follows_rotation(out, kept->fd, kept->path)) {

        kept->max_num_files = out->output.log_rotation.max_num_files;
    }

    if ((MODULE_MAGIC_NUMBER == out->magic_number) && (0 != out->func_outputs)) {
        log_hashtable_for_each(out->func_outputs, max_files_kept, kept);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A rotation is begun under g_lock (the decision, the number of files to
 * keep), its files are created and renamed without g_lock (a slow disk
 * stopped every thread which logs), and it is ended under g_lock again,
 * where the output gets the new file if it is still the one the rotation
 * was begun for. One rotation at a time: another thread which reaches the
 * limit meanwhile leaves its counter, and rotates with its next message
 * if the limit is still reached by then. */
struct rotation {
    bool active;
    int old;
    int fh;
    size_t max_num_files;
    char path[PATH_MAX];
};

/*----------------------------------------------------------------------------*/

/* Under g_lock: wait while the descriptor of the output of module and func
 * is rotated. Its counter is at the limit until then: a message more ended
 * in the file of the past. */
static void wait_for_rotation_nolock(char const *module, char const *func) {

    while (g_rotating &&
           (output_for(module, func)->output.filehandle == g_rotation_fd)) {
        pthread_cond_wait(&g_rotated, &g_lock);
    }
}

/*----------------------------------------------------------------------------*/

/* Under g_lock: true if mout has to be rotated, r is begun then */
static bool rotation_begin_nolock(module_output *mout, struct rotation *r,
                                  complaint *out) {

    LOG_ASSERT(0 != mout);
    LOG_ASSERT(0 != r);

    r->active = false;
    r->fh = -1;

    char const *path = mout->output.log_rotation.path;

    if (0 == path) {
        return false;
    }

    if (mout->output.log_rotation.messages_per_file > mout->message_counter) {
        return false;
    }

    if (g_rotating) {
        return false;
    }

    /* Reset counter so a failing rotation retries after the next interval */
    mout->message_counter = 0;

    size_t length = strlen(path);

    if (length >= sizeof(r->path)) {
        snprintf(out->text, sizeof(out->text),
                 "Could not rotate log file: path too long\n");
        return false;
    }

    /* The scopes which rotate the same file may keep different numbers of
     * files: no scope loses one it wants to keep */
    struct files_kept kept = {
        .fd = mout->output.filehandle,
        .path = path,
        .max_num_files = mout->output.log_rotation.max_num_files,
    };

    max_files_kept(0, &g_default_output, &kept);

    if (0 != g_default_output.func_outputs) {
        log_hashtable_for_each(g_default_output.func_outputs, max_files_kept,
                               &kept);
    }

    memcpy(r->path, path, length + 1);
    r->old = mout->output.filehandle;
    r->max_num_files = kept.max_num_files;
    r->active = true;
    g_rotating = true;
    g_rotation_fd = r->old;

    return true;
}

/*----------------------------------------------------------------------------*/

/* Without g_lock: the files of a rotation begun, r->fh the new one */
static void rotation_files(struct rotation *r, complaint *out) {

    LOG_ASSERT(0 != r);

    if (!r->active) {
        return;
    }

#ifdef OV_LOG_TEST_ROTATION_FILES
    // the test of a rotation which takes its time
    OV_LOG_TEST_ROTATION_FILES;
#endif

    /* The new file first, under a name of its own: the log goes on with the
     * file it has if there is none (no descriptor or inode left). The files
     * were renamed before, with each attempt, and so the older ones deleted
     * one after the other. */
    char fresh[PATH_MAX] = {0};
    int length = snprintf(fresh, sizeof(fresh), "%s.new.XXXXXX", r->path);

    if ((0 > length) || ((size_t)length >= sizeof(fresh))) {
        snprintf(out->text, sizeof(out->text),
                 "Could not rotate log file: path too long\n");
        return;
    }

    int fh = create_log_file(fresh, out);

    if (0 > fh) {
        return;
    }

    if (!ov_log_rotate_files(r->path, r->max_num_files) ||
        (0 != rename(fresh, r->path))) {

        snprintf(out->text, sizeof(out->text), "Could not rotate log file %s\n",
                 r->path);
        close(fh);
        unlink(fresh);
        return;
    }

    r->fh = fh;
}

/*----------------------------------------------------------------------------*/

/* Under g_lock: the output of module and func gets the new file of r */
static void rotation_end_nolock(struct rotation *r, char const *module,
                                char const *func) {

    LOG_ASSERT(0 != r);

    if (!r->active) {
        return;
    }

    r->active = false;
    g_rotating = false;
    g_rotation_fd = -1;
    pthread_cond_broadcast(&g_rotated);

    int fh = r->fh;
    r->fh = -1;

    if (0 > fh) {
        return;
    }

    module_output *mout = output_for(module, func);

    if ((0 == mout->output.log_rotation.path) ||
        (0 != strcmp(mout->output.log_rotation.path, r->path)) ||
        (mout->output.filehandle != r->old)) {

        /* The output was changed meanwhile: nobody writes to the new file,
         * it stays at path (empty) for the next one which rotates it */
        close(fh);
        return;
    }

    int old = mout->output.filehandle;

    mout->output.filehandle = fh;
    mout->filehandle_owned = true;

    if (2 < old) {

        /* The scopes which write to the same descriptor write to the same
         * file, so they follow to the new one. They kept the old one, which
         * is the renamed file by now: their entries ended in the file of
         * the past, and were lost once that one was removed.
         *
         * Not the scopes which rotate another file (follows_rotation): all
         * of them were taken along, into the file of whichever scope
         * rotated last. */
        struct fd_move move = {.from = old, .to = fh, .path = r->path};

        // the global scope, then its modules and their functions
        move_fd_user(0, &g_default_output, &move);

        if (0 != g_default_output.func_outputs) {
            log_hashtable_for_each(g_default_output.func_outputs, move_fd_user,
                                   &move);
        }

        /* Closed once nobody writes to it any more. A scope which stayed
         * keeps it as it had it: lent by the caller, or opened by a
         * rotation before. */
        if (0 == fd_users_nolock(old)) {
            close(old);
        }
    }
}

/*****************************************************************************
                                      LOG
 ****************************************************************************/

static bool log_vng(ov_log_level level, char const *file, char const *function,
                    size_t line, char const *format, va_list ap)
    __attribute__((format(printf, 5, 0)));

static bool log_vng(ov_log_level level, char const *file, char const *function,
                    size_t line, char const *format, va_list ap) {

    int saved_errno = errno;
    bool result = true;

    if ((0 == file) || (0 == format)) {
        errno = saved_errno;
        return false;
    }

    if (((int)level < 0) || (level >= OV_LOG_INVALID)) {
        errno = saved_errno;
        return false;
    }

    /* Forwarded whatever the outputs are set to */
    const bool forward = ov_log_i_forward_wanted(level);

    bool wanted = !(atomic_load_explicit(&g_muted, memory_order_acquire) &&
                    (OV_LOG_ERR < level));

    /* Lock-free fast-path: skip mutex + lookup when level exceeds every
     * configured threshold across the entire process. */
    if ((int)level > atomic_load_explicit(&g_max_level, memory_order_acquire)) {
        wanted = false;
    }

    ov_log_format fmt = OV_LOG_TEXT;
    bool want_stream = false;

    if (wanted) {

        lock();
        module_output *snap = output_for(file, function);
        wanted = (level <= snap->level);
        fmt = snap->output.format;
        want_stream = (0 < snap->output.filehandle);
        unlock();
    }

    if (!wanted && !forward) {
        errno = saved_errno;
        return true;
    }

    /* Only the name shown: the scope is looked up with function as given
     * both times, with "UNKNOWN" the second lookup found the scope of a
     * function of that name, not the one checked above. */
    char const *const shown = (0 != function) ? function : "UNKNOWN";

    ov_log_text_buf tb = {0};
    if (!ov_log_format_vtext(&tb, format, ap)) {
        errno = saved_errno;
        return false;
    }

    if (forward) {
        ov_log_i_forward(level, file, shown, line, tb.data);
    }

    if (!wanted) {
        ov_log_text_buf_clear(&tb);
        errno = saved_errno;
        return true;
    }

    /* Format the complete log line outside g_lock (zero heap alloc fast path) */
    ov_log_buf line_buf;
    ov_log_buf_init(&line_buf);
    bool formatted = false;

    if (want_stream) {
        formatted = ov_log_format_entry(&line_buf, fmt, level, file, shown,
                                        line, tb.data);
    }

    bool use_systemd = false;

    fd_writer *writer = 0;
    int write_fd = -1;
    bool wait_for_writer = false;
    complaint failed;
    failed.text[0] = 0;
    struct rotation rotation; // (not zeroed: its path is set when begun)
    rotation.active = false;
    rotation.fh = -1;

    lock();
    wait_for_rotation_nolock(file, function);

    /* Re-resolve under lock in case outputs changed concurrently */
    module_output *fout = output_for(file, function);

    if (level <= fout->level) {

        use_systemd = fout->output.use.systemd;

        int fd = fout->output.filehandle;

        /* The same text would be twice in the journal. (JSON is not the same:
         * who reads it there gets it still.) */
        if (use_systemd && (OV_LOG_TEXT == fout->output.format) &&
            is_journal_stream(fd)) {
            fd = -1;
        }

        if (0 < fd) {

            if (!formatted || (fout->output.format != fmt)) {
                fmt = fout->output.format;
                formatted = ov_log_format_entry(&line_buf, fmt, level, file,
                                                shown, line, tb.data);
            }

            if (formatted) {
                write_fd = writer_fd_nolock(fd);
                writer = writer_acquire_nolock(fd);
            }

            if ((0 != writer) && (0 <= write_fd)) {

                /* Counted now, written below: the rotation which this
                 * message may cause leaves it in the file it was counted
                 * for (write_fd is that file, also once renamed). */
                ++fout->message_counter;

            } else if (0 != writer) {

                /* No copy of the descriptor (none left, or not open): the
                 * write goes to fd itself, which is the output's only as
                 * long as g_lock is held, and it needs the lock of fd as
                 * well, or its line mixes with the one of a thread which
                 * writes to a copy of fd. That lock is never waited for
                 * under g_lock (a blocked output stopped every thread
                 * which logs): taken first, below, then g_lock again. */
                wait_for_writer = true;

            } else if (formatted && write_all(fd, line_buf.data, line_buf.len)) {

                /* No memory for the lock of fd: then there is none, so
                 * no thread writes to fd or a copy of it, and none can
                 * start while g_lock is held. Written under g_lock. */
                ++fout->message_counter;

            } else {
                result = false;
            }

            if ((0 == writer) && writer_fd_is_copy(write_fd, fd)) {
                close(write_fd);
                write_fd = -1;
            }
        }

        if (!wait_for_writer) {
            rotation_begin_nolock(fout, &rotation, &failed);
        }
    }

    unlock();

    /* Twice at most: a rotation (or a new output) while the lock of the
     * descriptor was waited for gives the output another descriptor, the
     * line goes there then, once. */
    for (int attempt = 0; wait_for_writer && (attempt < 2); ++attempt) {

        bool again = false;

        // order: the lock of the descriptor, then g_lock
        pthread_mutex_lock(&writer->mutex);
        lock();
        wait_for_rotation_nolock(file, function);

        // the output may have changed meanwhile
        fout = output_for(file, function);

        if ((level <= fout->level) && (writer->fd == fout->output.filehandle)) {

            /* A descriptor may have become free meanwhile: then the write
             * goes to a copy, without g_lock, as any other one. Without a
             * copy fd is written to under g_lock: it may be closed (and its
             * number taken by another file) by whoever holds g_lock. */
            int copy = writer_fd_nolock(writer->fd);

            if (writer_fd_is_copy(copy, writer->fd)) {

                ++fout->message_counter;
                rotation_begin_nolock(fout, &rotation, &failed);
                unlock();

                if (!write_all(copy, line_buf.data, line_buf.len)) {
                    result = false;
                }

                close(copy);
                lock();

            } else if (write_all(writer->fd, line_buf.data, line_buf.len)) {

                ++fout->message_counter;
                rotation_begin_nolock(fout, &rotation, &failed);

            } else {
                result = false;
            }

        } else if ((level <= fout->level) && (0 == attempt) &&
                   (0 < fout->output.filehandle)) {

            // another descriptor by now (rotated): written there
            again = true;

        } else if (level <= fout->level) {

            // another output by now: not written
            result = false;
        }

        // unlocked before its release may free it
        pthread_mutex_unlock(&writer->mutex);
        writer_release_nolock(writer);
        writer = 0;

        if (again && (fout->output.format != fmt)) {
            fmt = fout->output.format;
            if (!ov_log_format_entry(&line_buf, fmt, level, file, shown, line,
                                     tb.data)) {
                again = false;
                result = false;
            }
        }

        if (again) {
            writer = writer_acquire_nolock(fout->output.filehandle);
        }

        if (again && (0 == writer)) {

            /* No memory for the lock of the descriptor: none writes to it
             * then (see above), written under g_lock */
            if (write_all(fout->output.filehandle, line_buf.data,
                          line_buf.len)) {
                ++fout->message_counter;
                rotation_begin_nolock(fout, &rotation, &failed);
            } else {
                result = false;
            }
            again = false;
        }

        unlock();

        // (never set again by the second attempt)
        wait_for_writer = again;
    }

    /* Before the write below: a thread which waits for the rotation may
     * hold the lock of the descriptor (wait_for_writer) */
    if (rotation.active) {

        rotation_files(&rotation, &failed);

        lock();
        rotation_end_nolock(&rotation, file, function);
        unlock();
    }

    if (0 != writer) {

        pthread_mutex_lock(&writer->mutex);
        bool written = write_all(write_fd, line_buf.data, line_buf.len);
        pthread_mutex_unlock(&writer->mutex);

        if (!written) {
            result = false;
        }

        if (writer_fd_is_copy(write_fd, writer->fd)) {
            close(write_fd);
        }

        lock();
        writer_release_nolock(writer);
        unlock();
    }

    complain(&failed);

    if (use_systemd && !log_to_systemd((int)level, file, shown, line, tb.data)) {
        result = false;
    }

    ov_log_buf_clear(&line_buf);
    ov_log_text_buf_clear(&tb);

    errno = saved_errno;
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_log_vng(ov_log_level level, char const *file, char const *function,
                size_t line, char const *format, va_list ap) {

    const int cancel = cancel_disable();
    const bool result = log_vng(level, file, function, line, format, ap);
    cancel_restore(cancel);

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_log_ng(ov_log_level level, char const *file, char const *function,
               size_t line, char const *format, ...) {

    va_list ap;
    va_start(ap, format);
    bool result = ov_log_vng(level, file, function, line, format, ap);
    va_end(ap);

    return result;
}

/*----------------------------------------------------------------------------*/

void ov_log_mute(void) {
    atomic_store_explicit(&g_muted, true, memory_order_release);
}

/*----------------------------------------------------------------------------*/

void ov_log_unmute(void) {
    atomic_store_explicit(&g_muted, false, memory_order_release);
}

/*----------------------------------------------------------------------------*/

bool ov_log_is_muted(void) {
    return atomic_load_explicit(&g_muted, memory_order_acquire);
}
