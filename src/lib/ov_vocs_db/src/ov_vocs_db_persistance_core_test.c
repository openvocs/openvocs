/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_vocs_db_persistance_core_test.c
        @author         Markus

        @date           2022-07-26

        Unit tests for ov_vocs_db_persistance_core.c.

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_persistance_core.c"
#include "ov_vocs_db_persistance_test_helper.h"

/* Wait until the thread which saves has done everything requested */
static void wait_for_saver(ov_vocs_db_persistance *self) {

    pthread_mutex_lock(&self->ref_lock);
    while (self->saver.started &&
           (self->saver.busy || self->saver.all || self->saver.snapshot_auth ||
            self->saver.snapshot_state))
        pthread_cond_wait(&self->ref_cond, &self->ref_lock);
    pthread_mutex_unlock(&self->ref_lock);
}

static bool run_auth_snapshot(uint32_t id, void *data) {

    bool ok = timer_auth_snapshot(id, data);
    if (ok) wait_for_saver(data);
    return ok;
}

static bool run_state_snapshot(uint32_t id, void *data) {

    bool ok = timer_state_snapshot(id, data);
    if (ok) wait_for_saver(data);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_vocs_db_persistance_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    testrun(loop);
    testrun(db);

    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop, .db = db});

    testrun(self);
    testrun(self->config.timeout.thread_lock_usec == IMPL_DEFAULT_LOCK_USEC);
    testrun(OV_TIMER_INVALID == self->timer.auth_snapshot);
    testrun(OV_TIMER_INVALID == self->timer.state_snapshot);

    testrun(ov_thread_lock_try_lock(&self->lock));
    testrun(ov_thread_lock_unlock(&self->lock));

    testrun(NULL == ov_vocs_db_persistance_free(self));

    self = ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop,
                                        .db = db,
                                        .timeout.thread_lock_usec = 10,
                                        .timeout.state_snapshot_seconds = 1,
                                        .timeout.auth_snapshot_seconds = 1});

    testrun(self);
    testrun(self->config.timeout.thread_lock_usec == 10);
    testrun(OV_TIMER_INVALID != self->timer.auth_snapshot);
    testrun(OV_TIMER_INVALID != self->timer.state_snapshot);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_persistance_free(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    testrun(loop);
    testrun(db);

    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop, .db = db});

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun((void *)loop == (void *)ov_vocs_db_persistance_free(
                                (ov_vocs_db_persistance *)loop));
    testrun((void *)db ==
            (void *)ov_vocs_db_persistance_free((ov_vocs_db_persistance *)db));

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_persistance_cast(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    testrun(loop);
    testrun(db);

    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop, .db = db});

    for (size_t i = 0; i < 0xffff; i++) {

        self->magic_byte = i;
        if (i == OV_VOCS_DB_PERSISTANCE_MAGIC_BYTE) {
            testrun(ov_vocs_db_persistance_cast(self));
        } else {
            testrun(!ov_vocs_db_persistance_cast(self));
        }
    }

    self->magic_byte = OV_VOCS_DB_PERSISTANCE_MAGIC_BYTE;

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_persistance_load(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    testrun(loop);
    testrun(db);

    /* a copy of the resources, which no other test program locks */
    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);
    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));

    db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    ov_vocs_db_persistance_config c =
        (ov_vocs_db_persistance_config){.loop = loop, .db = db};
    strncpy(c.path, root, PATH_MAX - 1);

    self = ov_vocs_db_persistance_create(c);
    testrun(self);

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(ov_vocs_db_persistance_load(self));
    uint64_t stop = ov_time_get_current_time_usecs();
    fprintf(stdout, "... loaded in %" PRIu64 " usec\n", stop - start);

    ov_value *out =
        ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project@localhost");
    testrun(out);
    out = ov_value_free(out);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_persistance_save(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    testrun(loop);
    testrun(db);

    /* saves go to a copy of the resources, never to the resources */
    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    testrun(ov_vocs_db_persistance_save(self));
    testrun(ov_vocs_db_persistance_load(self));

    /* One process (persistance) per DB: another one neither loads nor
     * saves it while the first one holds it */
    ov_vocs_db *other_db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(other_db);
    ov_vocs_db_persistance_config other_config = {.loop = loop,
                                                  .db = other_db};
    strncpy(other_config.path, root, PATH_MAX - 1);
    ov_vocs_db_persistance *other =
        ov_vocs_db_persistance_create(other_config);
    testrun(other);
    testrun(-1 != self->lock_fd);
    testrun(!ov_vocs_db_persistance_load(other));
    testrun(!ov_vocs_db_persistance_save(other));
    testrun(-1 == other->lock_fd);
    testrun(NULL == ov_vocs_db_persistance_free(other));
    other_db = ov_vocs_db_free(other_db);

    // the state alone, also via the DB (true without persistance)
    testrun(!ov_vocs_db_persistance_save_state(NULL));
    testrun(ov_vocs_db_persistance_save_state(self));
    testrun(!ov_vocs_db_save_state(NULL));
    testrun(ov_vocs_db_save_state(db));
    testrun(ov_vocs_db_set_persistance(db, self));
    testrun(ov_vocs_db_save_state(db));
    testrun(ov_vocs_db_set_persistance(db, NULL));

    ov_value *cpy = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    testrun(cpy);

    ov_value *out =
        ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project@localhost");
    testrun(out);
    out = ov_value_free(out);

    testrun(
        ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT, "project@localhost"));

    testrun(
        !ov_vocs_db_get_entity(db, OV_VOCS_DB_PROJECT, "project@localhost"));

    uint64_t start = ov_time_get_current_time_usecs();
    testrun(ov_vocs_db_persistance_save(self));
    uint64_t stop1 = ov_time_get_current_time_usecs();
    testrun(ov_vocs_db_persistance_load(self));
    uint64_t stop2 = ov_time_get_current_time_usecs();

    fprintf(stdout, "save %" PRIu64 " usec load %" PRIu64 " usec\n",
            stop1 - start, stop2 - stop1);

    out = ov_vocs_db_get_entity(db, OV_VOCS_DB_USER, "admin");
    testrun(out);
    out = ov_value_free(out);

    // add some state to the system

    /* ov_vocs_db accepts state of existing users, roles and loops only,
     * which are in the project deleted above */
    ov_value *with_project = NULL;
    testrun(ov_value_copy((void **)&with_project, cpy));
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, with_project));

    testrun(ov_vocs_db_set_state(db, "user1", "role1", "loop1", OV_VOCS_SEND));
    testrun(ov_vocs_db_set_state(db, "user1", "role2", "loop1", OV_VOCS_SEND));
    testrun(ov_vocs_db_set_state(db, "user1", "role1", "loop2", OV_VOCS_SEND));
    testrun(ov_vocs_db_set_volume(db, "user1", "role1", "loop1", 40));
    testrun(ov_vocs_db_set_volume(db, "user1", "role2", "loop1", 50));
    testrun(ov_vocs_db_set_volume(db, "user1", "role1", "loop2", 60));

    start = ov_time_get_current_time_usecs();
    testrun(ov_vocs_db_persistance_save(self));
    stop1 = ov_time_get_current_time_usecs();
    testrun(ov_vocs_db_persistance_load(self));
    stop2 = ov_time_get_current_time_usecs();

    fprintf(stdout, "save %" PRIu64 " usec load %" PRIu64 " usec\n",
            stop1 - start, stop2 - stop1);

    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user1", "role1", "loop1"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user1", "role2", "loop1"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "user1", "role1", "loop2"));
    testrun(40 == ov_vocs_db_get_volume(db, "user1", "role1", "loop1"));
    testrun(50 == ov_vocs_db_get_volume(db, "user1", "role2", "loop1"));
    testrun(60 == ov_vocs_db_get_volume(db, "user1", "role1", "loop2"));

    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, cpy));
    testrun(ov_vocs_db_persistance_save(self));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Ids the file system takes for one (case, normalization of Unicode on
 * APFS): the entity is saved to another directory, not every save of auth
 * failed. Loaded by the id of its config. */
