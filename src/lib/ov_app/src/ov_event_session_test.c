/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_session_test.c
        @author         Markus Töpfer

        @date           2023-12-09


        ------------------------------------------------------------------------
*/
#include "ov_event_session.c"
#include <ov_test/testrun.h>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_dir.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

/* The timer saves by a thread */
static bool wait_for_save(ov_event_session *self) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        pthread_mutex_lock(&g_session_lifecycle_lock);
        size_t active = self->active_timers;
        pthread_mutex_unlock(&g_session_lifecycle_lock);

        if (0 == active)
            return true;

        usleep(1000);
    }

    return false;
}

/* A save started by ov_event_session_init_id or _renew_id is done */
static bool wait_for_background_save(ov_event_session *self) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        pthread_mutex_lock(&g_session_lifecycle_lock);
        bool busy = self->save_running || self->save_pending;
        pthread_mutex_unlock(&g_session_lifecycle_lock);

        if (!busy)
            return true;

        usleep(1000);
    }

    return false;
}

/* The tests below check the file right after a session was created or
 * renewed: they wait for the thread which saves it */

static bool init_id_saved(ov_event_session *self, const char *client,
                          const char *user, ov_id out) {

    bool result = ov_event_session_init_id(self, client, user, out);
    if (self) wait_for_background_save(self);
    return result;
}

static bool renew_id_saved(ov_event_session *self, const char *client,
                           const char *user, const char *id, ov_id out) {

    bool result = ov_event_session_renew_id(self, client, user, id, out);
    if (self) wait_for_background_save(self);
    return result;
}

static size_t delete_user_saved(ov_event_session *self, const char *user) {

    size_t result = ov_event_session_delete_user(self, user);
    if (self) wait_for_background_save(self);
    return result;
}

/* (each of them may drop a session, which is saved by the thread then) */
static bool delete_saved(ov_event_session *self, const char *client) {

    bool result = ov_event_session_delete(self, client);
    if (self) wait_for_background_save(self);
    return result;
}

static bool update_saved(ov_event_session *self, const char *client,
                         const char *user, const char *id) {

    bool result = ov_event_session_update(self, client, user, id);
    if (self) wait_for_background_save(self);
    return result;
}

static bool verify_saved(ov_event_session *self, const char *client,
                         const char *user, const char *id) {

    bool result = ov_event_session_verify(self, client, user, id);
    if (self) wait_for_background_save(self);
    return result;
}

static bool get_user_copy_saved(ov_event_session *self, const char *client,
                                char *out, size_t size) {

    bool result = ov_event_session_get_user_copy(self, client, out, size);
    if (self) wait_for_background_save(self);
    return result;
}

/* Files kept aside in dir */
static size_t damaged_count(const char *dir) {

    size_t count = 0;
    DIR *d = opendir(dir);
    if (!d) return 0;

    const struct dirent *e = NULL;
    while ((e = readdir(d)))
        if (strstr(e->d_name, OV_EVENT_SESSIONS_FILE ".damaged-")) count++;

    closedir(d);
    return count;
}

/* The file kept aside is the one of the sessions again */
static bool damaged_restore(const char *dir) {

    char from[2 * PATH_MAX] = {0};
    char to[2 * PATH_MAX] = {0};
    DIR *d = opendir(dir);
    if (!d) return false;

    const struct dirent *e = NULL;
    while ((e = readdir(d)))
        if (strstr(e->d_name, OV_EVENT_SESSIONS_FILE ".damaged-"))
            snprintf(from, sizeof(from), "%s/%s", dir, e->d_name);

    closedir(d);
    snprintf(to, sizeof(to), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);
    return from[0] && (0 == rename(from, to));
}

/* Creating and renewing a session does not wait for the disk: the save
 * lock is held (a save in work), the calls return nevertheless */
int check_saved_in_background(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);
    testrun(session->save_lock_init);

    pthread_mutex_lock(&session->save_lock);

    ov_id id = {0};
    testrun(ov_event_session_init_id(session, "client", "user", id));
    ov_id renewed = {0};
    testrun(ov_event_session_renew_id(session, "client", "user", id, renewed));

    // nothing written yet: the thread waits for the save lock
    testrun(0 != access(path, F_OK));

    pthread_mutex_unlock(&session->save_lock);
    testrun(wait_for_background_save(session));
    testrun(0 == access(path, F_OK));

    // what was saved is the session renewed
    ov_event_session *loaded = ov_event_session_create(config);
    testrun(loaded);
    testrun(ov_event_session_load(loaded));
    testrun(ov_event_session_verify(loaded, "client", "user", renewed));
    testrun(!ov_event_session_verify(loaded, "client", "user", id));

    testrun(NULL == ov_event_session_free(loaded));
    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

#define ov_event_session_init_id init_id_saved
#define ov_event_session_renew_id renew_id_saved
#define ov_event_session_delete_user delete_user_saved
#define ov_event_session_delete delete_saved
#define ov_event_session_update update_saved
#define ov_event_session_verify verify_saved
#define ov_event_session_get_user_copy get_user_copy_saved

/*----------------------------------------------------------------------------*/

