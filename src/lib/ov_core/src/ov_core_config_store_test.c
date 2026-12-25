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

#include <stdatomic.h>

/* mkstemp of the store, to fail a write when a test wants it */
static int (*test_mkstemp_hook)(char *template) = NULL;
static int test_mkstemp(char *template);
#define mkstemp test_mkstemp

/* read of the store: the next one fails with this error (0: none does) */
#include <unistd.h>
static int test_read_errno = 0;
static ssize_t test_read(int fd, void *buffer, size_t size);
#define read(fd, buffer, size) test_read(fd, buffer, size)
#include "ov_core_config_store.c"
#undef read
#undef mkstemp

static ssize_t test_read(int fd, void *buffer, size_t size) {
    if (0 == test_read_errno) return read(fd, buffer, size);
    errno = test_read_errno;
    test_read_errno = 0;
    return -1;
}

static int test_mkstemp(char *template) {
    if (test_mkstemp_hook) return test_mkstemp_hook(template);
    return mkstemp(template);
}

#include <ov_base/ov_string.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_time.h>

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

static size_t count_prefix(const char *dir, const char *prefix) {

    size_t count = 0;
    DIR *d = opendir(dir);
    if (!d) return 0;

    struct dirent *entry = NULL;
    while (NULL != (entry = readdir(d))) {
        if (0 == strncmp(entry->d_name, prefix, strlen(prefix))) count++;
    }

    closedir(d);
    return count;
}

/*----------------------------------------------------------------------------*/

