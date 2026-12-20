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
        @file           ov_core_config_store_test.c
        @author         Markus Töpfer

        @date           2026-11-20


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_core_config_store.c"

#include <ov_base/ov_string.h>
#include <ov_base/ov_file.h>

#include <pthread.h>
#include <unistd.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

static bool temp_dir(char *buffer, size_t size) {

    snprintf(buffer, size, "%s", "/tmp/ov_core_config_store_test_XXXXXX");
    return NULL != mkdtemp(buffer);
}

/*----------------------------------------------------------------------------*/

static ov_core_config_store *create_in(ov_event_loop *loop, const char *path) {

    ov_core_config_store_config config = (ov_core_config_store_config){.loop = loop};
    snprintf(config.path, sizeof(config.path), "%s", path);
    return ov_core_config_store_create(config);
}

/*----------------------------------------------------------------------------*/

static ov_value *json_from(const char *string) {

    return ov_value_json_parse(string, strlen(string), ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

static bool json_equal(const ov_value *a, const ov_value *b) {

    char *sa = ov_value_json_encode(a);
    char *sb = ov_value_json_encode(b);
    bool result = sa && sb && (0 == strcmp(sa, sb));
    ov_data_pointer_free(sa);
    ov_data_pointer_free(sb);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                    #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_init_config(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_core_config_store_config config = {0};

    testrun(!init_config(NULL));
    testrun(!init_config(&config));

    /* defaults set */
    config.loop = loop;
    testrun(init_config(&config));
    testrun(1000000 == config.limits.threadlock_timeout_usec);

    /* custom values kept */
    config.limits.threadlock_timeout_usec = 42;
    testrun(init_config(&config));
    testrun(42 == config.limits.threadlock_timeout_usec);

    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_config_store_create(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    /* loop required */
    testrun(NULL == ov_core_config_store_create((ov_core_config_store_config){0}));

    /* non existing (nested) directory is created */
    char sub[PATH_MAX + 20] = {0};
    snprintf(sub, sizeof(sub), "%s/a/b", path);
    ov_core_config_store *config = create_in(loop, sub);
    testrun(config);
    testrun(ov_core_config_store_cast(config));
    testrun(ov_dir_access_to_path(sub));
    testrun(config->data.store);
    testrun(ov_value_is_object(config->data.store));
    testrun(0 == ov_value_object_count(config->data.store));
    testrun(1000000 == config->config.limits.threadlock_timeout_usec);
    testrun(NULL == ov_core_config_store_free(config));

    /* existing config file is loaded */
    char file[PATH_MAX + 50] = {0};
    snprintf(file, sizeof(file), "%s/%s", path, OV_CORE_CONFIG_STORE_FILE);
    ov_value *content = json_from("{\"vocs\":{\"n1\":{\"a\":1}}}");
    testrun(content);
    testrun(ov_value_json_write_file(file, content, false));
    content = ov_value_free(content);

    config = create_in(loop, path);
    testrun(config);
    testrun(1 == ov_value_get_number(
        ov_value_pointer_get(config->data.store, "/vocs/n1/a")));
    testrun(NULL == ov_core_config_store_free(config));

    /* invalid config file content results in empty store */
    testrun(OV_FILE_SUCCESS == ov_file_write(
        file, (uint8_t *)"no json {", 9, "w"));
    config = create_in(loop, path);
    testrun(config);
    testrun(ov_value_is_object(config->data.store));
    testrun(0 == ov_value_object_count(config->data.store));

    /* it is kept, whatever is stored afterwards */
    char damaged[PATH_MAX + 60] = {0};
    snprintf(damaged, sizeof(damaged), "%s.damaged", file);
    ov_value *val = json_from("{\"a\":1}");
    testrun(ov_core_config_store_set(config, "t", "n", val));
    val = ov_value_free(val);

    uint8_t *kept = NULL;
    size_t size = 0;
    testrun(OV_FILE_SUCCESS == ov_file_read(damaged, &kept, &size));
    testrun(9 == size);
    testrun(0 == memcmp(kept, "no json {", 9));
    kept = ov_data_pointer_free(kept);
    testrun(NULL == ov_core_config_store_free(config));

    /* JSON, but no object */
    testrun(OV_FILE_SUCCESS == ov_file_write(file, (uint8_t *)"[1]", 3, "w"));
    config = create_in(loop, path);
    testrun(config);
    testrun(0 == ov_value_object_count(config->data.store));
    testrun(0 != access(file, F_OK));
    testrun(NULL == ov_core_config_store_free(config));

    /* Symlink config file must be refused (O_NOFOLLOW) */
    char target_file[PATH_MAX + 60] = {0};
    snprintf(target_file, sizeof(target_file), "%s/external.json", path);
    content = json_from("{\"vocs\":{\"sym\":{\"secret\":1}}}");
    testrun(content);
    testrun(ov_value_json_write_file(target_file, content, false));
    content = ov_value_free(content);
    testrun(0 == symlink(target_file, file));
    testrun(NULL == read_file(file));
    config = create_in(loop, path);
    testrun(config);
    testrun(0 == ov_value_object_count(config->data.store));
    testrun(NULL == ov_core_config_store_free(config));

    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_config_store_free(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    testrun(NULL == ov_core_config_store_free(NULL));

    /* non config pointer is returned untouched */
    uint16_t other = 0x1234;
    testrun(&other == (uint16_t *)ov_core_config_store_free((ov_core_config_store *)&other));

    ov_core_config_store *config = create_in(loop, path);
    testrun(config);
    ov_value *val = json_from("{\"x\":true}");
    testrun(ov_core_config_store_set(config, "t", "n", val));
    val = ov_value_free(val);
    testrun(NULL == ov_core_config_store_free(config));

    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_config_store_cast(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    testrun(NULL == ov_core_config_store_cast(NULL));

    uint16_t other = 0;
    testrun(NULL == ov_core_config_store_cast(&other));
    other = MAGIC_BYTES + 1;
    testrun(NULL == ov_core_config_store_cast(&other));
    other = MAGIC_BYTES;
    testrun((void *)&other == (void *)ov_core_config_store_cast(&other));

    ov_core_config_store *config = create_in(loop, path);
    testrun(config == ov_core_config_store_cast(config));
    config = ov_core_config_store_free(config);

    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *get_in_thread(void *config) {

    return ov_core_config_store_get(config, "t", "n");
}

int test_ov_core_config_store_get(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store *config = create_in(loop, path);
    testrun(config);

    testrun(NULL == ov_core_config_store_get(NULL, NULL, NULL));
    testrun(NULL == ov_core_config_store_get(NULL, "t", "n"));
    testrun(NULL == ov_core_config_store_get(config, NULL, "n"));
    testrun(NULL == ov_core_config_store_get(config, "t", NULL));

    /* unknown type -> empty object */
    ov_value *out = ov_core_config_store_get(config, "t", "n");
    testrun(out);
    testrun(ov_value_is_object(out));
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    ov_value *val = json_from("{\"a\":1}");
    testrun(ov_core_config_store_set(config, "t", "n", val));

    /* known type, unknown name -> empty object */
    out = ov_core_config_store_get(config, "t", "other");
    testrun(out);
    testrun(0 == ov_value_object_count(out));
    out = ov_value_free(out);

    /* known -> copy of the stored value */
    out = ov_core_config_store_get(config, "t", "n");
    testrun(out);
    testrun(json_equal(out, val));
    testrun(out != ov_value_pointer_get(config->data.store, "/t/n"));

    /* modifying the copy does not change the store */
    testrun(ov_value_object_set(out, "c", ov_value_null()));
    ov_value *again = ov_core_config_store_get(config, "t", "n");
    testrun(json_equal(again, val));
    again = ov_value_free(again);
    out = ov_value_free(out);

    /* get waits for the lock, as long as it takes (held by a change which is
     * written to the disk) */
    testrun(ov_thread_lock_try_lock(&config->data.lock));
    config->data.lock.timeout = (struct timespec){0, 1000000};
    /* Same-thread lock failure (EDEADLK) fails closed instead of reading unlocked */
    testrun(NULL == ov_core_config_store_get(config, "t", "n"));
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, get_in_thread, config));
    usleep(50000);
    testrun(ov_thread_lock_unlock(&config->data.lock));
    void *got = NULL;
    testrun(0 == pthread_join(thread, &got));
    testrun(json_equal(got, val));
    ov_value_free(got);

    val = ov_value_free(val);
    config = ov_core_config_store_free(config);
    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* More nodes, and deeper, than what is accepted as input of others */
int test_large_store(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store *config = create_in(loop, path);
    testrun(config);

    ov_value *val = json_from("{\"deep\":1}");
    testrun(val);

    for (size_t i = 0; i < OV_VALUE_DEFAULT_MAX_DEPTH - 2; i++) {
        ov_value *outer = ov_value_object();
        testrun(ov_value_object_set(outer, "a", val));
        val = outer;
    }

    ov_value *list = ov_value_array();
    for (size_t i = 0; i < OV_VALUE_DEFAULT_MAX_NODES; i++)
        testrun(ov_value_array_push(list, ov_value_number(1)));
    testrun(ov_value_object_set(val, "list", list));

    testrun(ov_core_config_store_set(config, "t", "n", val));
    config = ov_core_config_store_free(config);

    config = create_in(loop, path);
    testrun(config);
    ov_value *out = ov_core_config_store_get(config, "t", "n");
    testrun(ov_value_equals(val, out));

    ov_value_free(out);
    ov_value_free(val);
    config = ov_core_config_store_free(config);
    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_config_store_set(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store *config = create_in(loop, path);
    testrun(config);

    ov_value *val = json_from("{\"a\":1}");
    ov_value *val2 = json_from("{\"b\":2}");
    testrun(val && val2);

    testrun(!ov_core_config_store_set(NULL, NULL, NULL, NULL));
    testrun(!ov_core_config_store_set(NULL, "t", "n", val));
    testrun(!ov_core_config_store_set(config, NULL, "n", val));
    testrun(!ov_core_config_store_set(config, "t", NULL, val));
    testrun(!ov_core_config_store_set(config, "t", "n", NULL));

    /* only JSON objects are accepted as input */
    ov_value *str = ov_value_string("x");
    ov_value *arr = ov_value_array();
    testrun(!ov_core_config_store_set(config, "t", "n", str));
    testrun(!ov_core_config_store_set(config, "t", "n", arr));
    str = ov_value_free(str);
    arr = ov_value_free(arr);
    testrun(0 == ov_value_object_count(config->data.store));

    /* set copies the input */
    testrun(ov_core_config_store_set(config, "t", "n", val));
    testrun(json_equal(val, ov_value_pointer_get(config->data.store, "/t/n")));
    testrun(val != ov_value_pointer_get(config->data.store, "/t/n"));

    /* second name for same type */
    testrun(ov_core_config_store_set(config, "t", "m", val2));
    testrun(2 == ov_value_object_count(ov_value_pointer_get(config->data.store, "/t")));

    /* other type */
    testrun(ov_core_config_store_set(config, "u", "n", val2));
    testrun(2 == ov_value_object_count(config->data.store));

    /* overwrite */
    testrun(ov_core_config_store_set(config, "t", "n", val2));
    testrun(json_equal(val2, ov_value_pointer_get(config->data.store, "/t/n")));
    testrun(NULL == ov_value_pointer_get(config->data.store, "/t/n/a"));

    /* set fails while the lock is held */
    testrun(ov_thread_lock_try_lock(&config->data.lock));
    config->data.lock.timeout = (struct timespec){0, 1000000};
    testrun(!ov_core_config_store_set(config, "t", "x", val));
    testrun(ov_thread_lock_unlock(&config->data.lock));
    testrun(NULL == ov_value_pointer_get(config->data.store, "/t/x"));

    /* set fails if it cannot be stored: nothing changed */
    snprintf(config->config.path, PATH_MAX, "%s/none", path);
    testrun(!ov_core_config_store_set(config, "t", "n", val));
    testrun(json_equal(val2, ov_value_pointer_get(config->data.store, "/t/n")));
    testrun(!ov_core_config_store_set(config, "t", "x", val));
    testrun(NULL == ov_value_pointer_get(config->data.store, "/t/x"));
    snprintf(config->config.path, PATH_MAX, "%s", path);

    /* set persists the store to file */
    char file[PATH_MAX + 50] = {0};
    snprintf(file, sizeof(file), "%s/%s", path, OV_CORE_CONFIG_STORE_FILE);
    ov_value *stored = ov_value_json_read_file(file, ov_value_config_default(), NULL);
    testrun(stored);
    testrun(json_equal(stored, config->data.store));
    stored = ov_value_free(stored);

    /* data is available after recreation */
    config = ov_core_config_store_free(config);
    config = create_in(loop, path);
    testrun(config);
    ov_value *out = ov_core_config_store_get(config, "t", "n");
    testrun(json_equal(out, val2));
    out = ov_value_free(out);
    out = ov_core_config_store_get(config, "t", "m");
    testrun(json_equal(out, val2));
    out = ov_value_free(out);
    out = ov_core_config_store_get(config, "u", "n");
    testrun(json_equal(out, val2));
    out = ov_value_free(out);

    val = ov_value_free(val);
    val2 = ov_value_free(val2);
    config = ov_core_config_store_free(config);
    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Holds the lock of the store longer than its timeout, as a set which writes
 * a large file does */
static void *hold_lock(void *data) {

    ov_core_config_store *store = data;

    if (!ov_thread_lock_lock(&store->data.lock)) return NULL;
    usleep(300 * 1000);
    ov_thread_lock_unlock(&store->data.lock);
    return NULL;
}

int test_set_waits_for_lock(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store_config cfg =
        (ov_core_config_store_config){.loop = loop};
    snprintf(cfg.path, sizeof(cfg.path), "%s", path);
    cfg.limits.threadlock_timeout_usec = 20 * 1000;

    ov_core_config_store *store = ov_core_config_store_create(cfg);
    testrun(store);

    ov_value *val = json_from("{\"a\":1}");
    testrun(val);

    /* set and get_all wait for a set in work, longer than the timeout:
     * else they failed while another config was written */
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, hold_lock, store));
    usleep(50 * 1000);
    testrun(ov_core_config_store_set(store, "t", "n", val));
    testrun(0 == pthread_join(thread, NULL));

    testrun(0 == pthread_create(&thread, NULL, hold_lock, store));
    usleep(50 * 1000);
    ov_value *all = ov_core_config_store_get_all(store);
    testrun(0 == pthread_join(thread, NULL));
    testrun(ov_value_pointer_get(all, "/t/n/a"));

    all = ov_value_free(all);
    val = ov_value_free(val);
    testrun(NULL == ov_core_config_store_free(store));
    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_persist_config(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    char file[PATH_MAX + 50] = {0};
    snprintf(file, sizeof(file), "%s/%s", path, OV_CORE_CONFIG_STORE_FILE);

    ov_core_config_store *config = create_in(loop, path);
    testrun(config);

    /* empty store is written */
    testrun(persist_config_locked(config));
    ov_value *stored = ov_value_json_read_file(file, ov_value_config_default(), NULL);
    testrun(stored);
    testrun(0 == ov_value_object_count(stored));
    stored = ov_value_free(stored);

    testrun(ov_value_object_set(config->data.store, "k", ov_value_true()));
    testrun(persist_config_locked(config));
    stored = ov_value_json_read_file(file, ov_value_config_default(), NULL);
    testrun(ov_value_is_true(ov_value_pointer_get(stored, "/k")));
    stored = ov_value_free(stored);

    config = ov_core_config_store_free(config);
    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_init_config);
    testrun_test(test_ov_core_config_store_create);
    testrun_test(test_ov_core_config_store_free);
    testrun_test(test_ov_core_config_store_cast);
    testrun_test(test_ov_core_config_store_get);
    testrun_test(test_ov_core_config_store_set);
    testrun_test(test_large_store);
    testrun_test(test_persist_config);
    testrun_test(test_set_waits_for_lock);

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
