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
        @file           ov_core_log.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "../include/ov_core_log.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_arch/ov_arch_pthread.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_log/ov_log_forward.h>
#include <ov_value/ov_log_value.h>
#include <ov_worm/ov_worm.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAGIC_BYTES 0xc109

/* Own messages written at once */
#define OWN_ENTRIES 1000
#define OWN_BYTES (1024 * 1024)

#define PURGE_SEC 3600
#define LIMIT_SEC 300 // the size

#define CLIENT_SHARE 4 // of the size, for the messages of clients

#define KEY_LENGTH 64 // of a key created
#define KEY_SIZE 1024

/* A daemon claims host and pid of each message: each process it names is a
 * store, with directories, files and a sync of its own. Stores of one package,
 * and of one daemon within STORES_SEC, without the messages of further
 * processes, which go to the overflow store of the daemon. */
#define PACKAGE_STORES 16
#define DAEMON_STORES 64
#define STORES_SEC 300
#define SENDERS 64 // daemons tracked at once
#define SENDER_SIZE 256

/* Packages remembered at once, a daemon waits for the answer to one before it
 * sends the next one */
#define PACKAGES 128
#define UUID_SIZE 64

/* A store with a lasting read error is set aside after this time, which doubles
 * if the next store has it as well: it is the disk then. Whoever did not write
 * for FAILING_FORGET_SEC begins again. */
#define FAILING 64 // stores tracked at once
#define FAILING_SEC 60
#define FAILING_TRIES 10
#define FAILING_FORGET_SEC 600

/* <path>/.clock: what clock_ahead knows, seen in the first line, top, doubt
 * and behind in the second one */
#define CLOCK_FILE ".clock"
#define CLOCK_SLACK_SEC 60
#define DAY_SEC (24 * 60 * 60)

/* <path>/<name of the daemon>/0.client: a store of the clients, which have a
 * part of the size only, so that it removes no messages of the daemons. */
#define OVERFLOW_PID 0

struct ov_core_log {

    uint16_t magic_bytes;
    ov_core_log_config config;

    /* Of the stores: none is removed while it is written to. Not
     * ov_thread_lock, which logs if it has to wait. */
    pthread_mutex_t lock;
    char key[KEY_SIZE]; // empty until it is needed
    bool failed;        // logged once, until it works again

    /* The stores each daemon wrote to lately (hashes), locked by lock */
    struct sender {
        char name[SENDER_SIZE];
        time_t since;
        size_t count;
        uint64_t stores[DAEMON_STORES];
    } senders[SENDERS];

    /* The last packages of the daemons, locked by lock: one is sent again if
     * it was written in part only, or if its answer was lost. What is in the
     * stores is not written once more. */
    struct package {
        char sender[SENDER_SIZE];
        char uuid[UUID_SIZE];
        uint64_t hash; // of the messages
        size_t count;
        bool complete;
        bool *stored; // of each message, NULL if complete
    } packages[PACKAGES];
    size_t next_package; // the oldest one

    /* The stores which cannot be written to, locked by lock */
    struct failing {
        uint64_t store; // hash of the path
        int64_t since;  // monotonic clock, of the first failure, 0: works
        int64_t last;   // of the last one, 0: not used
        unsigned tries; // to set it aside
    } failing[FAILING];

    /* What is known of the time, see clock_ahead. Locked by lock. */
    struct {
        int64_t seen; // latest time known, seconds since 1970
        int64_t mono; // monotonic clock then

        int64_t top;    // latest time of the clock
        int64_t doubt;  // seconds this host was running with a clock ahead
        int64_t behind; // seconds without a break it was behind top

        int64_t taken; // small jumps not counted since the start, not saved
    } clock;

    struct {

        pthread_t id;
        pthread_mutex_t lock;
        pthread_cond_t wake;
        bool stop;

        ov_log_entry *own; // not written yet

    } thread;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      KEY
 *
 *      ------------------------------------------------------------------------
 */

/* At its place in one step, and never instead of one which is there */
static bool put_key(const char *temporary, const char *path, const char *dir) {

    if ((0 != link(temporary, path)) && (EEXIST != errno)) {

        // a file system without links
        const int error = errno;
        if ((EPERM != error) && (ENOTSUP != error) && (EOPNOTSUPP != error) &&
            (ENOSYS != error))
            return false;

        // (another process was first: its key is used)
        if ((0 != access(path, F_OK)) && (0 != rename(temporary, path)))
            return false;
    }

    int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (-1 != fd) {
        fsync(fd);
        close(fd);
    }
    return true;
}

/*----------------------------------------------------------------------------*/

/* A key which is there in part only, as the host went down, is none: nothing
 * was logged any more until somebody removed it */
static bool create_key(const char *path) {

    static const char digits[] = "0123456789abcdef";

    char dir[PATH_MAX] = {0};
    char key[KEY_LENGTH + 1] = {0};
    char *ptr = key;

    snprintf(dir, sizeof(dir), "%s", path);

    char *slash = strrchr(dir, '/');
    if (!slash) {
        snprintf(dir, sizeof(dir), ".");
    } else if (slash == dir) {
        slash[1] = 0;
    } else {
        *slash = 0;
        if (!ov_dir_tree_create(dir)) return false;
    }

    char temporary[PATH_MAX + 8] = {0};
    snprintf(temporary, sizeof(temporary), "%s.XXXXXX", path);

    if (!ov_random_string(&ptr, sizeof(key), digits)) return false;

    int fd = mkstemp(temporary); // (for the owner only)
    if (-1 == fd) {
        ov_arch_explicit_bzero(key, sizeof(key));
        return false;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    bool ok = (KEY_LENGTH == write(fd, key, KEY_LENGTH)) && (0 == fsync(fd));
    ok = (0 == close(fd)) && ok;
    ov_arch_explicit_bzero(key, sizeof(key));

    ok = ok && put_key(temporary, path, dir);

    const int error = errno;
    unlink(temporary);
    errno = error;
    return ok;
}

/*----------------------------------------------------------------------------*/

/* With the lock held */
static bool load_key(ov_core_log *self) {

    const char *path = self->config.key;
    char key[KEY_SIZE] = {0};

    if (0 != self->key[0]) return true;

    if ((0 != access(path, F_OK)) && (ENOENT == errno) && !create_key(path))
        return false;

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (-1 == fd) return false;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode)) {
        close(fd);
        ov_log_error("key file %s is not a regular file", path);
        errno = EINVAL;
        return false;
    }

