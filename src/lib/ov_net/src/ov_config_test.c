/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_config_test.c
        @author         Markus Töpfer
        @author         Michael Beer

        @date           2020-03-11


        ------------------------------------------------------------------------
*/

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../include/ov_config.h"
#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif

#include <limits.h>
#include <pthread.h>
#include <ov_base/ov_utils.h>
#include "sys/stat.h"
#include <ov_test/ov_test.h>

#include <ov_arch/ov_getopt.h>

#include "ov_config.c"

/******************************************************************************
 *                                  HELPERS
 ******************************************************************************/

bool create_dummy_config_file(char const *filename) {

    ov_value *dummy_config = ov_value_object();

    struct stat statbuf = {0};
    if (0 == stat(filename, &statbuf)) {
        goto error;
    }

    if (0 == dummy_config) {
        goto error;
    }

    if (!ov_value_json_write_file(filename, dummy_config, false)) {
        goto error;
    }

    dummy_config = ov_value_free(dummy_config);

    return true;

error:

    dummy_config = ov_value_free(dummy_config);

    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static void *default_file_of_other(void *of_main) {

    char const *file = ov_config_default_config_file_for("other_test");
    bool ok = file && (file != of_main) && strstr(file, "other_test");
    return ok ? of_main : NULL;
}

/*----------------------------------------------------------------------------*/

int test_ov_config_default_config_file_for(void) {

    testrun(0 == ov_config_default_config_file_for(0));

    char const *file = ov_config_default_config_file_for("me_test");

    testrun(0 != file);

    const size_t len = strlen(file);
    testrun(0 < len);

    /* File ends in ".json" - Rest cannot be assumed */
    testrun('n' == file[len - 1]);
    testrun('o' == file[len - 2]);
    testrun('s' == file[len - 3]);
    testrun('j' == file[len - 4]);
    testrun('.' == file[len - 5]);

    /* The name is one of the calling thread: another thread does not
     * change it */
    char expected[PATH_MAX] = {0};
    snprintf(expected, sizeof(expected), "%s", file);

    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, default_file_of_other,
                                (void *)file));
    void *ok = NULL;
    testrun(0 == pthread_join(thread, &ok));
    testrun(ok);
    testrun(0 == strcmp(expected, file));

    file = 0;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_config_load(void) {

    const char *path = OV_TEST_RESOURCE_DIR "JSON/json.ok1";

    testrun(!ov_config_load(NULL));

    ov_value *value = ov_config_load(path);
    testrun(value);

    testrun(NULL == ov_value_free(value));

    // not if writable by anybody
    char tmp[] = "/tmp/ov_config_test_XXXXXX";
    int fd = mkstemp(tmp);
    testrun(-1 != fd);
    testrun(2 == write(fd, "{}", 2));
    close(fd);

    testrun(0 == chmod(tmp, 0600));
    value = ov_config_load(tmp);
    testrun(value);
    value = ov_value_free(value);

    // (warned only)
    testrun(0 == chmod(tmp, 0664));
    value = ov_config_load(tmp);
    testrun(value);
    value = ov_value_free(value);

    testrun(0 == chmod(tmp, 0666));
    testrun(NULL == ov_config_load(tmp));

    unlink(tmp);

    // read from the checked fd: more than one read buffer, empty, no file
    char big[] = "/tmp/ov_config_test_XXXXXX";
    fd = mkstemp(big);
    testrun(-1 != fd);
    testrun(6 == write(fd, "{\"a\":\"", 6));
    for (size_t i = 0; i < 10000; ++i) {
        testrun(1 == write(fd, "x", 1));
    }
    testrun(2 == write(fd, "\"}", 2));
    close(fd);

    value = ov_config_load(big);
    testrun(value);
    testrun(10000 ==
            ov_value_get_string_len(ov_value_object_get(value, "a")));
    value = ov_value_free(value);

    fd = open(big, O_WRONLY | O_TRUNC);
    testrun(-1 != fd);
    close(fd);
    testrun(NULL == ov_config_load(big));

    unlink(big);

    testrun(NULL == ov_config_load("/tmp"));
    testrun(NULL == ov_config_load("/tmp/ov_config_test_does_not_exist"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *load_text(const char *ending, const char *text) {

    char path[64] = {0};
    snprintf(path, sizeof(path), "/tmp/ov_config_test_XXXXXX%s", ending);

    int fd = mkstemps(path, (int)strlen(ending));
    if (-1 == fd)
        return NULL;

    ssize_t length = (ssize_t)strlen(text);
    bool written = (length == write(fd, text, (size_t)length));
    close(fd);

    ov_value *value = written ? ov_config_load(path) : NULL;
    unlink(path);
    return value;
}

/*----------------------------------------------------------------------------*/

static bool is_expected(ov_value *value) {

    const char *host = ov_value_get_string(
        ov_value_pointer_get(value, "/control/socket/host"));

    bool ok =
        host && (0 == strcmp("127.0.0.1", host)) &&
        (10020 == ov_value_get_number(
                      ov_value_pointer_get(value, "/control/socket/port"))) &&
        (1000 == ov_value_get_number(ov_value_pointer_get(
                     value, "/control/threadlock timeout (usec)"))) &&
        ov_value_is_false(ov_value_pointer_get(value, "/control/enabled"));

    ov_value_free(value);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_ov_config_load_formats(void) {

    const char *yaml = "# a comment\n"
                       "control:\n"
                       "  socket:\n"
                       "    host: 127.0.0.1\n"
                       "    port: 10020\n"
                       "  threadlock timeout (usec): 1000\n"
                       "  enabled: false\n";

    const char *toml = "# a comment\n"
                       "[control]\n"
                       "\"threadlock timeout (usec)\" = 1000\n"
                       "enabled = false\n"
                       "[control.socket]\n"
                       "host = \"127.0.0.1\"\n"
                       "port = 10020\n";

    const char *json = "{\n\t\"control\" :\n\t{\n"
                       "\t\t\"socket\" : {\n"
                       "\t\t\t\"host\" : \"127.0.0.1\",\n"
                       "\t\t\t\"port\" : 10020\n\t\t},\n"
                       "\t\t\"threadlock timeout (usec)\" : 1000,\n"
                       "\t\t\"enabled\" : false\n\t}\n}\n";

    // YAML is the default
    const char *yaml_endings[] = {"", ".yaml", ".yml", ".conf", "."};

    for (size_t i = 0; i < 5; i++) {
        testrun(is_expected(load_text(yaml_endings[i], yaml)));
        testrun(NULL == load_text(yaml_endings[i], toml));

        // JSON is YAML too, indented with tabs as well
        testrun(is_expected(load_text(yaml_endings[i], json)));
    }

    testrun(is_expected(load_text(".json", json)));
    testrun(is_expected(load_text(".JSON", json)));
    testrun(NULL == load_text(".json", yaml));
    testrun(NULL == load_text(".json", toml));

    testrun(is_expected(load_text(".toml", toml)));
    testrun(is_expected(load_text(".TOML", toml)));
    testrun(NULL == load_text(".toml", yaml));
    testrun(NULL == load_text(".toml", json));

    // valid, but no config
    testrun(NULL == load_text("", ""));
    testrun(NULL == load_text("", "just some text"));
    testrun(NULL == load_text("", "- a\n- b\n"));
    testrun(NULL == load_text(".json", "[1,2]"));
    testrun(NULL == load_text(".json", ""));

    // not valid
    testrun(NULL == load_text("", "a: [1, 2\nb: 3\n"));
    testrun(NULL == load_text(".json", "{\"a\":"));
    testrun(NULL == load_text(".toml", "a = \n"));

    // the ending of the file, not the one of a directory
    testrun(0 == strcmp("YAML", format_of("/etc/some.json/config")->name));
    testrun(0 == strcmp("YAML", format_of("json")->name));
    testrun(0 == strcmp("TOML", format_of("/etc/some.json/a.b.toml")->name));
    testrun(0 == strcmp("JSON", format_of("./config.json")->name));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_config_path_from_command_line(void) {

    char *path = OV_TEST_RESOURCE_DIR "JSON/json.ok1";

    char *argv[] = {"filename", "-v", "-y", "-x"};
    ov_reset_getopt();
    testrun(NULL == ov_config_path_from_command_line(1, argv));

    ov_reset_getopt();
    testrun(VERSION_REQUEST_ONLY == ov_config_path_from_command_line(2, argv));
    ov_reset_getopt();
    testrun(VERSION_REQUEST_ONLY == ov_config_path_from_command_line(3, argv));
    ov_reset_getopt();
    testrun(VERSION_REQUEST_ONLY == ov_config_path_from_command_line(4, argv));

    argv[1] = "-c";
    argv[2] = path;

    ov_reset_getopt();
    const char *p = ov_config_path_from_command_line(3, argv);
    testrun(p == path);

    /* An unknown option was skipped: the program ran with its default
     * config. Now the command line is refused. */

    ov_reset_getopt();
    testrun(OV_CONFIG_ARGS_INVALID ==
            ov_config_path_from_command_line(4, argv));

    char *typo[] = {"filename", "-C", path};
    ov_reset_getopt();
    testrun(OV_CONFIG_ARGS_INVALID ==
            ov_config_path_from_command_line(3, typo));

    // -c without its path
    char *no_path[] = {"filename", "-c"};
    ov_reset_getopt();
    testrun(OV_CONFIG_ARGS_INVALID ==
            ov_config_path_from_command_line(2, no_path));

    // the path without -c
    char *positional[] = {"filename", path};
    ov_reset_getopt();
    testrun(OV_CONFIG_ARGS_INVALID ==
            ov_config_path_from_command_line(2, positional));

    // which is never loaded
    testrun(NULL == ov_config_load(OV_CONFIG_ARGS_INVALID));
    testrun(NULL == ov_config_load(VERSION_REQUEST_ONLY));

    ov_reset_getopt();
    testrun(NULL == ov_config_from_command_line(3, typo));

    // -c given twice: the last one counts
    char *twice[] = {"filename", "-c", "a", "-c", path};
    ov_reset_getopt();
    testrun(path == ov_config_path_from_command_line(5, twice));

    // again without a reset: it resets getopt itself
    testrun(path == ov_config_path_from_command_line(5, twice));
    testrun(path == ov_config_path_from_command_line(3, argv));
    testrun(OV_CONFIG_ARGS_INVALID ==
            ov_config_path_from_command_line(3, typo));
    testrun(path == ov_config_path_from_command_line(3, argv));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_config_from_command_line(void) {

    /* Only patholocial cases are checked here,
     * see ov_config_load_test for remainder of tests */

    /* Critical string with special meaning - must NOT be loaded */

    /* The file has to be named like the string, relative to the working
     * directory. It is created within a directory of its own: in the
     * directory the test was started from, a file left behind by a run
     * which was interrupted (or one of a test running at the same time)
     * made this test fail from then on. */

    char cwd[PATH_MAX] = {0};
    testrun(NULL != getcwd(cwd, sizeof(cwd)));

    char dir[] = "/tmp/ov_config_test_dir_XXXXXX";
    testrun(NULL != mkdtemp(dir));
    testrun(0 == chdir(dir));

    bool created = create_dummy_config_file(VERSION_REQUEST_ONLY);

    if (!created) {
        testrun(0 == chdir(cwd));
        rmdir(dir);
    }

    testrun(created);

    char *argv[] = {"filename", "-v"};

    optind = 0;
    optarg = 0;

    /* this sequence of commands grants removal of test file */

    ov_value *loaded = ov_config_from_command_line(2, argv);

    if (0 != unlink(VERSION_REQUEST_ONLY)) {
        testrun_log_error("Could not remove file %s", VERSION_REQUEST_ONLY);
    }

    int back = chdir(cwd);
    int removed = rmdir(dir);

    testrun(0 == back);
    testrun(0 == removed);
    testrun(0 == loaded);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *json_from_str(char const *str) {
    return ov_value_json_parse(str, strlen(str), ov_value_config_default(), NULL);
}

/*----------------------------------------------------------------------------*/

static int test_ov_config_double_or_default(void) {

    testrun(3 == ov_config_double_or_default(0, "/o", 3));

    ov_value *jval = json_from_str("{\"o\": 1, \"p\": -1, \"q\":1.12}");

    testrun(1.0 == ov_config_double_or_default(jval, "o", 3));
    testrun(-1.0 == ov_config_double_or_default(jval, "p", 3));
    testrun(1.12 == ov_config_double_or_default(jval, "q", 3));
    testrun(3 == ov_config_double_or_default(jval, "r", 3));

    jval = ov_value_free(jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_config_u32_or_default(void) {

    testrun(3 == ov_config_u32_or_default(0, "/o", 3));

    ov_value *jval = json_from_str("{\"o\": 1, \"p\": -1, \"q\":1.12}");

    testrun(1 == ov_config_u32_or_default(jval, "o", 3));
    testrun(3 == ov_config_u32_or_default(jval, "p", 3));
    testrun(3 == ov_config_u32_or_default(jval, "q", 3));
    testrun(3 == ov_config_u32_or_default(jval, "r", 3));

    jval = ov_value_free(jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_config_u64_or_default(void) {

    testrun(3 == ov_config_u64_or_default(0, "/o", 3));

    ov_value *jval = json_from_str("{\"o\": 1, \"p\": -1, \"q\":1.12}");

    testrun(1 == ov_config_u32_or_default(jval, "o", 3));
    testrun(3 == ov_config_u32_or_default(jval, "p", 3));
    testrun(3 == ov_config_u32_or_default(jval, "q", 3));
    testrun(3 == ov_config_u32_or_default(jval, "r", 3));

    jval = ov_value_free(jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_config_bool_or_default(void) {

    testrun(false == ov_config_bool_or_default(0, 0, false));
    testrun(true == ov_config_bool_or_default(0, 0, true));

    testrun(false == ov_config_bool_or_default(
                         0, "tralladi trallada - nicht da", false));
    testrun(true ==
            ov_config_bool_or_default(0, "tralladi trallada - nicht da", true));

    ov_value *jval = ov_value_object();
    testrun(0 != jval);

    testrun(false == ov_config_bool_or_default(jval, 0, false));
    testrun(true == ov_config_bool_or_default(jval, 0, true));

    testrun(false == ov_config_bool_or_default(
                         jval, "tralladi trallada - nicht da", false));
    testrun(true == ov_config_bool_or_default(
                        jval, "tralladi trallada - nicht da", true));

    testrun(ov_value_object_set(jval, "wahr", ov_value_true()));
    testrun(ov_value_object_set(jval, "falsch", ov_value_false()));
    testrun(ov_value_object_set(jval, "muell", ov_value_string("muellme")));

    testrun(false == ov_config_bool_or_default(jval, 0, false));
    testrun(true == ov_config_bool_or_default(jval, 0, true));

    testrun(false == ov_config_bool_or_default(
                         jval, "tralladi trallada - nicht da", false));
    testrun(true == ov_config_bool_or_default(
                        jval, "tralladi trallada - nicht da", true));

    testrun(true == ov_config_bool_or_default(jval, "wahr", false));
    testrun(true == ov_config_bool_or_default(jval, "wahr", true));

    testrun(false == ov_config_bool_or_default(jval, "falsch", false));
    testrun(false == ov_config_bool_or_default(jval, "falsch", true));

    testrun(false == ov_config_bool_or_default(jval, "muell", false));
    testrun(true == ov_config_bool_or_default(jval, "muell", true));

    jval = ov_value_free(jval);
    testrun(0 == jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_config_limits(void) {

    /* 2^64 is no uint64_t: it passed the check of the range, as
     * UINT64_MAX is 2^64 as a double, and was converted. */

    ov_value *jval = json_from_str(
        "{\"a\": 18446744073709551616, \"b\": 1e30, \"c\": -0.5,"
        " \"d\": 9007199254740992, \"e\": \"12\", \"f\": 0,"
        " \"g\": 18446744073709549568}");

    testrun(jval);

    testrun(3 == ov_config_u64_or_default(jval, "a", 3));
    testrun(3 == ov_config_u64_or_default(jval, "b", 3));
    testrun(3 == ov_config_u64_or_default(jval, "c", 3));
    testrun(9007199254740992ULL == ov_config_u64_or_default(jval, "d", 3));
    testrun(3 == ov_config_u64_or_default(jval, "e", 3));
    testrun(0 == ov_config_u64_or_default(jval, "f", 3));
    // the largest double below 2^64
    testrun(18446744073709549568ULL == ov_config_u64_or_default(jval, "g", 3));
    testrun(3 == ov_config_u64_or_default(jval, "none", 3));

    jval = ov_value_free(jval);

    /* The name of an application is the name of a file in the config
     * directory. */

    testrun(0 != ov_config_default_config_file_for("ov_cc_vocs"));
    testrun(0 == ov_config_default_config_file_for("../../tmp/x"));
    testrun(0 == ov_config_default_config_file_for("a/b"));
    testrun(0 == ov_config_default_config_file_for("/etc/passwd"));
    testrun(0 == ov_config_default_config_file_for(""));
    testrun(0 == ov_config_default_config_file_for("."));
    testrun(0 == ov_config_default_config_file_for(".."));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_config_values(void) {

    /* The name of an application: up to 30 characters. */

    char name[40] = {0};
    memset(name, 'a', 30);

    const char *file = ov_config_default_config_file_for(name);
    testrun(0 != file);

    char expect[300] = {0};
    snprintf(expect, sizeof(expect), "%s/%s_config.json",
             OV_DEFAULT_CONFIG_DIRECTORY, name);
    testrun(0 == strcmp(expect, file));

    name[30] = 'a';
    testrun(0 == ov_config_default_config_file_for(name));

    memset(name, 'a', sizeof(name) - 1);
    testrun(0 == ov_config_default_config_file_for(name));

    // a name with dots is a name
    file = ov_config_default_config_file_for("...");
    testrun(0 != file);
    snprintf(expect, sizeof(expect), "%s/..._config.json",
             OV_DEFAULT_CONFIG_DIRECTORY);
    testrun(0 == strcmp(expect, file));

    /* Files which are not there, or no JSON. */

    testrun(NULL == ov_config_load("/tmp/ov_config_test_no_such_file.json"));
    testrun(NULL == ov_config_load("/tmp"));

    char tmp[] = "/tmp/ov_config_test_XXXXXX";
    int fd = mkstemp(tmp);
    testrun(-1 != fd);
    testrun(9 == write(fd, "{\"a\": 12}", 9));
    close(fd);
    testrun(0 == chmod(tmp, 0600));

    ov_value *value = ov_config_load(tmp);
    testrun(ov_value_is_object(value));
    testrun(12 == ov_value_get_number(ov_value_object_get(value, "a")));
    value = ov_value_free(value);

    // readable by anybody: used (warned only)
    testrun(0 == chmod(tmp, 0644));
    value = ov_config_load(tmp);
    testrun(ov_value_is_object(value));
    value = ov_value_free(value);

    // writable by anybody, whatever else is set
    testrun(0 == chmod(tmp, 0602));
    testrun(NULL == ov_config_load(tmp));

    // over the command line
    testrun(0 == chmod(tmp, 0600));

    char *argv[] = {"filename", "-c", tmp};
    ov_reset_getopt();
    value = ov_config_from_command_line(3, argv);
    testrun(ov_value_is_object(value));
    testrun(12 == ov_value_get_number(ov_value_object_get(value, "a")));
    value = ov_value_free(value);

    // no option at all: nothing to load
    ov_reset_getopt();
    testrun(NULL == ov_config_from_command_line(1, argv));

    char *invalid[] = {"filename", "-x", "-c", tmp};
    ov_reset_getopt();
    testrun(NULL == ov_config_from_command_line(4, invalid));

    ov_reset_getopt();
    testrun(NULL == ov_config_path_from_command_line(3, NULL));

    // no JSON
    fd = open(tmp, O_WRONLY | O_TRUNC);
    testrun(-1 != fd);
    testrun(5 == write(fd, "{\"a\":", 5));
    close(fd);

    testrun(NULL == ov_config_load(tmp));
    testrun(0 == unlink(tmp));

    /* Numbers. */

    ov_value *jval = json_from_str(
        "{\"max\": 4294967295, \"more\": 4294967296, \"zero\": 0,"
        " \"string\": \"12\", \"true\": true, \"null\": null,"
        " \"half\": 0.5, \"huge\": 1e30, \"neg\": -1e30,"
        " \"object\": {\"x\": 1}}");
    testrun(jval);

    testrun(UINT32_MAX == ov_config_u32_or_default(jval, "max", 3));
    testrun(3 == ov_config_u32_or_default(jval, "more", 3));
    testrun(0 == ov_config_u32_or_default(jval, "zero", 3));
    testrun(3 == ov_config_u32_or_default(jval, "string", 3));
    testrun(3 == ov_config_u32_or_default(jval, "true", 3));
    testrun(3 == ov_config_u32_or_default(jval, "null", 3));
    testrun(3 == ov_config_u32_or_default(jval, "half", 3));
    testrun(3 == ov_config_u32_or_default(jval, "huge", 3));
    testrun(3 == ov_config_u32_or_default(jval, "neg", 3));
    testrun(3 == ov_config_u32_or_default(jval, "object", 3));
    testrun(3 == ov_config_u32_or_default(jval, "none", 3));

    testrun(4294967295ULL == ov_config_u64_or_default(jval, "max", 3));
    testrun(4294967296ULL == ov_config_u64_or_default(jval, "more", 3));
    testrun(0 == ov_config_u64_or_default(jval, "zero", 3));
    testrun(3 == ov_config_u64_or_default(jval, "string", 3));
    testrun(3 == ov_config_u64_or_default(jval, "true", 3));
    testrun(3 == ov_config_u64_or_default(jval, "null", 3));
    testrun(3 == ov_config_u64_or_default(jval, "half", 3));
    testrun(3 == ov_config_u64_or_default(jval, "huge", 3));
    testrun(3 == ov_config_u64_or_default(jval, "neg", 3));
    testrun(3 == ov_config_u64_or_default(jval, "object", 3));

    testrun(4294967296.0 == ov_config_double_or_default(jval, "more", 3));
    testrun(0.5 == ov_config_double_or_default(jval, "half", 3));
    testrun(0 == ov_config_double_or_default(jval, "zero", 3));
    testrun(3 == ov_config_double_or_default(jval, "string", 3));
    testrun(3 == ov_config_double_or_default(jval, "true", 3));
    testrun(3 == ov_config_double_or_default(jval, "null", 3));
    testrun(3 == ov_config_double_or_default(jval, "object", 3));

    // values which are no number of JSON
    testrun(ov_value_object_set(jval, "nan", ov_value_double(NAN)));
    testrun(ov_value_object_set(jval, "inf", ov_value_double(INFINITY)));
    testrun(ov_value_object_set(jval, "ninf", ov_value_double(-INFINITY)));

    testrun(3 == ov_config_u64_or_default(jval, "nan", 3));
    testrun(3 == ov_config_u64_or_default(jval, "inf", 3));
    testrun(3 == ov_config_u64_or_default(jval, "ninf", 3));
    testrun(3 == ov_config_u32_or_default(jval, "nan", 3));
    testrun(3 == ov_config_u32_or_default(jval, "inf", 3));
    testrun(3 == ov_config_u32_or_default(jval, "ninf", 3));

    jval = ov_value_free(jval);

    /* A socket, with a pointer to it. */

    const ov_socket_configuration defaults = {
        .type = UDP, .host = "default", .port = 1};

    jval = json_from_str(
        "{\"a\": {\"socket\": {\"host\": \"10.0.0.1\", \"port\": 2000,"
        " \"type\": \"TCP\"}, \"bad\": {\"host\": \"10.0.0.1\","
        " \"port\": 70000, \"type\": \"TCP\"}, \"part\": {\"port\": 9}}}");
    testrun(jval);

    ov_socket_configuration socket =
        ov_config_socket_configuration_or_default(jval, "/a/socket", defaults);
    testrun(TCP == socket.type);
    testrun(2000 == socket.port);
    testrun(0 == strcmp("10.0.0.1", socket.host));

    // what is not set is the default
    socket =
        ov_config_socket_configuration_or_default(jval, "/a/part", defaults);
    testrun(UDP == socket.type);
    testrun(9 == socket.port);
    testrun(0 == strcmp("default", socket.host));

    // one item wrong, not there, no object, nothing at all
    socket = ov_config_socket_configuration_or_default(jval, "/a/bad", defaults);
    testrun(ov_socket_configuration_equals(defaults, socket));

    socket =
        ov_config_socket_configuration_or_default(jval, "/a/none", defaults);
    testrun(ov_socket_configuration_equals(defaults, socket));

    socket = ov_config_socket_configuration_or_default(jval, "/a/socket/port",
                                                       defaults);
    testrun(ov_socket_configuration_equals(defaults, socket));

    socket = ov_config_socket_configuration_or_default(NULL, "/a", defaults);
    testrun(ov_socket_configuration_equals(defaults, socket));

    jval = ov_value_free(jval);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_config_command_line_refused(void) {

    /* A command line which is not understood loads no config, not even
     * with a config given within it: the program does not run with a
     * config which was not meant. */

    char *path = OV_TEST_RESOURCE_DIR "JSON/json.ok1";

    char *typo[] = {"filename", "-C", path};
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(3, typo));

    char *more[] = {"filename", "-c", path, "-x"};
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(4, more));

    char *positional[] = {"filename", "-c", path, path};
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(4, positional));

    char *no_path[] = {"filename", "-c"};
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(2, no_path));

    // asked for the version only: no config, with or without one given
    char *version[] = {"filename", "-v", "-c", path};
    ov_reset_getopt();
    testrun(VERSION_REQUEST_ONLY ==
            ov_config_path_from_command_line(4, version));
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(4, version));
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(2, version));

    // no arguments at all: no config
    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(0, 0));

    ov_reset_getopt();
    testrun(0 == ov_config_from_command_line(1, typo));

    // the same config, asked for as it is to be
    char *good[] = {"filename", "-c", path};
    ov_reset_getopt();
    ov_value *loaded = ov_config_from_command_line(3, good);
    testrun(ov_value_is_object(loaded));
    loaded = ov_value_free(loaded);

    ov_reset_getopt();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_config", test_ov_config_default_config_file_for,
            test_ov_config_load, test_ov_config_load_formats,
            test_ov_config_path_from_command_line,
            test_ov_config_from_command_line, test_ov_config_double_or_default,
            test_ov_config_u32_or_default, test_ov_config_u64_or_default,
            test_ov_config_bool_or_default,
            check_config_limits, check_config_values,
            check_config_command_line_refused);