int test_ov_vocs_db_persistance_save_collisions(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    /* The name taken (a directory there before, as the file system tells
     * for a name equal to one of its own): another one */

    ov_value *entity = ov_value_json_decode("{\"id\":\"X y\"}");
    testrun(entity);

    char path[PATH_MAX] = {0};
    pathf(path, "%s/X y", root);
    testrun(0 == mkdir(path, 0700));

    struct container_write cw = {.path = root, .is_project = true};
    testrun(ov_vocs_db_persistance_i_save_config("X y", entity, &cw));
    pathf(path, "%s/~1-Xy/config.json", root);
    testrun(path_exists(path));

    // and the next one
    testrun(ov_vocs_db_persistance_i_save_config("X y", entity, &cw));
    pathf(path, "%s/~2-Xy/config.json", root);
    testrun(path_exists(path));
    entity = ov_value_free(entity);
    testrun(ov_dir_tree_remove(root));

    /* Saved and loaded: ids which differ in case only (loaded from a file
     * system with case, kept), and in normalization of Unicode only (NFC
     * and NFD of e acute) */

    testrun(make_tmp_dir(root));

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};
    strncpy(config.path, root, PATH_MAX - 1);
    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(config);
    testrun(self);
    testrun(ov_vocs_db_set_persistance(db, self));

    ov_value *data = ov_value_json_decode(
        "{\"A\":{\"id\":\"A\"},\"a\":{\"id\":\"a\"},"
        "\"B\":{\"id\":\"B\",\"projects\":{\"X\":{\"id\":\"X\"},"
        "\"x\":{\"id\":\"x\"},"
        "\"\xc3\xa9\":{\"id\":\"\xc3\xa9\"},"
        "\"e\xcc\x81\":{\"id\":\"e\xcc\x81\"}}}}");
    testrun(data);
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data));

    testrun(ov_vocs_db_persistance_save(self));

    // twice: the tree of the save is a new one each time
    testrun(ov_vocs_db_persistance_save(self));

    ov_vocs_db *loaded = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loaded);
    testrun(ov_vocs_db_set_persistance(db, NULL));
    self->config.db = loaded;
    testrun(ov_vocs_db_persistance_load(self));

    const char *domains[] = {"A", "a", "B"};
    for (size_t i = 0; i < 3; ++i) {
        ov_value *out =
            ov_vocs_db_get_entity(loaded, OV_VOCS_DB_DOMAIN, domains[i]);
        testrun(out);
        out = ov_value_free(out);
    }

    const char *projects[] = {"X", "x", "\xc3\xa9", "e\xcc\x81"};
    for (size_t i = 0; i < 4; ++i) {
        ov_value *out =
            ov_vocs_db_get_entity(loaded, OV_VOCS_DB_PROJECT, projects[i]);
        testrun(out);
        out = ov_value_free(out);
    }

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(loaded));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_vocs_db_persistance_config_from_value(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});

    ov_vocs_db_persistance_config config =
        ov_vocs_db_persistance_config_from_value(NULL);
    testrun(0 == config.path[0]);

    ov_value *json = ov_value_object();
    ov_value *timeout = ov_value_object();
    testrun(ov_value_object_set(json, OV_KEY_TIMEOUT, timeout));
    testrun(ov_value_object_set(timeout, OV_KEY_THREAD_LOCK_TIMEOUT,
                               ov_value_number(1000)));
    testrun(ov_value_object_set(timeout, OV_KEY_LDAP, ov_value_number(2000)));
    testrun(ov_value_object_set(timeout, OV_KEY_STATE_SNAPSHOT_TIMEOUT,
                               ov_value_number(3)));
    testrun(ov_value_object_set(timeout, OV_KEY_AUTH_SNAPSHOT_TIMEOUT,
                               ov_value_number(4)));
    testrun(ov_value_object_set(json, OV_KEY_PATH, ov_value_string("/tmp/x")));

    config = ov_vocs_db_persistance_config_from_value(json);
    testrun(1000 == config.timeout.thread_lock_usec);
    testrun(2000 == config.timeout.ldap_request_usec);
    testrun(3 == config.timeout.state_snapshot_seconds);
    testrun(4 == config.timeout.auth_snapshot_seconds);
    testrun(0 == strcmp(config.path, "/tmp/x"));

    /* out of range timeouts are ignored */
    testrun(ov_value_object_set(timeout, OV_KEY_THREAD_LOCK_TIMEOUT,
                               ov_value_number(-1)));
    testrun(ov_value_object_set(timeout, OV_KEY_LDAP, ov_value_number(1e30)));
    testrun(ov_value_object_set(timeout, OV_KEY_STATE_SNAPSHOT_TIMEOUT,
                               ov_value_number(-5)));
    testrun(ov_value_object_set(timeout, OV_KEY_AUTH_SNAPSHOT_TIMEOUT,
                               ov_value_string("10")));

    config = ov_vocs_db_persistance_config_from_value(json);
    testrun(0 == config.timeout.thread_lock_usec);
    testrun(0 == config.timeout.ldap_request_usec);
    testrun(0 == config.timeout.state_snapshot_seconds);
    testrun(0 == config.timeout.auth_snapshot_seconds);

    /* ldap_request_usec is read, ldap is the old alias */
    testrun(ov_value_object_set(timeout, OV_KEY_LDAP, ov_value_number(2000)));
    config = ov_vocs_db_persistance_config_from_value(json);
    testrun(2000 == config.timeout.ldap_request_usec);

    testrun(ov_value_object_set(timeout, "ldap_request_usec",
                               ov_value_number(7000)));
    config = ov_vocs_db_persistance_config_from_value(json);
    testrun(7000 == config.timeout.ldap_request_usec);

    /* a path which does not fit is refused by create */

    char *long_path = calloc(1, PATH_MAX + 10);
    memset(long_path, 'a', PATH_MAX + 5);
    long_path[0] = '/';
    testrun(ov_value_object_set(json, OV_KEY_PATH, ov_value_string(long_path)));
    free(long_path);

    config = ov_vocs_db_persistance_config_from_value(json);
    testrun(NULL == memchr(config.path, 0, PATH_MAX));
    config.loop = loop;
    config.db = db;
    testrun(!ov_vocs_db_persistance_create(config));

    /* exactly PATH_MAX - 1 fits */
    long_path = calloc(1, PATH_MAX);
    memset(long_path, 'a', PATH_MAX - 1);
    long_path[0] = '/';
    testrun(ov_value_object_set(json, OV_KEY_PATH, ov_value_string(long_path)));
    config = ov_vocs_db_persistance_config_from_value(json);
    testrun(0 == strcmp(config.path, long_path));
    free(long_path);

    /* out of range timeouts are refused by create */
    config = (ov_vocs_db_persistance_config){.loop = loop, .db = db};
    config.timeout.auth_snapshot_seconds = UINT64_MAX;
    testrun(!ov_vocs_db_persistance_create(config));

    json = ov_value_free(json);
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}


