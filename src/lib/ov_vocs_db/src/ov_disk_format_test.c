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
        @file           ov_disk_format_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "ov_disk_format.c"
#include <ov_base/ov_dir.h>
#include <ov_test/testrun.h>

#include <sys/resource.h>

static char g_dir[] = "/tmp/ov_disk_format_test_XXXXXX";

static bool put(const char *name, const char *text) {

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *file = fopen(path, "w");
    if (!file) return false;
    bool ok = (strlen(text) == fwrite(text, 1, strlen(text), file));
    return (0 == fclose(file)) && ok;
}

static bool has(const char *name, const char *text) {

    char path[PATH_MAX] = {0};
    char buffer[512] = {0};
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE *file = fopen(path, "r");
    if (!file) return false;
    size_t size = fread(buffer, 1, sizeof(buffer) - 1, file);
    fclose(file);
    return (strlen(text) == size) && (0 == strcmp(text, buffer));
}

static bool drop(const char *name) {

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    return 0 == remove(path);
}

/* Names in the directory which start with prefix */
static size_t count(const char *prefix) {

    size_t found = 0;
    DIR *dir = opendir(g_dir);
    if (!dir) return 0;
    const struct dirent *entry = NULL;
    while (NULL != (entry = readdir(dir)))
        if (0 == strncmp(prefix, entry->d_name, strlen(prefix))) found++;
    closedir(dir);
    return found;
}

/*----------------------------------------------------------------------------*/

