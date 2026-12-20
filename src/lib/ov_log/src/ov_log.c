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
#include <sys/stat.h>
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

/*----------------------------------------------------------------------------*/

static void atfork_prepare(void) { pthread_mutex_lock(&g_lock); }

static void atfork_release(void) { pthread_mutex_unlock(&g_lock); }

static void atfork_child(void) {

    /* The threads which wrote in the parent do not exist in the child: a
     * lock of a descriptor they held stays locked for good. Their records
     * are left (not freed, a lock held must not be destroyed), the child
     * starts without any. */
    g_writers = 0;
    pthread_mutex_unlock(&g_lock);
}

/*----------------------------------------------------------------------------*/

static void lock_init(void) {

    /* Ensure a fork() while another thread is logging never leaves g_lock
     * permanently locked in the child process. */
    pthread_atfork(atfork_prepare, atfork_release, atfork_child);
}

/*----------------------------------------------------------------------------*/

static void lock(void) {

    pthread_once(&g_lock_once, lock_init);
    pthread_mutex_lock(&g_lock);
}

/*----------------------------------------------------------------------------*/

static void unlock(void) { pthread_mutex_unlock(&g_lock); }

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

int ov_log_set_output(char const *module_name, char const *function_name,
                      ov_log_level level, const ov_log_output output) {

    module_output *scope = 0;

    lock();
    int old =
        set_output_nolock(module_name, function_name, level, output, &scope);
    unlock();

    return old;
}

/*----------------------------------------------------------------------------*/

int ov_log_set_output_file(char const *module_name, char const *function_name,
                           ov_log_level level, const ov_log_output output) {

    const int given = output.filehandle;

    ov_log_output shared = output;
    bool owned = (2 < given);
    module_output *scope = 0;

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

/* Time a descriptor which does not block gets to take the rest of a record */
#define WRITE_REST_MSEC 100

static bool write_all(int fh, char const *data, size_t length) {

    bool begun = false;

    while (0 < length) {

        ssize_t written = write(fh, data, length);

        if (0 > written) {

            if (EINTR == errno) {
                continue;
            }

            /* Nobody reads fast enough. A record which was not begun is
             * dropped; one which was is finished, else the next one is
             * appended to half a line. Waited for once. */
            if (begun && ((EAGAIN == errno) || (EWOULDBLOCK == errno))) {

                begun = false;
                struct pollfd wait = {.fd = fh, .events = POLLOUT};

                if (0 < poll(&wait, 1, WRITE_REST_MSEC)) {
                    continue;
                }
            }

            return false;
        }

        if (0 == written) {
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

#if OV_ARCH == OV_LINUX
/* Report the caller's source location rather than ov_log.c */
#define SD_JOURNAL_SUPPRESS_LOCATION
#include <systemd/sd-journal.h>
#endif

/*----------------------------------------------------------------------------*/

static bool log_to_systemd(int level, char const *file, char const *func,
                           size_t line, char const *const text) {

/* As the include above: the include guard of sd-journal.h is private to
 * systemd, with another one nothing was sent to the journal. */
#if OV_ARCH == OV_LINUX

    /* Journal priorities match syslog (0..7) */
    if (level > OV_LOG_DEBUG) {
        level = OV_LOG_DEBUG;
    }

    return 0 <= sd_journal_send("MESSAGE=%s:%zu (%s): %s", file, line, func,
                                text, "PRIORITY=%i", level, "CODE_FILE=%s",
                                file, "CODE_LINE=%zu", line, "CODE_FUNC=%s",
                                func, NULL);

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

static bool rotate_log_if_required(module_output *mout, complaint *out) {

    LOG_ASSERT(0 != mout);

    char const *path = mout->output.log_rotation.path;

    if (0 == path) {
        return true;
    }

    if (mout->output.log_rotation.messages_per_file > mout->message_counter) {
        return true;
    }

    /* Reset counter so a failing rotation retries after the next interval */
    mout->message_counter = 0;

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

    /* The new file first, under a name of its own: the log goes on with the
     * file it has if there is none (no descriptor or inode left). The files
     * were renamed before, with each attempt, and so the older ones deleted
     * one after the other. */
    char fresh[PATH_MAX] = {0};
    int length = snprintf(fresh, sizeof(fresh), "%s.new.XXXXXX", path);

    if ((0 > length) || ((size_t)length >= sizeof(fresh))) {
        snprintf(out->text, sizeof(out->text),
                 "Could not rotate log file: path too long\n");
        return false;
    }

    int fh = create_log_file(fresh, out);

    if (0 > fh) {
        return false;
    }

    if (!ov_log_rotate_files(path, kept.max_num_files) ||
        (0 != rename(fresh, path))) {

        snprintf(out->text, sizeof(out->text), "Could not rotate log file %s\n",
                 path);
        close(fh);
        unlink(fresh);
        return false;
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
        struct fd_move move = {.from = old, .to = fh, .path = path};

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

    return true;
}

/*****************************************************************************
                                      LOG
 ****************************************************************************/

bool ov_log_vng(ov_log_level level, char const *file, char const *function,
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

    lock();

    /* Re-resolve under lock in case outputs changed concurrently */
    module_output *fout = output_for(file, function);

    if (level <= fout->level) {

        use_systemd = fout->output.use.systemd;

        int fd = fout->output.filehandle;

        if (0 < fd) {

            if (!formatted || (fout->output.format != fmt)) {
                formatted = ov_log_format_entry(&line_buf, fout->output.format,
                                                level, file, shown, line,
                                                tb.data);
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
            rotate_log_if_required(fout, &failed);
        }
    }

    unlock();

    if (wait_for_writer) {

        // order: the lock of the descriptor, then g_lock
        pthread_mutex_lock(&writer->mutex);
        lock();

        // the output may have changed meanwhile
        fout = output_for(file, function);

        if ((level <= fout->level) && (writer->fd == fout->output.filehandle) &&
            write_all(writer->fd, line_buf.data, line_buf.len)) {

            ++fout->message_counter;
            rotate_log_if_required(fout, &failed);

        } else if (level <= fout->level) {

            // another output by now, or the write failed: not written
            result = false;
        }

        // unlocked before its release may free it
        pthread_mutex_unlock(&writer->mutex);
        writer_release_nolock(writer);
        writer = 0;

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