int test_case(void) {
    testrun(1 == 1);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_update_and_verify(void) {

    /* ov_event_session_update used the user with strcmp without a check
     * (segmentation fault for NULL). A session loaded without id matched
     * an empty id, one without user was used with strcmp too. */

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    ov_id id = {0};
    testrun(ov_event_session_init_id(session, "client", "user", id));
    testrun(0 != id[0]);

    testrun(!ov_event_session_update(session, "client", NULL, id));
    testrun(!ov_event_session_update(session, "client", "other", id));
    testrun(!ov_event_session_update(session, "client", "user", ""));
    testrun(!ov_event_session_update(session, "client", "user", NULL));
    testrun(!ov_event_session_update(session, "other", "user", id));
    testrun(ov_event_session_update(session, "client", "user", id));

    testrun(!ov_event_session_verify(session, "client", NULL, id));
    testrun(!ov_event_session_verify(session, "client", "other", id));
    testrun(!ov_event_session_verify(session, "client", "user", ""));
    testrun(ov_event_session_verify(session, "client", "user", id));

    char id_copy[sizeof(ov_id)] = {0};
    strncpy(id_copy, id, sizeof(ov_id) - 1);

    testrun(NULL == ov_event_session_free(session));

    // add sessions without id and without user to the stored file

    char path[2 * PATH_MAX] = {0};
    snprintf(path, 2 * PATH_MAX, "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    // stored file must contain only hashed session IDs, never the plaintext UUID
    ov_value *stored = ov_value_json_read_file(path, ov_value_config_default(), NULL);
    testrun(stored);
    const char *disk_id = ov_value_get_string(
        ov_value_object_get(ov_value_object_get(stored, "client"), OV_KEY_ID));
    testrun(disk_id);
    testrun(0 == strncmp(disk_id, OV_EVENT_SESSION_HASH_PREFIX,
                         sizeof(OV_EVENT_SESSION_HASH_PREFIX) - 1));
    testrun(NULL == strstr(disk_id, id_copy));
    char disk_id_copy[OV_EVENT_SESSION_HASH_STR_LEN + 1] = {0};
    strncpy(disk_id_copy, disk_id, sizeof(disk_id_copy) - 1);

    ov_value *item = ov_value_object();
    testrun(ov_value_object_set(
        item, OV_KEY_LAST_UPDATE,
        ov_value_number((double)session_now_utc_usecs())));
    testrun(ov_value_object_set(item, OV_KEY_CLIENT, ov_value_string("noid")));
    testrun(ov_value_object_set(item, OV_KEY_USER, ov_value_string("user")));
    testrun(ov_value_object_set(stored, "noid", item));

    item = ov_value_object();
    testrun(ov_value_object_set(
        item, OV_KEY_LAST_UPDATE,
        ov_value_number((double)session_now_utc_usecs())));
    testrun(ov_value_object_set(item, OV_KEY_CLIENT, ov_value_string("nouser")));
    testrun(ov_value_object_set(item, OV_KEY_ID, ov_value_string(id_copy)));
    testrun(ov_value_object_set(stored, "nouser", item));

    testrun(ov_value_json_write_file(path, stored, false));
    testrun(0 == chmod(path, 0600));
    stored = ov_value_free(stored);

    session = ov_event_session_create(config);
    testrun(session);

    // the session stored is loaded; presenting the stored hash itself fails
    testrun(ov_event_session_verify(session, "client", "user", id_copy));
    testrun(!ov_event_session_verify(session, "client", "user", disk_id_copy));
    testrun(ov_event_session_update(session, "client", "user", id_copy));

    testrun(!ov_event_session_verify(session, "noid", "user", ""));
    testrun(!ov_event_session_update(session, "noid", "user", ""));

    testrun(!ov_event_session_verify(session, "nouser", "user", id_copy));
    testrun(!ov_event_session_update(session, "nouser", "user", id_copy));
    testrun(!ov_event_session_update(session, "nouser", "", id_copy));

    // Expired session must be rejected immediately on verify & update
    Session *s = ov_dict_get(session->sessions, "client");
    testrun(s);
    s->last_update -= (session->config.limit.max_lifetime_usec + 1000000ULL);
    testrun(!ov_event_session_verify(session, "client", "user", id_copy));
    char user_buf[128] = {0};
    testrun(!ov_event_session_get_user_copy(session, "client", user_buf,
                                            sizeof(user_buf)));

    // Re-init and verify immediate expiry on update as well
    ov_id id_exp_copy = {0};
    testrun(ov_event_session_init_id(session, "client_exp", "user",
                                     id_exp_copy));
    s = ov_dict_get(session->sessions, "client_exp");
    testrun(s);
    s->last_update -= (session->config.limit.max_lifetime_usec + 1000000ULL);
    testrun(!ov_event_session_update(session, "client_exp", "user", id_exp_copy));
    testrun(!ov_event_session_get_user_copy(session, "client_exp", user_buf,
                                            sizeof(user_buf)));

    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_expired(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    ov_id copy = {0};
    testrun(ov_event_session_init_id(session, "client", "user", copy));
    testrun(ov_event_session_verify(session, "client", "user", copy));

    // expired, but not dropped by the timer yet: neither used nor renewed

    Session *s = ov_dict_get(session->sessions, "client");
    s->last_update -= session->config.limit.max_lifetime_usec + 1000000;

    testrun(!ov_event_session_verify(session, "client", "user", copy));
    testrun(!ov_event_session_update(session, "client", "user", copy));
    testrun(!ov_event_session_verify(session, "client", "user", copy));

    // not loaded again

    ov_id id2_tmp = {0};
    testrun(ov_event_session_init_id(session, "client2", "user2", id2_tmp));
    testrun(NULL == ov_event_session_free(session));

    session = ov_event_session_create(config);
    testrun(1 == ov_dict_count(session->sessions));
    testrun(!ov_event_session_verify(session, "client", "user", copy));
    testrun(ov_dict_get(session->sessions, "client2"));
    testrun(NULL == ov_event_session_free(session));

    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The save of a change fails (e.g. the disk is full) and is tried again:
 * a session which is gone is not valid again after a restart */
int check_failed_save_retried(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    char kept[2 * PATH_MAX] = {0};
    char block[2 * PATH_MAX + 10] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);
    snprintf(kept, sizeof(kept), "%s/kept", dir);
    snprintf(block, sizeof(block), "%s/x", path);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    // deleted with the client, with the user, renewed; saved on free or timer
    for (size_t i = 0; i < 6; ++i) {

        ov_event_session *session = ov_event_session_create(config);
        testrun(session);

        ov_id id = {0};
        ov_id renewed = {0};
        testrun(ov_event_session_init_id(session, "client", "user", id));
        testrun(!session->dirty);

        // a directory which is not empty: no file replaces it (root neither)
        testrun(0 == rename(path, kept));
        testrun(0 == mkdir(path, 0700));
        testrun(0 == mkdir(block, 0700));

        switch (i % 3) {
        case 0:
            testrun(ov_event_session_delete(session, "client"));
            break;
        case 1:
            testrun(1 == ov_event_session_delete_user(session, "user"));
            break;
        default:
            testrun(ov_event_session_renew_id(session, "client", "user", id,
                                              renewed));
        }

        testrun(session->dirty);
        testrun(!ov_event_session_verify(session, "client", "user", id));

        testrun(0 == rmdir(block));
        testrun(0 == rmdir(path));
        testrun(0 == rename(kept, path));

        if (i < 3) {
            invalidate_expired_sessions(0, session);
            testrun(wait_for_save(session));
            testrun(!session->dirty);
        }

        testrun(NULL == ov_event_session_free(session));

        session = ov_event_session_create(config);
        testrun(session);
        testrun(ov_event_session_load(session));
        testrun(!ov_event_session_verify(session, "client", "user", id));
        if (2 == (i % 3))
            testrun(ov_event_session_verify(session, "client", "user",
                                            renewed));
        testrun(NULL == ov_event_session_free(session));
        testrun(0 == unlink(path));
    }

    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_delete_saves_changes_only(void) {

    /* ov_event_session_delete saved all sessions (encode, fsync, rename)
     * on the thread of the caller for each logout, also when there was no
     * such session: nothing changed, nothing is to be written. */

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    ov_id id = {0};
    testrun(ov_event_session_init_id(session, "client", "user", id));
    testrun(0 == access(path, F_OK));

    // a save is seen by the file being there again
    testrun(0 == unlink(path));

    ov_event_session_delete(session, "unknown");
    testrun(0 != access(path, F_OK));

    testrun(ov_event_session_delete(session, "client"));
    testrun(0 == access(path, F_OK));
    testrun(!ov_event_session_verify(session, "client", "user", id));

    testrun(0 == unlink(path));
    ov_event_session_delete(session, "client");
    testrun(0 != access(path, F_OK));

    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static double stored_last_update(const char *path, const char *client) {

    ov_value *stored =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);

    double last_update = ov_value_get_number(ov_value_object_get(
        ov_value_object_get(stored, client), OV_KEY_LAST_UPDATE));

    ov_value_free(stored);
    return last_update;
}

/*----------------------------------------------------------------------------*/

int check_update_saved_lazily(void) {

    /* ov_event_session_update saved all sessions (encode, mkstemp, fsync,
     * rename) on the thread of the loop, for each update. Updates are now
     * saved by the invalidate timer and on free. */

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    // a new session is saved at once
    ov_id id = {0};
    testrun(ov_event_session_init_id(session, "client", "user", id));
    testrun(!session->dirty);

    Session *s = ov_dict_get(session->sessions, "client");
    testrun(s);
    testrun((double)s->last_update == stored_last_update(path, "client"));
    double saved = (double)s->last_update;

    // an update is not written at once
    s->last_update -= 1000000;
    testrun(ov_event_session_update(session, "client", "user", id));
    testrun(session->dirty);
    testrun((double)s->last_update > saved);
    testrun(saved == stored_last_update(path, "client"));

    // ... but by the invalidate timer
    testrun(ov_event_loop_timer_unset(loop, session->timer.invalidate, NULL));
    testrun(invalidate_expired_sessions(0, session));
    testrun(wait_for_save(session));
    testrun(!session->dirty);
    testrun((double)s->last_update == stored_last_update(path, "client"));

    // ... and on free
    s->last_update -= 1000000;
    saved = (double)s->last_update;
    testrun(ov_event_session_update(session, "client", "user", id));
    testrun(session->dirty);
    double updated = (double)s->last_update;
    testrun(updated > saved);
    testrun(NULL == ov_event_session_free(session));
    testrun(updated == stored_last_update(path, "client"));

    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Temporary files of saves which never ended are removed at start, but a
 * young one (which may be written right now) and others are kept */
int check_stale_temps_removed(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char old_tmp[PATH_MAX] = {0};
    char young_tmp[PATH_MAX] = {0};
    char other[PATH_MAX] = {0};
    snprintf(old_tmp, sizeof(old_tmp), "%s/.%s.AbC123", dir,
             OV_EVENT_SESSIONS_FILE);
    snprintf(young_tmp, sizeof(young_tmp), "%s/.%s.XyZ789", dir,
             OV_EVENT_SESSIONS_FILE);
    snprintf(other, sizeof(other), "%s/.%s.keep_me", dir,
             OV_EVENT_SESSIONS_FILE);

    const char *files[] = {old_tmp, young_tmp, other};
    for (size_t i = 0; i < 3; i++) {
        FILE *f = fopen(files[i], "w");
        testrun(f);
        fputs("{}", f);
        fclose(f);
    }

    // written before a crash, long ago
    struct timeval times[2] = {{.tv_sec = time(NULL) - 3600},
                               {.tv_sec = time(NULL) - 3600}};
    testrun(0 == utimes(old_tmp, times));
    testrun(0 == utimes(other, times));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    testrun(0 != access(old_tmp, F_OK));
    testrun(0 == access(young_tmp, F_OK));
    testrun(0 == access(other, F_OK));

    testrun(NULL == ov_event_session_free(session));
    loop = ov_event_loop_free(loop);

    for (size_t i = 0; i < 3; i++) unlink(files[i]);
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_stale_temps_removed_through_link(void) {

    /* The configured directory is a link to the private one: checked
     * through (realpath), and the stale files of the directory it names
     * are removed (it was opened with O_NOFOLLOW by its configured name,
     * which failed) */

    char base[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(base));

    char real[PATH_MAX] = {0};
    char link[PATH_MAX] = {0};
    snprintf(real, sizeof(real), "%s/real", base);
    snprintf(link, sizeof(link), "%s/link", base);
    testrun(0 == mkdir(real, 0700));
    testrun(0 == symlink(real, link));

    char old_tmp[2 * PATH_MAX] = {0};
    snprintf(old_tmp, sizeof(old_tmp), "%s/.%s.AbC123", real,
             OV_EVENT_SESSIONS_FILE);

    FILE *f = fopen(old_tmp, "w");
    testrun(f);
    fputs("{}", f);
    fclose(f);

    struct timeval times[2] = {{.tv_sec = time(NULL) - 3600},
                               {.tv_sec = time(NULL) - 3600}};
    testrun(0 == utimes(old_tmp, times));

    testrun(1 == remove_stale_temps(link));
    testrun(0 != access(old_tmp, F_OK));

    // the same through a session created with the link
    f = fopen(old_tmp, "w");
    testrun(f);
    fclose(f);
    testrun(0 == utimes(old_tmp, times));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, link, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);
    testrun(0 != access(old_tmp, F_OK));

    testrun(NULL == ov_event_session_free(session));
    loop = ov_event_loop_free(loop);

    // a link to a directory others may write to: nothing is removed
    testrun(0 == chmod(real, 0777));
    f = fopen(old_tmp, "w");
    testrun(f);
    fclose(f);
    testrun(0 == utimes(old_tmp, times));
    testrun(0 == remove_stale_temps(link));
    testrun(0 == access(old_tmp, F_OK));
    testrun(0 == chmod(real, 0700));

    char sessions[2 * PATH_MAX] = {0};
    snprintf(sessions, sizeof(sessions), "%s/%s", real, OV_EVENT_SESSIONS_FILE);
    unlink(sessions);
    unlink(old_tmp);
    testrun(0 == unlink(link));
    testrun(ov_dir_tree_remove(real));
    testrun(0 == rmdir(base));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_private_storage(void) {

    /* The sessions file holds what logs a client in: it was written
     * readable by all (umask), following links, within whatever directory
     * - one of somebody else, who could read it, or put his own sessions
     * in there. */

    char base[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(base));

    char dir[PATH_MAX] = {0};
    snprintf(dir, sizeof(dir), "%s/a/sessions", base);

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    ov_id id_copy = {0};
    testrun(ov_event_session_init_id(session, "client", "user", id_copy));

    // a directory of ours only, a file of ours only

    struct stat st = {0};
    testrun(0 == lstat(dir, &st));
    testrun(0700 == (st.st_mode & 0777));
    testrun(0 == lstat(path, &st));
    testrun(S_ISREG(st.st_mode));
    testrun(0600 == (st.st_mode & 0777));

    testrun(NULL == ov_event_session_free(session));

    // loaded again

    session = ov_event_session_create(config);
    testrun(ov_event_session_verify(session, "client", "user", id_copy));
    testrun(NULL == ov_event_session_free(session));

    // a file others may write is not loaded, nor saved to

    testrun(0 == chmod(path, 0666));
    session = ov_event_session_create(config);
    testrun(!ov_event_session_verify(session, "client", "user", id_copy));
    testrun(NULL == ov_event_session_free(session));

    // ... but kept
    testrun(0 != access(path, F_OK));
    testrun(1 == damaged_count(dir));
    testrun(damaged_restore(dir));
    testrun(0 == chmod(path, 0600));

    // a file readable by others is loaded - and not readable any more

    testrun(0 == chmod(path, 0644));
    session = ov_event_session_create(config);
    testrun(ov_event_session_verify(session, "client", "user", id_copy));
    testrun(NULL == ov_event_session_free(session));
    testrun(0 == lstat(path, &st));
    testrun(0600 == (st.st_mode & 0777));

    // a link instead of the file is not followed

    char other[2 * PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/other.json", base);
    testrun(0 == rename(path, other));
    testrun(0 == symlink(other, path));

    session = ov_event_session_create(config);
    testrun(!ov_event_session_verify(session, "client", "user", id_copy));

    // a save replaces the link, the file linked to is left alone
    ov_id id2 = {0};
    testrun(ov_event_session_init_id(session, "client2", "user2", id2));

    testrun(0 == lstat(path, &st));
    testrun(S_ISREG(st.st_mode));
    testrun(NULL == ov_event_session_free(session));

    ov_value *linked = ov_value_json_read_file(other, ov_value_config_default(), NULL);
    testrun(linked);
    testrun(!ov_value_pointer_get(linked, "/client2"));
    linked = ov_value_free(linked);

    // a directory others may write: neither loaded nor saved

    char parent[PATH_MAX] = {0};
    snprintf(parent, sizeof(parent), "%s/a", base);

    testrun(0 == lstat(path, &st));
    ino_t before = st.st_ino;

    testrun(0 == chmod(parent, 0777));
    session = ov_event_session_create(config);
    testrun(!ov_event_session_verify(session, "client2", "user2", id2));
    ov_id tmp_id = {0};
    testrun(ov_event_session_init_id(session, "x", "y", tmp_id));
    testrun(NULL == ov_event_session_free(session));
    testrun(0 == chmod(parent, 0755));

    testrun(0 == chmod(dir, 0755));
    session = ov_event_session_create(config);
    testrun(!ov_event_session_verify(session, "client2", "user2", id2));
    testrun(ov_event_session_init_id(session, "x", "y", tmp_id));
    testrun(NULL == ov_event_session_free(session));
    testrun(0 == chmod(dir, 0700));

    testrun(0 == lstat(path, &st));
    testrun(before == st.st_ino);

    // back to private: loaded again
    session = ov_event_session_create(config);
    testrun(ov_event_session_verify(session, "client2", "user2", id2));
    testrun(NULL == ov_event_session_free(session));

    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    unlink(other);
    ov_dir_tree_remove(dir);
    rmdir(parent);
    rmdir(base);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_renew_and_limits(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop,
                                      .limit.max_sessions_per_user = 3};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    ov_id id = {0};
    ov_id renewed = {0};
    testrun(ov_event_session_init_id(session, "c1", "user", id));

    // renewed: a new id, the time of creation stays
    Session *s = ov_dict_get(session->sessions, "c1");
    testrun(s);
    s->created_at -= 1000000ULL;
    uint64_t created = s->created_at;

    testrun(!ov_event_session_renew_id(NULL, "c1", "user", id, renewed));
    testrun(!ov_event_session_renew_id(session, "c1", "other", id, renewed));
    testrun(!ov_event_session_renew_id(session, "c2", "user", id, renewed));
    testrun(!ov_event_session_renew_id(session, "c1", "user", "x", renewed));
    testrun(0 == renewed[0]);
    testrun(ov_event_session_renew_id(session, "c1", "user", id, renewed));
    testrun(0 != strcmp(id, renewed));
    testrun(!ov_event_session_verify(session, "c1", "user", id));
    testrun(ov_event_session_verify(session, "c1", "user", renewed));
    s = ov_dict_get(session->sessions, "c1");
    testrun(s && (created == s->created_at));

    // beyond its absolute lifetime no renewal helps
    s->created_at -= session->config.limit.max_absolute_lifetime_usec;
    testrun(!ov_event_session_renew_id(session, "c1", "user", renewed, id));
    testrun(NULL == ov_dict_get(session->sessions, "c1"));

    // 3 sessions of a user at most, the one unused longest goes
    ov_id ids[4] = {0};
    testrun(ov_event_session_init_id(session, "a", "user", ids[0]));
    testrun(ov_event_session_init_id(session, "b", "user", ids[1]));
    testrun(ov_event_session_init_id(session, "c", "user", ids[2]));
    testrun(ov_event_session_init_id(session, "x", "other", id));
    s = ov_dict_get(session->sessions, "b");
    testrun(s);
    // (more than the time between the calls above)
    s->last_update -= 1000000;
    testrun(ov_event_session_init_id(session, "d", "user", ids[3]));
    testrun(ov_event_session_verify(session, "a", "user", ids[0]));
    testrun(!ov_event_session_verify(session, "b", "user", ids[1]));
    testrun(ov_event_session_verify(session, "c", "user", ids[2]));
    testrun(ov_event_session_verify(session, "d", "user", ids[3]));

    // a new one for the same client replaces its own
    testrun(ov_event_session_init_id(session, "d", "user", ids[3]));
    testrun(ov_event_session_verify(session, "a", "user", ids[0]));

    // all of a user
    testrun(0 == ov_event_session_delete_user(NULL, "user"));
    testrun(0 == ov_event_session_delete_user(session, NULL));
    testrun(0 == ov_event_session_delete_user(session, "nobody"));
    size_t deleted = 42;
    testrun(!ov_event_session_delete_user_checked(NULL, "user", &deleted));
    testrun(0 == deleted);
    testrun(!ov_event_session_delete_user_checked(session, NULL, NULL));
    // none is no failure
    testrun(ov_event_session_delete_user_checked(session, "nobody", &deleted));
    testrun(0 == deleted);
    testrun(3 == ov_event_session_delete_user(session, "user"));
    testrun(!ov_event_session_verify(session, "a", "user", ids[0]));
    testrun(ov_event_session_verify(session, "x", "other", id));

    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, 2 * PATH_MAX, "%s/%s", dir, OV_EVENT_SESSIONS_FILE);
    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

#include <dirent.h>

/*----------------------------------------------------------------------------*/

int check_session_is_expired(void) {

    const uint64_t now = 1000ULL * 1000000ULL;
    const uint64_t idle = 10ULL * 1000000ULL;
    const uint64_t absolute = 100ULL * 1000000ULL;
    const uint64_t skew = OV_EVENT_SESSION_MAX_CLOCK_SKEW_USEC;

    // never updated
    testrun(session_is_expired(now, 0, now, idle, absolute));

    // used right now, and up to the idle lifetime ago
    testrun(!session_is_expired(now, now, now, idle, absolute));
    testrun(!session_is_expired(now, now - idle, now - idle, idle, absolute));
    testrun(session_is_expired(now, now - idle - 1, now - idle - 1, idle,
                               absolute));

    // updated in the future: within the clock skew only
    testrun(!session_is_expired(now, now + skew, now, idle, absolute));
    testrun(session_is_expired(now, now + skew + 1, now, idle, absolute));

    // created in the future: within the clock skew only
    testrun(!session_is_expired(now, now, now + skew, idle, absolute));
    testrun(session_is_expired(now, now, now + skew + 1, idle, absolute));

    // absolute lifetime
    testrun(!session_is_expired(now, now, now - absolute, idle, absolute));
    testrun(session_is_expired(now, now, now - absolute - 1, idle, absolute));

    // no absolute lifetime, or no time of creation: idle lifetime only
    testrun(!session_is_expired(now, now, now - absolute - 1, idle, 0));
    testrun(!session_is_expired(now, now, 0, idle, absolute));
    testrun(session_is_expired(now, now - idle - 1, 0, idle, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_config_defaults(void) {

    ov_event_session_config config = {0};

    // no loop
    testrun(!check_config(&config));
    testrun(NULL == ov_event_session_create(config));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    config.loop = loop;
    testrun(check_config(&config));
    testrun(OV_EVENT_SESSION_DEFAULT_LIFETIME ==
            config.limit.max_lifetime_usec);
    testrun(OV_EVENT_SESSION_DEFAULT_ABSOLUTE_LIFETIME ==
            config.limit.max_absolute_lifetime_usec);
    testrun(2000000 == config.limit.threadlock_timeout_usec);
    testrun(OV_EVENT_SESSION_DEFAULT_SESSIONS_PER_USER ==
            config.limit.max_sessions_per_user);
    testrun(0 == strcmp(config.path, OV_EVENT_SESSIONS_PATH));

    // an idle lifetime above the default absolute one: absolute follows
    uint64_t week = 7ULL * 24ULL * 3600000000ULL;
    config = (ov_event_session_config){.loop = loop,
                                       .limit.max_lifetime_usec = week};
    testrun(check_config(&config));
    testrun(week == config.limit.max_lifetime_usec);
    testrun(week == config.limit.max_absolute_lifetime_usec);

    // whatever is set is kept
    config = (ov_event_session_config){.loop = loop,
                                       .limit.max_lifetime_usec = 5,
                                       .limit.max_absolute_lifetime_usec = 7,
                                       .limit.threadlock_timeout_usec = 9,
                                       .limit.max_sessions_per_user = 2,
                                       .path = "/some/path"};
    testrun(check_config(&config));
    testrun(5 == config.limit.max_lifetime_usec);
    testrun(7 == config.limit.max_absolute_lifetime_usec);
    testrun(9 == config.limit.threadlock_timeout_usec);
    testrun(2 == config.limit.max_sessions_per_user);
    testrun(0 == strcmp(config.path, "/some/path"));

    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool session_is_live(const void *ptr) {

    pthread_mutex_lock(&g_session_lifecycle_lock);
    bool live = session_is_live_locked(ptr);
    pthread_mutex_unlock(&g_session_lifecycle_lock);
    return live;
}

/*----------------------------------------------------------------------------*/

static size_t stored_count(const char *path) {

    ov_value *stored =
        ov_value_json_read_file(path, ov_value_config_default(), NULL);
    size_t count = ov_value_object_count(stored);
    ov_value_free(stored);
    return count;
}

/*----------------------------------------------------------------------------*/

int check_timer_lifecycle(void) {

    /* The invalidate timer of a session store which is freed (or some
     * stale pointer) must not use the store: only stores registered as
     * live are touched by the timer callback. */

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    // something which never was a session store: not used
    ov_event_session fake = {.magic_bytes = OV_EVENT_SESSION_MAGIC_BYTES};
    fake.timer.invalidate = 4711;
    testrun(!session_is_live(&fake));
    testrun(!session_is_live(NULL));
    testrun(!invalidate_expired_sessions(0, &fake));
    testrun(!invalidate_expired_sessions(0, NULL));
    testrun(4711 == fake.timer.invalidate);
    testrun(0 == fake.active_timers);

    ov_event_session *one = ov_event_session_create(config);
    ov_event_session *two = ov_event_session_create(config);
    ov_event_session *three = ov_event_session_create(config);
    testrun(one && two && three);

    testrun(session_is_live(one));
    testrun(session_is_live(two));
    testrun(session_is_live(three));

    // registered once only
    pthread_mutex_lock(&g_session_lifecycle_lock);
    session_register_live_locked(two);
    session_register_live_locked(NULL);
    size_t live = 0;
    for (ov_event_session *cur = g_live_sessions; cur;
         cur = cur->lifecycle_next)
        live++;
    pthread_mutex_unlock(&g_session_lifecycle_lock);
    testrun(3 == live);

    // freed out of the middle, the end and the start of the list
    testrun(NULL == ov_event_session_free(two));
    testrun(session_is_live(one));
    testrun(!session_is_live(two));
    testrun(session_is_live(three));

    // the timer of the freed store is not run (the pointer is not used)
    testrun(!invalidate_expired_sessions(0, two));

    testrun(NULL == ov_event_session_free(one));
    testrun(!session_is_live(one));
    testrun(session_is_live(three));
    testrun(!invalidate_expired_sessions(0, one));

    /* A store about to be freed: the timer does nothing */

    ov_id id = {0};
    testrun(ov_event_session_init_id(three, "client", "user", id));
    testrun(ov_event_session_init_id(three, "expired", "user", id));
    testrun(2 == stored_count(path));

    Session *s = ov_dict_get(three->sessions, "expired");
    testrun(s);
    s->last_update -= three->config.limit.max_lifetime_usec + 1000000ULL;

    uint32_t timer = three->timer.invalidate;
    testrun(OV_TIMER_INVALID != timer);

    three->freeing = true;
    testrun(!invalidate_expired_sessions(0, three));
    testrun(timer == three->timer.invalidate);
    testrun(0 == three->active_timers);
    testrun(2 == ov_dict_count(three->sessions));
    three->freeing = false;

    /* The store is in use (locked): nothing is dropped, but the timer is
     * set again */

    testrun(ov_event_loop_timer_unset(loop, three->timer.invalidate, NULL));
    testrun(ov_thread_lock_try_lock(&three->lock));
    testrun(invalidate_expired_sessions(0, three));
    testrun(ov_thread_lock_unlock(&three->lock));
    testrun(2 == ov_dict_count(three->sessions));
    testrun(OV_TIMER_INVALID != three->timer.invalidate);
    testrun(0 == three->active_timers);
    testrun(2 == stored_count(path));

    /* Not locked: the expired session is dropped and saved as gone, the
     * timer is set again */

    testrun(ov_event_loop_timer_unset(loop, three->timer.invalidate, NULL));
    testrun(invalidate_expired_sessions(0, three));
    testrun(wait_for_save(three));
    testrun(1 == ov_dict_count(three->sessions));
    testrun(ov_dict_get(three->sessions, "client"));
    testrun(NULL == ov_dict_get(three->sessions, "expired"));
    testrun(OV_TIMER_INVALID != three->timer.invalidate);
    testrun(0 == three->active_timers);
    testrun(!three->freeing);
    testrun(1 == stored_count(path));

    // nothing expired, nothing updated: nothing is written
    struct stat before = {0};
    struct stat after = {0};
    testrun(0 == lstat(path, &before));
    testrun(ov_event_loop_timer_unset(loop, three->timer.invalidate, NULL));
    testrun(invalidate_expired_sessions(0, three));
    testrun(wait_for_save(three));
    testrun(0 == lstat(path, &after));
    testrun(before.st_ino == after.st_ino);

    testrun(NULL == ov_event_session_free(three));
    testrun(!session_is_live(three));
    testrun(NULL == g_live_sessions);

    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_parameter_and_lock(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop,
                                      .limit.threadlock_timeout_usec = 1000};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    // cast and free of something else
    uint16_t other = 0x1234;
    testrun(NULL == ov_event_session_cast(NULL));
    testrun(NULL == ov_event_session_cast(&other));
    testrun(session == ov_event_session_cast(session));
    testrun(NULL == ov_event_session_free(NULL));
    testrun((void *)&other ==
            (void *)ov_event_session_free((ov_event_session *)&other));
    testrun(0x1234 == other);

    ov_id id = {0};
    char user[10] = {0};

    testrun(!ov_event_session_init_id(NULL, "client", "user", id));
    testrun(!ov_event_session_init_id(session, NULL, "user", id));
    testrun(!ov_event_session_init_id(session, "client", NULL, id));
    testrun(!ov_event_session_init_id(session, "client", "user", NULL));
    testrun(0 == ov_dict_count(session->sessions));
    testrun(0 == id[0]);

    testrun(ov_event_session_init_id(session, "client", "user", id));
    testrun(ov_id_valid(id));

    ov_id renewed = {0};
    testrun(!ov_event_session_renew_id(session, NULL, "user", id, renewed));
    testrun(!ov_event_session_renew_id(session, "client", NULL, id, renewed));
    testrun(!ov_event_session_renew_id(session, "client", "user", NULL,
                                       renewed));
    testrun(!ov_event_session_renew_id(session, "client", "user", id, NULL));
    testrun(ov_event_session_verify(session, "client", "user", id));

    testrun(!ov_event_session_update(NULL, "client", "user", id));
    testrun(!ov_event_session_update(session, NULL, "user", id));
    testrun(!ov_event_session_verify(NULL, "client", "user", id));
    testrun(!ov_event_session_verify(session, NULL, "user", id));
    testrun(!ov_event_session_verify(session, "client", "user", NULL));
    testrun(!ov_event_session_verify(session, "unknown", "user", id));

    testrun(!ov_event_session_get_user_copy(NULL, "client", user, 10));
    testrun(!ov_event_session_get_user_copy(session, NULL, user, 10));
    testrun(!ov_event_session_get_user_copy(session, "client", NULL, 10));
    testrun(!ov_event_session_get_user_copy(session, "client", user, 0));
    testrun(!ov_event_session_get_user_copy(session, "unknown", user, 10));
    testrun(0 == user[0]);

    // the buffer must hold the user with its terminating zero
    memset(user, 'x', sizeof(user));
    testrun(!ov_event_session_get_user_copy(session, "client", user, 4));
    testrun(0 == user[0]);
    testrun(ov_event_session_get_user_copy(session, "client", user, 5));
    testrun(0 == strcmp(user, "user"));

    testrun(!ov_event_session_delete(NULL, "client"));
    testrun(!ov_event_session_delete(session, NULL));
    testrun(!ov_event_session_save(NULL));
    testrun(!ov_event_session_load(NULL));

    /* The store is locked by someone else: nothing is done */

    testrun(ov_thread_lock_try_lock(&session->lock));

    ov_id unused = {0};
    testrun(!ov_event_session_init_id(session, "other", "user", unused));
    testrun(0 == unused[0]);
    testrun(!ov_event_session_renew_id(session, "client", "user", id, unused));
    testrun(0 == unused[0]);
    testrun(!ov_event_session_update(session, "client", "user", id));
    testrun(!ov_event_session_verify(session, "client", "user", id));
    testrun(!ov_event_session_delete(session, "client"));
    testrun(0 == ov_event_session_delete_user(session, "user"));
    // failed, which is not the same as none
    testrun(!ov_event_session_delete_user_checked(session, "user", NULL));
    memset(user, 'x', sizeof(user));
    testrun(!ov_event_session_get_user_copy(session, "client", user, 10));
    testrun(0 == user[0]);
    testrun(!ov_event_session_save(session));
    testrun(!ov_event_session_load(session));

    testrun(ov_thread_lock_unlock(&session->lock));

    testrun(1 == ov_dict_count(session->sessions));
    testrun(ov_event_session_verify(session, "client", "user", id));
    testrun(!session->dirty);

    // delete: saved at once
    testrun(1 == stored_count(path));
    testrun(ov_event_session_delete(session, "client"));
    testrun(!ov_event_session_verify(session, "client", "user", id));
    testrun(0 == stored_count(path));
    testrun(0 == ov_dict_count(session->sessions));

    // callbacks of the timer
    struct container c = {.self = session};
    testrun(check_invalid_session(NULL, NULL, &c));
    testrun(!check_invalid_session("key", NULL, &c));
    Session dummy = {.last_update = 1};
    testrun(!check_invalid_session("key", &dummy, NULL));
    testrun(!delete_session("key", &other));
    testrun(!delete_session(NULL, session));

    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *session_item(const char *json) {

    return ov_value_json_parse(json, strlen(json), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

int check_session_values(void) {

    testrun(NULL == session_to_value(NULL));
    testrun(NULL == session_from_value(NULL));

    Session in = {.last_update = 2000, .created_at = 1000};
    testrun(session_hash_id("some-id", in.id_hash));
    in.has_hash = true;
    in.client = "client";
    in.user = "user";

    ov_value *val = session_to_value(&in);
    testrun(val);
    testrun(2000 ==
            ov_value_get_number(ov_value_object_get(val, OV_KEY_LAST_UPDATE)));
    testrun(1000 == ov_value_get_number(ov_value_object_get(
                        val, OV_EVENT_SESSION_KEY_CREATED_AT)));
    const char *stored_id =
        ov_value_get_string(ov_value_object_get(val, OV_KEY_ID));
    testrun(stored_id);
    testrun(0 == strncmp(stored_id, OV_EVENT_SESSION_HASH_PREFIX,
                         sizeof(OV_EVENT_SESSION_HASH_PREFIX) - 1));
    testrun(OV_EVENT_SESSION_HASH_STR_LEN == strlen(stored_id));
    testrun(NULL == strstr(stored_id, "some-id"));
    testrun(0 == strcmp("client", ov_value_get_string(ov_value_object_get(
                                      val, OV_KEY_CLIENT))));
    testrun(0 == strcmp("user", ov_value_get_string(
                                    ov_value_object_get(val, OV_KEY_USER))));

    Session *out = session_from_value(val);
    testrun(out);
    testrun(2000 == out->last_update);
    testrun(1000 == out->created_at);
    testrun(out->has_hash);
    testrun(!out->migrated);
    testrun(session_id_matches(out, "some-id"));
    testrun(!session_id_matches(out, stored_id));
    testrun(0 == strcmp(out->client, "client"));
    testrun(0 == strcmp(out->user, "user"));
    out = session_free(out);
    val = ov_value_free(val);

    // malformed sha256: prefix is rejected
    val = session_item("{\"last update\":5,\"id\":\"sha256:nothex\","
                       "\"client\":\"c\",\"user\":\"u\"}");
    testrun(val);
    testrun(NULL == session_from_value(val));
    val = ov_value_free(val);

    // no time of creation: the one of the last update is written
    in.created_at = 0;
    val = session_to_value(&in);
    testrun(val);
    testrun(2000 == ov_value_get_number(ov_value_object_get(
                        val, OV_EVENT_SESSION_KEY_CREATED_AT)));
    val = ov_value_free(val);

    // no time of creation stored: the one of the last update is used
    val = session_item("{\"last update\":5,\"id\":\"i\",\"client\":\"c\","
                       "\"user\":\"u\"}");
    testrun(val);
    out = session_from_value(val);
    testrun(out);
    testrun(5 == out->last_update);
    testrun(5 == out->created_at);
    out = session_free(out);
    val = ov_value_free(val);

    val = session_item("{\"last update\":5,\"created_at\":\"3\",\"id\":\"i\","
                       "\"client\":\"c\",\"user\":\"u\"}");
    testrun(val);
    out = session_from_value(val);
    testrun(out);
    testrun(5 == out->created_at);
    out = session_free(out);
    val = ov_value_free(val);

    // times out of range are no time
    val = session_item("{\"last update\":-5,\"created_at\":-3,\"id\":\"i\","
                       "\"client\":\"c\",\"user\":\"u\"}");
    testrun(val);
    out = session_from_value(val);
    testrun(out);
    testrun(0 == out->last_update);
    testrun(0 == out->created_at);
    out = session_free(out);
    val = ov_value_free(val);

    val = session_item("{\"last update\":1e30,\"created_at\":1e30,"
                       "\"id\":\"i\",\"client\":\"c\",\"user\":\"u\"}");
    testrun(val);
    out = session_from_value(val);
    testrun(out);
    testrun(0 == out->last_update);
    testrun(0 == out->created_at);
    out = session_free(out);
    val = ov_value_free(val);

    // without (valid) id, client or user: no session
    const char *invalid[] = {
        "{}",
        "{\"last update\":5,\"client\":\"c\",\"user\":\"u\"}",
        "{\"last update\":5,\"id\":\"\",\"client\":\"c\",\"user\":\"u\"}",
        "{\"last update\":5,\"id\":7,\"client\":\"c\",\"user\":\"u\"}",
        "{\"last update\":5,\"id\":"
        "\"0123456789012345678901234567890123456789\","
        "\"client\":\"c\",\"user\":\"u\"}",
        "{\"last update\":5,\"id\":\"i\",\"user\":\"u\"}",
        "{\"last update\":5,\"id\":\"i\",\"client\":\"\",\"user\":\"u\"}",
        "{\"last update\":5,\"id\":\"i\",\"client\":\"c\"}",
        "{\"last update\":5,\"id\":\"i\",\"client\":\"c\",\"user\":\"\"}",
        "{\"last update\":5,\"id\":\"i\",\"client\":\"c\",\"user\":1}"};

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {

        val = session_item(invalid[i]);
        testrun(val);
        testrun(NULL == session_from_value(val));
        val = ov_value_free(val);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool write_sessions_file(const char *path, const char *content) {

    FILE *fp = fopen(path, "w");
    if (!fp)
        return false;

    size_t len = strlen(content);
    bool result = (len == fwrite(content, 1, len, fp));
    fclose(fp);

    return result && (0 == chmod(path, 0600));
}

/*----------------------------------------------------------------------------*/

int check_load(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    // no file yet
    testrun(!ov_event_session_load(session));

    // not JSON
    testrun(write_sessions_file(path, "{\"client\":"));
    testrun(!ov_event_session_load(session));
    testrun(0 == ov_dict_count(session->sessions));

    // an empty file
    testrun(write_sessions_file(path, ""));
    testrun(!ov_event_session_load(session));

    // no sessions
    testrun(write_sessions_file(path, "{}"));
    testrun(ov_event_session_load(session));
    testrun(0 == ov_dict_count(session->sessions));

    // a valid session, and an expired one which is dropped
    char content[2048] = {0};
    uint64_t now = session_now_utc_usecs();

    snprintf(content, sizeof(content),
             "{\"valid\":{\"last update\":%" PRIu64 ",\"created_at\":%" PRIu64
             ",\"id\":\"id-1\",\"client\":\"valid\",\"user\":\"user\"},"
             "\"old\":{\"last update\":1000,\"created_at\":1000,"
             "\"id\":\"id-2\",\"client\":\"old\",\"user\":\"user\"},"
             "\"future\":{\"last update\":%" PRIu64 ",\"created_at\":%" PRIu64
             ",\"id\":\"id-3\",\"client\":\"future\",\"user\":\"user\"}}",
             now, now, now + (uint64_t)3600 * 1000000, now);

    testrun(write_sessions_file(path, content));
    testrun(ov_event_session_load(session));
    testrun(1 == ov_dict_count(session->sessions));
    testrun(ov_event_session_verify(session, "valid", "user", "id-1"));
    testrun(!ov_event_session_verify(session, "old", "user", "id-2"));
    testrun(!ov_event_session_verify(session, "future", "user", "id-3"));

    char user[10] = {0};
    testrun(ov_event_session_get_user_copy(session, "valid", user, 10));
    testrun(0 == strcmp(user, "user"));

    testrun(ov_event_session_delete(session, "valid"));

    // something which is no session within the file: skipped
    testrun(write_sessions_file(path, "{\"broken\":{\"id\":\"id-1\"}}"));
    testrun(ov_event_session_load(session));
    testrun(0 == ov_dict_count(session->sessions));

    // ... the sessions before and after it are loaded
    snprintf(content, sizeof(content),
             "{\"a\":{\"last update\":%" PRIu64 ",\"created_at\":%" PRIu64
             ",\"id\":\"id-a\",\"client\":\"a\",\"user\":\"user\"},"
             "\"b\":1,\"c\":{\"id\":\"id-c\"},\"d\":null,"
             "\"e\":{\"last update\":%" PRIu64 ",\"created_at\":%" PRIu64
             ",\"id\":\"id-e\",\"client\":\"e\",\"user\":\"user\"}}",
             now, now, now, now);

    testrun(write_sessions_file(path, content));
    testrun(ov_event_session_load(session));
    testrun(2 == ov_dict_count(session->sessions));
    testrun(ov_event_session_verify(session, "a", "user", "id-a"));
    testrun(ov_event_session_verify(session, "e", "user", "id-e"));
    testrun(2 == ov_event_session_delete_user(session, "user"));

    // no object of sessions at all
    testrun(write_sessions_file(path, "[1]"));
    testrun(!ov_event_session_load(session));

    // each of those which were none is kept, not replaced by the next save
    testrun(0 != access(path, F_OK));
    testrun(3 == damaged_count(dir));

    // a directory instead of the file is not loaded
    testrun(0 == mkdir(path, 0700));
    testrun(!ov_event_session_load(session));

    // ... but kept as well
    testrun(4 == damaged_count(dir));
    testrun(0 == mkdir(path, 0700));

    /* Nothing can be saved there: changes not saved yet are kept to be saved
     * later */

    char inner[2 * PATH_MAX + 10] = {0};
    snprintf(inner, sizeof(inner), "%s/x", path);
    testrun(0 == mkdir(inner, 0700));

    ov_id id = {0};
    testrun(ov_event_session_init_id(session, "client", "user", id));
    testrun(session->dirty);
    testrun(!ov_event_session_save(session));
    testrun(session->dirty);

    testrun(ov_event_session_update(session, "client", "user", id));
    testrun(session->dirty);
    testrun(!ov_event_session_save(session));
    testrun(session->dirty);

    // no temporary file is left
    char cmd_path[2 * PATH_MAX] = {0};
    snprintf(cmd_path, sizeof(cmd_path), "%s", dir);
    DIR *d = opendir(cmd_path);
    testrun(d);
    size_t entries = 0;
    struct dirent *e = NULL;
    while ((e = readdir(d))) {
        if ((0 == strcmp(e->d_name, ".")) || (0 == strcmp(e->d_name, "..")) ||
            (0 == strcmp(e->d_name, OV_DISK_FORMAT_FILE)) ||
            strstr(e->d_name, ".damaged-"))
            continue;
        entries++;
    }
    closedir(d);
    testrun(1 == entries);

    // saved once that is possible again
    testrun(0 == rmdir(inner));
    testrun(0 == rmdir(path));
    testrun(ov_event_session_save(session));
    testrun(!session->dirty);
    testrun(1 == stored_count(path));

    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* More sessions than the default limits of the parser are for (some 16600):
 * written, but refused with the next start, which lost all of them */
int check_many_sessions(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(mkdtemp(dir));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    const size_t count = 20000;
    const uint64_t now = session_now_utc_usecs();

    for (size_t i = 0; i < count; i++) {

        char name[64] = {0};
        snprintf(name, sizeof(name), "client-%zu", i);

        Session *s = calloc(1, sizeof(Session));
        testrun(s);
        s->client = ov_string_dup(name);
        s->user = ov_string_dup("user");
        s->created_at = now;
        s->last_update = now - i; // client-0 is the newest one
        s->has_hash = session_hash_id("id", s->id_hash);
        testrun(s->client && s->user && s->has_hash);
        testrun(ov_dict_set(session->sessions, ov_string_dup(name), s, NULL));
    }

    testrun(ov_event_session_save(session));
    testrun(NULL == ov_event_session_free(session));

    session = ov_event_session_create(config);
    testrun(session);
    testrun((int64_t)count == ov_dict_count(session->sessions));
    testrun(ov_event_session_verify(session, "client-0", "user", "id"));
    testrun(ov_event_session_verify(session, "client-19999", "user", "id"));
    testrun(0 == damaged_count(dir));

    // more than there is room for: the ones used last
    struct session_copies copies = {0};
    testrun(ov_dict_for_each(session->sessions, &copies, copy_session));
    testrun(count == copies.count);

    char *all = encode_sessions(&copies, SESSIONS_MAX_BYTES);
    testrun(all);
    const size_t length = strlen(all);

    char *json = encode_sessions(&copies, length);
    testrun(json);
    testrun(0 == strcmp(json, all));
    free(json);
    free(all);

    json = encode_sessions(&copies, length - 1);
    testrun(json);
    testrun(strlen(json) < length);
    ov_value *value =
        ov_value_json_parse(json, strlen(json), ov_disk_json_limits(), NULL);
    testrun(count - 1 == ov_value_object_count(value));
    testrun(ov_value_object_get(value, "client-0"));
    testrun(!ov_value_object_get(value, "client-19999"));
    value = ov_value_free(value);
    free(json);

    json = encode_sessions(&copies, 2);
    testrun(json);
    testrun(0 == strcmp("{}", json));
    free(json);

    session_copies_clear(&copies);
    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Files of a later version are neither loaded nor written */
int check_format(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    char format[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);
    snprintf(format, sizeof(format), "%s/%s", dir, OV_DISK_FORMAT_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);
    testrun(!session->format_refused);

    ov_id id = {0};
    testrun(init_id_saved(session, "client", "user", id));
    testrun(1 == stored_count(path));
    testrun(0 == access(format, F_OK));
    testrun(NULL == ov_event_session_free(session));

    // a file as former versions left it: without a format
    testrun(0 == unlink(format));
    session = ov_event_session_create(config);
    testrun(ov_event_session_verify(session, "client", "user", id));
    testrun(NULL == ov_event_session_free(session));

    testrun(write_sessions_file(format, "{\"format\":2}"));
    session = ov_event_session_create(config);
    testrun(session);
    testrun(session->format_refused);
    testrun(!ov_event_session_verify(session, "client", "user", id));

    // sessions work, they are not kept
    ov_id other = {0};
    testrun(init_id_saved(session, "other", "user", other));
    testrun(ov_event_session_verify(session, "other", "user", other));
    testrun(!ov_event_session_save(session));
    testrun(NULL == ov_event_session_free(session));
    testrun(1 == stored_count(path));
    testrun(0 == damaged_count(dir));

    testrun(write_sessions_file(format, "{\"format\":1,\"minor\":7}"));
    session = ov_event_session_create(config);
    testrun(ov_event_session_verify(session, "client", "user", id));
    testrun(!ov_event_session_verify(session, "other", "user", other));

    /* The format cannot be read for a moment: not saved then, but afterwards,
     * a session ended meanwhile is not valid again after a restart */
    if (0 != geteuid()) {

        testrun(ov_event_session_verify(session, "client", "user", id));
        testrun(2 == stored_count(path) || ov_event_session_save(session));
        testrun(0 == chmod(format, 0));
        testrun(ov_event_session_delete(session, "client"));
        testrun(!ov_event_session_save(session));
        testrun(!session->format_refused);
        testrun(session->dirty);
        testrun(0 == chmod(format, 0600));
        testrun(NULL == ov_event_session_free(session));

        session = ov_event_session_create(config);
        testrun(session);
        testrun(!ov_event_session_verify(session, "client", "user", id));

        // the same at the start: nobody is logged in, also not with the next
        testrun(init_id_saved(session, "client", "user", id));
        testrun(NULL == ov_event_session_free(session));
        testrun(0 == chmod(format, 0));
        session = ov_event_session_create(config);
        testrun(session);
        testrun(!session->format_refused);
        testrun(!ov_event_session_verify(session, "client", "user", id));
        testrun(0 == chmod(format, 0600));
        testrun(NULL == ov_event_session_free(session));
        session = ov_event_session_create(config);
        testrun(session);
        testrun(!ov_event_session_verify(session, "client", "user", id));
    }

    /* The files of a later version are there since the start, as a volume
     * which was mounted late: not written over */
    testrun(!session->format_refused);
    testrun(write_sessions_file(format, "{\"format\":2}"));
    testrun(write_sessions_file(path, "later"));
    testrun(!ov_event_session_save(session));
    testrun(session->format_refused);
    testrun(NULL == ov_event_session_free(session));

    char content[10] = {0};
    FILE *in = fopen(path, "r");
    testrun(in);
    testrun(5 == fread(content, 1, sizeof(content) - 1, in));
    fclose(in);
    testrun(0 == strcmp("later", content));

    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_private_path(void) {

    char base[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(base));

    char file[PATH_MAX] = {0};
    snprintf(file, sizeof(file), "%s/file", base);

    char below[PATH_MAX] = {0};
    snprintf(below, sizeof(below), "%s/file/below", base);

    char missing[PATH_MAX] = {0};
    snprintf(missing, sizeof(missing), "%s/missing", base);

    FILE *fp = fopen(file, "w");
    testrun(fp);
    fclose(fp);
    testrun(0 == chmod(file, 0600));

    testrun(!path_is_private(NULL));
    testrun(!path_is_private(missing));
    testrun(!path_is_private(file));
    testrun(path_is_private(base));

    // access of the group or of others
    testrun(0 == chmod(base, 0750));
    testrun(!path_is_private(base));
    testrun(0 == chmod(base, 0701));
    testrun(!path_is_private(base));
    testrun(0 == chmod(base, 0700));
    testrun(path_is_private(base));

    testrun(!ensure_private_dir(NULL));
    testrun(!ensure_private_dir(""));

    char too_long[PATH_MAX + 10] = {0};
    memset(too_long, 'a', sizeof(too_long) - 1);
    too_long[0] = '/';
    testrun(!ensure_private_dir(too_long));

    // a file within the path: nothing is created
    testrun(!ensure_private_dir(below));
    struct stat st = {0};
    testrun(0 == lstat(file, &st));
    testrun(S_ISREG(st.st_mode));

    // an existing directory which is not private is not made private
    testrun(0 == chmod(base, 0755));
    testrun(!ensure_private_dir(base));
    testrun(0 == chmod(base, 0700));
    testrun(ensure_private_dir(base));

    // created with mode 700, each part of it
    char deep[PATH_MAX] = {0};
    snprintf(deep, sizeof(deep), "%s/a/b", base);
    char parent[PATH_MAX] = {0};
    snprintf(parent, sizeof(parent), "%s/a", base);

    testrun(ensure_private_dir(deep));
    testrun(0 == lstat(parent, &st));
    testrun(S_ISDIR(st.st_mode));
    testrun(0700 == (st.st_mode & 0777));
    testrun(0 == lstat(deep, &st));
    testrun(S_ISDIR(st.st_mode));
    testrun(0700 == (st.st_mode & 0777));

    // write_private
    char target[PATH_MAX] = {0};
    snprintf(target, sizeof(target), "%s/%s", deep, OV_EVENT_SESSIONS_FILE);

    // no directory to write to
    testrun(-1 == open_private_dir(missing));
    testrun(-1 == open_private_dir(NULL));
    testrun(!write_private(-1, missing, "content"));
    testrun(0 != lstat(target, &st));

    int dfd = open_private_dir(deep);
    testrun(dfd >= 0);
    testrun(!write_private(dfd, deep, NULL));

    testrun(write_private(dfd, deep, "content"));
    testrun(0 == lstat(target, &st));
    testrun(S_ISREG(st.st_mode));
    testrun(0600 == (st.st_mode & 0777));
    testrun(7 == st.st_size);

    // replaced, the content is the new one
    testrun(write_private(dfd, deep, "other content"));
    char buffer[100] = {0};
    fp = fopen(target, "r");
    testrun(fp);
    testrun(13 == fread(buffer, 1, sizeof(buffer), fp));
    fclose(fp);
    testrun(0 == strcmp(buffer, "other content"));

    // an empty content
    testrun(write_private(dfd, deep, ""));
    testrun(0 == lstat(target, &st));
    testrun(0 == st.st_size);
    close(dfd);

    /* The directory opened is written to, not the one its path names at
     * the time of the write: a link of the path changed after the check
     * (to a directory of others e.g.) */
    char moved[PATH_MAX] = {0};
    snprintf(moved, sizeof(moved), "%s/moved", base);
    char other[PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/other", base);
    char via[PATH_MAX] = {0};
    snprintf(via, sizeof(via), "%s/via", base);
    testrun(0 == mkdir(moved, 0700));
    testrun(0 == mkdir(other, 0755));
    testrun(0 == symlink(moved, via));

    dfd = open_private_dir(via);
    testrun(dfd >= 0);
    testrun(0 == unlink(via));
    testrun(0 == symlink(other, via));
    testrun(write_private(dfd, via, "checked"));
    close(dfd);

    char in_moved[2 * PATH_MAX] = {0};
    snprintf(in_moved, sizeof(in_moved), "%s/%s", moved,
             OV_EVENT_SESSIONS_FILE);
    char in_other[2 * PATH_MAX] = {0};
    snprintf(in_other, sizeof(in_other), "%s/%s", other,
             OV_EVENT_SESSIONS_FILE);
    testrun(0 == lstat(in_moved, &st));
    testrun(7 == st.st_size);
    testrun(0 != lstat(in_other, &st));

    // a directory not private is not opened: no file there
    testrun(-1 == open_private_dir(other));

    unlink(in_moved);
    unlink(via);
    rmdir(moved);
    rmdir(other);

    unlink(target);
    rmdir(deep);
    rmdir(parent);
    unlink(file);
    rmdir(base);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_user_sessions(void) {

    char dir[] = "/tmp/ov_event_session_test_XXXXXX";
    testrun(NULL != mkdtemp(dir));

    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", dir, OV_EVENT_SESSIONS_FILE);

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_event_session_config config = {.loop = loop,
                                      .limit.max_sessions_per_user = 1};
    strncpy(config.path, dir, PATH_MAX - 1);

    ov_event_session *session = ov_event_session_create(config);
    testrun(session);

    // one session per user: the next login replaces the former one
    ov_id id1 = {0};
    ov_id id2 = {0};
    ov_id id3 = {0};
    testrun(ov_event_session_init_id(session, "a", "user", id1));
    testrun(ov_event_session_init_id(session, "x", "other", id3));
    testrun(ov_event_session_init_id(session, "b", "user", id2));
    testrun(!ov_event_session_verify(session, "a", "user", id1));
    testrun(ov_event_session_verify(session, "b", "user", id2));
    testrun(ov_event_session_verify(session, "x", "other", id3));
    testrun(2 == ov_dict_count(session->sessions));
    testrun(2 == stored_count(path));

    // the id of a session is of its client and user only
    testrun(!ov_event_session_verify(session, "x", "other", id2));
    testrun(!ov_event_session_verify(session, "b", "other", id2));
    testrun(!ov_event_session_update(session, "x", "user", id3));

    /* A session without user or id (e.g. half created) is no session of
     * anybody */

    Session *broken = calloc(1, sizeof(Session));
    testrun(broken);
    broken->last_update = session_now_utc_usecs();
    broken->created_at = broken->last_update;
    testrun(ov_dict_set(session->sessions, ov_string_dup("broken"), broken,
                        NULL));

    ov_id out = {0};
    testrun(!ov_event_session_renew_id(session, "broken", "user", "", out));
    testrun(!ov_event_session_verify(session, "broken", "user", ""));
    char user[10] = {0};
    testrun(!ov_event_session_get_user_copy(session, "broken", user, 10));

    testrun(session_hash_id("some-id", broken->id_hash));
    broken->has_hash = true;
    testrun(!ov_event_session_renew_id(session, "broken", "user", "some-id",
                                       out));
    testrun(!ov_event_session_verify(session, "broken", "user", "some-id"));
    testrun(!ov_event_session_update(session, "broken", "user", "some-id"));
    testrun(0 == out[0]);

    testrun(1 == ov_event_session_delete_user(session, "user"));
    testrun(ov_dict_get(session->sessions, "broken"));
    testrun(ov_dict_get(session->sessions, "x"));
    testrun(NULL == ov_dict_get(session->sessions, "b"));
    testrun(ov_dict_del(session->sessions, "broken"));
    testrun(ov_event_session_save(session));

    // a session idle for too long is not renewed, but dropped and saved
    testrun(1 == stored_count(path));
    Session *s = ov_dict_get(session->sessions, "x");
    testrun(s);
    s->last_update -= session->config.limit.max_lifetime_usec + 1000000ULL;
    testrun(!ov_event_session_renew_id(session, "x", "other", id3, out));
    testrun(0 == out[0]);
    testrun(0 == ov_dict_count(session->sessions));
    testrun(0 == stored_count(path));

    // an expired session found by get_user_copy is dropped and saved
    testrun(ov_event_session_init_id(session, "y", "other", id3));
    testrun(1 == stored_count(path));
    s = ov_dict_get(session->sessions, "y");
    testrun(s);
    s->last_update -= session->config.limit.max_lifetime_usec + 1000000ULL;
    testrun(!ov_event_session_get_user_copy(session, "y", user, 10));
    testrun(0 == ov_dict_count(session->sessions));
    testrun(0 == stored_count(path));

    testrun(NULL == ov_event_session_free(session));
    testrun(NULL == ov_event_loop_free(loop));

    unlink(path);
    ov_dir_tree_remove(dir);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_case);
    testrun_test(check_saved_in_background);
    testrun_test(check_update_and_verify);
    testrun_test(check_expired);
    testrun_test(check_delete_saves_changes_only);
    testrun_test(check_failed_save_retried);
    testrun_test(check_update_saved_lazily);
    testrun_test(check_private_storage);
    testrun_test(check_stale_temps_removed);
    testrun_test(check_stale_temps_removed_through_link);
    testrun_test(check_renew_and_limits);
    testrun_test(check_session_is_expired);
    testrun_test(check_config_defaults);
    testrun_test(check_timer_lifecycle);
    testrun_test(check_parameter_and_lock);
    testrun_test(check_session_values);
    testrun_test(check_load);
    testrun_test(check_many_sessions);
    testrun_test(check_format);
    testrun_test(check_private_path);
    testrun_test(check_user_sessions);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