/*----------------------------------------------------------------------------*/

int check_create_and_args(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    testrun(!ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.db = db}));
    testrun(!ov_vocs_db_persistance_create(
        (ov_vocs_db_persistance_config){.loop = loop}));

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};

    config.timeout.thread_lock_usec = IMPL_MAX_TIMEOUT_USEC + 1;
    testrun(!ov_vocs_db_persistance_create(config));
    config.timeout.thread_lock_usec = 0;

    config.timeout.ldap_request_usec = IMPL_MAX_TIMEOUT_USEC + 1;
    testrun(!ov_vocs_db_persistance_create(config));
    config.timeout.ldap_request_usec = 0;

    config.timeout.state_snapshot_seconds = IMPL_MAX_SNAPSHOT_SECONDS + 1;
    testrun(!ov_vocs_db_persistance_create(config));
    config.timeout.state_snapshot_seconds = 0;

    // the maximum and the defaults
    config.timeout.ldap_request_usec = IMPL_MAX_TIMEOUT_USEC;
    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(config);
    testrun(self);
    testrun(IMPL_MAX_TIMEOUT_USEC == self->config.timeout.ldap_request_usec);
    testrun(0 == strcmp(IMPL_DEFAULT_PATH, self->config.path));
    testrun(NULL == ov_vocs_db_persistance_free(self));

    config.timeout.ldap_request_usec = 0;
    self = ov_vocs_db_persistance_create(config);
    testrun(IMPL_DEFAULT_LDAP_TIMEOUT_USEC ==
            self->config.timeout.ldap_request_usec);
    testrun(NULL == ov_vocs_db_persistance_free(self));

    // no persistance
    testrun(!ov_vocs_db_persistance_load(NULL));
    testrun(!ov_vocs_db_persistance_save(NULL));
    testrun(!ov_vocs_db_persistance_load((ov_vocs_db_persistance *)db));
    testrun(!ov_vocs_db_persistance_save((ov_vocs_db_persistance *)db));
    testrun(!ov_vocs_db_persistance_cast(NULL));

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The snapshot timers save and are set again - also if the persistance is
 * busy, the save waits for it */