    if (0 != (st.st_mode & 0077)) {
        ov_log_warning("key file %s has overly permissive mode %04o",
                       path, (unsigned)(st.st_mode & 0777));
    }

    size_t total = 0;
    bool read_ok = true;
    while (total < sizeof(key)) {
        ssize_t n = read(fd, key + total, sizeof(key) - total);
        if (n < 0) {
            if (EINTR == errno) continue;
            read_ok = false;
            break;
        }
        if (0 == n) break;
        total += (size_t)n;
    }
    close(fd);

    // a key which is too long is not cut
    bool ok = read_ok && (0 < total) && (total < sizeof(key));

    if (ok) {
        key[strcspn(key, "\r\n")] = 0;
        ok = (0 != key[0]);
        memcpy(self->key, key, sizeof(key));
    } else {
        ov_log_error("no usable key in %s", path);
        errno = EINVAL;
    }

    ov_arch_explicit_bzero(key, sizeof(key));
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      STORES (messages of the caller are not queued, see ov_log_forward_pause)
 *
 *      ------------------------------------------------------------------------
 */

/* Name of the directory of a host: told by the daemon, so it must not lead to
 * anywhere else */
static void host_to_name(const char *host, char out[NAME_MAX + 1]) {

    snprintf(out, NAME_MAX + 1, "%s", host[0] ? host : "unknown");

    for (char *c = out; *c; c++) {

        if (!isalnum((unsigned char)*c) && !strchr(".-_", *c)) *c = '_';
        if (!isascii((unsigned char)*c)) *c = '_';
    }

    if ('.' == out[0]) out[0] = '_';
}

/*----------------------------------------------------------------------------*/

#define DAMAGED ".damaged-"

/* Store of messages passed on for others: host and pid are what a client claims,
 * which may be the ones of a daemon */
#define CLIENT ".client"

/* A store nothing can be written to any more is set aside: refused again and
 * again, it kept back the messages of all other processes of its package, or had
 * them written once more with each try. The same for one which cannot be read,
 * see store_failed. */
static bool set_aside(const char *path) {

    char other[PATH_MAX] = {0};
    const long long now = (long long)time(NULL);

    for (long long i = 0; i < 100; i++) {

        int size = snprintf(other, sizeof(other), "%s" DAMAGED "%lld", path,
                            now + i);
        if ((0 > size) || (PATH_MAX <= size)) return false;

        if (0 == access(other, F_OK)) continue;
        if (ENOENT != errno) return false; // the file system is gone

        if (0 != rename(path, other)) return false;

        ov_log_error("the log store %s is damaged or cannot be read, kept as %s", path, other);
        return true;
    }

    return false;
}

/* <pid> or <pid>.client, and the same with .damaged-<time> */
static bool is_store_name(const char *name) {

    static const char digits[] = "0123456789";

    size_t len = strspn(name, digits);
    if (0 == len) return false;

    name += len;
    if (0 == strncmp(name, CLIENT, strlen(CLIENT))) name += strlen(CLIENT);
    if (0 == name[0]) return true;

    if (0 != strncmp(name, DAMAGED, strlen(DAMAGED))) return false;

    name += strlen(DAMAGED);
    return (0 != name[0]) && (strlen(name) == strspn(name, digits));
}

/*----------------------------------------------------------------------------*/

static int64_t monotonic_sec(void) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec;
}

/*----------------------------------------------------------------------------*/

static uint64_t path_hash(const char *path) {

    // FNV-1a
    uint64_t hash = 0xcbf29ce484222325ULL;

    for (const char *c = path; *c; c++)
        hash = (hash ^ (uint8_t)*c) * 0x100000001b3ULL;

    return hash;
}

/* NULL if the store did not fail lately */
static struct failing *failing_of(ov_core_log *self, const char *path,
                                  int64_t now) {

    const uint64_t store = path_hash(path);

    for (size_t i = 0; i < FAILING; i++) {

        struct failing *f = &self->failing[i];

        if ((0 == f->last) || (store != f->store)) continue;
        if (now - f->last <= FAILING_FORGET_SEC) return f;

        *f = (struct failing){0};
    }

    return NULL;
}

/* Whether there is any store which cannot be written to */
static bool is_any_failing(const ov_core_log *self, int64_t now) {

    for (size_t i = 0; i < FAILING; i++)
        if ((0 != self->failing[i].last) && (0 != self->failing[i].since) &&
            (now - self->failing[i].last <= FAILING_FORGET_SEC))
            return true;

    return false;
}

/* The error is of the store, and not of this process or of its rights. Not
 * damage, which is EBADMSG: the disk may read the file again a moment later. */
static bool is_read_error(int err) {

#ifdef EUCLEAN
    if (EUCLEAN == err) return true;
#endif
    return (EIO == err) || (ESTALE == err);
}

