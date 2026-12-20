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

static bool create_key(const char *path) {

    static const char digits[] = "0123456789abcdef";

    char dir[PATH_MAX] = {0};
    char key[KEY_LENGTH + 1] = {0};
    char *ptr = key;

    snprintf(dir, sizeof(dir), "%s", path);

    char *slash = strrchr(dir, '/');
    if (slash && (slash != dir)) {
        *slash = 0;
        if (!ov_dir_tree_create(dir)) return false;
    }

    if (!ov_random_string(&ptr, sizeof(key), digits)) return false;

    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                  S_IRUSR | S_IWUSR);
    if (-1 == fd) return false;

    bool ok = (KEY_LENGTH == write(fd, key, KEY_LENGTH)) && (0 == fsync(fd));
    ok = (0 == close(fd)) && ok;
    ov_arch_explicit_bzero(key, sizeof(key));

    // a part of a key was used as key by the next start
    if (!ok) unlink(path);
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
 * them written once more with each try */
static bool set_aside(const char *path) {

    char other[PATH_MAX] = {0};
    const long long now = (long long)time(NULL);

    for (long long i = 0; i < 100; i++) {

        int size = snprintf(other, sizeof(other), "%s" DAMAGED "%lld", path,
                            now + i);
        if ((0 > size) || (PATH_MAX <= size)) return false;

        if ((0 == access(other, F_OK)) || (ENOENT != errno)) continue;

        if (0 != rename(path, other)) return false;

        ov_log_error("the log store %s is damaged, kept as %s", path, other);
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

/* One record: messages of one process */
static bool write_record(ov_core_log *self, const ov_value *daemon,
                         const char *host, uint64_t pid, bool client,
                         ov_value *messages) {

    char name[NAME_MAX + 1] = {0};
    char path[PATH_MAX] = {0};
    bool ok = false;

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

    if (!ok && (EBADMSG == errno) && set_aside(path))
        ok = ov_worm_log(path, record, self->key);

done:
    ov_value_free(from);
    ov_value_free(copy);
    ov_value_free(record);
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
 * @param messages  checked by ov_log_value_check */
static bool write_messages(ov_core_log *self, const ov_value *daemon,
                           const ov_value *messages) {

    const size_t count = ov_value_array_count(messages);
    if (0 == count) return true;

    char name[SENDER_SIZE] = {0};
    sender_name(daemon, name);

    // (the messages of the control itself: one process, and its clients)
    struct sender *sender = daemon ? sender_of(self, name) : NULL;

    bool *written = calloc(count, sizeof(bool));
    ov_value *overflow = ov_value_array();
    bool ok = (NULL != written) && (NULL != overflow);
    size_t stores = 0;

    for (size_t i = 0; ok && (i < count); i++) {

        if (written[i]) continue;

        const ov_value *first = ov_value_array_get(messages, i);

        bool allowed = !daemon || ((stores < PACKAGE_STORES) &&
                                   sender_allows(sender, store_hash(first)));
        if (allowed) ++stores;

        ov_value *group = allowed ? ov_value_array() : overflow;

        for (size_t k = i; ok && (k < count); k++) {

            const ov_value *message = ov_value_array_get(messages, k);

            if (written[k] || !same_process(message, first)) continue;

            ov_value *copy = ov_value_clone(message);
            ok = copy && ov_value_array_push(group, copy);
            if (!ok) ov_value_free(copy);
            written[k] = true;
        }

        if (!allowed) continue;

        ok = ok &&
             write_record(self, daemon, host_of(first), pid_of(first),
                          is_of_client(first), group);

        ov_value_free(group);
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
    }

    ov_value_free(overflow);
    free(written);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool write_locked(ov_core_log *self, const ov_value *daemon,
                         const ov_value *messages) {

    pthread_mutex_lock(&self->lock);

    bool ok = write_messages(self, daemon, messages);
    bool changed = (ok == self->failed);
    self->failed = !ok;

    pthread_mutex_unlock(&self->lock);

    if (changed && ok)
        ov_log_info("log messages are written to %s again", self->config.path);

    if (changed && !ok)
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

static void purge_store(ov_core_log *self, const char *host,
                        const char *store, void *data) {

    UNUSED(host);
    UNUSED(data);

    pthread_mutex_lock(&self->lock);

    if (!ov_worm_purge_old_logs(store, (int)self->config.days))
        ov_log_error("failed to remove old log messages at %s", store);
    else
        remove_if_empty(store);

    pthread_mutex_unlock(&self->lock);
}

static void purge(ov_core_log *self) {

    for_each_store(self, purge_store, NULL);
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

    return (one->written > two->written) - (one->written < two->written);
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

/* Messages which cannot be written are kept for the next time */
static void write_own(ov_core_log *self) {

    while (true) {

        if (!self->thread.own)
            self->thread.own = ov_log_forward_take(OWN_ENTRIES, OWN_BYTES);

        if (!self->thread.own) return;

        ov_value *messages = ov_log_value_from_entries(self->thread.own);
        bool ok = messages && write_locked(self, NULL, messages);
        ov_value_free(messages);

        if (!ok) return;

        self->thread.own = ov_log_entry_free(self->thread.own);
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

    if (0 == pthread_create(&self->thread.id, NULL, run, self)) return self;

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
        ok = write_locked(self, daemon, valid);
        ov_log_forward_pause(false);
    }

    ov_value_free(valid);

    if (0 < invalid)
        ov_log_warning("%zu of %zu log messages of a daemon not valid", invalid,
                       count);

    return ok;
}
