/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_event_session.c
        @author         Markus Töpfer

        @date           2023-12-09


        ------------------------------------------------------------------------
*/
#include "../include/ov_event_session.h"
#include <stdatomic.h>
#include <ov_base/ov_utils.h>
#include <ov_vocs_db/ov_disk_format.h>
#include <ov_net/ov_timer_keep.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_thread_lock.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define OV_EVENT_SESSION_MAGIC_BYTES 0x531d
#define OV_EVENT_SESSION_DEFAULT_LIFETIME 3600000000             // 60 min
#define OV_EVENT_SESSION_DEFAULT_ABSOLUTE_LIFETIME (24ULL * 3600000000ULL)
#define OV_EVENT_SESSION_DEFAULT_SESSIONS_PER_USER 16
#define OV_EVENT_SESSION_DEFAULT_LIFETIME_CHECK 60 * 1000 * 1000 // 1 min

/* Of the file, written and read: more than 250000 sessions. (The most
 * former versions read, which is why it is not more.) */
#define SESSIONS_MAX_BYTES ((size_t)64 * 1024 * 1024 - 1)

#define OV_EVENT_SESSION_MAX_CLOCK_SKEW_USEC (60ULL * 1000000ULL)
#define OV_EVENT_SESSION_KEY_CREATED_AT "created_at"
#define OV_EVENT_SESSION_HASH_BYTES 32
#define OV_EVENT_SESSION_HASH_PREFIX "sha256:"
#define OV_EVENT_SESSION_HASH_HEX_LEN (OV_EVENT_SESSION_HASH_BYTES * 2)
#define OV_EVENT_SESSION_HASH_STR_LEN                                          \
    ((sizeof(OV_EVENT_SESSION_HASH_PREFIX) - 1) + OV_EVENT_SESSION_HASH_HEX_LEN)

/*----------------------------------------------------------------------------*/

static uint64_t session_now_utc_usecs(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(CLOCK_REALTIME, &ts))
        return 0;

    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000);
}

static bool session_is_expired(uint64_t now, uint64_t last_update,
                               uint64_t created_at,
                               uint64_t max_lifetime_usec,
                               uint64_t max_absolute_lifetime_usec) {

    if (0 == last_update)
        return true;

    if (last_update > now) {
        if ((last_update - now) > OV_EVENT_SESSION_MAX_CLOCK_SKEW_USEC)
            return true;
    } else if ((now - last_update) > max_lifetime_usec) {
        return true;
    }

    if ((0 != created_at) && (0 != max_absolute_lifetime_usec)) {
        if (created_at > now) {
            if ((created_at - now) > OV_EVENT_SESSION_MAX_CLOCK_SKEW_USEC)
                return true;
        } else if ((now - created_at) > max_absolute_lifetime_usec) {
            return true;
        }
    }

    return false;
}

/*----------------------------------------------------------------------------*/

struct ov_event_session {

    uint16_t magic_bytes;
    struct ov_event_session *lifecycle_next;
    ov_event_session_config config;

    ov_thread_lock lock;
    bool lock_init;
    pthread_mutex_t save_lock;
    bool save_lock_init;
    bool save_running;
    bool save_pending;
    bool freeing;
    size_t active_timers;
    ov_dict *sessions;

    /* Set (under lock) with each change of the sessions, taken back by the
     * save which contains it: a save which fails is tried again by the
     * invalidate timer and on free. Else a session deleted was valid again
     * after a restart.
     *
     * Creating and deleting a session is saved at once. An update only
     * moves the expiry of a session, and is done for each request of a
     * logged in client: saving it at once encoded all sessions and wrote
     * them with fsync and rename on the thread of the event loop, each
     * time. Updates are saved by the invalidate timer (at most once per
     * OV_EVENT_SESSION_DEFAULT_LIFETIME_CHECK) and on free. The price: on
     * a crash, the updates of up to that interval are lost, and a session
     * loaded again may expire that much earlier than it would have. */
    bool dirty;

    /* The files are of a later version, see ov_disk_format.h: they are neither
     * loaded nor written. Set by the load, read by the thread which saves. */
    atomic_bool format_refused;

    struct {

        uint32_t invalidate;

    } timer;
};

/*----------------------------------------------------------------------------*/

typedef struct Session {

    uint64_t last_update;
    uint64_t created_at;

    uint8_t id_hash[OV_EVENT_SESSION_HASH_BYTES];
    bool has_hash;
    bool migrated;
    char *client;
    char *user;

} Session;

/*----------------------------------------------------------------------------*/

static int session_hex_nibble(char c) {

    if (('0' <= c) && (c <= '9')) return c - '0';
    if (('a' <= c) && (c <= 'f')) return c - 'a' + 10;
    if (('A' <= c) && (c <= 'F')) return c - 'A' + 10;
    return -1;
}

/*----------------------------------------------------------------------------*/

static bool session_hash_id(const char *id,
                            uint8_t out[OV_EVENT_SESSION_HASH_BYTES]) {

    if (!id || (0 == id[0]) || !out)
        return false;

    unsigned int out_len = 0;
    if (1 != EVP_Digest(id, strlen(id), out, &out_len, EVP_sha256(), NULL))
        return false;

    return OV_EVENT_SESSION_HASH_BYTES == out_len;
}

/*----------------------------------------------------------------------------*/

static void session_hash_encode(
    const uint8_t hash[OV_EVENT_SESSION_HASH_BYTES],
    char out[OV_EVENT_SESSION_HASH_STR_LEN + 1]) {

    static const char hex[] = "0123456789abcdef";
    const size_t prefix_len = sizeof(OV_EVENT_SESSION_HASH_PREFIX) - 1;

    memcpy(out, OV_EVENT_SESSION_HASH_PREFIX, prefix_len);
    for (size_t i = 0; i < OV_EVENT_SESSION_HASH_BYTES; i++) {
        out[prefix_len + i * 2] = hex[(hash[i] >> 4) & 0x0f];
        out[prefix_len + i * 2 + 1] = hex[hash[i] & 0x0f];
    }
    out[OV_EVENT_SESSION_HASH_STR_LEN] = 0;
}

/*----------------------------------------------------------------------------*/

