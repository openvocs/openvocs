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
        @file           ov_core_log_test.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <ov_worm/ov_worm.h>
#include <string.h>
#include <unistd.h>

/* Stores which fail with an error of the disk */
static const char *fail_path = NULL; // end of the path, "" for any
static int fail_errno = 0;

static bool failing_worm_log(const char *path, ov_value *record,
                             const char *key) {

    const size_t len = strlen(path);
    const size_t end = fail_path ? strlen(fail_path) : 0;

    if (fail_path && (len >= end) && (0 == strcmp(path + len - end, fail_path))) {
        errno = fail_errno;
        return false;
    }

    return ov_worm_log(path, record, key);
}

static int accesses = 0; // calls

static int counted_access(const char *path, int mode) {

    accesses++;
    return access(path, mode);
}

#define access(path, mode) counted_access(path, mode)
#define ov_worm_log(path, record, key) failing_worm_log(path, record, key)
#include "ov_core_log.c"
#undef ov_worm_log
#undef access

#include <ov_test/testrun.h>

#include <ftw.h>
#include <sys/time.h>
#include <ov_base/ov_time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

#if defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

#define UUID "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11"

/*----------------------------------------------------------------------------*/

/* As root the files of ov_worm are append-only on Linux (FS_APPEND_FL): they
 * are removed by ov_worm_remove_file only, a tree with them was not removed */
static int remove_tree_entry(const char *path, const struct stat *st, int type,
                             struct FTW *ftw) {

    (void)type;
    (void)ftw;
    if (S_ISREG(st->st_mode))
        return ov_worm_remove_file(path) ? 0 : -1;
    return remove(path);
}

static bool remove_tree(const char *path) {

    return 0 == nftw(path, remove_tree_entry, 16, FTW_DEPTH | FTW_PHYS);
}

/*----------------------------------------------------------------------------*/

static char g_dir[] = "/tmp/ov_core_log_test_XXXXXX";

static ov_core_log_config config_for(const char *name) {

    ov_core_log_config config = {0};
    snprintf(config.path, sizeof(config.path), "%s/%s", g_dir, name);
    snprintf(config.key, sizeof(config.key), "%s/%s.key", g_dir, name);
    return config;
}

static bool add(ov_value *messages, const char *host, int pid,
                const char *text) {

    char buffer[1000] = {0};
    snprintf(buffer, sizeof(buffer),
             "{\"uuid\":\"" UUID "\",\"time\":\"t\",\"host\":\"%s\","
             "\"application\":\"a\",\"pid\":%i,\"level\":\"info\","
             "\"file\":\"f\",\"function\":\"g\",\"line\":2,"
             "\"message\":\"%s\"}", host, pid, text);

    return ov_value_array_push(messages, ov_value_json_decode(buffer));
}

/* Number of messages within the store name ("host/pid") of today. The last
 * record is kept in g_record.
 * @returns -1 if there is none, or if it is not valid */
static ov_value *g_record = NULL;