/* No store can be written to with it */
static bool is_error_of_all(int err) {

    switch (err) {
    case EMFILE:
    case ENFILE:
    case ENOMEM:
    case ENOSPC:
    case EROFS:
#ifdef EDQUOT
    case EDQUOT:
#endif
        return true;
    default:
        return false;
    }
}

/* Remember that the store failed with err.
 * @returns true if it did for long enough to be set aside */
static bool store_failed(ov_core_log *self, const char *path, int err,
                         int64_t now) {

    struct failing *f = failing_of(self, path, now);

    if (!f) {

        // (none left: the ones there are set aside or forgotten first)
        for (size_t i = 0; !f && (i < FAILING); i++)
            if ((0 == self->failing[i].last) ||
                (now - self->failing[i].last > FAILING_FORGET_SEC))
                f = &self->failing[i];

        if (!f) return false;

        *f = (struct failing){.store = path_hash(path), .since = now};
    }

    // (0 is not used)
    f->last = (0 < now) ? now : 1;
    if (0 == f->since) f->since = f->last;

    if (!is_read_error(err)) {
        f->since = now;
        return false;
    }

    if (now - f->since < ((int64_t)FAILING_SEC << f->tries)) return false;

    if (FAILING_TRIES > f->tries) f->tries++;
    f->since = now;
    return true;
}

/* The first write to a new store reads nothing: the tries are kept, or one was
 * set aside each minute while the disk fails */
static void store_works(ov_core_log *self, const char *path, int64_t now) {

    struct failing *f = failing_of(self, path, now);
    if (!f) return;

    f->since = 0;
    if (0 == f->tries) *f = (struct failing){0};
}

/*----------------------------------------------------------------------------*/

/* One record: messages of one process.
 * @returns false with errno */
static bool write_record(ov_core_log *self, const ov_value *daemon,
                         const char *host, uint64_t pid, bool client,
                         ov_value *messages) {

    char name[NAME_MAX + 1] = {0};
    char path[PATH_MAX] = {0};
    bool ok = false;
    int err = ENOMEM;

    ov_value *record = ov_value_object();
    ov_value *copy = ov_value_clone(messages);
    ov_value *from = NULL;

    host_to_name(host, name);

    int size = snprintf(path, sizeof(path), "%s/%s/%" PRIu64 "%s",
                        self->config.path, name, pid, client ? CLIENT : "");

    if ((0 > size) || (PATH_MAX <= size)) goto done;

    if (daemon) {

        /* (Type and name only: the rest is what the daemon sent, nested as
         * deep as it liked, and is not for a log) */
        const char *keys[] = {"type", "name"};
        from = ov_value_object();

        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {

            const ov_value *given = ov_value_object_get(daemon, keys[i]);
            if (!ov_value_is_string(given)) continue;

            ov_value *value = ov_value_clone(given);
            if (!value || !ov_value_object_set(from, keys[i], value)) {
                ov_value_free(value);
                goto done;
            }
        }

        if (!ov_value_object_set(record, "daemon", from)) goto done;
        from = NULL;
    }

    if (!copy || !ov_value_object_set(record, "messages", copy)) goto done;
    copy = NULL;

    errno = 0;
    if (!load_key(self)) goto done;

    ok = ov_worm_log(path, record, self->key);
    if (!ok) err = errno;

    const int64_t now = monotonic_sec();

    if (!ok) {

        /* A read error may be gone with the next try. One which lasts kept back
         * all messages of the process for good. */
        const bool lasting = store_failed(self, path, err, now);

        if (((EBADMSG == err) || lasting) && set_aside(path)) {
            errno = 0;
            ok = ov_worm_log(path, record, self->key);
            if (!ok) err = errno;
        }
    }

    if (ok) store_works(self, path, now);

done:
    ov_value_free(from);
    ov_value_free(copy);
    ov_value_free(record);
    if (!ok) errno = err;
    return ok;
}

/*----------------------------------------------------------------------------*/

static const char *host_of(const ov_value *message) {

    return ov_value_get_string(ov_value_object_get(message, "host"));
}

static uint64_t pid_of(const ov_value *message) {

    double d = ov_value_get_number(ov_value_object_get(message, "pid"));
    if (!isfinite(d) || (d < 0.0) || (d >= 18446744073709551616.0))
        return 0;
    return (uint64_t)d;
}

/*----------------------------------------------------------------------------*/

static bool is_of_client(const ov_value *message) {

    const char *origin =
        ov_value_get_string(ov_value_object_get(message, "origin"));

    return origin && (0 != origin[0]);
}

/*----------------------------------------------------------------------------*/

static bool same_process(const ov_value *a, const ov_value *b) {

    return (is_of_client(a) == is_of_client(b)) && (pid_of(a) == pid_of(b)) && (0 == strcmp(host_of(a), host_of(b)));
}

/*----------------------------------------------------------------------------*/

/* Of a daemon: type/name, empty for none */
static void sender_name(const ov_value *daemon, char out[SENDER_SIZE]) {

    const char *type =
        ov_value_get_string(ov_value_object_get(daemon, "type"));
    const char *name =
        ov_value_get_string(ov_value_object_get(daemon, "name"));

    out[0] = 0;
    if (daemon)
        snprintf(out, SENDER_SIZE, "%s/%s", type ? type : "",
                 name ? name : "");
}

/*----------------------------------------------------------------------------*/

/* The table of a daemon, begun again each STORES_SEC. The one used least
 * lately is taken for a daemon which has none. */
static struct sender *sender_of(ov_core_log *self, const char *name) {

    const time_t now = time(NULL);
    struct sender *found = NULL;
    struct sender *oldest = &self->senders[0];