static bool session_hash_decode(const char *str,
                                uint8_t out[OV_EVENT_SESSION_HASH_BYTES]) {

    const size_t prefix_len = sizeof(OV_EVENT_SESSION_HASH_PREFIX) - 1;

    if (!str || !out || (OV_EVENT_SESSION_HASH_STR_LEN != strlen(str)) ||
        (0 != strncmp(str, OV_EVENT_SESSION_HASH_PREFIX, prefix_len)))
        return false;

    const char *p = str + prefix_len;
    for (size_t i = 0; i < OV_EVENT_SESSION_HASH_BYTES; i++) {
        int hi = session_hex_nibble(p[i * 2]);
        int lo = session_hex_nibble(p[i * 2 + 1]);
        if ((hi < 0) || (lo < 0))
            return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool session_id_matches(const Session *s, const char *id) {

    if (!s || !s->has_hash || !id || (0 == id[0]))
        return false;

    uint8_t digest[OV_EVENT_SESSION_HASH_BYTES] = {0};
    bool ok = session_hash_id(id, digest) &&
              (0 == CRYPTO_memcmp(s->id_hash, digest, sizeof(digest)));

    ov_arch_explicit_bzero(digest, sizeof(digest));
    return ok;
}

/*----------------------------------------------------------------------------*/

static void *session_free(void *self) {

    if (!self)
        goto error;

    Session *s = (Session *)self;
    ov_arch_explicit_bzero(s->id_hash, sizeof(s->id_hash));
    s->has_hash = false;
    s->client = ov_data_pointer_free(s->client);
    s->user = ov_data_pointer_free(s->user);
    self = ov_data_pointer_free(self);

error:
    return self;
}

/*----------------------------------------------------------------------------*/

static bool check_config(ov_event_session_config *config) {

    if (!config->loop)
        goto error;

    if (0 == config->limit.max_lifetime_usec)
        config->limit.max_lifetime_usec = OV_EVENT_SESSION_DEFAULT_LIFETIME;

    if (0 == config->limit.max_absolute_lifetime_usec) {
        uint64_t abs_def = OV_EVENT_SESSION_DEFAULT_ABSOLUTE_LIFETIME;
        config->limit.max_absolute_lifetime_usec =
            (config->limit.max_lifetime_usec > abs_def)
                ? config->limit.max_lifetime_usec
                : abs_def;
    }

    if (0 == config->limit.threadlock_timeout_usec)
        config->limit.threadlock_timeout_usec = 2000000;

    if (0 == config->limit.max_sessions_per_user)
        config->limit.max_sessions_per_user =
            OV_EVENT_SESSION_DEFAULT_SESSIONS_PER_USER;

    if (0 == config->path[0])
        snprintf(config->path, sizeof(config->path), "%s",
                 OV_EVENT_SESSIONS_PATH);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container {

    uint64_t now;
    ov_event_session *self;
    ov_list *expired;
};

/*----------------------------------------------------------------------------*/

static bool delete_session(void *key, void *data) {

    ov_event_session *self = ov_event_session_cast(data);
    if (!self || !key)
        goto error;

    return ov_dict_del(self->sessions, key);
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool check_invalid_session(const void *key, void *val, void *data) {

    if (!key)
        return true;

    Session *s = (Session *)val;
    struct container *c = (struct container *)data;

    if (!s || !c)
        goto error;

    if (session_is_expired(c->now, s->last_update, s->created_at,
                           c->self->config.limit.max_lifetime_usec,
                           c->self->config.limit.max_absolute_lifetime_usec)) {

        ov_list_push(c->expired, (void *)key);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static pthread_mutex_t g_session_lifecycle_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_session_lifecycle_cond = PTHREAD_COND_INITIALIZER;
static ov_event_session *g_live_sessions = NULL;

static bool session_is_live_locked(const void *ptr) {
    for (ov_event_session *cur = g_live_sessions; cur;
         cur = cur->lifecycle_next) {
        if (cur == ptr)
            return true;
    }
    return false;
}

static void session_register_live_locked(ov_event_session *self) {
    if (!self || session_is_live_locked(self))
        return;
    self->lifecycle_next = g_live_sessions;
    g_live_sessions = self;
}

static void session_unregister_live_locked(ov_event_session *self) {
    ov_event_session **pp = &g_live_sessions;
    while (*pp) {
        if (*pp == self) {
            *pp = self->lifecycle_next;
            self->lifecycle_next = NULL;
            break;
        }
        pp = &(*pp)->lifecycle_next;
    }
}

/*----------------------------------------------------------------------------*/

static void *run_save(void *data) {

    ov_event_session *self = data;

    for (;;) {
        ov_event_session_save(self);

        pthread_mutex_lock(&g_session_lifecycle_lock);
        if (self->save_pending && !self->freeing) {
            self->save_pending = false;
            pthread_mutex_unlock(&g_session_lifecycle_lock);
            continue;
        }
        self->save_running = false;
        self->save_pending = false;
        if (self->active_timers > 0)
            self->active_timers--;
        if (self->freeing && (0 == self->active_timers))
            pthread_cond_broadcast(&g_session_lifecycle_cond);
        pthread_mutex_unlock(&g_session_lifecycle_lock);
        break;
    }

    return NULL;
}

/* Save by a thread: the event loop does not wait for the disk (fsync).
 * Coalesces concurrent requests so at most one save thread runs at a time. */
static void save_in_background(ov_event_session *self) {

    pthread_t thread;

    pthread_mutex_lock(&g_session_lifecycle_lock);
    if (self->freeing) {
        pthread_mutex_unlock(&g_session_lifecycle_lock);
        return;
    }
    if (self->save_running) {
        self->save_pending = true;
        pthread_mutex_unlock(&g_session_lifecycle_lock);
        return;
    }
    self->save_running = true;
    self->save_pending = false;
    self->active_timers++;
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    // signals are for the threads of the service
    sigset_t all;
    sigset_t old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);
    const bool created = (0 == pthread_create(&thread, NULL, run_save, self));
    pthread_sigmask(SIG_SETMASK, &old, NULL);

    if (created) {
        pthread_detach(thread);
        return;
    }

    run_save(self);
}

/*----------------------------------------------------------------------------*/

static bool invalidate_expired_sessions(uint32_t timer, void *data) {

    UNUSED(timer);

    pthread_mutex_lock(&g_session_lifecycle_lock);
    if (!session_is_live_locked(data)) {
        pthread_mutex_unlock(&g_session_lifecycle_lock);
        return false;
    }
    ov_event_session *self = ov_event_session_cast(data);
    if (!self || self->freeing) {
        pthread_mutex_unlock(&g_session_lifecycle_lock);
        return false;
    }
    self->timer.invalidate = OV_TIMER_INVALID;
    self->active_timers++;
    ov_event_loop *loop = self->config.loop;
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    if (!ov_thread_lock_try_lock(&self->lock)) goto reschedule;

    struct container container = (struct container){
        .now = session_now_utc_usecs(),
        .self = self,
        .expired = ov_linked_list_create((ov_list_config){0})};

    ov_dict_for_each(self->sessions, &container, check_invalid_session);

    // sessions expired are saved as gone, with the updates (see dirty)
    bool save = self->dirty || (container.expired &&
                                 !ov_list_is_empty(container.expired));

    ov_list_for_each(container.expired, self, delete_session);
    self->dirty = save;

    container.expired = ov_list_free(container.expired);

    ov_thread_lock_unlock(&self->lock);

    if (save)
        save_in_background(self);

reschedule:
    pthread_mutex_lock(&g_session_lifecycle_lock);
    bool freeing = self->freeing;
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    uint32_t new_timer = OV_TIMER_INVALID;
    if (!freeing) {
        ov_timer_keep_set(loop, OV_EVENT_SESSION_DEFAULT_LIFETIME_CHECK, self,
                          invalidate_expired_sessions, &new_timer);
    }

    pthread_mutex_lock(&g_session_lifecycle_lock);
    if (!self->freeing) {
        self->timer.invalidate = new_timer;
    } else if (!freeing) {
        /* Freed meanwhile: before the count tells that this is done, self
         * and maybe the loop are gone then */
        pthread_mutex_unlock(&g_session_lifecycle_lock);
        ov_timer_keep_unset(loop, new_timer, self, invalidate_expired_sessions);
        pthread_mutex_lock(&g_session_lifecycle_lock);
    }
    if (self->active_timers > 0)
        self->active_timers--;
    if (self->freeing && (0 == self->active_timers))
        pthread_cond_broadcast(&g_session_lifecycle_cond);
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    return true;
}

/*----------------------------------------------------------------------------*/

/* frees an instance without the magic-bytes check, used by create and free
 * (the analyzer cannot follow the magic bytes through ov_magic_u16 and would
 * report the partly created instance as leaked) */
static ov_event_session *session_destroy(ov_event_session *self) {

    if (!self)
        return NULL;

    pthread_mutex_lock(&g_session_lifecycle_lock);
    session_unregister_live_locked(self);
    self->freeing = true;
    uint32_t timer_id = self->timer.invalidate;
    self->timer.invalidate = OV_TIMER_INVALID;
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    ov_timer_keep_unset(self->config.loop, timer_id, self,
                        invalidate_expired_sessions);

    pthread_mutex_lock(&g_session_lifecycle_lock);
    while (self->active_timers > 0) {
        pthread_cond_wait(&g_session_lifecycle_cond, &g_session_lifecycle_lock);
    }
    self->magic_bytes = 0;
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    // updates not saved yet by the timer (see dirty)
    if (self->dirty && self->sessions && self->lock_init)
        ov_event_session_save(self);

    self->sessions = ov_dict_free(self->sessions);
    if (self->save_lock_init)
        pthread_mutex_destroy(&self->save_lock);
    if (self->lock_init)
        ov_thread_lock_clear(&self->lock);
    return ov_data_pointer_free(self);
}

/*----------------------------------------------------------------------------*/

/* Temporary files of write_private older than this are left of a save which
 * never ended (crash, power loss) */
#define STALE_TEMP_SECONDS 60

static bool path_is_private(const char *path);
static bool path_is_private_resolved(const char *dir, char real[PATH_MAX]);

/* Removes the temporary files of saves which never ended: each one was a copy
 * of all sessions, kept for ever. A younger one may be written right now. */
static size_t remove_stale_temps(const char *dir) {

    /* The path checked is the one resolved (realpath): a link as the
     * configured directory, checked through, was refused by O_NOFOLLOW
     * here, the temporary files were never removed. */
    char real[PATH_MAX] = {0};
    if (!dir || !path_is_private_resolved(dir, real))
        return 0;

    char prefix[64] = {0};
    snprintf(prefix, sizeof(prefix), ".%s.", OV_EVENT_SESSIONS_FILE);
    size_t plen = strlen(prefix);
    size_t removed = 0;

    int dfd = open(real, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0)
        return 0;

    DIR *d = fdopendir(dfd);
    if (!d) {
        close(dfd);
        return 0;
    }

    uid_t me = geteuid();
    time_t now = time(NULL);
    struct dirent *entry = NULL;

    while (NULL != (entry = readdir(d))) {

        // .sessions.json.XXXXXX of mkstemp
        if ((0 != strncmp(entry->d_name, prefix, plen)) ||
            (6 != strlen(entry->d_name + plen)))
            continue;

        struct stat st = {0};
        if ((0 != fstatat(dirfd(d), entry->d_name, &st, AT_SYMLINK_NOFOLLOW)) ||
            !S_ISREG(st.st_mode) || (st.st_uid != me) || (st.st_mtime > now) ||
            (now - st.st_mtime < STALE_TEMP_SECONDS))
            continue;

        if (0 == unlinkat(dirfd(d), entry->d_name, 0)) {
            ov_log_warning("sessions: removed stale temporary file %s/%s", dir,
                           entry->d_name);
            removed++;
        }
    }

    closedir(d);
    return removed;
}

/*----------------------------------------------------------------------------*/

ov_event_session *ov_event_session_create(ov_event_session_config config) {

    ov_event_session *self = NULL;
    if (!check_config(&config))
        goto error;

    self = calloc(1, sizeof(ov_event_session));
    if (!self)
        goto error;

    self->magic_bytes = OV_EVENT_SESSION_MAGIC_BYTES;
    self->config = config;

    ov_dict_config d_config = ov_dict_string_key_config(4096);
    d_config.value.data_function.free = session_free;

    self->sessions = ov_dict_create(d_config);
    if (!self->sessions)
        goto error;

    if (!ov_thread_lock_init(&self->lock,
                             self->config.limit.threadlock_timeout_usec))
        goto error;
    self->lock_init = true;

    if (0 != pthread_mutex_init(&self->save_lock, NULL))
        goto error;
    self->save_lock_init = true;

    pthread_mutex_lock(&g_session_lifecycle_lock);
    session_register_live_locked(self);
    pthread_mutex_unlock(&g_session_lifecycle_lock);

    self->timer.invalidate = ov_event_loop_timer_set(
        self->config.loop, OV_EVENT_SESSION_DEFAULT_LIFETIME_CHECK, self,
        invalidate_expired_sessions);

    if (self->timer.invalidate == OV_TIMER_INVALID)
        goto error;

    ov_event_session_load(self);

    if (!self->format_refused)
        (void)remove_stale_temps(self->config.path);

    return self;

error:
    session_destroy(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_event_session *ov_event_session_free(ov_event_session *self) {

    if (!ov_event_session_cast(self))
        return self;

    return session_destroy(self);
}

/*----------------------------------------------------------------------------*/

ov_event_session *ov_event_session_cast(const void *self) {

    if (!self)
        goto error;

    if (ov_magic_u16(self) == OV_EVENT_SESSION_MAGIC_BYTES)
        return (ov_event_session *)self;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

struct user_sessions {

    const char *user;
    const char *except; // key which is not counted
    size_t count;
    const void *oldest_key;
    uint64_t oldest_update;
};

static bool find_user_sessions(const void *key, void *val, void *data) {

    if (!key)
        return true;

    Session *s = (Session *)val;
    struct user_sessions *u = (struct user_sessions *)data;

    if (!s || !s->user || (0 != strcmp(s->user, u->user)))
        return true;

    if (u->except && (0 == strcmp((const char *)key, u->except)))
        return true;

    u->count++;

    if (!u->oldest_key || (s->last_update < u->oldest_update)) {
        u->oldest_key = key;
        u->oldest_update = s->last_update;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A user has limit.max_sessions_per_user at most: the one unused longest
 * goes for a new one. Else whoever is logged in created sessions without
 * end (a new "client" each), all of them written with each login. */
static void limit_user_sessions_locked(ov_event_session *self,
                                       const char *client, const char *user) {

    uint64_t max = self->config.limit.max_sessions_per_user;

    for (;;) {

        struct user_sessions u = {.user = user, .except = client};
        ov_dict_for_each(self->sessions, &u, find_user_sessions);

        if ((u.count < max) || !u.oldest_key)
            return;

        if (!ov_dict_del(self->sessions, u.oldest_key))
            return;
    }
}

/*----------------------------------------------------------------------------*/

static Session *session_create_locked(ov_event_session *self,
                                      const char *client, const char *user,
                                      ov_id out_id) {

    // whatever comes of it, sessions may be gone
    self->dirty = true;

    limit_user_sessions_locked(self, client, user);

    Session *s = calloc(1, sizeof(Session));
    if (!s)
        return NULL;

    char *key = ov_string_dup(client);
    if (!key) {
        s = ov_data_pointer_free(s);
        return NULL;
    }

    if (!ov_dict_set(self->sessions, key, s, NULL)) {
        key = ov_data_pointer_free(key);
        s = ov_data_pointer_free(s);
        return NULL;
    }

    uint64_t now = session_now_utc_usecs();
    s->last_update = now;
    s->created_at = now;
    s->client = ov_string_dup(client);
    s->user = ov_string_dup(user);
    if (!s->client || !s->user) {
        ov_dict_del(self->sessions, client);
        return NULL;
    }

    ov_id raw = {0};
    ov_id_fill_with_uuid(raw);
    if (!session_hash_id(raw, s->id_hash)) {
        ov_arch_explicit_bzero(raw, sizeof(raw));
        ov_dict_del(self->sessions, client);
        return NULL;
    }
    s->has_hash = true;
    ov_id_set(out_id, raw);
    ov_arch_explicit_bzero(raw, sizeof(raw));
    return s;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_init_id(ov_event_session *self, const char *client,
                              const char *user, ov_id out) {

    if (!self || !client || !user || !out)
        return false;

    if (!ov_thread_lock_lock(&self->lock))
        return false;

    Session *s = session_create_locked(self, client, user, out);
    if (!s) {
        ov_thread_lock_unlock(&self->lock);
        return false;
    }

    ov_thread_lock_unlock(&self->lock);

    /* By a thread: a login does not wait for the whole file to be written
     * and synced (fsync). A session not saved yet is lost with a crash, the
     * user logs in with the password again. */
    save_in_background(self);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_renew_id(ov_event_session *self, const char *client,
                               const char *user, const char *id, ov_id out) {

    if (!self || !client || !user || !id || !out)
        return false;

    if (!ov_thread_lock_lock(&self->lock))
        return false;

    bool ok = false;
    bool changed = false;

    Session *s = ov_dict_get(self->sessions, client);

    if (s && s->user && session_id_matches(s, id) &&
        (0 == strcmp(s->user, user))) {

        uint64_t now = session_now_utc_usecs();

        if (session_is_expired(now, s->last_update, s->created_at,
                               self->config.limit.max_lifetime_usec,
                               self->config.limit.max_absolute_lifetime_usec)) {

            ov_dict_del(self->sessions, client);
            changed = true;
            self->dirty = true;

        } else {

            /* created_at stays: the absolute lifetime is the one of the
             * login with the password, not of the last renewal */
            ov_id raw = {0};
            ov_id_fill_with_uuid(raw);
            if (session_hash_id(raw, s->id_hash)) {
                s->has_hash = true;
                s->last_update = now;
                ov_id_set(out, raw);
                ok = true;
                changed = true;
                self->dirty = true;
            }
            ov_arch_explicit_bzero(raw, sizeof(raw));
        }
    }

    ov_thread_lock_unlock(&self->lock);

    // by a thread, as the one of ov_event_session_init_id
    if (changed)
        save_in_background(self);

    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_delete_user_checked(ov_event_session *self,
                                          const char *user, size_t *deleted) {

    size_t count = 0;

    if (deleted)
        *deleted = 0;

    if (!self || !user)
        return false;

    if (!ov_thread_lock_lock(&self->lock)) {
        ov_log_error("sessions of a user NOT deleted, they are valid still");
        return false;
    }

    /* One after the other (there are max_sessions_per_user at most): without
     * a list of them, which could not be made without memory */
    for (;;) {

        struct user_sessions u = {.user = user};
        ov_dict_for_each(self->sessions, &u, find_user_sessions);

        if (!u.oldest_key || !ov_dict_del(self->sessions, u.oldest_key))
            break;

        count++;
        self->dirty = true;
    }

    ov_thread_lock_unlock(&self->lock);

    if (deleted)
        *deleted = count;

    /* By a thread, and many users at once (an import) as one: it writes and
     * syncs all sessions, for each user on the event loop of the caller. One
     * which fails is tried again, see dirty. */
    if (0 != count)
        save_in_background(self);

    return true;
}

/*----------------------------------------------------------------------------*/

size_t ov_event_session_delete_user(ov_event_session *self, const char *user) {

    size_t deleted = 0;
    ov_event_session_delete_user_checked(self, user, &deleted);
    return deleted;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_delete(ov_event_session *self, const char *client) {

    if (!self || !client)
        goto error;

    if (!ov_thread_lock_lock(&self->lock)) goto error;

    /* (ov_dict_del succeeds for a key which is not there) */
    bool found = (NULL != ov_dict_get(self->sessions, client));
    bool result = ov_dict_del(self->sessions, client);
    if (found)
        self->dirty = true;

    ov_thread_lock_unlock(&self->lock);

    /* By a thread, and only if a session is gone: all sessions are written and
     * synced. A logout did that on the event loop, with the lock of the vocs:
     * nobody could talk or switch loops while the disk was busy. */
    if (found)
        save_in_background(self);

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_update(ov_event_session *self, const char *client,
                             const char *user, const char *id) {

    // user was not checked, but used with strcmp
    if (!self || !client || !user || !id)
        goto error;

    if (!ov_thread_lock_lock(&self->lock)) goto error;

    Session *s = ov_dict_get(self->sessions, client);
    if (!s){
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    /* A session loaded from some file without id or user is none:
     * its empty id matched an empty id. */

    if (!s->user || !session_id_matches(s, id)){
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    if (0 != strcmp(s->user, user)){
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    uint64_t now = session_now_utc_usecs();
    if (session_is_expired(now, s->last_update, s->created_at,
                           self->config.limit.max_lifetime_usec,
                           self->config.limit.max_absolute_lifetime_usec)) {
        ov_dict_del(self->sessions, client);
        self->dirty = true;
        ov_thread_lock_unlock(&self->lock);
        save_in_background(self);
        goto error;
    }

    s->last_update = now;

    // saved later by the timer or on free, see dirty
    self->dirty = true;

    ov_thread_lock_unlock(&self->lock);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_get_user_copy(ov_event_session *self, const char *client,
                                    char *out, size_t out_size) {

    if (!self || !client || !out || (0 == out_size))
        goto error;

    out[0] = 0;

    if (!ov_thread_lock_lock(&self->lock))
        goto error;

    Session *s = ov_dict_get(self->sessions, client);
    bool found = false;
    bool expired = false;

    if (s) {
        uint64_t now = session_now_utc_usecs();
        if (session_is_expired(now, s->last_update, s->created_at,
                               self->config.limit.max_lifetime_usec,
                               self->config.limit.max_absolute_lifetime_usec)) {
            ov_dict_del(self->sessions, client);
            self->dirty = true;
            expired = true;
        } else if (s->user) {
            size_t len = strlen(s->user);
            if (len < out_size) {
                memcpy(out, s->user, len + 1);
                found = true;
            }
        }
    }

    ov_thread_lock_unlock(&self->lock);

    if (expired)
        save_in_background(self);

    return found;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_verify(ov_event_session *self, const char *client,
                             const char *user, const char *id) {

    if (!self || !client || !user || !id)
        goto error;

    if (!ov_thread_lock_lock(&self->lock)) goto error;

    Session *s = ov_dict_get(self->sessions, client);
    if (!s){
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    if (!s->user || !session_id_matches(s, id)){
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    if (0 != ov_string_compare(s->user, user)){
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    uint64_t now = session_now_utc_usecs();
    if (session_is_expired(now, s->last_update, s->created_at,
                           self->config.limit.max_lifetime_usec,
                           self->config.limit.max_absolute_lifetime_usec)) {
        ov_dict_del(self->sessions, client);
        self->dirty = true;
        ov_thread_lock_unlock(&self->lock);
        save_in_background(self);
        goto error;
    }

    ov_thread_lock_unlock(&self->lock);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_value *session_to_value(Session *s) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    char encoded[OV_EVENT_SESSION_HASH_STR_LEN + 1] = {0};

    if (!s || !s->has_hash)
        goto error;

    out = ov_value_object();

    val = ov_value_number((double)s->last_update);
    if (!ov_value_object_set(out, OV_KEY_LAST_UPDATE, val))
        goto error;

    val = ov_value_number(s->created_at ? (double)s->created_at : (double)s->last_update);
    if (!ov_value_object_set(out, OV_EVENT_SESSION_KEY_CREATED_AT, val))
        goto error;

    session_hash_encode(s->id_hash, encoded);
    val = ov_value_string(encoded);
    ov_arch_explicit_bzero(encoded, sizeof(encoded));
    if (!ov_value_object_set(out, OV_KEY_ID, val))
        goto error;

    val = ov_value_string((char *)s->client);
    if (!ov_value_object_set(out, OV_KEY_CLIENT, val))
        goto error;

    val = ov_value_string((char *)s->user);
    if (!ov_value_object_set(out, OV_KEY_USER, val))
        goto error;

    return out;
error:
    ov_arch_explicit_bzero(encoded, sizeof(encoded));
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static Session *session_from_value(ov_value *item) {

    Session *s = NULL;
    if (!item)
        goto error;

    s = calloc(1, sizeof(Session));
    if (!s)
        goto error;

    double last_update =
        ov_value_get_number(ov_value_object_get(item, OV_KEY_LAST_UPDATE));
    if (!isfinite(last_update) || (last_update < 0.0) ||
        (last_update >= (double)UINT64_MAX)) {
        s->last_update = 0;
    } else {
        s->last_update = (uint64_t)last_update;
    }

    const ov_value *created_val =
        ov_value_object_get(item, OV_EVENT_SESSION_KEY_CREATED_AT);
    if (ov_value_is_number(created_val)) {
        double created_at = ov_value_get_number(created_val);
        if (!isfinite(created_at) || (created_at < 0.0) ||
            (created_at >= (double)UINT64_MAX)) {
            s->created_at = 0;
        } else {
            s->created_at = (uint64_t)created_at;
        }
    } else {
        s->created_at = s->last_update;
    }

    const char *string = NULL;

    string = ov_value_get_string(ov_value_object_get(item, OV_KEY_ID));
    if (!string || !string[0])
        goto error;

    const size_t prefix_len = sizeof(OV_EVENT_SESSION_HASH_PREFIX) - 1;
    if (0 == strncmp(string, OV_EVENT_SESSION_HASH_PREFIX, prefix_len)) {
        if (!session_hash_decode(string, s->id_hash))
            goto error;
        s->has_hash = true;
        s->migrated = false;
    } else {
        /* Legacy plaintext session id from pre-upgrade sessions.json:
         * hash in memory and mark for rewrite on disk. */
        if ((strlen(string) >= sizeof(ov_id)) ||
            !session_hash_id(string, s->id_hash))
            goto error;
        s->has_hash = true;
        s->migrated = true;
    }

    string = ov_value_get_string(ov_value_object_get(item, OV_KEY_CLIENT));
    if (!string || !string[0])
        goto error;
    s->client = ov_string_dup(string);
    if (!s->client)
        goto error;

    string = ov_value_get_string(ov_value_object_get(item, OV_KEY_USER));
    if (!string || !string[0])
        goto error;
    s->user = ov_string_dup(string);
    if (!s->user)
        goto error;

    return s;
error:
    session_free(s);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* What is saved of the sessions: copied with them locked, which takes as long as
 * copying the strings, the JSON is made of it afterwards. It was made with the
 * sessions locked, as one object: everybody waited for seconds with some
 * 10000 sessions. */

struct session_copy {

    uint64_t last_update;
    uint64_t created_at;
    uint8_t id_hash[OV_EVENT_SESSION_HASH_BYTES];
    size_t key; // offsets in text
    size_t client;
    size_t user;
};

struct session_copies {

    struct session_copy *items;
    size_t count;
    size_t max;

    char *text; // the strings, each with its zero byte
    size_t length;
    size_t size;
};

static void session_copies_clear(struct session_copies *c) {

    if (c->items)
        ov_arch_explicit_bzero(c->items, c->max * sizeof(c->items[0]));
    free(c->items);
    free(c->text);
    *c = (struct session_copies){0};
}

/*----------------------------------------------------------------------------*/

static bool text_append(char **text, size_t *length, size_t *size,
                        const char *str, size_t len) {

    if (*size - *length < len) {

        size_t next = (*size < 4096) ? 4096 : *size;
        while (next - *length < len) {
            if (next > SIZE_MAX / 2)
                return false;
            next *= 2;
        }

        char *more = realloc(*text, next);
        if (!more)
            return false;

        *text = more;
        *size = next;
    }

    memcpy(*text + *length, str, len);
    *length += len;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool copy_string(struct session_copies *c, const char *str,
                        size_t *offset) {

    *offset = c->length;
    return text_append(&c->text, &c->length, &c->size, str, strlen(str) + 1);
}

/*----------------------------------------------------------------------------*/

static bool copy_session(const void *key, void *value, void *data) {

    const Session *s = value;
    struct session_copies *c = data;

    if (!key)
        return true;

    if (!s || !s->has_hash || !s->client || !s->user)
        return false;

    if (c->count == c->max) {

        const size_t max = c->max ? 2 * c->max : 64;

        // (not realloc: the hashes are not left in freed memory)
        struct session_copy *items = calloc(max, sizeof(items[0]));
        if (!items)
            return false;

        if (c->items) {
            memcpy(items, c->items, c->count * sizeof(items[0]));
            ov_arch_explicit_bzero(c->items, c->max * sizeof(items[0]));
        }

        free(c->items);
        c->items = items;
        c->max = max;
    }

    struct session_copy *copy = &c->items[c->count];

    copy->last_update = s->last_update;
    copy->created_at = s->created_at;
    memcpy(copy->id_hash, s->id_hash, sizeof(copy->id_hash));

    if (!copy_string(c, key, &copy->key) ||
        !copy_string(c, s->client, &copy->client) ||
        !copy_string(c, s->user, &copy->user))
        return false;

    c->count++;
    return true;
}

/*----------------------------------------------------------------------------*/

static int newest_first(const void *a, const void *b) {

    const struct session_copy *x = a;
    const struct session_copy *y = b;

    if (x->last_update == y->last_update)
        return 0;

    return (x->last_update > y->last_update) ? -1 : 1;
}

/*----------------------------------------------------------------------------*/

/* "<key>":{...} @returns NULL on error */
static char *session_member(const struct session_copies *c,
                            const struct session_copy *copy) {

    Session s = {.last_update = copy->last_update,
                 .created_at = copy->created_at,
                 .has_hash = true,
                 .client = c->text + copy->client,
                 .user = c->text + copy->user};
    memcpy(s.id_hash, copy->id_hash, sizeof(s.id_hash));

    char *out = NULL;
    ov_value *key = ov_value_string(c->text + copy->key);
    ov_value *val = session_to_value(&s);
    char *k = key ? ov_value_json_encode(key) : NULL;
    char *v = val ? ov_value_json_encode(val) : NULL;

    if (k && v) {

        const size_t size = strlen(k) + strlen(v) + 2;
        out = malloc(size);
        if (out)
            snprintf(out, size, "%s:%s", k, v);
    }

    if (v)
        ov_arch_explicit_bzero(v, strlen(v));

    ov_arch_explicit_bzero(s.id_hash, sizeof(s.id_hash));
    free(k);
    free(v);
    ov_value_free(key);
    ov_value_free(val);
    return out;
}

/*----------------------------------------------------------------------------*/

/* The sessions as JSON, max bytes at most: the ones used last. A file which is
 * larger is not loaded, all of the sessions were lost. */
static char *encode_sessions(struct session_copies *c, size_t max) {

    char *out = NULL;
    size_t length = 0;
    size_t size = 0;
    size_t i = 0;

    if (1 < c->count)
        qsort(c->items, c->count, sizeof(c->items[0]), newest_first);

    if (!text_append(&out, &length, &size, "{", 1))
        goto error;

    for (; i < c->count; i++) {

        char *member = session_member(c, &c->items[i]);
        if (!member)
            goto error;

        const size_t len = strlen(member);

        // with the separator, and the end
        const bool fits = (length + len + 2 <= max);
        const bool ok =
            !fits || (((0 == i) ||
                       text_append(&out, &length, &size, ",", 1)) &&
                      text_append(&out, &length, &size, member, len));

        ov_arch_explicit_bzero(member, len);
        free(member);

        if (!ok)
            goto error;

        if (!fits)
            break;
    }

    if (i < c->count)
        ov_log_error("sessions: too many to be saved, the %zu unused longest "
                     "of %zu are not: they end with a restart",
                     c->count - i, c->count);

    // (with its zero byte)
    if (!text_append(&out, &length, &size, "}", 2))
        goto error;

    return out;

error:
    if (out)
        ov_arch_explicit_bzero(out, length);
    free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The sessions file holds the ids which log a client in: nobody but us
 * may read it, nor put another one in its place. Each directory of the
 * path is owned by us or root, and not writable by others - unless it is
 * sticky (e.g. /tmp), where nobody else may remove or rename what is ours.
 * The directory of the file itself is ours, without access of others. */
/* As path_is_private, real is the path resolved which was checked */
static bool path_is_private_resolved(const char *dir, char real[PATH_MAX]) {

    if (!dir || !realpath(dir, real)) {

        // not there: created with the first session which is saved
        if (!dir || (ENOENT != errno))
            ov_log_error("sessions: cannot resolve %s", dir ? dir : "(null)");

        return false;
    }

    uid_t me = geteuid();
    struct stat st = {0};

    if ((0 != lstat(real, &st)) || !S_ISDIR(st.st_mode) || (st.st_uid != me) ||
        (0 != (st.st_mode & 077))) {
        ov_log_error("sessions: %s is not a directory of this user only "
                     "(mode 700) - sessions are neither saved nor loaded",
                     real);
        return false;
    }

    char prefix[PATH_MAX] = {0};
    size_t len = strlen(real);

    for (size_t i = 1; i <= len; i++) {

        if ((i < len) && ('/' != real[i]))
            continue;

        memcpy(prefix, real, i);
        prefix[i] = 0;

        if (i == len)
            break;

        if (0 != lstat(prefix, &st))
            return false;

        bool trusted = (st.st_uid == me) || (0 == st.st_uid);
        bool writable = (0 != (st.st_mode & 022));
        bool sticky = (0 != (st.st_mode & S_ISVTX));

        if (!trusted || (writable && !sticky)) {
            ov_log_error("sessions: %s within the path of %s may be changed "
                         "by others - sessions are neither saved nor loaded",
                         prefix, real);
            return false;
        }
    }

    // the root itself
    if ((0 != lstat("/", &st)) || (0 != st.st_uid) || (st.st_mode & 022))
        return false;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool path_is_private(const char *dir) {

    char real[PATH_MAX] = {0};
    return path_is_private_resolved(dir, real);
}

/*----------------------------------------------------------------------------*/

/* Whatever is missing of the path is created for us only (mode 700): a
 * directory created with the umask was writable by the group. */
static bool ensure_private_dir(const char *dir) {

    char path[PATH_MAX] = {0};
    size_t len = dir ? strlen(dir) : 0;

    if ((0 == len) || (len >= PATH_MAX))
        return false;

    memcpy(path, dir, len);

    for (size_t i = 1; i <= len; i++) {

        if ((i < len) && ('/' != path[i]))
            continue;

        path[i] = 0;

        if ((0 != mkdir(path, 0700)) && (EEXIST != errno)) {
            ov_log_error("sessions: failed to create dir %s", path);
            return false;
        }

        if (i < len)
            path[i] = '/';
    }

    return path_is_private(dir);
}

/*----------------------------------------------------------------------------*/

/* The directory checked by path_is_private, opened: what is saved and loaded
 * is done relative to it (openat, renameat). The configured path was used
 * again for each of them before: a link or a directory of the path changed
 * after the check named another directory. -1 if it is not private. */
static int open_private_dir(const char *dir) {

    char real[PATH_MAX] = {0};
    if (!dir || !path_is_private_resolved(dir, real))
        return -1;

    int dfd = open(real, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) {
        ov_log_error("sessions: cannot open %s", real);
        return -1;
    }

    // the one opened is the one checked: ours, without access of others
    struct stat st = {0};
    if ((0 != fstat(dfd, &st)) || !S_ISDIR(st.st_mode) ||
        (st.st_uid != geteuid()) || (0 != (st.st_mode & 077))) {
        ov_log_error("sessions: %s changed after its check", real);
        close(dfd);
        return -1;
    }

    return dfd;
}

/*----------------------------------------------------------------------------*/

/* A temporary file of mode 600 within dfd, ".sessions.json.XXXXXX" as of
 * mkstemp (see remove_stale_temps), its name in name */
static int create_temp_at(int dfd, char *name, size_t size) {

    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz"
                                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

    for (size_t attempt = 0; attempt < 100; ++attempt) {

        char suffix[7] = {0};
        for (size_t i = 0; i < 6; ++i)
            suffix[i] = alphabet[ov_random_range(0, sizeof(alphabet) - 2)];

        int n = snprintf(name, size, ".%s.%s", OV_EVENT_SESSIONS_FILE, suffix);
        if ((n <= 0) || ((size_t)n >= size))
            return -1;

        int fd = openat(dfd, name,
                        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                        0600);

        if ((fd >= 0) || (EEXIST != errno))
            return fd;
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

/* Written to a file of mode 600 which replaces the sessions file within the
 * directory dfd (of open_private_dir, dir its name for the log): the file was
 * written with the umask (readable by all), following a link. */
static bool write_private(int dfd, const char *dir, const char *str) {

    char tmp[64] = {0};

    if ((dfd < 0) || !str)
        return false;

    int fd = create_temp_at(dfd, tmp, sizeof(tmp));
    if (fd < 0)
        return false;

    size_t len = strlen(str);
    size_t done = 0;

    while (done < len) {

        ssize_t bytes = write(fd, str + done, len - done);

        if (bytes < 0) {

            if (EINTR == errno)
                continue;

            goto error;
        }

        done += (size_t)bytes;
    }

    if ((0 != fchmod(fd, 0600)) || (0 != fsync(fd)))
        goto error;

    if (0 != close(fd)) {
        fd = -1;
        goto error;
    }

    fd = -1;

    if (0 != renameat(dfd, tmp, dfd, OV_EVENT_SESSIONS_FILE))
        goto error;

    // replaced already: nothing to be undone if this fails
    if (0 != fsync(dfd))
        ov_log_warning("failed to sync directory %s", dir ? dir : "?");

    return true;
error:
    if (fd >= 0)
        close(fd);
    unlinkat(dfd, tmp, 0);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_save(ov_event_session *self) {

    struct session_copies copies = {0};
    char *str = NULL;
    bool save_locked = false;
    bool was_dirty = false;
    int dfd = -1;

    // (told when they were loaded)
    if (!self || self->format_refused)
        return false;

    if (!ensure_private_dir(self->config.path))
        return false;

    if (self->save_lock_init) {
        pthread_mutex_lock(&self->save_lock);
        save_locked = true;
    }

    if (!ov_thread_lock_lock(&self->lock))
        goto error;

    const bool copied = ov_dict_for_each(self->sessions, &copies, copy_session);

    // all updates are in the copies, see dirty
    if (copied) {
        was_dirty = self->dirty;
        self->dirty = false;
    }

    ov_thread_lock_unlock(&self->lock);

    str = copied ? encode_sessions(&copies, SESSIONS_MAX_BYTES) : NULL;

    // the directory checked, not the path once more (see open_private_dir)
    dfd = str ? open_private_dir(self->config.path) : -1;

    /* Not only at the start: the directory may be there since (a volume mounted
     * late), with the files of a later version */
    if ((0 <= dfd) &&
        !ov_disk_format_check_at(dfd, self->config.path, "Sessions")) {

        if (0 == errno) {
            self->format_refused = true;
            goto error;
        }

        /* Only not read now (no descriptor left, ...): tried again as any other
         * save which failed. Else a session ended meanwhile was valid again
         * after a restart. */
        if (was_dirty && ov_thread_lock_lock(&self->lock)) {
            self->dirty = true;
            ov_thread_lock_unlock(&self->lock);
        }

        goto error;
    }

    if (0 <= dfd)
        ov_disk_format_write_at(dfd, self->config.path);

    if (!str || !write_private(dfd, self->config.path, str)) {

        ov_log_error("Failed to save sessions at %s/%s", self->config.path,
                     OV_EVENT_SESSIONS_FILE);

        // the updates are tried to be saved again
        if (was_dirty && ov_thread_lock_lock(&self->lock)) {
            self->dirty = true;
            ov_thread_lock_unlock(&self->lock);
        }

        goto error;
    }

    if (save_locked)
        pthread_mutex_unlock(&self->save_lock);

    close(dfd);
    session_copies_clear(&copies);
    ov_arch_explicit_bzero(str, strlen(str));
    free(str);
    return true;
error:
    if (dfd >= 0)
        close(dfd);
    if (save_locked)
        pthread_mutex_unlock(&self->save_lock);
    session_copies_clear(&copies);
    if (str)
        ov_arch_explicit_bzero(str, strlen(str));
    free(str);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool add_session_data(const char *key, ov_value *val, void *data) {

    if (!key)
        return true;

    ov_event_session *self = ov_event_session_cast(data);

    /* One entry which is no session is no reason to log everybody else
     * out: the others are loaded. */
    Session *s = session_from_value(val);
    if (!s) {
        ov_log_error("sessions: entry of client %s is no session - skipped",
                     ov_string_sanitize(key));
        return true;
    }

    if (session_is_expired(session_now_utc_usecs(), s->last_update,
                           s->created_at,
                           self->config.limit.max_lifetime_usec,
                           self->config.limit.max_absolute_lifetime_usec)) {
        s = session_free(s);
        return true;
    }

    char *k = ov_string_dup((char *)key);

    if (!ov_dict_set(self->sessions, k, s, NULL)) {
        k = ov_data_pointer_free(k);
        s = session_free(s);
        goto error;
    }

    if (s->migrated) {
        s->migrated = false;
        self->dirty = true;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The sessions saved, of fd, which is closed. NULL if they are none (logged)
 * @param path  for the log */
static ov_value *read_sessions(int fd, const char *path) {

    struct stat st = {0};

    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) ||
        (st.st_uid != geteuid()) || (0 != (st.st_mode & 022))) {

        ov_log_error("sessions: %s is not a file of this user only - "
                     "not loaded",
                     path);
        close(fd);
        return NULL;
    }

    // readable by others before: not any more
    if ((0 != (st.st_mode & 077)) && (0 != fchmod(fd, 0600))) {
        ov_log_error("sessions: failed to restrict permissions on %s", path);
        close(fd);
        return NULL;
    }

    /* What was checked is read: not the path once more, which might be
     * some other file by now. */

    size_t size = (size_t)st.st_size;
    char *buffer = (size <= SESSIONS_MAX_BYTES) ? calloc(1, size + 1) : NULL;
    size_t have = 0;

    while (buffer && (have < size)) {

        ssize_t bytes = read(fd, buffer + have, size - have);

        if ((bytes < 0) && (EINTR == errno))
            continue;

        if (bytes <= 0)
            break;

        have += (size_t)bytes;
    }

    close(fd);

    /* With the limits for the input of others (100000 values) a file of 17000
     * sessions was written, but not loaded */
    ov_value *data = NULL;
    if (buffer && (have == size))
        data = ov_value_json_parse(buffer, size, ov_disk_json_limits(), NULL);

    if (buffer)
        ov_arch_explicit_bzero(buffer, size + 1);
    free(buffer);

    if (data && !ov_value_is_object(data))
        data = ov_value_free(data);

    if (!data)
        ov_log_error("Failed to read sessions from %s", path);

    return data;
}

/*----------------------------------------------------------------------------*/

bool ov_event_session_load(ov_event_session *self) {

    ov_value *data = NULL;

    if (!self)
        goto error;

    char path[2 * PATH_MAX] = {0};
    int path_len = snprintf(path, sizeof(path), "%s/%s", self->config.path,
                            OV_EVENT_SESSIONS_FILE);
    if ((path_len <= 0) || ((size_t)path_len >= sizeof(path)))
        goto error;

    // nothing saved yet
    if (!ov_dir_access_to_path(self->config.path))
        goto error;

    /* Some file of another one, or some file others may write, logged
     * in whoever it named. */

    int dfd = open_private_dir(self->config.path);
    if (dfd < 0)
        goto error;

    if (!ov_disk_format_check_at(dfd, self->config.path, "Sessions")) {

        self->format_refused = (0 == errno);

        /* Only not read now: nobody is logged in, and this is saved once it
         * can be read. Left in place the file was loaded with the next start,
         * with the sessions which were ended meanwhile. */
        if (!self->format_refused && ov_thread_lock_lock(&self->lock)) {
            self->dirty = true;
            ov_thread_lock_unlock(&self->lock);
        }

        close(dfd);
        goto error;
    }

    self->format_refused = false;

    // within the directory checked, not the path once more
    int fd = openat(dfd, OV_EVENT_SESSIONS_FILE,
                    O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);

    if ((fd < 0) && (ENOENT == errno)) {
        close(dfd);
        goto error;
    }

    if (fd < 0)
        ov_log_error("Failed to open sessions %s: %s", path,
                     ov_arch_strerror(errno, (char[128]){0}, 128));
    else
        data = read_sessions(fd, path);

    if (!data) {

        /* Else the next login replaces it. Also if it could not be read: left
         * in place it was loaded with the next start, with the sessions which
         * were ended meanwhile. */
        char aside[NAME_MAX + 1] = {0};

        if (ov_disk_keep_aside(dfd, OV_EVENT_SESSIONS_FILE, aside,
                               sizeof(aside)))
            ov_log_error("sessions: starting without, everybody has to log in "
                         "again. The file is kept as %s/%s",
                         self->config.path, aside);

        close(dfd);
        goto error;
    }

    close(dfd);

    if (!ov_thread_lock_lock(&self->lock)) goto error;

    bool result = ov_value_object_for_each(data, self, add_session_data);
    bool migrated = self->dirty;

    ov_thread_lock_unlock(&self->lock);

    if (result && migrated)
        ov_event_session_save(self);

    ov_value_free(data);
    return result;
error:
    ov_value_free(data);
    return false;
}