int test_ov_disk_format_check(void) {

    testrun(!ov_disk_format_check(NULL, "x"));
    testrun(!ov_disk_format_check("", "x"));

    // nothing there
    testrun(ov_disk_format_check("/tmp/does/not/exist", "x"));
    testrun(ov_disk_format_check(g_dir, "x"));

    const char *known[] = {
        "{\"format\":1}", "{\"format\":1,\"written_by\":\"9.8.7\"}",
        // added by a later version
        "{\"format\":1,\"minor\":12,\"written_by\":\"4.9.0\",\"else\":[1]}"};

    for (size_t i = 0; i < 3; i++) {
        testrun(put("format", known[i]));
        testrun(ov_disk_format_check(g_dir, "x"));
    }

    const char *refused[] = {"{\"format\":2}",
                             "{\"format\":2,\"written_by\":\"5.0.0\"}",
                             "{\"format\":4000000000,\"written_by\":7}",
                             "{\"format\":0}",
                             "{\"format\":-1}",
                             "{\"format\":1.5}",
                             "{\"format\":\"1\"}",
                             "{\"format\":1,\"minor\":\"x\"}",
                             "{}",
                             "[1]",
                             "{\"format\":1",
                             ""};

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        testrun(put("format", refused[i]));
        testrun(!ov_disk_format_check(g_dir, "x"));

        // and left as it is
        ov_disk_format_write(g_dir);
        testrun(has("format", refused[i]));
    }

    testrun(drop("format"));

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/format", g_dir);
    testrun(0 == mkdir(path, 0700));
    testrun(!ov_disk_format_check(g_dir, NULL));
    testrun(drop("format"));

    // no link is followed
    testrun(put("other", "{\"format\":1}"));
    testrun(0 == symlink("other", path));
    testrun(!ov_disk_format_check(g_dir, "x"));
    testrun(drop("format"));
    testrun(drop("other"));

    /* May be searched, but not listed: checked as well. (root lists it) */
    testrun(put("format", "{\"format\":2}"));
    testrun(0 == chmod(g_dir, 0300));
    testrun(!ov_disk_format_check(g_dir, "x"));
    testrun(put("format", "{\"format\":1}"));
    testrun(ov_disk_format_check(g_dir, "x"));
    testrun(0 == chmod(g_dir, 0700));

    // a directory which cannot be opened was one without format
    struct rlimit former = {0};
    testrun(0 == getrlimit(RLIMIT_NOFILE, &former));
    struct rlimit none = {.rlim_cur = 0, .rlim_max = former.rlim_max};
    testrun(0 == setrlimit(RLIMIT_NOFILE, &none));
    const bool checked = ov_disk_format_check(g_dir, "x");
    testrun(0 == setrlimit(RLIMIT_NOFILE, &former));
    testrun(!checked);
    testrun(ov_disk_format_check(g_dir, "x"));

    // no directory
    snprintf(path, sizeof(path), "%s/format/x", g_dir);
    testrun(ov_disk_format_check(path, "x"));
    testrun(drop("format"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_disk_format_write(void) {

    ov_disk_format_write(NULL);
    ov_disk_format_write("/tmp/does/not/exist");

    const char *own = "{\"format\":1,\"minor\":0,\"written_by\":\"" OV_VERSION
                      "\"}\n";

    ov_disk_format_write(g_dir);
    testrun(has("format", own));
    testrun(0 == count(".format"));
    testrun(ov_disk_format_check(g_dir, "x"));

    // once: neither the one of another version of the same format is replaced
    const char *others[] = {"{\"format\":1,\"written_by\":\"9.8.7\"}",
                            "{\"format\":1,\"minor\":3}", "{\"format\":2}"};
    for (size_t i = 0; i < 3; i++) {
        testrun(put("format", others[i]));
        ov_disk_format_write(g_dir);
        testrun(has("format", others[i]));
    }

    testrun(drop("format"));

    // not written: nothing else happens
    if (0 != geteuid()) {
        testrun(0 == chmod(g_dir, 0500));
        ov_disk_format_write(g_dir);
        testrun(0 == chmod(g_dir, 0700));
        testrun(0 == count("format"));
        testrun(0 == count(".format"));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_disk_json_limits(void) {

    // the ones of the parser: nothing larger can be read
    ov_value_config limits = ov_disk_json_limits();
    limits.limits.max_input_size = OV_DISK_JSON_MAX_BYTES + 1;

    char *json = calloc(1, OV_DISK_JSON_MAX_BYTES + 2);
    testrun(json);
    memset(json, ' ', OV_DISK_JSON_MAX_BYTES + 1);
    json[0] = '7';

    ov_value *value =
        ov_value_json_parse(json, OV_DISK_JSON_MAX_BYTES, limits, NULL);
    testrun(value);
    testrun(ov_disk_json_fits(value, OV_DISK_JSON_MAX_BYTES));
    testrun(!ov_disk_json_fits(value, OV_DISK_JSON_MAX_BYTES + 1));
    testrun(!ov_disk_json_fits(NULL, 1));
    value = ov_value_free(value);

    testrun(!ov_value_json_parse(json, OV_DISK_JSON_MAX_BYTES + 1, limits,
                                 NULL));

    // a string
    memset(json, 'a', OV_DISK_JSON_MAX_STRING + 4);
    json[0] = '"';
    json[OV_DISK_JSON_MAX_STRING + 1] = '"';
    value = ov_value_json_parse(json, OV_DISK_JSON_MAX_STRING + 2, limits, NULL);
    testrun(value);
    testrun(ov_disk_json_fits(value, OV_DISK_JSON_MAX_STRING + 2));
    value = ov_value_free(value);

    json[OV_DISK_JSON_MAX_STRING + 1] = 'a';
    json[OV_DISK_JSON_MAX_STRING + 2] = '"';
    testrun(!ov_value_json_parse(json, OV_DISK_JSON_MAX_STRING + 3, limits,
                                 NULL));
    json[OV_DISK_JSON_MAX_STRING + 2] = 0;
    value = ov_value_string(json + 1);
    testrun(value);
    testrun(!ov_disk_json_fits(value, OV_DISK_JSON_MAX_STRING + 3));
    value = ov_value_free(value);
    free(json);

    // values: counted as the parser does, an object with an array of them
    value = ov_value_json_decode("{\"a\":{\"b\":[1,\"x\",null]},\"c\":true}");
    uint64_t nodes = 0;
    testrun(count_nodes(NULL, value, &nodes));
    testrun(7 == nodes);

    char *text = ov_value_json_encode(value);
    value = ov_value_free(value);
    limits.limits.max_nodes = 7;
    value = ov_value_json_parse(text, strlen(text), limits, NULL);
    testrun(value);
    value = ov_value_free(value);
    limits.limits.max_nodes = 6;
    testrun(!ov_value_json_parse(text, strlen(text), limits, NULL));
    free(text);

    limits.limits.max_nodes = 0;
    testrun(OV_DISK_JSON_MAX_NODES == ov_disk_json_limits().limits.max_nodes);

    // too many
    nodes = OV_DISK_JSON_MAX_NODES;
    value = ov_value_null();
    testrun(!count_nodes(NULL, value, &nodes));
    value = ov_value_free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_disk_keep_aside(void) {

    char name[NAME_MAX + 1] = {0};
    char small[4] = {0};

    int dfd = open(g_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    testrun(0 <= dfd);

    testrun(!ov_disk_keep_aside(-1, "file", name, sizeof(name)));
    testrun(!ov_disk_keep_aside(dfd, NULL, name, sizeof(name)));
    testrun(!ov_disk_keep_aside(dfd, "", name, sizeof(name)));
    testrun(!ov_disk_keep_aside(dfd, "file", NULL, 0));

    // there is none
    testrun(!ov_disk_keep_aside(dfd, "file", name, sizeof(name)));

    testrun(put("file", "one"));
    testrun(!ov_disk_keep_aside(dfd, "file", small, sizeof(small)));
    testrun(has("file", "one"));
    testrun(ov_disk_keep_aside(dfd, "file", name, sizeof(name)));
    testrun(0 == strncmp(name, "file.damaged-", 13));
    testrun(has(name, "one"));
    testrun(!has("file", "one"));

    // none is replaced
    char second[NAME_MAX + 1] = {0};
    testrun(put("file", "two"));
    testrun(ov_disk_keep_aside(dfd, "file", second, sizeof(second)));
    testrun(0 != strcmp(name, second));
    testrun(has(name, "one"));
    testrun(has(second, "two"));
    testrun(drop(name));
    testrun(drop(second));

    // the oldest ones go, other files stay
    testrun(put("file.damaged-", "x"));
    testrun(put("file.damaged-1x", "x"));
    testrun(put("other.damaged-1", "x"));
    for (int i = 1; i <= OV_DISK_DAMAGED_MAX + 2; i++) {
        snprintf(name, sizeof(name), "file.damaged-%i", i);
        testrun(put(name, "x"));
    }
    testrun(put("file", "new"));
    testrun(ov_disk_keep_aside(dfd, "file", name, sizeof(name)));
    testrun(has(name, "new"));
    testrun(OV_DISK_DAMAGED_MAX + 2 == count("file.damaged-"));
    testrun(1 == count("other.damaged-1"));
    testrun(!has("file.damaged-3", "x"));
    testrun(has("file.damaged-4", "x"));

    close(dfd);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    if (!mkdtemp(g_dir)) return -1;
    testrun_test(test_ov_disk_format_check);
    testrun_test(test_ov_disk_format_write);
    testrun_test(test_ov_disk_json_limits);
    testrun_test(test_ov_disk_keep_aside);
    ov_dir_tree_remove(g_dir);

    return testrun_counter;
}

testrun_run(all_tests);