    for (size_t i = 0; !found && (i < SENDERS); i++) {

        struct sender *sender = &self->senders[i];

        if (0 == strcmp(sender->name, name)) found = sender;
        if (sender->since < oldest->since) oldest = sender;
    }

    if (!found) {
        found = oldest;
        memset(found, 0, sizeof(*found));
        snprintf(found->name, sizeof(found->name), "%s", name);
        found->since = now;
    }

    // (the clock may be set back)
    if ((now < found->since) || (now - found->since >= STORES_SEC)) {
        found->count = 0;
        found->since = now;
    }

    return found;
}

/*----------------------------------------------------------------------------*/

static uint64_t store_hash(const ov_value *message) {

    // FNV-1a: a collision lets a store through, it adds none
    uint64_t hash = 0xcbf29ce484222325ULL;
    const char *host = host_of(message);
    const uint64_t pid = pid_of(message);

    for (const char *c = host ? host : ""; *c; c++)
        hash = (hash ^ (uint8_t)*c) * 0x100000001b3ULL;

    for (size_t i = 0; i < sizeof(pid); i++)
        hash = (hash ^ ((pid >> (8 * i)) & 0xff)) * 0x100000001b3ULL;

    return (hash ^ (is_of_client(message) ? 1 : 2)) * 0x100000001b3ULL;
}

/*----------------------------------------------------------------------------*/

/* Whether the daemon may write to one more store */
static bool sender_allows(struct sender *sender, uint64_t store) {

    if (!sender) return true;

    for (size_t i = 0; i < sender->count; i++)
        if (store == sender->stores[i]) return true;

    if (DAEMON_STORES <= sender->count) return false;

    sender->stores[sender->count++] = store;
    return true;
}

/*----------------------------------------------------------------------------*/

/* One record for each process: the messages of the clients of a vocs are mixed,
 * and each record waits for the disk. Messages of more processes than a
 * daemon may have stores for (see PACKAGE_STORES) are written in one record
 * to its overflow store, with their own host and pid.
 *
 * A process whose store cannot be written to does not keep back the others. Not
 * without stored: all of them were written once more with the next try.
 *
 * @param messages  checked by ov_log_value_check
 * @param stored    set for each message which is in a store, also if others
 *                  could not be written. The ones set already are not written.
 *                  For count of them, may be NULL */
static bool write_messages(ov_core_log *self, const ov_value *daemon,
                           const ov_value *messages, bool *stored) {

    const size_t count = ov_value_array_count(messages);
    if (0 == count) return true;

    char name[SENDER_SIZE] = {0};
    sender_name(daemon, name);

    // (the messages of the control itself: one process, and its clients)
    struct sender *sender = daemon ? sender_of(self, name) : NULL;

    bool *written = calloc(count, sizeof(bool));
    ov_value *overflow = ov_value_array();
    bool *late = calloc(count, sizeof(bool)); // the ones of overflow
    bool ok = (NULL != written) && (NULL != overflow) && (NULL != late);
    bool all = true;
    size_t stores = 0;

    if (ok && stored) memcpy(written, stored, count * sizeof(bool));

    for (size_t i = 0; ok && (i < count); i++) {

        if (written[i]) continue;

        const ov_value *first = ov_value_array_get(messages, i);

        bool allowed = !daemon || ((stores < PACKAGE_STORES) &&
                                   sender_allows(sender, store_hash(first)));
        if (allowed) ++stores;

        ov_value *group = allowed ? ov_value_array() : overflow;

        // (the overflow store is written last: these are not stored yet)
        for (size_t k = i; ok && (k < count); k++) {

            const ov_value *message = ov_value_array_get(messages, k);

            if (written[k] || !same_process(message, first)) continue;

            ov_value *copy = ov_value_clone(message);
            ok = copy && ov_value_array_push(group, copy);
            if (!ok) ov_value_free(copy);
            written[k] = true;
            late[k] = !allowed;
        }

        if (!allowed) continue;

        const bool done =
            ok && write_record(self, daemon, host_of(first), pid_of(first),
                               is_of_client(first), group);
        const int err = errno;

        ov_value_free(group);

        if (!done) {
            all = false;
            ok = ok && stored && (0 != self->key[0]) && !is_error_of_all(err);
        }

        for (size_t k = i; done && stored && (k < count); k++)
            if (same_process(ov_value_array_get(messages, k), first))
                stored[k] = true;
    }

    const size_t left = ov_value_array_count(overflow);

    if (ok && (0 < left)) {

        const char *daemon_name =
            ov_value_get_string(ov_value_object_get(daemon, "name"));

        ov_log_warning("log messages of more processes than %i in a package, "
                       "or than %i within %i seconds, of daemon %s: %zu of "
                       "them written to its overflow store",
                       PACKAGE_STORES, DAEMON_STORES, STORES_SEC, name, left);

        ok = write_record(self, daemon, daemon_name ? daemon_name : "",
                          OVERFLOW_PID, true, overflow);

        for (size_t k = 0; ok && stored && (k < count); k++)
            if (late[k]) stored[k] = true;
    }

    ov_value_free(overflow);
    free(written);
    free(late);
    return ok && all;
}

/*----------------------------------------------------------------------------*/

static uint64_t messages_hash(const ov_value *messages) {

    // FNV-1a
    uint64_t hash = 0xcbf29ce484222325ULL;
    char *text = ov_value_json_encode(messages);

    for (const char *c = text ? text : ""; *c; c++)
        hash = (hash ^ (uint8_t)*c) * 0x100000001b3ULL;

    free(text);
    return hash;
}

/*----------------------------------------------------------------------------*/

/* With the lock held: the package of uuid, a new one if it is not known. NULL
 * without uuid (not remembered). */