static int stored(const ov_core_log_config *config, const char *name) {

    char path[PATH_MAX + 300] = {0};
    char key[KEY_SIZE] = {0};
    uint8_t *text = NULL;
    size_t size = 0;
    int count = 0;

    g_record = ov_value_free(g_record);

    FILE *in = fopen(config->key, "r");
    if (!in) return -1;
    if (!fgets(key, sizeof(key), in)) key[0] = 0;
    fclose(in);

    snprintf(path, sizeof(path), "%s/%s", config->path, name);
    if (!ov_worm_read(path, (ov_time){0}, &text, &size, key)) return -1;

    char *save = NULL;

    for (char *line = strtok_r((char *)text, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {

        ov_value_free(g_record);
        g_record = ov_value_json_decode(line);
        count += (int)ov_value_array_count(
            ov_value_pointer_get(g_record, "/data/messages"));
    }

    free(text);
    return count;
}

static bool exists(const ov_core_log_config *config, const char *name) {

    char path[PATH_MAX + 300] = {0};
    snprintf(path, sizeof(path), "%s/%s", config->path, name);
    return 0 == access(path, F_OK);
}

/*----------------------------------------------------------------------------*/

int test_ov_core_log_create(void) {

    ov_core_log_config config = config_for("create");

    ov_core_log_config bad = config;
    bad.path[0] = 0;
    testrun(!ov_core_log_create(bad));
    bad = config;
    bad.key[0] = 0;
    testrun(!ov_core_log_create(bad));
    memset(bad.key, 'a', sizeof(bad.key));
    testrun(!ov_core_log_create(bad));
    bad = config;
    memset(bad.path, 'a', sizeof(bad.path));
    testrun(!ov_core_log_create(bad));

    ov_core_log *log = ov_core_log_create(config);
    testrun(log);
    testrun(log == ov_core_log_cast(log));
    testrun(OV_CORE_LOG_DEFAULT_DAYS == log->config.days);
    testrun(NULL == ov_core_log_free(log));

    // nothing to write: nothing is created
    testrun(0 != access(config.path, F_OK));
    testrun(0 != access(config.key, F_OK));

    uint16_t other = 0x1234;
    testrun(!ov_core_log_cast(NULL));
    testrun(!ov_core_log_cast(&other));
    testrun(!ov_core_log_free(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_core_log_write(void) {

    ov_core_log_config config = config_for("write");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_value *daemon =
        ov_value_json_decode("{\"type\":\"vocs\",\"name\":\"host\"}");
    ov_value *val = ov_value_array();

    // whatever else it sent: its messages could not be read again
    ov_value *nested = ov_value_array();
    for (size_t i = 0; i < 130; i++) {
        ov_value *outer = ov_value_array();
        testrun(ov_value_array_push(outer, nested));
        nested = outer;
    }
    testrun(ov_value_object_set(daemon, "nested", nested));

    testrun(!ov_core_log_write(NULL, daemon, val));
    testrun(!ov_core_log_write(log, daemon, NULL));
    testrun(!ov_core_log_write(log, daemon, daemon));

    // a package without messages
    testrun(ov_core_log_write(log, daemon, val));
    testrun(0 != access(config.path, F_OK));

    testrun(add(val, "one.host", 5, "1"));
    testrun(add(val, "one.host", 5, "2"));
    testrun(ov_core_log_write(log, daemon, val));
    testrun(2 == stored(&config, "one.host/5"));
    testrun(!ov_value_pointer_get(g_record, "/data/daemon/nested"));
    testrun(0 == strcmp("vocs", ov_value_get_string(ov_value_pointer_get(
                                    g_record, "/data/daemon/type"))));
    testrun(0 == strcmp("2", ov_value_get_string(ov_value_pointer_get(
                                 g_record, "/data/messages/1/message"))));

    // the next package, whatever is no message is left out
    testrun(ov_value_array_push(val, ov_value_string("text")));
    testrun(ov_core_log_write(log, daemon, val));
    testrun(4 == stored(&config, "one.host/5"));
    val = ov_value_free(val);

    // the same host, another process. Another host, the same pid
    val = ov_value_array();
    testrun(add(val, "one.host", 6, "1"));
    testrun(add(val, "two.host", 5, "1"));
    testrun(add(val, "two.host", 5, "2"));
    testrun(ov_core_log_write(log, daemon, val));
    val = ov_value_free(val);
    testrun(4 == stored(&config, "one.host/5"));
    testrun(1 == stored(&config, "one.host/6"));
    testrun(2 == stored(&config, "two.host/5"));

    // the key is for the owner only, and kept
    struct stat st = {0};
    testrun(0 == stat(config.key, &st));
    testrun(0 == (st.st_mode & (S_IRWXG | S_IRWXO)));
    testrun(KEY_LENGTH == st.st_size);

    // put there in one step: nothing is left of it, and none is replaced
    testrun(1 == st.st_nlink);
    char first[KEY_SIZE] = {0};
    char second[KEY_SIZE] = {0};
    FILE *key = fopen(config.key, "r");
    testrun(key && fgets(first, sizeof(first), key));
    fclose(key);
    testrun(create_key(config.key));
    key = fopen(config.key, "r");
    testrun(key && fgets(second, sizeof(second), key));
    fclose(key);
    testrun(0 == strcmp(first, second));
    size_t files = 0;
    DIR *keys = opendir(g_dir);
    testrun(keys);
    const char *key_name = strrchr(config.key, '/') + 1;
    for (const struct dirent *entry = readdir(keys); entry; entry = readdir(keys))
        if (0 == strncmp(entry->d_name, key_name, strlen(key_name))) files++;
    closedir(keys);
    testrun(1 == files);

    testrun(NULL == ov_core_log_free(log));
    log = ov_core_log_create(config);
    val = ov_value_array();
    testrun(add(val, "one.host", 5, "1"));
    testrun(ov_core_log_write(log, daemon, val));
    testrun(5 == stored(&config, "one.host/5"));

    val = ov_value_free(val);
    daemon = ov_value_free(daemon);
    testrun(NULL == ov_core_log_free(log));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The clients of a vocs are mixed: one record for each process, not for each
 * message */
int test_mixed(void) {

    ov_core_log_config config = config_for("mixed");
    ov_core_log *log = ov_core_log_create(config);
    ov_value *val = ov_value_array();

    for (size_t i = 0; i < 10; i++) {
        testrun(add(val, "one", 1, (i < 9) ? "x" : "last"));
        testrun(add(val, "one", 2, "y"));
        testrun(add(val, "two", 1, "z"));
    }

    testrun(ov_core_log_write(log, NULL, val));

    const char *stores[] = {"one/1", "one/2", "two/1"};

    for (size_t i = 0; i < 3; i++) {
        testrun(10 == stored(&config, stores[i]));
        // the last record is the only one
        testrun(10 == ov_value_array_count(ov_value_pointer_get(
                          g_record, "/data/messages")));
    }

    // in order
    testrun(10 == stored(&config, "one/1"));
    testrun(0 == strcmp("last", ov_value_get_string(ov_value_pointer_get(
                                    g_record, "/data/messages/9/message"))));

    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The host is told by the daemon: it names no other directory */
int test_host_names(void) {

    const struct {
        const char *host;
        const char *name;
    } cases[] = {{"a-b_c.D9", "a-b_c.D9"},
                 {"..", "_."},
                 {"../../x", "_._.._x"},
                 {"/etc", "_etc"},
                 {".hidden", "_hidden"},
                 {"", "unknown"},
                 {"a b\xc3\xa4", "a_b__"}};

    char name[NAME_MAX + 1] = {0};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        host_to_name(cases[i].host, name);
        testrun(0 == strcmp(cases[i].name, name));
    }

    char large[2 * NAME_MAX] = {0};
    memset(large, 'a', sizeof(large) - 1);
    host_to_name(large, name);
    testrun(NAME_MAX == strlen(name));

    ov_core_log_config config = config_for("names");
    ov_core_log *log = ov_core_log_create(config);
    ov_value *val = ov_value_array();
    testrun(add(val, "../../outside", 5, "1"));
    testrun(ov_core_log_write(log, NULL, val));
    testrun(1 == stored(&config, "_._.._outside/5"));
    testrun(!ov_value_pointer_get(g_record, "/data/daemon"));

    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* As root the files are append-only on Linux, their times cannot be set */
static void allow_change(const char *path) {

#if defined(__linux__)
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (0 > fd) return;

    int flags = 0;
    if ((0 == ioctl(fd, FS_IOC_GETFLAGS, &flags)) && (flags & FS_APPEND_FL)) {
        flags &= ~FS_APPEND_FL;
        (void)ioctl(fd, FS_IOC_SETFLAGS, &flags);
    }
    close(fd);
#else
    (void)path;
#endif
}

/* Set the last write of the files of store back */
static bool make_old(const ov_core_log_config *config, const char *store,
                     int days) {

    char path[PATH_MAX + 300] = {0};
    snprintf(path, sizeof(path), "%s/%s", config->path, store);

    DIR *dir = opendir(path);
    struct dirent *entry = NULL;
    bool ok = (NULL != dir);

    while (ok && (NULL != (entry = readdir(dir)))) {

        if ('.' == entry->d_name[0]) continue;

        char file[2 * PATH_MAX] = {0};
        snprintf(file, sizeof(file), "%s/%s", path, entry->d_name);

        struct timeval times[2] = {0};
        times[0].tv_sec = time(NULL) - (time_t)days * 86400 - 60;
        times[1] = times[0];
        allow_change(file);
        ok = (0 == utimes(file, times));
    }

    if (dir) closedir(dir);
    return ok;
}

int test_purge(void) {

    ov_core_log_config config = config_for("purge");
    config.days = 3;

    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    // nothing there yet
    purge(log);

    ov_value *val = ov_value_array();
    testrun(add(val, "one", 1, "x"));
    testrun(add(val, "one", 2, "x"));
    testrun(add(val, "two", 1, "x"));
    testrun(ov_core_log_write(log, NULL, val));

    // not ours
    char other[PATH_MAX + 20] = {0};
    snprintf(other, sizeof(other), "%s/one/other", config.path);
    testrun(0 == mkdir(other, 0700));

    purge(log);
    testrun(exists(&config, "one/1"));
    testrun(exists(&config, "one/2"));
    testrun(exists(&config, "two/1"));

    testrun(make_old(&config, "one/1", 3));
    testrun(make_old(&config, "one/2", 2));
    testrun(make_old(&config, "two/1", 3));
    purge(log);
    testrun(!exists(&config, "one/1"));
    testrun(exists(&config, "one/2"));
    testrun(exists(&config, "one/other"));
    testrun(!exists(&config, "two"));

    // a store which was removed is created again
    testrun(ov_core_log_write(log, NULL, val));
    testrun(1 == stored(&config, "one/1"));
    testrun(1 == stored(&config, "two/1"));

    // done by the thread as well, at the start
    testrun(NULL == ov_core_log_free(log));
    testrun(make_old(&config, "two/1", 3));
    log = ov_core_log_create(config);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         exists(&config, "two") &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) usleep(10000);
    testrun(!exists(&config, "two"));
    testrun(exists(&config, "one/1"));

    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The messages of this process */
int test_limit_size(void) {

    ov_core_log_config config = config_for("limit");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);
    testrun(OV_CORE_LOG_DEFAULT_BYTES == log->config.max_bytes);

    // nothing there yet
    limit_size(log, log->config.max_bytes);

    ov_value *val = ov_value_array();
    testrun(add(val, "one", 1, "x"));
    testrun(add(val, "one", 2, "x"));
    testrun(add(val, "two", 1, "x"));
    testrun(ov_core_log_write(log, NULL, val));

    testrun(make_old(&config, "one/1", 1));
    testrun(make_old(&config, "two/1", 2));

    limit_size(log, log->config.max_bytes);
    testrun(exists(&config, "two/1"));

    struct log_files files = {0};
    for_each_store(log, add_files, &files);
    testrun(3 == files.count);
    testrun(0 < files.bytes);
    for (size_t i = 0; i < files.count; i++) free(files.items[i].path);
    free(files.items);

    // the oldest one only
    limit_size(log, files.bytes - 1);
    testrun(!exists(&config, "two"));
    testrun(exists(&config, "one/1"));
    testrun(exists(&config, "one/2"));

    limit_size(log, 1);
    testrun(!exists(&config, "one"));

    // written again
    testrun(ov_core_log_write(log, NULL, val));
    testrun(1 == stored(&config, "one/2"));

    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Clients cannot write to the store of a daemon, nor have it removed */
int test_clients(void) {

    ov_core_log_config config = config_for("clients");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_value *val = ov_value_array();
    testrun(add(val, "one", 1, "daemon"));

    for (size_t i = 1; i < 4; i++) {
        testrun(add(val, "one", (int)i, "client"));
        testrun(ov_value_object_set(ov_value_array_get(val, i), "origin",
                                    ov_value_string("user@host")));
    }

    testrun(ov_core_log_write(log, NULL, val));
    testrun(1 == stored(&config, "one/1"));
    testrun(1 == stored(&config, "one/1.client"));
    testrun(1 == stored(&config, "one/2.client"));
    testrun(!exists(&config, "one/2"));

    testrun(make_old(&config, "one/1", 3));
    testrun(make_old(&config, "one/1.client", 2));
    testrun(make_old(&config, "one/2.client", 1));

    struct log_files files = {0};
    for_each_store(log, add_files, &files);
    testrun(4 == files.count);
    testrun(files.client_bytes < files.bytes);

    // small ones count as what they take, with the directories and the rest
    testrun(3 * STORE_BYTES < files.client_bytes);
    for (size_t i = 0; i < files.count; i++) free(files.items[i].path);
    free(files.items);

    // enough for all, but not for the part of the clients
    const uint64_t max = CLIENT_SHARE * (files.client_bytes - 1);
    testrun(files.bytes < max);
    limit_size(log, max);
    testrun(exists(&config, "one/1"));
    testrun(!exists(&config, "one/1.client"));
    testrun(exists(&config, "one/2.client"));
    testrun(exists(&config, "one/3.client"));

    limit_size(log, 0);
    testrun(!exists(&config, "one"));

    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A daemon claims host and pid: it gets a bounded number of stores, the
 * messages of further processes go to its overflow store */
int test_stores_of_daemon(void) {

    ov_core_log_config config = config_for("bounded");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_value *daemon =
        ov_value_json_decode("{\"type\":\"vocs\",\"name\":\"v1\"}");
    ov_value *val = ov_value_array();

    for (int pid = 1; pid <= PACKAGE_STORES + 4; pid++)
        testrun(add(val, "h", pid, "x"));

    testrun(ov_core_log_write(log, daemon, val));

    testrun(1 == stored(&config, "h/1"));
    testrun(1 == stored(&config, "h/16"));
    testrun(!exists(&config, "h/17"));
    testrun(4 == stored(&config, "v1/0.client"));
    // with their own host and pid
    testrun(17 == ov_value_get_number(
                      ov_value_pointer_get(g_record, "/data/messages/0/pid")));

    // the same processes again: their stores, no others
    testrun(ov_core_log_write(log, daemon, val));
    testrun(2 == stored(&config, "h/1"));
    testrun(8 == stored(&config, "v1/0.client"));

    // within some minutes, DAEMON_STORES over all packages
    size_t written = PACKAGE_STORES;
    for (int pid = 100; written < DAEMON_STORES + 10; pid += 10) {

        ov_value_free(val);
        val = ov_value_array();
        for (int i = 0; i < 10; i++) testrun(add(val, "h", pid + i, "y"));
        testrun(ov_core_log_write(log, daemon, val));
        written += 10;
    }

    struct sender *sender = sender_of(log, "vocs/v1");
    testrun(DAEMON_STORES == sender->count);
    testrun(1 == stored(&config, "h/100"));
    testrun(!exists(&config, "h/159"));

    // another daemon has its own
    ov_value *other =
        ov_value_json_decode("{\"type\":\"vocs\",\"name\":\"v2\"}");
    testrun(ov_core_log_write(log, other, val));
    testrun(1 == stored(&config, "h/159"));
    testrun(!exists(&config, "v2/0.client"));

    // the control itself is not limited
    ov_value_free(val);
    val = ov_value_array();
    for (int pid = 200; pid < 200 + PACKAGE_STORES + 1; pid++)
        testrun(add(val, "h", pid, "own"));
    testrun(ov_core_log_write(log, NULL, val));
    testrun(1 == stored(&config, "h/216"));

    ov_value_free(other);
    ov_value_free(daemon);
    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_own(void) {

    ov_core_log_config config = config_for("own");
    char host[NAME_MAX + 1] = {0};
    char name[2 * NAME_MAX] = {0};

    testrun(ov_log_forward_start("app"));
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_log_info("one");
    ov_log_info("two");

    ov_log_entry *entry = NULL;
    char own[256] = {0};
    testrun(0 == gethostname(own, sizeof(own) - 1));
    host_to_name(own, host);
    snprintf(name, sizeof(name), "%s/%ld", host, (long)getpid());

    int count = 0;
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (2 > count) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {
        usleep(10000);
        if (exists(&config, name)) count = stored(&config, name);
    }
    testrun(2 == count);

    // the last ones, written by free
    ov_log_info("three");
    testrun(NULL == ov_core_log_free(log));
    testrun(3 == stored(&config, name));

    // writing causes no messages to be written
    entry = ov_log_forward_take(100, SIZE_MAX);
    for (ov_log_entry *e = entry; e; e = e->next)
        testrun(!strstr(e->file, "ov_worm.c"));
    ov_log_entry_free(entry);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Of the messages of two processes the ones of the second cannot be written:
 * the ones of the first are not written again with each try */
int test_own_in_part(void) {

    ov_core_log_config config = config_for("own_in_part");

    testrun(ov_log_forward_start("app"));
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    // no thread meanwhile
    pthread_mutex_lock(&log->thread.lock);
    log->thread.stop = true;
    pthread_cond_broadcast(&log->thread.wake);
    pthread_mutex_unlock(&log->thread.lock);
    testrun(0 == pthread_join(log->thread.id, NULL));
    ov_log_entry_free(ov_log_forward_take(1000, 1000000));

    // the directory of the second host is a file
    char blocked[PATH_MAX] = {0};
    snprintf(blocked, sizeof(blocked), "%s/hostb", config.path);
    testrun(ov_dir_tree_create(config.path));
    FILE *file = fopen(blocked, "w");
    testrun(file);
    testrun(0 == fclose(file));

    const char *hosts[] = {"hosta", "hostb", "hosta"};
    for (size_t i = 0; i < 3; i++) {
        ov_log_entry entry = {.uuid = "3b8a0f0c-0a4e-4e0a-8a55-000000000001",
                              .time = "2026-12-22T00:00:00.000000Z",
                              .host = hosts[i],
                              .pid = 7,
                              .message = "m",
                              .origin = "client"};
        testrun(ov_log_forward_add(&entry));
    }

    ov_log_forward_pause(true);
    for (int i = 0; i < 3; i++) write_own(log);
    testrun(2 == stored(&config, "hosta/7.client"));
    testrun(log->thread.own && !log->thread.own->next);
    testrun(0 == strcmp("hostb", log->thread.own->host));

    // possible again
    testrun(0 == unlink(blocked));
    write_own(log);
    ov_log_forward_pause(false);
    testrun(2 == stored(&config, "hosta/7.client"));
    testrun(1 == stored(&config, "hostb/7.client"));
    testrun(!log->thread.own);

    // (freed with a thread)
    log->thread.stop = false;
    testrun(0 == pthread_create(&log->thread.id, NULL, run, log));
    testrun(NULL == ov_core_log_free(log));
    ov_log_forward_stop();
    testrun(ov_dir_tree_remove(config.path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Told once, and written again as soon as it is possible */
int test_write_fails(void) {

    ov_core_log_config config = config_for("fails");

    // the directory is a file
    FILE *file = fopen(config.path, "w");
    testrun(file);
    fclose(file);

    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_value *val = ov_value_array();
    testrun(add(val, "host", 1, "x"));
    testrun(!ov_core_log_write(log, NULL, val));
    testrun(log->failed);
    testrun(!ov_core_log_write(log, NULL, val));

    testrun(0 == unlink(config.path));
    testrun(ov_core_log_write(log, NULL, val));
    testrun(!log->failed);
    testrun(1 == stored(&config, "host/1"));
    testrun(NULL == ov_core_log_free(log));

    // keys which cannot be used: no other one is created
    const char *keys[] = {"", "\n"};

    for (size_t i = 0; i < 2; i++) {

        file = fopen(config.key, "w");
        testrun(file);
        testrun(0 <= fputs(keys[i], file));
        fclose(file);

        log = ov_core_log_create(config);
        testrun(!ov_core_log_write(log, NULL, val));
        testrun(NULL == ov_core_log_free(log));
    }

    // symlink key file must be refused (O_NOFOLLOW)
    char real_key[PATH_MAX + 20] = {0};
    snprintf(real_key, sizeof(real_key), "%s.real", config.key);
    file = fopen(real_key, "w");
    testrun(file);
    testrun(0 <= fputs("0123456789abcdef0123456789abcdef\n", file));
    fclose(file);
    testrun(0 == unlink(config.key));
    testrun(0 == symlink(real_key, config.key));
    log = ov_core_log_create(config);
    testrun(!ov_core_log_write(log, NULL, val));
    testrun(NULL == ov_core_log_free(log));
    testrun(0 == unlink(config.key));
    testrun(0 == unlink(real_key));

    ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A clock which is ahead does not remove all messages */
int test_purge_clock_ahead(void) {

    ov_core_log_config config = config_for("ahead");
    config.days = 3;

    ov_core_log log = {.config = config};

    // the first time
    testrun(0 == clock_ahead(&log, 1000000, 50));
    // some hours later, and a day after a day
    testrun(0 == clock_ahead(&log, 1000000 + 7200, 50 + 7200));
    testrun(0 == clock_ahead(&log, 1000000 + 7200 + DAY_SEC,
                             50 + 7200 + DAY_SEC));

    // a year at once
    int64_t now = 1000000 + 7200 + DAY_SEC + 365LL * DAY_SEC;
    int64_t mono = 50 + 7200 + DAY_SEC;
    int64_t ahead = clock_ahead(&log, now, mono);
    testrun(ahead <= 365LL * DAY_SEC);
    testrun(ahead > 364LL * DAY_SEC);

    // the days which pass do not make up for it: messages went after half of
    // the time they are to be kept
    int64_t later = clock_ahead(&log, now + DAY_SEC, mono + DAY_SEC);
    testrun(later <= ahead);
    testrun(later >= ahead - 2 * CLOCK_SLACK_SEC);

    // set back: right at once
    testrun(0 == clock_ahead(&log, 1000000 + 7200 + 3 * DAY_SEC,
                             mono + 2 * DAY_SEC));

    // back by some years, then right: these are not known
    testrun(0 == clock_ahead(&log, 1000, mono + 2 * DAY_SEC));
    testrun(1000 == log.clock.seen);
    testrun(0 < clock_ahead(&log, 1000000, mono + 2 * DAY_SEC));

    // kept with a restart
    ov_core_log *self = ov_core_log_create(config);
    testrun(self);
    ov_value *val = ov_value_array();
    testrun(add(val, "one", 1, "x"));
    testrun(add(val, "one", 2, "x"));
    testrun(ov_core_log_write(self, NULL, val));
    testrun(NULL == ov_core_log_free(self));

    // (without its thread: both would write the same file at once, which only
    // one thread of a service does)
    self = calloc(1, sizeof(ov_core_log));
    testrun(self);
    self->config = config;
    testrun(0 == pthread_mutex_init(&self->lock, NULL));
    purge(self);
    pthread_mutex_destroy(&self->lock);
    free(self);
    testrun(exists(&config, CLOCK_FILE));
    testrun(!exists(&config, CLOCK_FILE ".tmp"));

    // last seen 100 days ago: the clock went on by these
    char path[PATH_MAX + 20] = {0};
    snprintf(path, sizeof(path), "%s/" CLOCK_FILE, config.path);
    FILE *file = fopen(path, "w");
    testrun(file);
    testrun(0 < fprintf(file, "%lld\n",
                        (long long)time(NULL) - 100LL * DAY_SEC));
    testrun(0 == fclose(file));

    testrun(make_old(&config, "one/1", 90));
    testrun(make_old(&config, "one/2", 110));

    self = calloc(1, sizeof(ov_core_log));
    testrun(self);
    self->config = config;
    self->clock.seen = clock_load(self);
    self->clock.mono = monotonic_sec();
    testrun(0 == pthread_mutex_init(&self->lock, NULL));
    testrun(0 < self->clock.seen);
    purge(self);
    testrun(exists(&config, "one/1"));
    testrun(!exists(&config, "one/2"));

    // a file which is none
    const char *texts[] = {"", "x\n", "12", "-5\n", "0\n"};
    for (size_t i = 0; i < 5; i++) {
        file = fopen(path, "w");
        testrun(file);
        testrun(EOF != fputs(texts[i], file));
        testrun(0 == fclose(file));
        testrun(0 == clock_load(self));
    }

    pthread_mutex_destroy(&self->lock);
    free(self);
    ov_value_free(val);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What messages are kept longer for is limited: one start with a clock of 2020
 * had them kept for years */
int test_purge_clock_doubt(void) {

    ov_core_log_config config = config_for("doubt");
    config.days = 3;
    ov_core_log log = {.config = config};

    const int64_t old = 1577836800; // 2020
    int64_t now = 1798000000;       // 2026
    int64_t mono = 100;

    // starts with the old clock, set right a minute later
    testrun(0 == clock_ahead(&log, now, mono));
    testrun(0 == clock_ahead(&log, old, mono));
    now += 60;
    mono += 60;
    testrun(2000 * (int64_t)DAY_SEC < clock_ahead(&log, now, mono));

    // nothing written before is removed until it is old: 3 days at least
    int64_t hours = 0;
    while (0 < clock_ahead(&log, now + 3600 * hours, mono + 3600 * hours)) {
        testrun(24 * 7 > hours);
        hours++;
    }
    testrun(24 * 3 <= hours);
    testrun(24 * 6 >= hours);
    now += 3600 * hours;
    mono += 3600 * hours;

    // right from now on, and the next jump is noticed again
    testrun(0 == clock_ahead(&log, now + 3600, mono + 3600));
    now += 3600 + 365LL * DAY_SEC;
    mono += 3600;
    testrun(364LL * DAY_SEC < clock_ahead(&log, now, mono));
    testrun(360LL * DAY_SEC < clock_ahead(&log, now + 2 * DAY_SEC,
                                          mono + 2 * DAY_SEC));

    /* A host which starts with the old clock each day, and runs for 12 hours:
     * the time in doubt goes on */
    log = (ov_core_log){.config = config};
    now = 1798000000;
    mono = 0;
    testrun(0 == clock_ahead(&log, now, mono));
    int64_t days = 0;
    while (true) {
        testrun(20 > days);
        days++;
        now += DAY_SEC;
        log.clock.mono = 0; // another start
        testrun(0 == clock_ahead(&log, old, 0));
        testrun(0 == clock_ahead(&log, old + 3600, 3600));
        clock_ahead(&log, now + 7200, 7200);
        if (0 == clock_ahead(&log, now + 12 * 3600, 12 * 3600)) break;
    }
    // (11 hours of each day with the right clock, until these are 6 days)
    testrun(12 <= days);
    testrun(14 >= days);

    // a clock which was right is never in doubt
    log = (ov_core_log){.config = config};
    for (int64_t i = 0; i < 24 * 30; i++) {
        testrun(0 == clock_ahead(&log, 1798000000 + 3600 * i, 3600 * i));
        testrun(0 == log.clock.doubt);
    }

    // kept with a restart
    testrun(ov_dir_tree_create(config.path));
    clock_save(&log, 10, 20, 30, 40);
    log = (ov_core_log){.config = config};
    testrun(10 == clock_load(&log));
    testrun(20 == log.clock.top);
    testrun(30 == log.clock.doubt);
    testrun(40 == log.clock.behind);

    // without the second line, or with one which is none
    char path[PATH_MAX + 20] = {0};
    snprintf(path, sizeof(path), "%s/" CLOCK_FILE, config.path);
    const char *texts[] = {"10\n",          "10\n20",       "10\n20 30",
                           "10\n20 30\n",    "10\n20 30 4",  "10\n20 -3 4\n",
                           "10\n20 30 -4\n", "10\nx 30 4\n", "10\n-2 30 4\n"};
    for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
        FILE *file = fopen(path, "w");
        testrun(file);
        testrun(EOF != fputs(texts[i], file));
        testrun(0 == fclose(file));
        testrun(10 == clock_load(&log));
        testrun(10 == log.clock.top);
        testrun(0 == log.clock.doubt);
        testrun(0 == log.clock.behind);
    }

    testrun(ov_dir_tree_remove(config.path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A host over years, hour by hour. It runs for on hours and is off for off
 * hours, from the day pause for pause_days as well. Its clock is of 2020 for the
 * hours bad_first after the first start, and bad_boot after each other one. From
 * the day jump on it is wrong by jump_by days, for jump_days, and once more
 * every again days. The jump has jump_hours more, or that many each creep hours.
 * ov_cc is restarted each restart hours, or once, half an hour after it has
 * removed messages last. */
struct host {

    const char *name;
    int on, off;
    int pause, pause_days;
    int bad_first, bad_boot;
    int jump, jump_days, jump_by, again;
    int jump_hours, creep;
    int restart;
    bool once;

    int max_days; // a message is kept, days of the calendar
    int early;    // hours it is removed before the days are over
};

#define SIM_DAYS 10
#define SIM_TOTAL (3 * 365)
#define SIM_STEP 6 // hours from one message to the next

struct sim_message {
    int64_t at;      // the real time
    int64_t written; // the clock then
    int64_t running; // seconds counted with the right clock before
    bool right;      // the clock then
};

static bool simulate_days(const struct host *host, int total, int *max_days) {

    static struct sim_message messages[SIM_TOTAL * 24 / SIM_STEP + 1];

    const int64_t start = 1798000000; // 2026
    const int64_t old = 1577836800;   // 2020
    const int cycle = host->on + host->off;

    ov_core_log log = {.config.days = SIM_DAYS};
    size_t count = 0;
    int64_t mono = 0;
    int64_t running = 0;
    int64_t longest = 0;
    int boots = 0;
    bool was_on = false;

    for (int hour = 0; hour < 24 * total; hour++) {

        const int day = hour / 24;
        const int64_t real = start + 3600LL * hour;

        if ((hour % cycle >= host->on) ||
            (host->pause_days && (day >= host->pause) &&
             (day < host->pause + host->pause_days))) {
            was_on = false;
            continue;
        }

        if (was_on) {
            mono += 3600;
        } else {
            mono = 0;
            log.clock.mono = 0;
            log.clock.taken = 0;
            boots++;
            was_on = true;
        }

        if (host->restart && (0 < mono) &&
            (host->once ? (hour == host->restart)
                        : (0 == hour % host->restart))) {
            log.clock.mono = mono - 1800;
            log.clock.taken = 0;
        }

        int64_t now = real;

        if (mono < 3600LL * ((1 == boots) ? host->bad_first : host->bad_boot))
            now = old + mono;

        int since = day - host->jump;
        if (host->again && (0 <= since)) since %= host->again;
        if ((0 <= since) && (since < host->jump_days)) {

            const int steps = host->creep
                                  ? 1 + (hour - 24 * host->jump) / host->creep
                                  : 1;

            now += (int64_t)host->jump_by * DAY_SEC +
                   3600LL * host->jump_hours * steps;
        }

        if ((now == real) && (0 < mono)) running += mono - log.clock.mono;

        // see purge and ov_worm_purge_old_logs
        const int64_t ahead = clock_ahead(&log, now, mono);
        const int64_t days = SIM_DAYS + (ahead + DAY_SEC - 1) / DAY_SEC;

        size_t left = 0;
        for (size_t i = 0; i < count; i++) {

            const struct sim_message *m = &messages[i];
            const int64_t age = real - m->at;

            if (now - m->written > days * DAY_SEC) {

                if (m->right &&
                    (age < SIM_DAYS * DAY_SEC - 3600LL * host->early)) {
                    testrun_log_error("%s: removed after %lld hours", host->name,
                                      (long long)age / 3600);
                    return false;
                }
                continue;
            }

            // its date is wrong: kept until then
            if (m->right) {

                if (age > longest) longest = age;
                if (running - m->running > (3 * SIM_DAYS + 1) * DAY_SEC) {
                    testrun_log_error("%s: kept for %lld days", host->name,
                                      (long long)age / DAY_SEC);
                    return false;
                }
            }

            messages[left++] = *m;
        }
        count = left;

        if (0 == hour % SIM_STEP)
            messages[count++] = (struct sim_message){
                .at = real,
                .written = now,
                .running = running,
                .right = (now == real)};
    }

    *max_days = (int)((longest + DAY_SEC - 1) / DAY_SEC);
    return true;
}

static bool simulate(const struct host *host, int *max_days) {

    return simulate_days(host, SIM_TOTAL, max_days);
}

/* Nothing younger than the days is removed, and nothing stays for longer than
 * the days and the time the host needs to run for twice of them */
int test_purge_clock_years(void) {

    const int always = 24 * SIM_TOTAL;

    const struct host hosts[] = {
        {.name = "right", .on = always, .max_days = 11},
        {.name = "off at night", .on = 8, .off = 16, .max_days = 11},
        {.name = "off for 2 days a week", .on = 120, .off = 48, .max_days = 30},
        {.name = "off for a month", .on = always, .pause = 60, .pause_days = 30,
         .max_days = 42},
        {.name = "first start wrong", .on = always, .bad_first = 1,
         .max_days = 21},
        {.name = "first start wrong, off at night", .on = 8, .off = 16,
         .bad_first = 1, .max_days = 70},
        {.name = "each start wrong", .on = 23, .off = 1, .bad_first = 1,
         .bad_boot = 1, .max_days = 34},
        {.name = "each start but the first wrong", .on = 23, .off = 1,
         .bad_boot = 1, .max_days = 34},
        {.name = "each start wrong, off at night", .on = 12, .off = 12,
         .bad_first = 1, .bad_boot = 1, .max_days = 60},
        // (both in one sum was accepted in the wrong hours each time)
        {.name = "wrong for 3 days a week", .on = 167, .off = 1, .bad_first = 72,
         .bad_boot = 72, .max_days = 60},
        {.name = "wrong for 6 of 16 hours", .on = 16, .off = 1, .bad_first = 6,
         .bad_boot = 6, .max_days = 60},
        {.name = "a year ahead for 5 days", .on = always, .jump = 50,
         .jump_days = 5, .jump_by = 365, .max_days = 31},
        {.name = "a week ahead for 5 days", .on = always, .jump = 50,
         .jump_days = 5, .jump_by = 7, .max_days = 31},
        {.name = "a year ahead for 5 days, 3 times a year", .on = always,
         .jump = 50, .jump_days = 5, .jump_by = 365, .again = 120,
         .max_days = 36},
        {.name = "a year behind for 5 days", .on = always, .jump = 50,
         .jump_days = 5, .jump_by = -365, .max_days = 36},
        {.name = "a year behind for 25 days", .on = always, .jump = 50,
         .jump_days = 25, .jump_by = -365, .max_days = 56},
        {.name = "a month behind for 25 days", .on = always, .jump = 50,
         .jump_days = 25, .jump_by = -30, .max_days = 56},
        {.name = "a year ahead for 5 days, off at night", .on = 8, .off = 16,
         .jump = 50, .jump_days = 5, .jump_by = 365, .max_days = 75},
        {.name = "restarted each day", .on = always, .restart = 24,
         .max_days = 11},
        {.name = "restarted each 7 hours, off at night", .on = 8, .off = 16,
         .restart = 7, .max_days = 11},
        // (small jumps are not noticed)
        {.name = "20 hours ahead each other day", .on = always, .jump = 50,
         .jump_days = 1, .jump_hours = 20, .again = 2, .early = 20,
         .max_days = 31},
        {.name = "20 hours ahead each other day, restarted", .on = always,
         .jump = 50, .jump_days = 1, .jump_hours = 20, .again = 2,
         .restart = 5, .early = 20, .max_days = 31},
        {.name = "20 hours more each 5 hours", .on = always, .jump = 50,
         .jump_days = 15, .jump_hours = 20, .creep = 5, .early = 48,
         .max_days = 60},
        {.name = "2 hours more each hour", .on = always, .jump = 50,
         .jump_days = 15, .jump_hours = 2, .creep = 1, .early = 48,
         .max_days = 60},
    };

    bool ok = true;

    for (size_t i = 0; i < sizeof(hosts) / sizeof(hosts[0]); i++) {

        int max_days = 0;
        const bool good = simulate(&hosts[i], &max_days);

        testrun_log("%s: %s, kept for %i days at most", hosts[i].name,
                    good ? "ok" : "FAILED", max_days);
        ok = ok && good && (max_days <= hosts[i].max_days);
    }

    testrun(ok);
    return testrun_log_success();
}

/* A host which is always on, with restarts, whose clock jumps for a day: nothing
 * goes before the days are over, on whichever day it is. A restart counted as a
 * clock which is ahead, all messages were removed with a jump just before the
 * limit. */
int test_purge_clock_restarts(void) {

    // hours, the first 24 is once. With each hour half of the time is not counted
    const int restarts[] = {0, 24, 24, 7, 1};
    const int jumps[] = {365, 2, -2, -365};

    for (size_t r = 0; r < sizeof(restarts) / sizeof(restarts[0]); r++) {
        for (size_t k = 0; k < sizeof(jumps) / sizeof(jumps[0]); k++) {
            for (int day = 1; day < 5 * SIM_DAYS; day++) {

                const struct host host = {.name = "restarts",
                                          .on = 24 * SIM_TOTAL,
                                          .restart = restarts[r],
                                          .once = (1 == r),
                                          .jump = day,
                                          .jump_days = 1,
                                          .jump_by = jumps[k]};
                int max_days = 0;

                if (simulate_days(&host, 9 * SIM_DAYS, &max_days) &&
                    (max_days <= ((1 == restarts[r]) ? 5 : 3) * SIM_DAYS + 3))
                    continue;

                testrun_log_error("restart %zu, jump by %i at day %i: kept for "
                                  "%i days", r, jumps[k], day, max_days);
                testrun(false);
            }
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The files of one second go in the order of their names: any other one left a
 * gap, which looks like a file taken away */
int test_limit_order(void) {

    const char *names[] = {
        "/s/h/1/audit_2026-12-23.log",     "/s/h/1/audit_2026-12-23.log.001",
        "/s/h/1/audit_2026-12-23.log.002", "/s/h/1/audit_2026-12-23.log.010",
        "/s/h/1/audit_2026-12-23.log.011", "/s/h/1/audit_2026-12-24.log"};
    enum { COUNT = sizeof(names) / sizeof(names[0]) };

    // (from each order a directory may have)
    for (size_t turn = 0; turn < COUNT; turn++) {

        struct log_file files[COUNT + 1] = {0};

        for (size_t i = 0; i < COUNT; i++)
            files[i] = (struct log_file){
                .path = (char *)names[(COUNT - 1 - i + turn) % COUNT],
                .written = 1000};

        // the time goes first
        files[COUNT] = (struct log_file){.path = "/s/h/2/audit_z", .written = 1};

        qsort(files, COUNT + 1, sizeof(files[0]), compare_written);

        testrun(1 == files[0].written);
        for (size_t i = 0; i < COUNT; i++)
            testrun(0 == strcmp(names[i], files[i + 1].path));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Damaged stores of a process */
static size_t set_aside_count(const ov_core_log_config *config,
                              const char *host) {

    char path[PATH_MAX + 20] = {0};
    size_t count = 0;
    struct dirent *entry = NULL;

    snprintf(path, sizeof(path), "%s/%s", config->path, host);
    DIR *dir = opendir(path);

    while (dir && (NULL != (entry = readdir(dir))))
        if (strstr(entry->d_name, DAMAGED)) ++count;

    if (dir) closedir(dir);
    return count;
}

/* A store which cannot be read keeps back its own messages only, and is set
 * aside if the error lasts */
int test_store_unreadable(void) {

    ov_core_log_config config = config_for("unreadable");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    // (nothing else is written by the thread)
    ov_value *daemon = ov_value_json_decode("{\"type\":\"vocs\",\"name\":\"a\"}");
    ov_value *val = ov_value_array();
    for (int pid = 1; pid < 4; pid++) testrun(add(val, "a", pid, "x"));

    testrun(ov_core_log_write_package(log, daemon, "p0", val, NULL));

    // the others are written, and once only
    fail_path = "/a/1";
    fail_errno = EIO;

    for (int i = 0; i < 3; i++) {
        testrun(!ov_core_log_write_package(log, daemon, "p1", val, NULL));
        testrun(1 == stored(&config, "a/1"));
        testrun(2 == stored(&config, "a/2"));
        testrun(2 == stored(&config, "a/3"));
    }
    testrun(0 == set_aside_count(&config, "a"));

    // told once, not again with each package which can be written
    ov_value *other = ov_value_array();
    testrun(add(other, "a", 2, "y"));
    testrun(log->failed);
    testrun(ov_core_log_write_package(log, daemon, "p2", other, NULL));
    testrun(log->failed);

    // no error of the store: never set aside
    const int none[] = {EMFILE, ENFILE, ENOMEM, EACCES, ENOSPC};
    for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++) {
        for (size_t k = 0; k < FAILING; k++) log->failing[k].since -= 3600;
        fail_errno = none[i];
        testrun(!ov_core_log_write_package(log, daemon, "p1", val, NULL));
    }
    testrun(0 == set_aside_count(&config, "a"));

    // the time begins with the error, and it has to last
    fail_errno = EIO;
    testrun(!ov_core_log_write_package(log, daemon, "p1", val, NULL));
    testrun(0 == set_aside_count(&config, "a"));
    for (size_t k = 0; k < FAILING; k++)
        log->failing[k].since -= FAILING_SEC / 2;
    testrun(!ov_core_log_write_package(log, daemon, "p1", val, NULL));
    testrun(0 == set_aside_count(&config, "a"));

    // the next store has the error as well: not one after the other
    for (size_t k = 0; k < FAILING; k++) log->failing[k].since -= FAILING_SEC;
    for (int i = 0; i < 3; i++)
        testrun(!ov_core_log_write_package(log, daemon, "p1", val, NULL));
    testrun(1 == set_aside_count(&config, "a"));
    for (size_t k = 0; k < FAILING; k++)
        log->failing[k].since -= FAILING_SEC + 5;
    testrun(!ov_core_log_write_package(log, daemon, "p1", val, NULL));
    testrun(1 == set_aside_count(&config, "a"));

    /* A new store takes the first write, and fails again: not set aside one
     * after the other. After some time without an error it begins again. */
    fail_path = NULL;
    testrun(ov_core_log_write_package(log, daemon, "t1", val, NULL));
    fail_path = "/a/1";
    testrun(!ov_core_log_write_package(log, daemon, "t2", val, NULL));
    for (size_t k = 0; k < FAILING; k++)
        log->failing[k].since -= FAILING_SEC + 5;
    testrun(!ov_core_log_write_package(log, daemon, "t2", val, NULL));
    testrun(1 == set_aside_count(&config, "a"));

    // with the file system gone it is tried once, the lock is held
    accesses = 0;
    testrun(!set_aside("/dev/null/store")); // ENOTDIR
    testrun(1 == accesses);
    for (size_t k = 0; k < FAILING; k++)
        if (0 != log->failing[k].last)
            log->failing[k].last -= FAILING_FORGET_SEC + 1;
    testrun(!is_any_failing(log, monotonic_sec()));
    testrun(!ov_core_log_write_package(log, daemon, "t2", val, NULL));
    fail_path = NULL;
    testrun(ov_core_log_write_package(log, daemon, "t2", val, NULL));

    // works again, with nothing written twice
    fail_path = NULL;
    testrun(ov_core_log_write_package(log, daemon, "p1", val, NULL));
    testrun(!log->failed);
    testrun(3 == stored(&config, "a/1"));
    testrun(5 == stored(&config, "a/2"));
    testrun(4 == stored(&config, "a/3"));
    testrun(!is_any_failing(log, monotonic_sec()));

    // an error which was gone in between begins again
    fail_path = "/a/1";
    ov_value *one = ov_value_array();
    testrun(add(one, "a", 1, "z"));
    testrun(!ov_core_log_write_package(log, daemon, "p4", one, NULL));
    for (size_t k = 0; k < FAILING; k++) log->failing[k].since -= 3600;
    fail_path = NULL;
    testrun(ov_core_log_write_package(log, daemon, "p4", one, NULL));
    fail_path = "/a/1";
    testrun(!ov_core_log_write_package(log, daemon, "p5", one, NULL));
    testrun(1 == set_aside_count(&config, "a"));

    // more stores than are tracked: no harm
    fail_path = "";
    ov_value *many = ov_value_array();
    for (int pid = 100; pid < 100 + 2 * FAILING; pid++)
        testrun(add(many, "b", pid, "x"));
    bool failed_all = !write_locked(log, NULL, NULL, many,
                                    (bool[2 * FAILING]){0}, NULL);
    testrun(failed_all);

    // the messages of the overflow store are not written twice either
    fail_path = "/c/1";
    ov_value *more = ov_value_array();
    for (int pid = 1; pid < PACKAGE_STORES + 4; pid++)
        testrun(add(more, "c", pid, "x"));
    testrun(!ov_core_log_write_package(log, daemon, "p6", more, NULL));
    const long overflow = stored(&config, "a/0.client");
    testrun(0 < overflow);
    testrun(!ov_core_log_write_package(log, daemon, "p6", more, NULL));
    testrun(overflow == stored(&config, "a/0.client"));
    fail_path = NULL;
    testrun(ov_core_log_write_package(log, daemon, "p6", more, NULL));
    testrun(overflow == stored(&config, "a/0.client"));
    // (nor to a store of their own)
    testrun(!exists(&config, "c/17"));
    testrun(1 == stored(&config, "c/1"));

    ov_value_free(more);
    ov_value_free(many);
    ov_value_free(one);
    ov_value_free(other);
    ov_value_free(val);
    ov_value_free(daemon);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A package which is sent again is not written twice */
int test_package(void) {

    ov_core_log_config config = config_for("package");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_value *daemon = ov_value_json_decode("{\"type\":\"vocs\",\"name\":\"a\"}");
    ov_value *other = ov_value_json_decode("{\"type\":\"vocs\",\"name\":\"b\"}");
    ov_value *val = ov_value_array();
    for (int pid = 1; pid < 4; pid++) testrun(add(val, "a", pid, "x"));

    bool again = true;
    testrun(ov_core_log_write_package(log, daemon, "p1", val, &again));
    testrun(!again);
    testrun(1 == stored(&config, "a/1"));

    // its answer was lost
    testrun(ov_core_log_write_package(log, daemon, "p1", val, &again));
    testrun(again);
    testrun(ov_core_log_write_package(log, daemon, "p1", val, NULL));
    testrun(1 == stored(&config, "a/1"));

    // another uuid, or none, too long, others with it, of another daemon
    char uuid[UUID_SIZE + 1] = {0};
    memset(uuid, 'u', UUID_SIZE);
    ov_value *more = ov_value_array();
    testrun(add(more, "a", 1, "y"));
    testrun(ov_core_log_write_package(log, daemon, "p2", val, &again));
    testrun(!again);
    testrun(2 == stored(&config, "a/1"));
    for (size_t i = 0; i < 2; i++) {
        testrun(ov_core_log_write_package(log, daemon, NULL, val, &again));
        testrun(!again);
        testrun(ov_core_log_write_package(log, daemon, uuid, val, &again));
        testrun(!again);
    }
    testrun(6 == stored(&config, "a/1"));
    testrun(ov_core_log_write_package(log, daemon, "p1", more, &again));
    testrun(!again);
    testrun(7 == stored(&config, "a/1"));
    testrun(ov_core_log_write_package(log, other, "p1", more, &again));
    testrun(!again);

    // written in part: only the rest of it
    char path[PATH_MAX + 300] = {0};
    char moved[PATH_MAX + 300] = {0};
    snprintf(path, sizeof(path), "%s/a/2", config.path);
    snprintf(moved, sizeof(moved), "%s/moved", config.path);
    const int first = stored(&config, "a/1");
    const int second = stored(&config, "a/2");
    const int third = stored(&config, "a/3");
    testrun(0 == rename(path, moved));
    FILE *file = fopen(path, "w");
    testrun(file);
    testrun(0 == fclose(file));

    testrun(!ov_core_log_write_package(log, daemon, "p3", val, &again));
    testrun(!again);
    testrun(!ov_core_log_write_package(log, daemon, "p3", val, &again));
    testrun(first + 1 == stored(&config, "a/1"));

    testrun(0 == unlink(path));
    testrun(0 == rename(moved, path));
    testrun(ov_core_log_write_package(log, daemon, "p3", val, &again));
    testrun(!again);
    testrun(first + 1 == stored(&config, "a/1"));
    testrun(second + 1 == stored(&config, "a/2"));
    testrun(third + 1 == stored(&config, "a/3"));

    ov_value_free(daemon);
    ov_value_free(other);
    ov_value_free(more);
    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* One damaged store: the messages of the others are written, and once */
int test_damaged_store(void) {

    ov_core_log_config config = config_for("damaged");
    ov_core_log *log = ov_core_log_create(config);
    testrun(log);

    ov_value *val = ov_value_array();
    for (int pid = 1; pid < 4; pid++) testrun(add(val, "host", pid, "x"));
    testrun(ov_core_log_write(log, NULL, val));

    char path[PATH_MAX + 300] = {0};
    snprintf(path, sizeof(path), "%s/host/2/.enc", config.path);
    FILE *file = fopen(path, "w");
    testrun(file);
    testrun(0 <= fputs("damaged", file));
    testrun(0 == fclose(file));

    testrun(ov_core_log_write(log, NULL, val));
    testrun(!log->failed);
    testrun(2 == stored(&config, "host/1"));
    testrun(1 == stored(&config, "host/2"));
    testrun(2 == stored(&config, "host/3"));

    // it is kept
    snprintf(path, sizeof(path), "%s/host", config.path);
    DIR *dir = opendir(path);
    testrun(dir);
    char damaged[300] = {0};
    struct dirent *entry = NULL;
    while (NULL != (entry = readdir(dir)))
        if (strstr(entry->d_name, "2.damaged-"))
            snprintf(damaged, sizeof(damaged), "host/%s", entry->d_name);
    closedir(dir);
    testrun(0 != damaged[0]);
    testrun(1 == stored(&config, damaged));

    // and removed as any other one
    limit_size(log, 0);
    testrun(!exists(&config, damaged));
    testrun(!exists(&config, "host/1"));

    testrun(is_store_name("17"));
    testrun(is_store_name("17.damaged-1"));
    testrun(!is_store_name(""));
    testrun(!is_store_name("17.damaged-"));
    testrun(!is_store_name("17.damaged-1x"));
    testrun(!is_store_name("17.other"));
    testrun(!is_store_name(".damaged-1"));
    testrun(is_store_name("17.client"));
    testrun(is_store_name("17.client.damaged-1"));
    testrun(!is_store_name("17.clients"));
    testrun(!is_store_name(".client"));

    ov_value_free(val);
    testrun(NULL == ov_core_log_free(log));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun(mkdtemp(g_dir));
    testrun_test(test_ov_core_log_create);
    testrun_test(test_ov_core_log_write);
    testrun_test(test_host_names);
    testrun_test(test_mixed);
    testrun_test(test_purge);
    testrun_test(test_limit_size);
    testrun_test(test_clients);
    testrun_test(test_stores_of_daemon);
    testrun_test(test_own);
    testrun_test(test_own_in_part);
    testrun_test(test_write_fails);
    testrun_test(test_damaged_store);
    testrun_test(test_purge_clock_ahead);
    testrun_test(test_purge_clock_doubt);
    testrun_test(test_purge_clock_years);
    testrun_test(test_purge_clock_restarts);
    testrun_test(test_limit_order);
    testrun_test(test_store_unreadable);
    testrun_test(test_package);
    testrun(remove_tree(g_dir));
    g_record = ov_value_free(g_record);

    return testrun_counter;
}

testrun_run(all_tests);