int check_snapshot_timers(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    char root[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    // a new, empty root
    testrun(ov_dir_tree_remove(root));
    testrun(0 == mkdir(root, 0700));

    self->config.timeout.state_snapshot_seconds = 3600;
    self->config.timeout.auth_snapshot_seconds = 3600;

    // busy: the timers do not wait, and are set again
    testrun(ov_thread_lock_lock(&self->lock));

    testrun(OV_TIMER_INVALID == self->timer.state_snapshot);
    testrun(timer_state_snapshot(self->timer.state_snapshot, self));
    testrun(OV_TIMER_INVALID != self->timer.state_snapshot);

    pathf(path, "%s/" IMPL_STATE_FILE, root);
    testrun(!path_exists(path));

    testrun(timer_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(OV_TIMER_INVALID != self->timer.auth_snapshot);
    pathf(path, "%s/" IMPL_AUTH_DIR, root);
    testrun(!path_exists(path));

    testrun(ov_thread_lock_unlock(&self->lock));

    // saved as soon as it is not busy any more
    wait_for_saver(self);
    uint32_t id = self->timer.auth_snapshot;
    loop->timer.unset(loop, id, NULL);
    testrun(run_auth_snapshot(id, self));
    testrun(OV_TIMER_INVALID != self->timer.auth_snapshot);
    testrun(path_exists(path));
    testrun(disk_has_test_data(loop, root));

    id = self->timer.state_snapshot;
    loop->timer.unset(loop, id, NULL);
    testrun(ov_vocs_db_set_state(db, "user1", "role1", "loop1", OV_VOCS_RECV));
    testrun(run_state_snapshot(id, self));
    testrun(OV_TIMER_INVALID != self->timer.state_snapshot);
    pathf(path, "%s/" IMPL_STATE_FILE, root);
    testrun(path_exists(path));

    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(OV_VOCS_RECV ==
            ov_vocs_db_get_state(other, "user1", "role1", "loop1"));
    other = ov_vocs_db_free(other);

    // the timers are unset with the persistance
    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------*/

/* The auth snapshot of the timer wrote and synced the whole tree each time,
 * on the thread of the event loop: it writes if something changed only */
int check_auth_snapshot_if_changed(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    char root[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);
    self->config.timeout.auth_snapshot_seconds = 3600;

    size_t writes = self->auth_writes;
    testrun(0 < writes);

    // nothing changed since the save
    testrun(run_auth_snapshot(OV_TIMER_INVALID, self));
    testrun(writes == self->auth_writes);
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(writes == self->auth_writes);
    testrun(disk_has_test_data(loop, root));

    // a change is written, once
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "snapshot_user",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(writes + 1 == self->auth_writes);
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(writes + 1 == self->auth_writes);

    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(ov_vocs_db_entity_exists(other, OV_VOCS_DB_USER, "snapshot_user"));
    other = ov_vocs_db_free(other);

    // what was written is gone: written again
    pathf(path, "%s/" IMPL_AUTH_DIR, root);
    testrun(ov_dir_tree_remove(path));
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(writes + 2 == self->auth_writes);
    testrun(disk_has_test_data(loop, root));

    // a save which is asked for writes in any case
    testrun(ov_vocs_db_persistance_save(self));
    testrun(writes + 3 == self->auth_writes);

    // another place is another disk
    char root2[PATH_MAX] = {0};
    testrun(make_tmp_dir(root2));
    memset(self->config.path, 0, PATH_MAX);
    strncpy(self->config.path, root2, PATH_MAX - 1);
    pathf(path, "%s/" IMPL_AUTH_DIR, root2);
    testrun(0 == mkdir(path, 0700));
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(writes + 4 == self->auth_writes);
    testrun(disk_has_test_data(loop, root2));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    testrun(ov_dir_tree_remove(root2));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A user is deleted and auth saved at once, the state with its next
 * snapshot. After a crash in between the state on disk is the one with the
 * user: a new user of the same id must not get it (its data, its
 * credentials of WebAuthn). */
int check_state_of_deleted_user_not_loaded(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);
    testrun(ov_vocs_db_set_persistance(db, self));

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user_a",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    ov_value *data = ov_value_object();
    testrun(ov_value_object_set(data, "secret", ov_value_string("of a")));
    testrun(ov_vocs_db_set_user_data(db, "user_a", data));
    testrun(ov_vocs_db_set_user_data(db, "admin", data));
    data = ov_value_free(data);

    testrun(ov_vocs_db_persistance_save(self));

    // auth is saved, the state is not
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user_a"));

    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(!ov_vocs_db_entity_exists(other, OV_VOCS_DB_USER, "user_a"));

    testrun(ov_vocs_db_create_entity(other, OV_VOCS_DB_USER, "user_a",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    data = ov_vocs_db_get_user_data(other, "user_a");
    testrun(NULL == ov_value_object_get(data, "secret"));
    data = ov_value_free(data);

    // the state of the others is loaded
    data = ov_vocs_db_get_user_data(other, "admin");
    testrun(NULL != ov_value_object_get(data, "secret"));
    data = ov_value_free(data);

    other = ov_vocs_db_free(other);

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A file of the resources, which were written by a former version */
static bool copy_resource(const char *from, const char *to) {

    char buffer[4096] = {0};
    FILE *in = fopen(from, "r");
    FILE *out = in ? fopen(to, "w") : NULL;
    size_t size = in ? fread(buffer, 1, sizeof(buffer), in) : 0;

    bool ok = out && (0 < size) && (size < sizeof(buffer)) &&
              (size == fwrite(buffer, 1, size, out));

    if (in) fclose(in);
    if (out) ok = (0 == fclose(out)) && ok;
    return ok && (0 == chmod(to, 0600));
}

/*----------------------------------------------------------------------------*/

/* The DB as 4.6.11 wrote it, with the state of a role deleted meanwhile */
int check_written_by_4_6(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    const char *names[] = {"/auth/localhost/project/config.json",
                           "/auth/localhost/config.json", "/state.json"};
    const char *dirs[] = {"/auth", "/auth/localhost",
                          "/auth/localhost/project"};

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    for (size_t i = 0; i < 3; i++) {
        char dir[PATH_MAX] = {0};
        pathf(dir, "%s%s", root, dirs[i]);
        testrun(0 == mkdir(dir, 0700));
    }

    for (size_t i = 0; i < 3; i++) {
        char from[PATH_MAX] = {0};
        char to[PATH_MAX] = {0};
        pathf(from, "%s/written_by_4.6.11%s", OV_TEST_RESOURCE_DIR, names[i]);
        pathf(to, "%s%s", root, names[i]);
        testrun(copy_resource(from, to));
    }

    testrun(load_root_into(loop, db, root));
    testrun(ov_vocs_db_authenticate(db, "alice", "secret of alice"));
    testrun(!ov_vocs_db_authenticate(db, "alice", "other"));
    testrun(OV_VOCS_SEND ==
            ov_vocs_db_get_state(db, "alice", "operator", "loop"));
    testrun(42 == ov_vocs_db_get_volume(db, "alice", "operator", "loop"));

    ov_value *state = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_STATE);
    testrun(state);
    testrun(!ov_value_pointer_get(state, "/alice/former"));
    testrun(1 == ov_value_object_count(ov_value_object_get(state, "alice")));
    state = ov_value_free(state);

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A directory of a later version is neither loaded nor written, one without a
 * format (of a former version) is as before */
int check_format(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    char root[PATH_MAX] = {0};
    char format[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));
    pathf(format, "%s/" OV_DISK_FORMAT_FILE, root);

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    // written with the first save
    testrun(ov_vocs_db_persistance_save(self));
    testrun(path_exists(format));
    testrun(ov_disk_format_check(root, "DB"));

    // as a former version left it
    testrun(0 == unlink(format));
    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    other = ov_vocs_db_free(other);
    testrun(ov_vocs_db_persistance_load(self));
    testrun(ov_vocs_db_persistance_save(self));
    testrun(path_exists(format));

    // more of the same format
    const char *texts[] = {"{\"format\":1,\"minor\":3}", "{\"format\":2}"};
    for (size_t i = 0; i < 2; i++) {

        FILE *file = fopen(format, "w");
        testrun(file);
        testrun(EOF != fputs(texts[i], file));
        testrun(0 == fclose(file));

        const bool known = (0 == i);
        char config[PATH_MAX] = {0};
        struct stat before = {0};
        struct stat after = {0};
        pathf(config, "%s/" IMPL_AUTH_DIR "/localhost/config.json", root);
        testrun(0 == lstat(config, &before));

        other = ov_vocs_db_create((ov_vocs_db_config){0});
        testrun(known == load_root_into(loop, other, root));
        other = ov_vocs_db_free(other);

        testrun(known == ov_vocs_db_persistance_load(self));
        if (!known) self->save_blocked = false; // the write checks it as well
        testrun(known == ov_vocs_db_persistance_save(self));
        testrun(known == ov_vocs_db_persistance_save_state(self));
        testrun(0 == lstat(config, &after));
        if (!known) testrun(before.st_ino == after.st_ino);
    }

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Passwords, deleted users and admins are on disk at once if the DB has a
 * persistance, not with the next snapshot only */
int check_auth_changes_saved_at_once(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user_a",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));

    // without a persistance of the DB nothing is saved
    size_t writes = self->auth_writes;
    testrun(ov_vocs_db_set_password(db, "user_a", "first"));
    testrun(writes == self->auth_writes);

    testrun(ov_vocs_db_set_persistance(db, self));

    // password
    testrun(ov_vocs_db_set_password(db, "user_a", "second"));
    testrun(writes + 1 == self->auth_writes);
    testrun(0 == self->active_ops);

    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(ov_vocs_db_authenticate(other, "user_a", "second"));
    testrun(!ov_vocs_db_authenticate(other, "user_a", "first"));
    other = ov_vocs_db_free(other);

    // not set: not saved
    testrun(!ov_vocs_db_set_password(db, "nobody", "second"));
    testrun(writes + 1 == self->auth_writes);

    // admin
    testrun(!ov_vocs_db_add_domain_admin(db, "localhost", "nobody"));
    testrun(writes + 1 == self->auth_writes);
    testrun(ov_vocs_db_add_domain_admin(db, "localhost", "user_a"));
    testrun(writes + 2 == self->auth_writes);
    testrun(ov_vocs_db_add_project_admin(db, "project@localhost", "user_a"));
    testrun(writes + 3 == self->auth_writes);

    other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(ov_vocs_db_authorize_domain_admin(other, "user_a", "localhost"));
    other = ov_vocs_db_free(other);

    // user deleted
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user_a"));
    testrun(writes + 4 == self->auth_writes);

    other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(!ov_vocs_db_entity_exists(other, OV_VOCS_DB_USER, "user_a"));
    testrun(ov_vocs_db_entity_exists(other, OV_VOCS_DB_USER, "admin"));
    other = ov_vocs_db_free(other);

    /* A project deleted: its admins and roles are gone with it. Left to
     * the snapshot, they were back after a crash in between. */
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_PROJECT,
                                     "project@localhost"));
    testrun(writes + 5 == self->auth_writes);

    other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(!ov_vocs_db_entity_exists(other, OV_VOCS_DB_PROJECT,
                                      "project@localhost"));
    other = ov_vocs_db_free(other);
    writes = self->auth_writes - 4;

    // a persistance which cannot save: the change is made still
    testrun(!auth_is_dirty(self));
    testrun(ov_thread_lock_lock(&self->lock));
    testrun(ov_vocs_db_set_password(db, "admin", "third"));
    testrun(writes + 4 == self->auth_writes);
    testrun(ov_thread_lock_unlock(&self->lock));
    testrun(ov_vocs_db_authenticate(db, "admin", "third"));

    /* What was not saved is saved with the next snapshot of the state, if
     * there are no snapshots of auth: it was never saved then (but with
     * the next change of auth, if any). */
    testrun(auth_is_dirty(self));
    testrun(0 == self->config.timeout.auth_snapshot_seconds);
    self->config.timeout.state_snapshot_seconds = 3600;
    testrun(run_state_snapshot(OV_TIMER_INVALID, self));
    testrun(writes + 5 == self->auth_writes);
    testrun(!auth_is_dirty(self));

    other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(ov_vocs_db_authenticate(other, "admin", "third"));
    other = ov_vocs_db_free(other);

    // nothing left to save: the snapshot of the state writes no auth
    testrun(run_state_snapshot(self->timer.state_snapshot, self));
    testrun(writes + 5 == self->auth_writes);

    // with snapshots of auth the one of the state leaves it to them
    self->config.timeout.auth_snapshot_seconds = 3600;
    testrun(ov_thread_lock_lock(&self->lock));
    testrun(ov_vocs_db_set_password(db, "admin", "fourth"));
    testrun(ov_thread_lock_unlock(&self->lock));
    testrun(auth_is_dirty(self));
    testrun(run_state_snapshot(self->timer.state_snapshot, self));
    testrun(writes + 5 == self->auth_writes);
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(writes + 6 == self->auth_writes);
    testrun(!auth_is_dirty(self));

    /* A key updated or deleted (e.g. the members of a role) is saved at
     * once, as an entity deleted */
    ov_value *name = ov_value_string("Admin");
    testrun(ov_vocs_db_update_entity_key(db, OV_VOCS_DB_USER, "admin",
                                         OV_KEY_NAME, name));
    name = ov_value_free(name);
    testrun(writes + 7 == self->auth_writes);

    testrun(ov_vocs_db_delete_entity_key(db, OV_VOCS_DB_USER, "admin",
                                         OV_KEY_NAME));
    testrun(writes + 8 == self->auth_writes);
    testrun(!auth_is_dirty(self));

    other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(load_root_into(loop, other, root));
    testrun(ov_vocs_db_entity_exists(other, OV_VOCS_DB_USER, "admin"));
    name = ov_vocs_db_get_entity_key(other, OV_VOCS_DB_USER, "admin",
                                     OV_KEY_NAME);
    testrun(ov_value_is_null(name));
    name = ov_value_free(name);
    other = ov_vocs_db_free(other);

    /* not saved (locked): deleted still (true), marked for the next
     * snapshot */
    testrun(ov_vocs_db_create_entity(db, OV_VOCS_DB_USER, "user_b",
                                     OV_VOCS_DB_SCOPE_DOMAIN, "localhost"));
    testrun(ov_thread_lock_lock(&self->lock));
    testrun(ov_vocs_db_delete_entity(db, OV_VOCS_DB_USER, "user_b"));
    testrun(ov_thread_lock_unlock(&self->lock));
    testrun(!ov_vocs_db_entity_exists(db, OV_VOCS_DB_USER, "user_b"));
    testrun(auth_is_dirty(self));
    testrun(run_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(!auth_is_dirty(self));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A DB with one user, role and loop, and a state of them */
static bool create_test_db_state(ov_vocs_db *db) {

    ov_value *data = ov_value_json_decode(
        "{\"d\":{\"users\":{\"u\":{}},\"roles\":{\"r\":{\"users\":"
        "{\"u\":null}}},\"loops\":{\"l\":{\"roles\":{\"r\":true}}}}}");

    if (!ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, data)) {
        data = ov_value_free(data);
        return false;
    }

    return ov_vocs_db_set_state(db, "u", "r", "l", OV_VOCS_RECV);
}

/*----------------------------------------------------------------------------*/

static uint32_t (*timer_set_of_loop)(ov_event_loop *, uint64_t, void *,
                                     bool (*)(uint32_t, void *)) = NULL;

/* Whether timer_set_failing fails. The function of the loop is set only once,
 * before a thread waits for a timer: it reads loop->timer.set */
static atomic_bool timers_failing = false;

/* Sets any timer but the ones of the snapshots */
static uint32_t timer_set_failing(ov_event_loop *self, uint64_t relative_usec,
                                  void *data,
                                  bool (*callback)(uint32_t id, void *data)) {

    if (atomic_load(&timers_failing) && ((callback == timer_auth_snapshot) ||
                                         (callback == timer_state_snapshot)))
        return OV_TIMER_INVALID;

    return timer_set_of_loop(self, relative_usec, data, callback);
}

/*----------------------------------------------------------------------------*/

/* Timers of a persistance which is gone, or about to go, do nothing */
int check_lifecycle(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    testrun(!g_live_persistance);

    /* what never was a persistance */
    ov_vocs_db_persistance none = {0};

    testrun(!timer_auth_snapshot(1, &none));
    testrun(!timer_state_snapshot(1, &none));
    testrun(!timer_auth_snapshot(1, NULL));
    testrun(!timer_state_snapshot(1, NULL));
    testrun(0 == none.active_ops);

    persistance_register_live(NULL);
    persistance_unregister_live(NULL);
    persistance_unregister_live(&none);
    testrun(!g_live_persistance);

    testrun(!ov_vocs_db_persistance_i_enter(NULL));
    testrun(!ov_vocs_db_persistance_i_enter(&none));
    testrun(!ov_vocs_db_persistance_i_enter((ov_vocs_db_persistance *)db));
    ov_vocs_db_persistance_i_leave(NULL);
    ov_vocs_db_persistance_i_leave(&none);
    testrun(0 == none.active_ops);
    ov_vocs_db_persistance_i_detach_db(NULL);
    ov_vocs_db_persistance_i_detach_db(&none);

    testrun(NULL == ov_vocs_db_persistance_free(NULL));
    testrun(&none == ov_vocs_db_persistance_free(&none));

    /* the ones alive */
    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};

    ov_vocs_db_persistance *one = ov_vocs_db_persistance_create(config);
    ov_vocs_db_persistance *two = ov_vocs_db_persistance_create(config);
    ov_vocs_db_persistance *three = ov_vocs_db_persistance_create(config);
    testrun(one && two && three);

    testrun(three == g_live_persistance);
    testrun(two == three->lifecycle_next);
    testrun(one == two->lifecycle_next);
    testrun(!one->lifecycle_next);

    testrun(persistance_is_live_locked(one));
    testrun(persistance_is_live_locked(three));
    testrun(!persistance_is_live_locked(&none));

    // registered once only
    persistance_register_live(two);
    testrun(three == g_live_persistance);
    testrun(two == three->lifecycle_next);
    testrun(one == two->lifecycle_next);

    persistance_unregister_live(&none);
    testrun(three == g_live_persistance);

    testrun(NULL == ov_vocs_db_persistance_free(two));
    testrun(three == g_live_persistance);
    testrun(one == three->lifecycle_next);

    // (the pointer is compared only)
    testrun(!timer_auth_snapshot(1, two));
    testrun(!timer_state_snapshot(1, two));

    testrun(NULL == ov_vocs_db_persistance_free(one));
    testrun(three == g_live_persistance);
    testrun(!three->lifecycle_next);
    testrun(!timer_auth_snapshot(1, one));

    /* operations are counted, none starts once the persistance is freed */
    ov_vocs_db_persistance *self = three;

    testrun(ov_vocs_db_persistance_i_enter(self));
    testrun(ov_vocs_db_persistance_i_enter(self));
    testrun(2 == self->active_ops);
    ov_vocs_db_persistance_i_leave(self);
    ov_vocs_db_persistance_i_leave(self);
    testrun(0 == self->active_ops);
    ov_vocs_db_persistance_i_leave(self);
    testrun(0 == self->active_ops);

    testrun(ov_vocs_db_persistance_i_enter(self));
    testrun(ov_vocs_db_persistance_i_enter(self));
    self->freeing = true;
    testrun(!ov_vocs_db_persistance_i_enter(self));
    testrun(2 == self->active_ops);
    testrun(!timer_auth_snapshot(self->timer.auth_snapshot, self));
    testrun(!timer_state_snapshot(self->timer.state_snapshot, self));
    testrun(2 == self->active_ops);
    ov_vocs_db_persistance_i_leave(self);
    testrun(1 == self->active_ops);
    ov_vocs_db_persistance_i_leave(self);
    testrun(0 == self->active_ops);
    self->freeing = false;

    // without the lock of the counter
    self->ref_lock_init = false;
    testrun(!ov_vocs_db_persistance_i_enter(self));
    testrun(!timer_auth_snapshot(1, self));
    testrun(!timer_state_snapshot(1, self));
    self->active_ops = 1;
    ov_vocs_db_persistance_i_leave(self);
    testrun(1 == self->active_ops);
    self->active_ops = 0;
    self->ref_lock_init = true;

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(!g_live_persistance);

    /* what is left of a persistance whose creation failed early */
    self = calloc(1, sizeof(ov_vocs_db_persistance));
    testrun(self);
    self->magic_byte = OV_VOCS_DB_PERSISTANCE_MAGIC_BYTE;
    self->lock_fd = -1;
    self->timer.auth_snapshot = OV_TIMER_INVALID;
    self->timer.state_snapshot = OV_TIMER_INVALID;
    self->config.db = db;
    ov_vocs_db_persistance_i_detach_db(self);
    testrun(!self->config.db);
    testrun(NULL == ov_vocs_db_persistance_free(self));

    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timers_failing(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop);
    testrun(db);

    char root[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_vocs_db_persistance *self = setup_copy(loop, db, root);
    testrun(self);

    testrun(ov_dir_tree_remove(root));
    testrun(0 == mkdir(root, 0700));

    self->config.timeout.state_snapshot_seconds = 3600;
    self->config.timeout.auth_snapshot_seconds = 3600;

    /* a save which is refused: the timers are set again nevertheless */
    self->save_blocked = true;

    testrun(run_auth_snapshot(OV_TIMER_INVALID, self));
    uint32_t auth_id = self->timer.auth_snapshot;
    testrun(OV_TIMER_INVALID != auth_id);
    pathf(path, "%s/" IMPL_AUTH_DIR, root);
    testrun(!path_exists(path));

    testrun(ov_vocs_db_set_state(db, "user1", "role1", "loop1", OV_VOCS_RECV));
    testrun(run_state_snapshot(OV_TIMER_INVALID, self));
    uint32_t state_id = self->timer.state_snapshot;
    testrun(OV_TIMER_INVALID != state_id);
    pathf(path, "%s/" IMPL_STATE_FILE, root);
    testrun(!path_exists(path));
    testrun(0 == self->active_ops);

    testrun(!ov_vocs_db_persistance_save(self));
    testrun(!ov_vocs_db_persistance_save_state(self));
    testrun(!path_exists(path));

    self->save_blocked = false;

    /* a timer which is not the one set */
    testrun(loop->timer.unset(loop, auth_id, NULL));
    testrun(loop->timer.unset(loop, state_id, NULL));

    testrun(run_auth_snapshot(auth_id + 1, self));
    testrun(OV_TIMER_INVALID != self->timer.auth_snapshot);
    pathf(path, "%s/" IMPL_AUTH_DIR, root);
    testrun(path_exists(path));

    testrun(run_state_snapshot(state_id + 1, self));
    testrun(OV_TIMER_INVALID != self->timer.state_snapshot);
    pathf(path, "%s/" IMPL_STATE_FILE, root);
    testrun(path_exists(path));

    /* the loop sets no timer: saved, and again once it does */
    auth_id = self->timer.auth_snapshot;
    state_id = self->timer.state_snapshot;
    testrun(loop->timer.unset(loop, auth_id, NULL));
    testrun(loop->timer.unset(loop, state_id, NULL));

    testrun(ov_dir_tree_remove(root));
    testrun(0 == mkdir(root, 0700));
    testrun(!path_exists(path));

    timer_set_of_loop = loop->timer.set;
    loop->timer.set = timer_set_failing;
    atomic_store(&timers_failing, true);

    testrun(run_auth_snapshot(auth_id, self));
    testrun(OV_TIMER_INVALID == self->timer.auth_snapshot);

    testrun(run_state_snapshot(state_id, self));
    testrun(OV_TIMER_INVALID == self->timer.state_snapshot);
    testrun(path_exists(path));
    testrun(0 == self->active_ops);

    /* no persistance without the timers configured */
    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(other);

    ov_vocs_db_persistance_config config = {.loop = loop, .db = other};
    config.timeout.state_snapshot_seconds = 1;
    testrun(!ov_vocs_db_persistance_create(config));

    config.timeout.state_snapshot_seconds = 0;
    config.timeout.auth_snapshot_seconds = 1;
    testrun(!ov_vocs_db_persistance_create(config));
    testrun(self == g_live_persistance);
    testrun(!self->lifecycle_next);

    // (the timers are all, which keeps it from being created)
    config.timeout.auth_snapshot_seconds = 0;
    ov_vocs_db_persistance *untimed = ov_vocs_db_persistance_create(config);
    testrun(untimed);
    testrun(NULL == ov_vocs_db_persistance_free(untimed));

    /* (a slow host: the timers were set meanwhile by the thread which tries
     * again, for the 3600 s from above) */
    ov_timer_keep_unset(loop, OV_TIMER_INVALID, self, timer_auth_snapshot);
    ov_timer_keep_unset(loop, OV_TIMER_INVALID, self, timer_state_snapshot);

    /* the snapshots stopped for good */
    self->config.timeout.state_snapshot_seconds = 1;
    self->config.timeout.auth_snapshot_seconds = 1;
    testrun(run_auth_snapshot(OV_TIMER_INVALID, self));
    testrun(run_state_snapshot(OV_TIMER_INVALID, self));
    testrun(OV_TIMER_INVALID == self->timer.auth_snapshot);
    testrun(OV_TIMER_INVALID == self->timer.state_snapshot);

    self->config.timeout.state_snapshot_seconds = 3600;
    self->config.timeout.auth_snapshot_seconds = 3600;
    atomic_store(&timers_failing, false);

    for (uint64_t start = ov_time_get_current_time_usecs();
         ((OV_TIMER_INVALID == self->timer.auth_snapshot) ||
          (OV_TIMER_INVALID == self->timer.state_snapshot)) &&
         (ov_time_get_current_time_usecs() - start < 10ULL * 1000 * 1000);)
        ov_event_loop_run(loop, 10000);

    testrun(OV_TIMER_INVALID != self->timer.auth_snapshot);
    testrun(OV_TIMER_INVALID != self->timer.state_snapshot);
    wait_for_saver(self);

    testrun(disk_has_test_data(loop, root));

    /* with the timers set */
    config.timeout.state_snapshot_seconds = 3600;
    config.timeout.auth_snapshot_seconds = 3600;

    ov_vocs_db_persistance *timed = ov_vocs_db_persistance_create(config);
    testrun(timed);
    auth_id = timed->timer.auth_snapshot;
    state_id = timed->timer.state_snapshot;
    testrun(OV_TIMER_INVALID != auth_id);
    testrun(OV_TIMER_INVALID != state_id);
    testrun(auth_id != state_id);

    testrun(NULL == ov_vocs_db_persistance_free(timed));

    testrun(NULL == ov_vocs_db_free(other));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* DB and persistance are freed in any order, and not while in use */
int check_detach(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    char root[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));
    pathf(path, "%s/" IMPL_STATE_FILE, root);

    /* the persistance first */
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(db);
    testrun(create_test_db_state(db));

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};
    config.timeout.thread_lock_usec = 1000;
    strncpy(config.path, root, PATH_MAX - 1);

    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(config);
    testrun(self);
    testrun(1000 == self->config.timeout.thread_lock_usec);
    testrun(ov_vocs_db_set_persistance(db, self));

    // the state is saved by the DB
    testrun(!path_exists(path));
    testrun(ov_vocs_db_save_state(db));
    testrun(path_exists(path));
    testrun(0 == unlink(path));
    testrun(0 == self->active_ops);

    // not once the persistance is about to be freed
    self->freeing = true;
    testrun(!ov_vocs_db_save_state(db));
    testrun(!path_exists(path));
    self->freeing = false;

    // busy: nothing is loaded or saved, and it is not freed
    testrun(ov_thread_lock_lock(&self->lock));

    testrun(!ov_vocs_db_persistance_load(self));
    testrun(!ov_vocs_db_persistance_save(self));
    testrun(!ov_vocs_db_persistance_save_state(self));
    testrun(!ov_vocs_db_save_state(db));
    testrun(!path_exists(path));

    testrun(self == ov_vocs_db_persistance_free(self));
    testrun(ov_vocs_db_persistance_cast(self));

    // ... but it is of no use any more, and the DB knows
    testrun(!g_live_persistance);
    testrun(ov_vocs_db_save_state(db));
    testrun(!path_exists(path));

    testrun(ov_thread_lock_unlock(&self->lock));
    testrun(NULL == ov_vocs_db_persistance_free(self));

    testrun(ov_vocs_db_save_state(db));
    testrun(!path_exists(path));

    /* the DB first */
    self = ov_vocs_db_persistance_create(config);
    testrun(self);
    testrun(ov_vocs_db_set_persistance(db, self));
    testrun(db == self->config.db);

    // (a persistance which is not the one of the DB)
    ov_vocs_db *other = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(other);
    config.db = other;
    ov_vocs_db_persistance *another = ov_vocs_db_persistance_create(config);
    testrun(another);
    testrun(NULL == ov_vocs_db_persistance_free(another));
    testrun(NULL == ov_vocs_db_free(other));
    testrun(ov_vocs_db_save_state(db));
    testrun(path_exists(path));
    testrun(0 == unlink(path));

    testrun(NULL == ov_vocs_db_free(db));
    testrun(!self->config.db);

    testrun(!ov_vocs_db_persistance_save(self));
    testrun(!ov_vocs_db_persistance_save_state(self));
    testrun(!path_exists(path));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(!g_live_persistance);

    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_timeouts_from_value(void) {

    ov_value *conf = ov_value_json_decode(
        "{\"a\":10,\"b\":11,\"c\":-1,\"d\":\"10\",\"e\":1.9,\"f\":0,"
        "\"g\":null,\"h\":{\"i\":7}}");
    testrun(conf);

    testrun(10 == timeout_from_value(conf, "/a", 10));
    testrun(0 == timeout_from_value(conf, "/b", 10));
    testrun(11 == timeout_from_value(conf, "/b", 11));
    testrun(0 == timeout_from_value(conf, "/c", 10));
    testrun(0 == timeout_from_value(conf, "/d", 10));
    testrun(1 == timeout_from_value(conf, "/e", 10));
    testrun(0 == timeout_from_value(conf, "/f", 10));
    testrun(0 == timeout_from_value(conf, "/g", 10));
    testrun(0 == timeout_from_value(conf, "/h", 10));
    testrun(7 == timeout_from_value(conf, "/h/i", 10));
    testrun(0 == timeout_from_value(conf, "/none", 10));
    testrun(0 == timeout_from_value(NULL, "/a", 10));
    conf = ov_value_free(conf);

    /* the config with and without "db" around it */
    const char *inner =
        "{\"" OV_KEY_PATH "\":\"/some/path\",\"" OV_KEY_TIMEOUT "\":{"
        "\"" OV_KEY_THREAD_LOCK_TIMEOUT "\":1000,"
        "\"" OV_KEY_LDAP "\":2000,"
        "\"" OV_KEY_STATE_SNAPSHOT_TIMEOUT "\":30,"
        "\"" OV_KEY_AUTH_SNAPSHOT_TIMEOUT "\":40}}";

    char outer[1000] = {0};
    snprintf(outer, sizeof(outer), "{\"" OV_KEY_DB "\":%s}", inner);

    const char *strings[] = {inner, outer};

    for (size_t i = 0; i < 2; i++) {

        conf = ov_value_json_decode(strings[i]);
        testrun(conf);

        ov_vocs_db_persistance_config config =
            ov_vocs_db_persistance_config_from_value(conf);

        testrun(0 == strcmp("/some/path", config.path));
        testrun(1000 == config.timeout.thread_lock_usec);
        testrun(2000 == config.timeout.ldap_request_usec);
        testrun(30 == config.timeout.state_snapshot_seconds);
        testrun(40 == config.timeout.auth_snapshot_seconds);
        testrun(!config.loop);
        testrun(!config.db);

        conf = ov_value_free(conf);
    }

    /* values out of range are the defaults */
    snprintf(outer, sizeof(outer),
             "{\"" OV_KEY_PATH "\":17,\"" OV_KEY_TIMEOUT "\":{"
             "\"" OV_KEY_THREAD_LOCK_TIMEOUT "\":%llu,"
             "\"" OV_KEY_LDAP "\":-5,"
             "\"" OV_KEY_STATE_SNAPSHOT_TIMEOUT "\":\"30\","
             "\"" OV_KEY_AUTH_SNAPSHOT_TIMEOUT "\":%llu}}",
             (unsigned long long)IMPL_MAX_TIMEOUT_USEC + 1,
             (unsigned long long)IMPL_MAX_SNAPSHOT_SECONDS);

    conf = ov_value_json_decode(outer);
    testrun(conf);

    ov_vocs_db_persistance_config config =
        ov_vocs_db_persistance_config_from_value(conf);

    testrun(0 == config.path[0]);
    testrun(0 == config.timeout.thread_lock_usec);
    testrun(0 == config.timeout.ldap_request_usec);
    testrun(0 == config.timeout.state_snapshot_seconds);
    testrun(IMPL_MAX_SNAPSHOT_SECONDS == config.timeout.auth_snapshot_seconds);
    conf = ov_value_free(conf);

    config = ov_vocs_db_persistance_config_from_value(NULL);
    testrun(0 == config.path[0]);
    testrun(0 == config.timeout.thread_lock_usec);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

/* Loops of each user of check_large_state. The sanitizers of gcc take some
 * minutes for 200 (each octet encoded is a call with a stack of its own), next
 * to other tests more than a test may run: as many as are needed to be more
 * than the parser takes from others (OV_VALUE_DEFAULT_MAX_NODES), which is
 * what is checked. */
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define LARGE_STATE_LOOPS 40
#endif
#endif
#if !defined(LARGE_STATE_LOOPS) &&                                             \
    (defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__))
#define LARGE_STATE_LOOPS 40
#endif
#ifndef LARGE_STATE_LOOPS
#define LARGE_STATE_LOOPS 200
#endif

static bool count_nodes(const char *key, ov_value *val, void *data) {

    UNUSED(key);
    size_t *nodes = data;
    (*nodes)++;

    // (the arrays of the user data do not matter)
    return !ov_value_is_object(val) ||
           ov_value_object_for_each(val, nodes, count_nodes);
}

/* 1000 users, roles and loops: whatever was saved is loaded again */
int check_large_state(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    char root[PATH_MAX] = {0};
    testrun(make_tmp_dir(root));

    ov_value *auth = ov_value_json_decode(
        "{\"d\":{\"users\":{},\"roles\":{},\"loops\":{}}}");
    const char *keys[] = {"users", "roles", "loops"};
    const int count[] = {1000, 1000, 1000};
    char id[3][30] = {0};

    for (int k = 0; k < 3; k++)
        for (int i = 0; i < count[k]; i++) {
            snprintf(id[k], 30, "%c%i", keys[k][0], i);
            testrun(ov_value_object_set(
                ov_value_object_get(ov_value_object_get(auth, "d"), keys[k]),
                id[k], ov_value_object()));
        }

    // 20 users of each role, and 20 roles of each loop
    for (int i = 0; i < 20 * 1000; i++) {

        char path[60] = {0};
        char member[30] = {0};

        for (int k = 1; k < 3; k++) {

            snprintf(path, sizeof(path), "/d/%s/%c%i", keys[k], keys[k][0],
                     i / 20);
            snprintf(member, sizeof(member), "%c%i", keys[k - 1][0],
                     (i / 20 + i % 20) % 1000);

            ov_value *item = ov_value_pointer_get(auth, path);
            if (0 == i % 20)
                testrun(ov_value_object_set(item, keys[k - 1],
                                            ov_value_object()));
            testrun(ov_value_object_set(ov_value_object_get(item, keys[k - 1]),
                                        member, ov_value_bool(true)));
        }
    }

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, auth));

    // each user with LARGE_STATE_LOOPS loops
    for (int u = 0; u < count[0]; u++)
        for (int l = 0; l < LARGE_STATE_LOOPS; l++) {
            snprintf(id[0], 30, "u%i", u);
            snprintf(id[1], 30, "r%i", u);
            snprintf(id[2], 30, "l%i", (u + l) % 1000);
            testrun(ov_vocs_db_set_state(db, id[0], id[1], id[2],
                                         OV_VOCS_RECV));
            testrun(ov_vocs_db_set_volume(db, id[0], id[1], id[2], 50));
        }

    size_t nodes = 0;
    ov_value *state = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_STATE);
    testrun(ov_value_object_for_each(state, &nodes, count_nodes));
    state = ov_value_free(state);
    testrun(OV_VALUE_DEFAULT_MAX_NODES < nodes);

    // nested as deep as the parser of input of others accepts
    char deep[2 * 120 + 20] = "{\"x\":";
    for (int i = 0; i < 120; i++) strcat(deep, "[");
    for (int i = 0; i < 120; i++) strcat(deep, "]");
    strcat(deep, "}");
    ov_value *data = ov_value_json_decode(deep);
    testrun(data);
    testrun(ov_vocs_db_set_user_data(db, "u0", data));
    ov_value_free(data);

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};
    snprintf(config.path, sizeof(config.path), "%s", root);
    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(config);
    testrun(self);

    // by the thread, at the latest with free
    testrun(ov_vocs_db_persistance_save_later(self));
    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));

    db = ov_vocs_db_create((ov_vocs_db_config){0});
    config.db = db;
    self = ov_vocs_db_persistance_create(config);
    testrun(OV_VOCS_DB_LOAD_OK == ov_vocs_db_persistance_load(self));
    snprintf(id[2], 30, "l%i", (999 + LARGE_STATE_LOOPS - 1) % 1000);
    testrun(OV_VOCS_RECV == ov_vocs_db_get_state(db, "u999", "r999", id[2]));
    testrun(ov_vocs_db_authorize(db, "u999", "r998"));
    testrun(OV_VOCS_SEND == ov_vocs_db_get_permission(db, "r999", "l998"));

    // not written again if nothing changed
    testrun(ov_vocs_db_persistance_save_later(self));
    wait_for_saver(self);
    size_t writes = self->state_writes;
    testrun(1 == writes);
    testrun(ov_vocs_db_persistance_save_later(self));
    wait_for_saver(self);
    testrun(writes == self->state_writes);
    testrun(ov_vocs_db_set_volume(db, "u0", "r0", "l0", 51));
    testrun(ov_vocs_db_persistance_save_later(self));
    wait_for_saver(self);
    testrun(writes + 1 == self->state_writes);

    testrun(!ov_vocs_db_persistance_save_later(NULL));
    stop_saver(self);
    testrun(!ov_vocs_db_persistance_save_later(self));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_vocs_db_persistance_create);
    testrun_test(test_ov_vocs_db_persistance_free);
    testrun_test(test_ov_vocs_db_persistance_cast);
    testrun_test(test_ov_vocs_db_persistance_save);
    testrun_test(test_ov_vocs_db_persistance_save_collisions);
    testrun_test(test_ov_vocs_db_persistance_load);
    testrun_test(test_ov_vocs_db_persistance_config_from_value);
    testrun_test(check_create_and_args);
    testrun_test(check_snapshot_timers);
    testrun_test(check_auth_snapshot_if_changed);
    testrun_test(check_auth_changes_saved_at_once);
    testrun_test(check_state_of_deleted_user_not_loaded);
    testrun_test(check_lifecycle);
    testrun_test(check_timers_failing);
    testrun_test(check_format);
    testrun_test(check_written_by_4_6);
    testrun_test(check_detach);
    testrun_test(check_timeouts_from_value);
    testrun_test(check_large_state);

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
