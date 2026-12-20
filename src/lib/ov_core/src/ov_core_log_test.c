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
#include "ov_core_log.c"
#include <ov_test/testrun.h>

#include <sys/time.h>

#define UUID "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11"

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
    for (size_t i = 0; (i < 200) && exists(&config, "two"); i++) usleep(10000);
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
    for (size_t i = 0; (i < 300) && (2 > count); i++) {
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
    testrun_test(test_write_fails);
    testrun_test(test_damaged_store);
    testrun(ov_dir_tree_remove(g_dir));
    g_record = ov_value_free(g_record);

    return testrun_counter;
}

testrun_run(all_tests);