static bool find_damaged(const char *dir, char *out, size_t size) {

    bool found = false;
    const char *prefix = OV_CORE_CONFIG_STORE_FILE OV_DISK_DAMAGED_SUFFIX;
    DIR *d = opendir(dir);
    if (!d) return false;

    struct dirent *entry = NULL;
    while (NULL != (entry = readdir(d))) {
        if (0 != strncmp(entry->d_name, prefix, strlen(prefix))) continue;
        snprintf(out, size, "%s/%s", dir, entry->d_name);
        found = true;
        break;
    }

    closedir(d);
    return found;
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
    testrun(find_damaged(path, damaged, sizeof(damaged)));
    testrun(1 == count_prefix(path, OV_CORE_CONFIG_STORE_FILE OV_DISK_DAMAGED_SUFFIX));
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
    file_result why = FILE_READ;
    testrun(!read_file(file, &why));
    testrun(FILE_UNREADABLE == why);
    testrun(strstr(unreadable_reason(errno), "a symbolic link"));
    testrun(0 == strcmp(strerror(EACCES), unreadable_reason(EACCES)));
    file_result result = FILE_READ;
    testrun(NULL == read_file(file, &result));
    testrun(FILE_UNREADABLE == result);
    testrun(NULL == create_in(loop, path));
    struct stat st = {0};
    testrun(0 == lstat(file, &st));
    testrun(S_ISLNK(st.st_mode));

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

/* A disk which is slow until it is told to go on, 10 s at most: whoever waits
 * for it takes that long, however slow the machine is */
#define SLOW_DISK_USEC (10ULL * 1000 * 1000)

static atomic_bool disk_busy;
static atomic_bool disk_go_on;

static void slow_disk(void) {

    const uint64_t start = ov_time_get_current_time_usecs();

    atomic_store(&disk_busy, true);

    while (!atomic_load(&disk_go_on) &&
           (ov_time_get_current_time_usecs() - start < SLOW_DISK_USEC))
        usleep(1000);
}

/* Holds the lock of the file, as a set which writes to a slow disk */
static void *hold_file_lock(void *data) {

    ov_core_config_store *store = data;

    pthread_mutex_lock(&store->file.lock);
    slow_disk();
    pthread_mutex_unlock(&store->file.lock);
    return NULL;
}

struct set_in_thread {

    ov_core_config_store *store;
    const ov_value *val;
    bool result;
};

static void *set_in_thread(void *data) {

    struct set_in_thread *s = data;
    s->result = ov_core_config_store_set(s->store, "t", "slow", s->val);
    return NULL;
}

/* A write to a slow disk */
static int slow_mkstemp(char *template) {

    slow_disk();
    return mkstemp(template);
}

/* A get does not wait for the disk: the file is written outside the lock
 * of the store. A set waits for one which is running (the store in memory
 * is the file until that one ended). */
int test_get_not_waiting_for_disk(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store_config cfg =
        (ov_core_config_store_config){.loop = loop};
    snprintf(cfg.path, sizeof(cfg.path), "%s", path);

    ov_core_config_store *store = ov_core_config_store_create(cfg);
    testrun(store);

    ov_value *val = json_from("{\"a\":1}");
    testrun(val);

    // another set is running: this one waits, the store is unchanged
    atomic_store(&disk_busy, false);
    atomic_store(&disk_go_on, false);
    pthread_t holder;
    testrun(0 == pthread_create(&holder, NULL, hold_file_lock, store));
    while (!atomic_load(&disk_busy)) usleep(1000);

    struct set_in_thread s = {.store = store, .val = val};
    pthread_t setter;
    testrun(0 == pthread_create(&setter, NULL, set_in_thread, &s));
    usleep(50 * 1000);

    uint64_t start = ov_time_get_current_time_usecs();
    ov_value *got = ov_core_config_store_get(store, "t", "slow");
    testrun(ov_time_get_current_time_usecs() - start < SLOW_DISK_USEC / 2);
    atomic_store(&disk_go_on, true);
    testrun(!ov_value_pointer_get(got, "/a"));
    got = ov_value_free(got);

    testrun(0 == pthread_join(setter, NULL));
    testrun(0 == pthread_join(holder, NULL));
    testrun(s.result);
    testrun(store->file.generation == store->data.generation);

    // the set waits for the disk, the change is there already
    atomic_store(&disk_busy, false);
    atomic_store(&disk_go_on, false);
    test_mkstemp_hook = slow_mkstemp;
    val = ov_value_free(val);
    val = json_from("{\"a\":2}");
    s = (struct set_in_thread){.store = store, .val = val};
    testrun(0 == pthread_create(&setter, NULL, set_in_thread, &s));
    while (!atomic_load(&disk_busy)) usleep(1000);

    start = ov_time_get_current_time_usecs();
    got = ov_core_config_store_get(store, "t", "slow");
    testrun(ov_time_get_current_time_usecs() - start < SLOW_DISK_USEC / 2);
    atomic_store(&disk_go_on, true);
    testrun(2 == ov_value_get_number(ov_value_pointer_get(got, "/a")));
    got = ov_value_free(got);

    testrun(0 == pthread_join(setter, NULL));
    test_mkstemp_hook = NULL;
    testrun(s.result);
    testrun(store->file.generation == store->data.generation);

    // and in the file
    ov_core_config_store_free(store);
    store = ov_core_config_store_create(cfg);
    testrun(store);
    got = ov_core_config_store_get(store, "t", "slow");
    testrun(2 == ov_value_get_number(ov_value_pointer_get(got, "/a")));
    got = ov_value_free(got);

    val = ov_value_free(val);
    testrun(NULL == ov_core_config_store_free(store));
    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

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

    /* set and get_all wait for the lock, longer than the timeout: else
     * they failed while another config was changed */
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
    testrun(write_store_file(config, encode_store_locked(config)));
    testrun(!write_store_file(config, NULL));
    testrun(!write_store_file(NULL, NULL));
    ov_value *stored = ov_value_json_read_file(file, ov_value_config_default(), NULL);
    testrun(stored);
    testrun(0 == ov_value_object_count(stored));
    stored = ov_value_free(stored);

    testrun(ov_value_object_set(config->data.store, "k", ov_value_true()));
    testrun(write_store_file(config, encode_store_locked(config)));
    stored = ov_value_json_read_file(file, ov_value_config_default(), NULL);
    testrun(ov_value_is_true(ov_value_pointer_get(stored, "/k")));
    stored = ov_value_free(stored);

    config = ov_core_config_store_free(config);
    testrun(ov_dir_tree_remove(path));
    loop = ov_event_loop_free(loop);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A set fails to write while another set is started: the file must not
 * keep the config rolled back. */

static atomic_int rollback_calls;
static atomic_int second_started;
static ov_core_config_store *rollback_store;

// waits until the second set started (and waits for the first one)
static void wait_for_second(void) {

    while (0 == atomic_load(&second_started)) usleep(1000);
    usleep(100 * 1000);
}

static int fail_first_write(char *template) {

    if (0 == atomic_fetch_add(&rollback_calls, 1)) {
        wait_for_second();
        errno = ENOSPC;
        return -1;
    }
    return mkstemp(template);
}

// the first write succeeds after the second set started, the second fails
static int fail_second_write(char *template) {

    int n = atomic_fetch_add(&rollback_calls, 1);

    if (0 == n) {
        wait_for_second();
    } else if (1 == n) {
        errno = EIO;
        return -1;
    }
    return mkstemp(template);
}

struct rollback_set {
    const char *name;
    const char *json;
    bool result;
};

static void *rollback_setter(void *arg) {

    struct rollback_set *s = arg;
    ov_value *val = json_from(s->json);
    s->result = ov_core_config_store_set(rollback_store, "t", s->name, val);
    ov_value_free(val);
    return NULL;
}

static void *second_setter(void *arg) {

    atomic_store(&second_started, 1);
    return rollback_setter(arg);
}

static const char *stored_pw(const char *name) {

    static char buffer[64];
    ov_value *got = ov_core_config_store_get(rollback_store, "t", name);
    const char *pw = ov_value_get_string(ov_value_object_get(got, "pw"));
    snprintf(buffer, sizeof(buffer), "%s", pw ? pw : "");
    ov_value_free(got);
    return buffer;
}

int test_rollback_rewrites_file(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store_config cfg =
        (ov_core_config_store_config){.loop = loop};
    snprintf(cfg.path, sizeof(cfg.path), "%s", path);

    rollback_store = ov_core_config_store_create(cfg);
    testrun(rollback_store);

    atomic_store(&rollback_calls, 0);
    atomic_store(&second_started, 0);
    test_mkstemp_hook = fail_first_write;

    struct rollback_set a = {.name = "a", .json = "{\"pw\":\"X\"}"};
    struct rollback_set b = {.name = "b", .json = "{\"pw\":\"Y\"}"};

    pthread_t ta, tb;
    testrun(0 == pthread_create(&ta, NULL, rollback_setter, &a));
    while (0 == atomic_load(&rollback_calls)) usleep(1000);
    testrun(0 == pthread_create(&tb, NULL, second_setter, &b));
    testrun(0 == pthread_join(ta, NULL));
    testrun(0 == pthread_join(tb, NULL));

    test_mkstemp_hook = NULL;

    testrun(!a.result);
    testrun(b.result);

    // a is not used
    ov_value *got = ov_core_config_store_get(rollback_store, "t", "a");
    testrun(0 == ov_value_object_count(got));
    got = ov_value_free(got);

    // the file is the store in memory
    testrun(rollback_store->file.generation == rollback_store->data.generation);

    // and a is not there after a restart, b is
    rollback_store = ov_core_config_store_free(rollback_store);
    rollback_store = ov_core_config_store_create(cfg);
    testrun(rollback_store);

    got = ov_core_config_store_get(rollback_store, "t", "a");
    testrun(0 == ov_value_object_count(got));
    got = ov_value_free(got);

    got = ov_core_config_store_get(rollback_store, "t", "b");
    const char *pw = ov_value_get_string(ov_value_object_get(got, "pw"));
    testrun(pw && (0 == strcmp("Y", pw)));
    got = ov_value_free(got);

    testrun(NULL == ov_core_config_store_free(rollback_store));
    rollback_store = NULL;
    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A sets X and is stored, B sets X while A writes and fails: X is the one
 * of A again, in memory and in the file (up to 4.6.6 B rolled back to the
 * one before A, which was no longer in the file). */
int test_rollback_to_stored(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    ov_core_config_store_config cfg =
        (ov_core_config_store_config){.loop = loop};
    snprintf(cfg.path, sizeof(cfg.path), "%s", path);

    rollback_store = ov_core_config_store_create(cfg);
    testrun(rollback_store);

    ov_value *val = json_from("{\"pw\":\"old\"}");
    testrun(ov_core_config_store_set(rollback_store, "t", "x", val));
    val = ov_value_free(val);

    atomic_store(&rollback_calls, 0);
    atomic_store(&second_started, 0);
    test_mkstemp_hook = fail_second_write;

    struct rollback_set a = {.name = "x", .json = "{\"pw\":\"a\"}"};
    struct rollback_set b = {.name = "x", .json = "{\"pw\":\"b\"}"};

    pthread_t ta, tb;
    testrun(0 == pthread_create(&ta, NULL, rollback_setter, &a));
    while (0 == atomic_load(&rollback_calls)) usleep(1000);
    testrun(0 == pthread_create(&tb, NULL, second_setter, &b));
    testrun(0 == pthread_join(ta, NULL));
    testrun(0 == pthread_join(tb, NULL));

    test_mkstemp_hook = NULL;

    testrun(a.result);
    testrun(!b.result);
    testrun(2 == atomic_load(&rollback_calls));

    testrun(0 == strcmp("a", stored_pw("x")));
    testrun(rollback_store->file.generation == rollback_store->data.generation);

    // a new config which fails is gone again, x unchanged
    test_mkstemp_hook = fail_second_write;
    atomic_store(&rollback_calls, 1);
    val = json_from("{\"pw\":\"new\"}");
    testrun(!ov_core_config_store_set(rollback_store, "t", "y", val));
    atomic_store(&rollback_calls, 1);
    testrun(!ov_core_config_store_set(rollback_store, "u", "y", val));
    val = ov_value_free(val);
    val = ov_core_config_store_get(rollback_store, "u", "y");
    testrun(0 == ov_value_object_count(val));
    val = ov_value_free(val);
    test_mkstemp_hook = NULL;
    testrun(0 == strcmp("", stored_pw("y")));

    // after a restart
    rollback_store = ov_core_config_store_free(rollback_store);
    rollback_store = ov_core_config_store_create(cfg);
    testrun(rollback_store);
    testrun(0 == strcmp("a", stored_pw("x")));
    testrun(0 == strcmp("", stored_pw("y")));

    testrun(NULL == ov_core_config_store_free(rollback_store));
    rollback_store = NULL;
    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A file which cannot be read is not damaged: it was moved away, and all
 * daemons started without configuration */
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

/* The directory of a later version is neither read nor changed */
int check_format(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    char file[PATH_MAX + 50] = {0};
    char format[PATH_MAX + 50] = {0};
    snprintf(file, sizeof(file), "%s/%s", path, OV_CORE_CONFIG_STORE_FILE);
    snprintf(format, sizeof(format), "%s/" OV_DISK_FORMAT_FILE, path);

    // as 4.6.11 wrote it
    testrun(copy_resource(
        OV_TEST_RESOURCE_DIR "/written_by_4.6.11/config_store.json", file));

    ov_core_config_store *store = create_in(loop, path);
    testrun(store);
    testrun(3 == ov_value_get_number(
                     ov_value_pointer_get(store->data.store, "/vocs/host1/n")));
    ov_value *config = json_from("{\"a\":2}");
    testrun(ov_core_config_store_set(store, "vocs", "n1", config));
    testrun(ov_disk_format_check(path, "x"));
    testrun(0 == access(format, F_OK));
    testrun(0 == unlink(format));

    // used by a later one meanwhile
    FILE *out = fopen(format, "w");
    testrun(out);
    testrun(EOF != fputs("{\"format\":2}", out));
    testrun(0 == fclose(out));

    struct stat before = {0};
    struct stat after = {0};
    testrun(0 == lstat(file, &before));
    testrun(ov_value_object_set(config, "a", ov_value_number(3)));
    testrun(!ov_core_config_store_set(store, "vocs", "n1", config));
    store = ov_core_config_store_free(store);

    testrun(NULL == create_in(loop, path));
    testrun(0 == lstat(file, &after));
    testrun(before.st_ino == after.st_ino);
    testrun(0 == count_prefix(path, OV_CORE_CONFIG_STORE_FILE OV_DISK_DAMAGED_SUFFIX));

    testrun(0 == unlink(format));
    store = create_in(loop, path);
    testrun(store);
    testrun(2 == ov_value_get_number(
                     ov_value_pointer_get(store->data.store, "/vocs/n1/a")));
    store = ov_core_config_store_free(store);

    config = ov_value_free(config);
    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_unreadable_file(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    char file[PATH_MAX + 50] = {0};
    snprintf(file, sizeof(file), "%s/%s", path, OV_CORE_CONFIG_STORE_FILE);
    ov_value *content = json_from("{\"vocs\":{\"n1\":{\"a\":1}}}");
    testrun(ov_value_json_write_file(file, content, false));
    content = ov_value_free(content);

    // an error of the disk: not started, the file is as it was
    test_read_errno = EIO;
    testrun(NULL == create_in(loop, path));
    testrun(0 == test_read_errno);
    testrun(0 == access(file, F_OK));
    testrun(0 == count_prefix(path, OV_CORE_CONFIG_STORE_FILE OV_DISK_DAMAGED_SUFFIX));

    // interrupted: read again. The configs are there
    test_read_errno = EINTR;
    ov_core_config_store *store = create_in(loop, path);
    testrun(store);
    testrun(1 == ov_value_get_number(
                     ov_value_pointer_get(store->data.store, "/vocs/n1/a")));
    store = ov_core_config_store_free(store);

    // no file, but something else
    testrun(0 == unlink(file));
    testrun(0 == mkdir(file, 0700));
    testrun(NULL == create_in(loop, path));
    testrun(0 == access(file, F_OK));
    testrun(0 == rmdir(file));

    // none is no error
    store = create_in(loop, path);
    testrun(store);
    testrun(0 == ov_value_object_count(store->data.store));
    store = ov_core_config_store_free(store);

    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_stale_temps_and_damaged_copies(void) {

    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    char path[PATH_MAX] = {0};
    testrun(temp_dir(path, sizeof(path)));

    char file[PATH_MAX + 50] = {0};
    snprintf(file, sizeof(file), "%s/%s", path, OV_CORE_CONFIG_STORE_FILE);

    // temporary files of a write which never ended are removed
    char tmp[PATH_MAX + 50] = {0};
    for (int i = 0; i < 3; i++) {
        snprintf(tmp, sizeof(tmp), "%s/" TMP_PREFIX "abc%d", path, i);
        testrun(OV_FILE_SUCCESS == ov_file_write(tmp, (uint8_t *)"{", 1, "w"));
    }
    snprintf(tmp, sizeof(tmp), "%s/other", path);
    testrun(OV_FILE_SUCCESS == ov_file_write(tmp, (uint8_t *)"{", 1, "w"));

    ov_core_config_store *store = create_in(loop, path);
    testrun(store);
    testrun(0 == count_prefix(path, TMP_PREFIX));
    testrun(0 == access(tmp, F_OK));
    store = ov_core_config_store_free(store);

    // damaged files: each one kept, never replaced, at most OV_DISK_DAMAGED_MAX
    char older[PATH_MAX + 80] = {0};
    for (int i = 0; i < 3; i++) {
        snprintf(older, sizeof(older), "%s" OV_DISK_DAMAGED_SUFFIX "%d", file, 100 + i);
        testrun(OV_FILE_SUCCESS == ov_file_write(older, (uint8_t *)"x", 1, "w"));
    }

    for (int i = 0; i < OV_DISK_DAMAGED_MAX + 2; i++) {
        testrun(OV_FILE_SUCCESS == ov_file_write(file, (uint8_t *)"bad", 3, "w"));
        store = create_in(loop, path);
        testrun(store);
        testrun(0 != access(file, F_OK));
        store = ov_core_config_store_free(store);
    }

    testrun(OV_DISK_DAMAGED_MAX ==
            count_prefix(path, OV_CORE_CONFIG_STORE_FILE OV_DISK_DAMAGED_SUFFIX));

    // the oldest went first
    snprintf(older, sizeof(older), "%s" OV_DISK_DAMAGED_SUFFIX "%d", file, 100);
    testrun(0 != access(older, F_OK));

    loop = ov_event_loop_free(loop);
    testrun(ov_dir_tree_remove(path));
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
    testrun_test(test_get_not_waiting_for_disk);
    testrun_test(test_rollback_rewrites_file);
    testrun_test(test_rollback_to_stored);
    testrun_test(check_unreadable_file);
    testrun_test(check_format);
    testrun_test(test_stale_temps_and_damaged_copies);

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