static struct package *package_of(ov_core_log *self, const ov_value *daemon,
                                  const char *uuid, const ov_value *messages) {

    char sender[SENDER_SIZE] = {0};
    const size_t count = ov_value_array_count(messages);

    if (!uuid || !uuid[0] || (UUID_SIZE <= strlen(uuid)) || (0 == count))
        return NULL;

    sender_name(daemon, sender);
    const uint64_t hash = messages_hash(messages);

    for (size_t i = 0; i < PACKAGES; i++) {

        struct package *package = &self->packages[i];

        // (others with the uuid of one before are written as any other)
        if ((count == package->count) && (hash == package->hash) &&
            (0 == strcmp(uuid, package->uuid)) &&
            (0 == strcmp(sender, package->sender)))
            return package;
    }

    bool *stored = calloc(count, sizeof(bool));
    if (!stored) return NULL;

    struct package *package = &self->packages[self->next_package];
    self->next_package = (self->next_package + 1) % PACKAGES;

    free(package->stored);
    *package = (struct package){.hash = hash, .count = count, .stored = stored};
    snprintf(package->sender, sizeof(package->sender), "%s", sender);
    snprintf(package->uuid, sizeof(package->uuid), "%s", uuid);
    return package;
}

/*----------------------------------------------------------------------------*/

/* @param uuid  of the package of a daemon, NULL: not remembered
 * @param again may be NULL, set to true if all of it was written before */
static bool write_locked(ov_core_log *self, const ov_value *daemon,
                         const char *uuid, const ov_value *messages,
                         bool *stored, bool *again) {

    pthread_mutex_lock(&self->lock);

    struct package *package = package_of(self, daemon, uuid, messages);

    if (package && package->complete) {
        pthread_mutex_unlock(&self->lock);
        if (again) *again = true;
        return true;
    }

    if (package) stored = package->stored;

    bool ok = write_messages(self, daemon, messages, stored);

    if (ok && package) {
        package->complete = true;
        free(package->stored);
        package->stored = NULL;
    }

    /* (not with the next package of another process, while a store still
     * fails: both were logged again and again) */
    const bool failed =
        !ok || (self->failed && is_any_failing(self, monotonic_sec()));
    const bool changed = (failed != self->failed);
    self->failed = failed;

    pthread_mutex_unlock(&self->lock);

    if (changed && !failed)
        ov_log_info("log messages are written to %s again", self->config.path);

    if (changed && failed)
        ov_log_error("failed to write log messages to %s, tried again",
                     self->config.path);

    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      REMOVE OLD MESSAGES
 *
 *      ------------------------------------------------------------------------
 */

/* Directory path/name, not a link to one. "." and ".." are none, as no name
 * created here begins with a dot. */
static bool sub_dir(const char *path, const char *name, char out[PATH_MAX]) {

    struct stat st = {0};

    if ('.' == name[0]) return false;

    int size = snprintf(out, PATH_MAX, "%s/%s", path, name);

    return (0 < size) && (PATH_MAX > size) && (0 == lstat(out, &st)) &&
           S_ISDIR(st.st_mode);
}

/*----------------------------------------------------------------------------*/

/* Nothing but the files ov_worm needs to write (which begin with a dot) */
static bool is_empty_store(const char *path) {

    DIR *dir = opendir(path);
    if (!dir) return false;

    bool empty = true;
    struct dirent *entry = NULL;

    while (empty && (NULL != (entry = readdir(dir))))
        empty = ('.' == entry->d_name[0]);

    closedir(dir);
    return empty;
}

/*----------------------------------------------------------------------------*/

/* Call visit for each store */
static void for_each_store(ov_core_log *self,
                           void (*visit)(ov_core_log *self, const char *host,
                                         const char *store, void *data),
                           void *data) {

    char host[PATH_MAX] = {0};
    char store[PATH_MAX] = {0};
    struct dirent *entry = NULL;

    // nothing was written yet
    DIR *dir = opendir(self->config.path);
    if (!dir) return;

    while (NULL != (entry = readdir(dir))) {

        if (!sub_dir(self->config.path, entry->d_name, host)) continue;

        DIR *stores = opendir(host);
        if (!stores) continue;

        while (NULL != (entry = readdir(stores))) {

            const char *name = entry->d_name;

            if (is_store_name(name) && sub_dir(host, name, store))
                visit(self, host, store, data);
        }

        closedir(stores);

        // fails as long as there is any store
        pthread_mutex_lock(&self->lock);
        rmdir(host);
        pthread_mutex_unlock(&self->lock);
    }

    closedir(dir);
}

/*----------------------------------------------------------------------------*/

static void remove_if_empty(const char *store) {

    if (is_empty_store(store) && !ov_dir_tree_remove(store))
        ov_log_error("failed to remove %s", store);
}

/*----------------------------------------------------------------------------*/

static bool clock_path(const ov_core_log *self, const char *suffix,
                       char out[PATH_MAX]) {

    int size = snprintf(out, PATH_MAX, "%s/" CLOCK_FILE "%s",
                        self->config.path, suffix);
    return (0 < size) && (PATH_MAX > size);
}

/* The time seen last, 0 if there is none (nothing else is set then) */
static int64_t clock_load(ov_core_log *self) {

    char path[PATH_MAX] = {0};
    char text[100] = {0};

    if (!clock_path(self, "", path)) return 0;

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (-1 == fd) return 0;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode)) {
        close(fd);
        return 0;
    }

    ssize_t size = read(fd, text, sizeof(text) - 1);
    close(fd);

    // (not a part of a number: with the newline)
    char *end = NULL;
    const long long seen = (0 < size) ? strtoll(text, &end, 10) : 0;
    if ((0 >= seen) || !end || ('\n' != *end)) return 0;

    // all of the second line, or none
    char *next = NULL;
    long long top = strtoll(end + 1, &next, 10);
    long long doubt = (' ' == *next) ? strtoll(next + 1, &next, 10) : -1;
    long long behind = (' ' == *next) ? strtoll(next + 1, &next, 10) : -1;

    if (('\n' != *next) || (0 >= top) || (0 > doubt) || (0 > behind)) {
        top = seen;
        doubt = 0;
        behind = 0;
    }

    self->clock.top = (int64_t)top;
    self->clock.doubt = (int64_t)doubt;
    self->clock.behind = (int64_t)behind;
    return (int64_t)seen;
}

/* Nothing depends on it but the time messages are kept: not told if it fails,
 * there is no directory before the first messages */
static void clock_save(const ov_core_log *self, int64_t seen, int64_t top,
                       int64_t doubt, int64_t behind) {

    char path[PATH_MAX] = {0};
    char tmp[PATH_MAX] = {0};
    char text[100] = {0};

    if (!clock_path(self, "", path) || !clock_path(self, ".tmp", tmp)) return;

    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                  S_IRUSR | S_IWUSR);
    if (-1 == fd) return;

    const int size =
        snprintf(text, sizeof(text),
                 "%" PRId64 "\n%" PRId64 " %" PRId64 " %" PRId64 "\n", seen,
                 top, doubt, behind);
    bool ok = (size == write(fd, text, (size_t)size)) && (0 == fsync(fd));
    ok = (0 == close(fd)) && ok;

    if (!ok || (0 != rename(tmp, path))) unlink(tmp);
}

/* Seconds the clock is ahead of the time known: the one seen last, and what the
 * monotonic clock went on since. Whoever has set the clock to next year has not
 * all messages removed.
 *
 * A host which was off is ahead as well. So the clock is taken for right once
 * this host was running for twice the days messages are kept while it was ahead:
 * whatever was written before is older than these by then, whichever clock is
 * right. Without this limit one start with a clock of 2020 (no battery, before
 * NTP) had messages kept for years. The time goes on from one start with an old
 * clock to the next, a host which begins each time with one would never get
 * there: it begins again only if the clock is right and at its latest time, or
 * was behind that time for as long without a break (it was wrong then).
 *
 * The time the clock is behind does not count for the one ahead: with both in one
 * sum, a host which is wrong for some days of each week was accepted at the
 * wrong moment again and again, and removed nothing.
 *
 * A jump of a day at most is taken for right: ov_cc was restarted, or the host
 * was off at night. These counted as ahead, and a healthy host was near the
 * limit at some time, when a clock which is wrong for an hour removed all
 * messages. While ov_cc is running the jumps are a day in all, with one more
 * for each time the days are over, so that many small ones do not add up. */
static int64_t clock_ahead(ov_core_log *self, int64_t now, int64_t mono) {

    const int64_t limit = 2 * (int64_t)self->config.days * DAY_SEC;
    const bool first = (0 == self->clock.seen);

    if (first) self->clock.top = now;

    // (started again: nothing is known of the time between)
    const int64_t elapsed =
        (mono > self->clock.mono) ? mono - self->clock.mono : 0;

    // set back, or the first time: the earlier one keeps more messages
    const int64_t known = (first || (now < self->clock.seen))
                              ? now
                              : self->clock.seen + elapsed;

    int64_t ahead =
        (now > known + CLOCK_SLACK_SEC) ? now - known - CLOCK_SLACK_SEC : 0;

    self->clock.taken -= elapsed / (int64_t)self->config.days;
    if (0 > self->clock.taken) self->clock.taken = 0;

    if ((0 < ahead) && (ahead <= DAY_SEC - self->clock.taken)) {
        self->clock.taken += ahead;
        ahead = 0;
    }

    self->clock.seen = (0 < ahead) ? known : now;
    self->clock.mono = mono;

    if (0 < ahead) {

        self->clock.behind = 0;
        self->clock.doubt += elapsed;
        if (now > self->clock.top) self->clock.top = now;
        if (self->clock.doubt < limit) return ahead;

    } else if (now < self->clock.top) {

        self->clock.behind += elapsed;
        if (self->clock.behind < limit) return 0;
    }

    self->clock.seen = now;
    self->clock.top = now;
    self->clock.doubt = 0;
    self->clock.behind = 0;
    return 0;
}

/*----------------------------------------------------------------------------*/

/* @param data  int, the days */
static void purge_store(ov_core_log *self, const char *host,
                        const char *store, void *data) {

    UNUSED(host);
    const int *days = data;

    pthread_mutex_lock(&self->lock);

    if (!ov_worm_purge_old_logs(store, *days))
        ov_log_error("failed to remove old log messages at %s", store);
    else
        remove_if_empty(store);

    pthread_mutex_unlock(&self->lock);
}

static void purge(ov_core_log *self) {

    pthread_mutex_lock(&self->lock);
    const int64_t ahead =
        clock_ahead(self, (int64_t)time(NULL), monotonic_sec());
    const int64_t seen = self->clock.seen;
    const int64_t top = self->clock.top;
    const int64_t doubt = self->clock.doubt;
    const int64_t behind = self->clock.behind;
    pthread_mutex_unlock(&self->lock);

    clock_save(self, seen, top, doubt, behind);

    // kept longer by the days the clock may be wrong
    const int64_t more = (ahead + DAY_SEC - 1) / DAY_SEC;
    int days = (int)self->config.days;
    days = (more > INT_MAX - days) ? INT_MAX : days + (int)more;

    // (not after each restart which took some minutes)
    if (DAY_SEC < ahead)
        ov_log_info("log messages: the clock went on by %" PRId64
                    " days more than this host was running, old messages are "
                    "kept that much longer for now",
                    more);

    for_each_store(self, purge_store, &days);
}

/*----------------------------------------------------------------------------*/

struct log_file {

    char *path;
    time_t written;
    uint64_t bytes;
    bool client;
    bool removed;
};

struct log_files {

    struct log_file *items;
    size_t count;
    size_t size;
    uint64_t bytes;
    uint64_t client_bytes; // part of bytes
};

/* What a file takes of the disk. Not its size: a message in a store of its own
 * takes two directories and three files, and a client names as many stores as it
 * wants to. 64 kB for them limit the number of files (inodes) as well. */
#define STORE_BYTES (64 * 1024)

static uint64_t disk_bytes(const struct stat *st) {

    const uint64_t blocks = 512 * (uint64_t)st->st_blocks;
    const uint64_t size = (uint64_t)st->st_size;

    return STORE_BYTES + ((blocks > size) ? blocks : size);
}

static void add_files(ov_core_log *self, const char *host,
                      const char *store, void *data) {

    UNUSED(self);
    UNUSED(host);

    struct log_files *files = data;
    struct dirent *entry = NULL;

    const bool client = (NULL != strstr(strrchr(store, '/'), CLIENT));

    DIR *dir = opendir(store);
    if (!dir) return;

    while (NULL != (entry = readdir(dir))) {

        char path[PATH_MAX] = {0};
        struct stat st = {0};

        if (0 != strncmp(entry->d_name, "audit_", 6)) continue;

        int size = snprintf(path, sizeof(path), "%s/%s", store, entry->d_name);

        if ((0 > size) || (PATH_MAX <= size) || (0 != lstat(path, &st)) ||
            !S_ISREG(st.st_mode))
            continue;

        if (files->count == files->size) {

            size_t next = files->size ? 2 * files->size : 64;
            struct log_file *items =
                realloc(files->items, next * sizeof(*items));
            if (!items) break;
            files->items = items;
            files->size = next;
        }

        char *copy = strdup(path);
        if (!copy) break;

        files->items[files->count++] =
            (struct log_file){.path = copy,
                              .written = st.st_mtime,
                              .bytes = disk_bytes(&st),
                              .client = client};
        files->bytes += disk_bytes(&st);
        if (client) files->client_bytes += disk_bytes(&st);
    }

    closedir(dir);
}

static int compare_written(const void *a, const void *b) {

    const struct log_file *one = a;
    const struct log_file *two = b;

    if (one->written != two->written)
        return (one->written > two->written) ? 1 : -1;

    /* Of one second: the names of a store are in the order of the files (at most
     * .999, see ov_worm), any other one left a gap, which looks like a file taken
     * away */
    return strcmp(one->path, two->path);
}

static bool remove_file(ov_core_log *self, struct log_files *files,
                        struct log_file *file) {

    char *path = file->path;

    pthread_mutex_lock(&self->lock);

    file->removed = ov_worm_remove_file(path);

    if (file->removed) {

        files->bytes -= file->bytes;
        if (file->client) files->client_bytes -= file->bytes;

        *strrchr(path, '/') = 0;
        remove_if_empty(path);

        // fails as long as there is any store
        *strrchr(path, '/') = 0;
        rmdir(path);
    }

    pthread_mutex_unlock(&self->lock);
    return file->removed;
}

/* Remove the files not written to for the longest time, until the others are
 * not larger than the limit. The ones of the clients have a part of it only, so
 * that no client has the messages of the daemons removed. */
static void limit_size(ov_core_log *self, uint64_t max_bytes) {

    struct log_files files = {0};
    size_t removed = 0;
    const uint64_t max_client = max_bytes / CLIENT_SHARE;

    for_each_store(self, add_files, &files);

    if ((files.bytes > max_bytes) || (files.client_bytes > max_client))
        qsort(files.items, files.count, sizeof(*files.items), compare_written);

    for (size_t i = 0;
         (i < files.count) && (files.client_bytes > max_client); i++)
        if (files.items[i].client &&
            remove_file(self, &files, &files.items[i]))
            ++removed;

    for (size_t i = 0; (i < files.count) && (files.bytes > max_bytes); i++)
        if (!files.items[i].removed &&
            remove_file(self, &files, &files.items[i]))
            ++removed;

    if (0 < removed)
        ov_log_warning("log messages larger than %" PRIu64
                       " bytes (%" PRIu64 " of clients), the oldest %zu files "
                       "were removed",
                       max_bytes, max_client, removed);

    if ((files.bytes > max_bytes) || (files.client_bytes > max_client))
        ov_log_error("failed to remove log messages");

    for (size_t i = 0; i < files.count; i++) free(files.items[i].path);
    free(files.items);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD
 *
 *      ------------------------------------------------------------------------
 */

/* Free the ones which are stored. @returns the others */
static ov_log_entry *drop_stored(ov_log_entry *list, const bool *stored) {

    ov_log_entry *left = NULL;
    ov_log_entry **last = &left;

    for (size_t i = 0; list; i++) {

        ov_log_entry *entry = list;
        list = entry->next;
        entry->next = NULL;

        if (stored[i]) {
            ov_log_entry_free(entry);
        } else {
            *last = entry;
            last = &entry->next;
        }
    }

    return left;
}

/* Messages which cannot be written are kept for the next time: only these, the
 * ones of the processes before are in their stores already, and were written
 * there again each second. */
static void write_own(ov_core_log *self) {

    while (true) {

        if (!self->thread.own)
            self->thread.own = ov_log_forward_take(OWN_ENTRIES, OWN_BYTES);

        if (!self->thread.own) return;

        ov_value *messages = ov_log_value_from_entries(self->thread.own);
        bool *stored = calloc(ov_value_array_count(messages) + 1, sizeof(bool));
        bool ok = messages && stored &&
                  write_locked(self, NULL, NULL, messages, stored, NULL);

        if (ok)
            self->thread.own = ov_log_entry_free(self->thread.own);
        else if (messages && stored)
            self->thread.own = drop_stored(self->thread.own, stored);

        ov_value_free(messages);
        free(stored);

        if (!ok) return;
    }
}

/*----------------------------------------------------------------------------*/

static void *run(void *data) {

    ov_core_log *self = data;
    bool stop = false;
    time_t purged = 0;
    time_t limited = 0;

    // whatever is logged here is about messages which were written just now
    ov_log_forward_pause(true);

    while (!stop) {

        time_t now = time(NULL);

        // (the clock may be set back)
        if ((now < purged) || (now - purged >= PURGE_SEC)) {
            purge(self);
            purged = now;
        }

        if ((now < limited) || (now - limited >= LIMIT_SEC)) {
            limit_size(self, self->config.max_bytes);
            limited = now;
        }

        pthread_mutex_lock(&self->thread.lock);
        if (!self->thread.stop)
            ov_arch_pthread_cond_wait_usec(&self->thread.wake,
                                           &self->thread.lock, 1000 * 1000);
        stop = self->thread.stop;
        pthread_mutex_unlock(&self->thread.lock);

        write_own(self);
    }

    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_core_log *ov_core_log_create(ov_core_log_config config) {

    if ((0 == config.path[0]) || !memchr(config.path, 0, PATH_MAX) ||
        (0 == config.key[0]) || !memchr(config.key, 0, PATH_MAX))
        return NULL;

    if (0 == config.days) config.days = OV_CORE_LOG_DEFAULT_DAYS;
    if (INT_MAX < config.days) config.days = INT_MAX;
    if (0 == config.max_bytes) config.max_bytes = OV_CORE_LOG_DEFAULT_BYTES;

    ov_core_log *self = calloc(1, sizeof(ov_core_log));
    if (!self) return NULL;

    self->magic_bytes = MAGIC_BYTES;
    self->config = config;

    if (0 != pthread_mutex_init(&self->lock, NULL)) {
        free(self);
        return NULL;
    }
    if (0 != pthread_mutex_init(&self->thread.lock, NULL)) {
        pthread_mutex_destroy(&self->lock);
        free(self);
        return NULL;
    }
    if (0 != ov_arch_pthread_cond_init(&self->thread.wake)) {
        pthread_mutex_destroy(&self->thread.lock);
        pthread_mutex_destroy(&self->lock);
        free(self);
        return NULL;
    }

    self->clock.seen = clock_load(self);
    self->clock.mono = monotonic_sec();

    // signals are for the threads of the service
    sigset_t all;
    sigset_t old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    const bool created =
        (0 == pthread_create(&self->thread.id, NULL, run, self));
    pthread_sigmask(SIG_SETMASK, &old, NULL);

    if (created) return self;

    ov_log_error("failed to start the thread of the log messages");
    pthread_cond_destroy(&self->thread.wake);
    pthread_mutex_destroy(&self->thread.lock);
    pthread_mutex_destroy(&self->lock);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_core_log *ov_core_log_free(ov_core_log *self) {

    if (!ov_core_log_cast(self)) return self;

    pthread_mutex_lock(&self->thread.lock);
    self->thread.stop = true;
    pthread_cond_signal(&self->thread.wake);
    pthread_mutex_unlock(&self->thread.lock);

    pthread_join(self->thread.id, NULL);

    for (size_t i = 0; i < PACKAGES; i++) free(self->packages[i].stored);

    ov_log_entry_free(self->thread.own);
    pthread_cond_destroy(&self->thread.wake);
    pthread_mutex_destroy(&self->thread.lock);
    pthread_mutex_destroy(&self->lock);

    ov_arch_explicit_bzero(self->key, sizeof(self->key));
    self->magic_bytes = 0;
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_core_log *ov_core_log_cast(const void *data) {

    if (!data || (MAGIC_BYTES != ov_magic_u16(data))) return NULL;

    return (ov_core_log *)data;
}

/*----------------------------------------------------------------------------*/

bool ov_core_log_write(ov_core_log *self, const ov_value *daemon,
                          const ov_value *messages) {

    return ov_core_log_write_package(self, daemon, NULL, messages, NULL);
}

/*----------------------------------------------------------------------------*/

bool ov_core_log_write_package(ov_core_log *self, const ov_value *daemon,
                               const char *uuid, const ov_value *messages,
                               bool *again) {

    if (again) *again = false;

    if (!ov_core_log_cast(self) || !ov_value_is_array(messages))
        return false;

    const size_t count = ov_value_array_count(messages);
    size_t invalid = 0;

    ov_value *valid = ov_value_array();
    bool ok = (NULL != valid);

    for (size_t i = 0; ok && (i < count); i++) {

        ov_value *message =
            ov_log_value_check(ov_value_array_get(messages, i));

        if (!message) {
            ++invalid;
        } else if (!ov_value_array_push(valid, message)) {
            ov_value_free(message);
            ok = false;
        }
    }

    if (ok) {

        // it would be one more message to be written
        ov_log_forward_pause(true);
        ok = write_locked(self, daemon, uuid, valid, NULL, again);
        ov_log_forward_pause(false);
    }

    ov_value_free(valid);

    if (0 < invalid)
        ov_log_warning("%zu of %zu log messages of a daemon not valid", invalid,
                       count);

    return ok;
}
