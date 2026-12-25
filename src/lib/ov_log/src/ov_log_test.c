/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "log_assert.h"
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>

/* While set, ov_log finds no descriptor left for a copy of an output */
static atomic_bool g_copy_fails = false;
#define OV_LOG_TEST_COPY_FAILS atomic_load(&g_copy_fails)

/* While g_hold_rotation is set, a rotation waits within its files (without
 * g_lock), g_in_rotation tells it is there */
static atomic_bool g_hold_rotation = false;
static atomic_bool g_in_rotation = false;

static void rotation_hook(void) {

    if (!atomic_load(&g_hold_rotation))
        return;

    atomic_store(&g_in_rotation, true);

    while (atomic_load(&g_hold_rotation))
        sched_yield();

    atomic_store(&g_in_rotation, false);
}

#define OV_LOG_TEST_ROTATION_FILES rotation_hook()

#include "ov_log.c"
#include <ov_arch/testrun.h>

#include <ctype.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <ftw.h>
#include <limits.h>
#include <sched.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>

/*----------------------------------------------------------------------------*/

static void lets_log_something(ov_log_level level) {

    ov_log_ng(level, __FILE__, __FUNCTION__, __LINE__, "LOGGED SOMETHIN");
}

/*****************************************************************************
                                    TEMP DIR
 ****************************************************************************/

static char g_temp_dir[PATH_MAX] = {0};
static char g_stdout_file[PATH_MAX] = {0};
static char g_stderr_file[PATH_MAX] = {0};
static char g_content_file[PATH_MAX] = {0};
static char g_rotate_file[PATH_MAX] = {0};

static bool init_tmp_dir(void) {
    char tmpl[] = "/tmp/ov_log_test_XXXXXX";
    char *dir = mkdtemp(tmpl);
    if (!dir)
        return false;
    snprintf(g_temp_dir, sizeof(g_temp_dir), "%s", dir);
    snprintf(g_stdout_file, sizeof(g_stdout_file), "%s/ov_log_test_stdout",
             g_temp_dir);
    snprintf(g_stderr_file, sizeof(g_stderr_file), "%s/ov_log_test_stderr",
             g_temp_dir);
    snprintf(g_content_file, sizeof(g_content_file), "%s/ov_log_test_content",
             g_temp_dir);
    snprintf(g_rotate_file, sizeof(g_rotate_file), "%s/ov_log_test_rotate",
             g_temp_dir);
    return true;
}

/*----------------------------------------------------------------------------*/

static int delete_node(char const *path, const struct stat *sb, int typeflag,
                       struct FTW *ftwbuf) {

    UNUSED(sb);
    UNUSED(typeflag);
    UNUSED(ftwbuf);

    int retval = remove(path);

    return retval;
}

/*----------------------------------------------------------------------------*/

static bool remove_tmp_dir(void) {

    struct stat statbuf = {0};
    errno = 0;

    char const *path = g_temp_dir;
    if (0 == path[0])
        return true;

    // no stat not existing
    if (0 != stat(path, &statbuf))
        return true;

    if (0 !=
        nftw(path, delete_node, FOPEN_MAX, FTW_DEPTH | FTW_MOUNT | FTW_PHYS)) {
        return false;
    }

    return true;
}

/*****************************************************************************
                                     Files
 ****************************************************************************/

static FILE *get_file_ptr(int fh) {

    FILE *f = fdopen(dup(fh), "w+");
    return f;
}

/*----------------------------------------------------------------------------*/

static bool file_empty(FILE *f) {

    long old_pos = ftell(f);
    LOG_ASSERT(0 <= old_pos);

    int retval = fseek(f, 0, SEEK_END);
    LOG_ASSERT(0 <= retval);

    bool is_empty = 0 == ftell(f);

    retval = fseek(f, old_pos, SEEK_SET);
    LOG_ASSERT(0 <= retval);

    return is_empty;
}

/*----------------------------------------------------------------------------*/

static bool file_clear(FILE *f) {

    int retval = fseek(f, 0, SEEK_SET);
    LOG_ASSERT(0 <= retval);
    return 0 == ftruncate(fileno(f), 0);
}

/*----------------------------------------------------------------------------*/

static int file_temp(void) {
    char template[PATH_MAX];
    snprintf(template, sizeof(template), "%s/ov_log_XXXXXX", g_temp_dir);
    return mkstemp(template);
}

/*****************************************************************************
                                     STDOUT
 ****************************************************************************/

#define STDOUT_FILE g_stdout_file

/*----------------------------------------------------------------------------*/

static bool stdout_redirect(void) {
    return stdout == freopen(STDOUT_FILE, "w+", stdout);
}

/*----------------------------------------------------------------------------*/

static bool stdout_empty(void) { return file_empty(stdout); }

/*----------------------------------------------------------------------------*/

static bool stdout_clear(void) { return file_clear(stdout); }

/*****************************************************************************
                                     STDERR
 ****************************************************************************/

#define STDERR_FILE g_stderr_file

static bool stderr_empty(void) { return file_empty(stderr); }

/*----------------------------------------------------------------------------*/

static bool stderr_clear(void) { return file_clear(stderr); }

/*----------------------------------------------------------------------------*/

static bool stderr_redirect(void) {
    return stderr == freopen(STDERR_FILE, "w+", stderr);
}

/*****************************************************************************
                                     Tests
 ****************************************************************************/

static int init(void) {

    init_tmp_dir();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log(void) {

    testrun(stdout_redirect());
    testrun(stdout_empty());
    testrun(stderr_redirect());
    testrun(stderr_empty());

    // Should log stdout, up to level info
    ov_log_error("ERROR");
    ov_log_warning("WARNING");
    ov_log_info("INFO");
    ov_log_debug("DEBUG");

    testrun(!stdout_empty());
    testrun(stdout_clear());
    testrun(stderr_empty());
    testrun(stderr_clear());

    ov_log_init();

    // Should stdout, up to level info
    ov_log_error("ERROR");
    ov_log_warning("WARNING");
    ov_log_info("INFO");
    ov_log_debug("DEBUG");

    testrun(!stdout_empty());
    testrun(stdout_clear());
    testrun(stderr_empty());
    testrun(stderr_clear());

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){
                          .use.systemd = false,
                          .filehandle = -1,
                      });

    // Should log nowhere
    ov_log_error("ERROR");
    ov_log_warning("WARNING");
    ov_log_info("INFO");
    ov_log_debug("DEBUG");

    testrun(stdout_empty());
    testrun(stderr_empty());

    int fh = file_temp();
    FILE *aaa = get_file_ptr(fh);
    testrun(0 != aaa);

    testrun(ov_log_set_output("aaa", 0, OV_LOG_DEBUG,
                              (ov_log_output){
                                  .filehandle = fh,
                              }));

    // Since we are in module 'ov_log_test.c', we should still log nowhere

    ov_log_error("ERROR");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));

    /* Now install an output handler for our own file -
     * `ov_log_test_c` file should receive our logs
     */

    fh = file_temp();
    FILE *ov_log_test_c = get_file_ptr(fh);
    testrun(0 != ov_log_test_c);

    testrun(ov_log_set_output("ov_log_test.c", 0, OV_LOG_WARNING,
                              (ov_log_output){
                                  .filehandle = fh,
                              }));

    ov_log_error("ERROR");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(!file_empty(ov_log_test_c));

    testrun(file_clear(ov_log_test_c));

    // Warning level should be logged as well

    ov_log_warning("WARNING");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(!file_empty(ov_log_test_c));

    testrun(file_clear(ov_log_test_c));

    // INFO should not logged since the highest level was set to WARNING

    ov_log_info("INFO");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(file_empty(ov_log_test_c));

    // DEBUG should not logged since the highest level was set to WARNING

    ov_log_debug("DEBUG");

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(file_empty(ov_log_test_c));

    // A function whose name has not been configured should log into
    // the output for our module
    lets_log_something(OV_LOG_ERR);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(!file_empty(ov_log_test_c));

    testrun(file_clear(ov_log_test_c));

    // Install handler for another function that does not log

    fh = file_temp();
    FILE *ov_log_test_c_not_our_func = get_file_ptr(fh);
    testrun(0 != ov_log_test_c_not_our_func);

    testrun(ov_log_set_output("ov_log_test.c", "not_our_func", OV_LOG_WARNING,
                              (ov_log_output){
                                  .filehandle = fh,
                              }));

    // Function should still log into our module log
    lets_log_something(OV_LOG_ERR);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(!file_empty(ov_log_test_c));
    testrun(file_empty(ov_log_test_c_not_our_func));

    testrun(file_clear(ov_log_test_c));

    // Install handler for lets_log_something

    fh = file_temp();
    FILE *ov_log_test_c_lets_log_something = get_file_ptr(fh);
    testrun(0 != ov_log_test_c_lets_log_something);

    testrun(ov_log_set_output("ov_log_test.c", "lets_log_something",
                              OV_LOG_WARNING,
                              (ov_log_output){
                                  .filehandle = fh,
                              }));

    lets_log_something(OV_LOG_ERR);

    testrun(stdout_empty());
    testrun(stderr_empty());
    testrun(file_empty(aaa));
    testrun(file_empty(ov_log_test_c));
    testrun(file_empty(ov_log_test_c_not_our_func));
    testrun(!file_empty(ov_log_test_c_lets_log_something));

    testrun(file_clear(ov_log_test_c_lets_log_something));

    /*************************************************************************
                                   Tear down
     ************************************************************************/

    fclose(aaa);
    aaa = 0;
    fclose(ov_log_test_c);
    ov_log_test_c = 0;
    fclose(ov_log_test_c_not_our_func);
    ov_log_test_c_not_our_func = 0;
    fclose(ov_log_test_c_lets_log_something);
    ov_log_test_c_lets_log_something = 0;

    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_level_from_string(void) {

    testrun(OV_LOG_INVALID == ov_log_level_from_string(0));
    testrun(OV_LOG_INVALID == ov_log_level_from_string("Drugstore from Hell"));

    testrun(OV_LOG_EMERG == ov_log_level_from_string("emergency"));
    testrun(OV_LOG_ALERT == ov_log_level_from_string("alert"));
    testrun(OV_LOG_CRIT == ov_log_level_from_string("critical"));
    testrun(OV_LOG_ERR == ov_log_level_from_string("error"));
    testrun(OV_LOG_WARNING == ov_log_level_from_string("warning"));
    testrun(OV_LOG_NOTICE == ov_log_level_from_string("notice"));
    testrun(OV_LOG_INFO == ov_log_level_from_string("info"));
    testrun(OV_LOG_DEBUG == ov_log_level_from_string("debug"));
    testrun(OV_LOG_DEV == ov_log_level_from_string("dev"));
    testrun(OV_LOG_INVALID == ov_log_level_from_string("invalid"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_level_to_string(void) {

    testrun(0 == strcmp("emergency", ov_log_level_to_string(OV_LOG_EMERG)));
    testrun(0 == strcmp("alert", ov_log_level_to_string(OV_LOG_ALERT)));
    testrun(0 == strcmp("critical", ov_log_level_to_string(OV_LOG_CRIT)));
    testrun(0 == strcmp("error", ov_log_level_to_string(OV_LOG_ERR)));
    testrun(0 == strcmp("warning", ov_log_level_to_string(OV_LOG_WARNING)));
    testrun(0 == strcmp("notice", ov_log_level_to_string(OV_LOG_NOTICE)));
    testrun(0 == strcmp("info", ov_log_level_to_string(OV_LOG_INFO)));
    testrun(0 == strcmp("debug", ov_log_level_to_string(OV_LOG_DEBUG)));
    testrun(0 == strcmp("dev", ov_log_level_to_string(OV_LOG_DEV)));
    testrun(0 == strcmp("invalid", ov_log_level_to_string(OV_LOG_INVALID)));

    testrun(0 == ov_log_level_to_string(-1));
    testrun(0 == ov_log_level_to_string(UINT16_MAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*****************************************************************************
                              Content of log files
 ****************************************************************************/

/* The content of a file as string, to be freed */
static char *file_content(char const *path) {

    FILE *f = fopen(path, "r");
    if (0 == f)
        return 0;

    char *content = calloc(1, 4 * 1024 * 1024);
    size_t bytes = fread(content, 1, 4 * 1024 * 1024 - 1, f);
    content[bytes] = 0;

    fclose(f);
    return content;
}

/*----------------------------------------------------------------------------*/

static size_t count_of(char const *content, char const *string) {

    size_t count = 0;

    for (char const *p = strstr(content, string); 0 != p;
         p = strstr(p + 1, string))
        count++;

    return count;
}

/*----------------------------------------------------------------------------*/

static int log_file_open(char const *path) {

    unlink(path);
    return open(path, O_WRONLY | O_CREAT | O_APPEND, S_IRUSR | S_IWUSR);
}

/*----------------------------------------------------------------------------*/

/* 2026-12-05T05:15:08.562983518Z, returns the char behind it */
static char const *check_timestamp(char const *str) {

    char const *pattern = "dddd-dd-ddTdd:dd:dd.dddddddddZ";

    for (size_t i = 0; 0 != pattern[i]; i++) {

        if ('d' == pattern[i]) {
            if ((str[i] < '0') || (str[i] > '9'))
                return 0;
        } else if (str[i] != pattern[i]) {
            return 0;
        }
    }

    return str + strlen(pattern);
}

/*----------------------------------------------------------------------------*/

#define CONTENT_FILE g_content_file

static int test_text_format(void) {

    int fh = log_file_open(CONTENT_FILE);
    testrun(0 < fh);

    ov_log_init();
    testrun(1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = fh}));

    /* The fraction of the time has all of its digits. Without the leading
     * zeros 12345678 ns were 123 ms: within 2000 messages there is some
     * time with a zero in front, whatever the clock is. */

    for (size_t i = 0; i < 2000; i++)
        ov_log_info("time %zu", i);

    char *content = file_content(CONTENT_FILE);
    testrun(0 != content);

    size_t lines = 0;

    for (char const *line = content; 0 != *line;) {

        char const *rest = check_timestamp(line);
        testrun(0 != rest);
        testrun(rest == strstr(rest, " [info] - "));

        char const *end = strchr(line, '\n');
        testrun(0 != end);

        line = end + 1;
        lines++;
    }

    testrun(2000 == lines);
    free(content);

    testrun(0 == ftruncate(fh, 0));

    /* Content of a message is not able to start a log entry: each line
     * after the first one starts with a tab, control characters are
     * printed. Line breaks at the end of a message are dropped. */

    ov_log_info("user %s logged in",
                "x\n2026-01-01T00:00:00.000000000Z [error] - forged");
    ov_log_info("bell \a escape \x1b[31m cr \r tab \t del \x7f");
    ov_log_info("end of line\n");
    ov_log_info("more of them\r\n\n\n");
    ov_log_info("%s", "");
    ov_log_info("utf8 t\xc3\xb6pfer");

    content = file_content(CONTENT_FILE);
    testrun(0 != content);

    testrun(6 == count_of(content, " [info] - "));
    testrun(0 == count_of(content, "\n2026-01-01"));
    testrun(1 == count_of(content, "user x\n\t2026-01-01T00:00:00.000000000Z "
                                   "[error] - forged logged in\n"));
    testrun(1 == count_of(content, "bell \\x07 escape \\x1B[31m cr \\x0D tab "
                                   "\t del \\x7F\n"));
    testrun(1 == count_of(content, "): end of line\n"));
    testrun(1 == count_of(content, "): more of them\n"));
    testrun(1 == count_of(content, "): \n"));
    testrun(1 == count_of(content, "utf8 t\xc3\xb6pfer\n"));

    // nothing but the 6 entries and the one line which is continued
    testrun(7 == count_of(content, "\n"));

    free(content);
    testrun(0 == ftruncate(fh, 0));

    /* A message which is too long is cut and marked */

    char *big = calloc(1, 3 * MESSAGE_MAX_CHARS);
    memset(big, 'x', 3 * MESSAGE_MAX_CHARS - 1);

    testrun(ov_log_ng(OV_LOG_INFO, "file.c", "func", 1, "%s", big));

    // cut within UTF-8: no part of a character is left
    memset(big, 0, 3 * MESSAGE_MAX_CHARS);
    memset(big, 'x', MESSAGE_MAX_CHARS - 1);
    strcat(big, "\xc3\xb6\xc3\xb6");

    testrun(ov_log_ng(OV_LOG_INFO, "file.c", "func", 2, "%s", big));

    // exactly the maximum
    memset(big, 0, 3 * MESSAGE_MAX_CHARS);
    memset(big, 'y', MESSAGE_MAX_CHARS);

    testrun(ov_log_ng(OV_LOG_INFO, "file.c", "func", 3, "%s", big));
    free(big);

    content = file_content(CONTENT_FILE);
    testrun(0 != content);

    testrun(3 == count_of(content, "\n"));
    testrun(2 == count_of(content, TRUNCATED_MARK "\n"));
    testrun(2 == count_of(content, "x" TRUNCATED_MARK "\n"));
    testrun(0 == count_of(content, "\xc3" TRUNCATED_MARK));
    testrun(1 == count_of(content, "yyy\n"));
    testrun(strlen(content) < 3 * (MESSAGE_MAX_CHARS + 200));

    free(content);

    // no level, no file, no format
    testrun(0 == ftruncate(fh, 0));

    testrun(!ov_log_ng(OV_LOG_INVALID, "file.c", "func", 1, "x"));
    testrun(!ov_log_ng(-1, "file.c", "func", 1, "x"));
    testrun(!ov_log_ng(1000, "file.c", "func", 1, "x"));
    testrun(!ov_log_ng(OV_LOG_ERR, 0, "func", 1, "x"));
    testrun(!ov_log_ng(OV_LOG_ERR, "file.c", "func", 1, 0));

    // no function is fine
    testrun(ov_log_ng(OV_LOG_ERR, "file.c", 0, 1, "x"));

    content = file_content(CONTENT_FILE);
    testrun(1 == count_of(content, "\n"));
    testrun(1 == count_of(content, "file.c:1 (UNKNOWN): x\n"));
    free(content);

    // the file handle comes back, to be closed by us
    testrun(fh == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));
    close(fh);

    ov_log_close();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Check one JSON string at str (behind its opening quote): nothing but
 * what is allowed within a JSON string. Returns the char behind the
 * closing quote, 0 on error. */
static char const *check_json_string(char const *str) {

    for (const unsigned char *c = (const unsigned char *)str; 0 != *c; c++) {

        if ('"' == *c)
            return (char const *)c + 1;

        if (*c < 0x20)
            return 0;

        if ('\\' != *c)
            continue;

        c++;

        if (0 != strchr("\"\\/bfnrt", *c))
            continue;

        if ('u' != *c)
            return 0;

        for (size_t i = 0; i < 4; i++) {
            c++;
            if (!isxdigit(*c))
                return 0;
        }
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* Check one log entry of the JSON format, returns what follows it */
static char const *check_json_entry(char const *str, char const *info) {

    char const *keys[] = {"\n{\n \"PRIO\" : ", ",\n \"TIME\" : \"",
                          ",\n \"FILE\" : \"", ",\n \"FUNC\" : \"",
                          ",\n \"LINE\" : ",   ",\n \"INFO\" : \""};

    for (size_t i = 0; i < 6; i++) {

        size_t length = strlen(keys[i]);

        if (0 != strncmp(str, keys[i], length))
            return 0;

        str += length;

        if ('"' == keys[i][length - 1]) {

            char const *start = str;
            str = check_json_string(str);

            if (0 == str)
                return 0;

            // the content of INFO as expected
            if ((5 == i) && (0 != info) &&
                ((strlen(info) != (size_t)(str - start - 1)) ||
                 (0 != strncmp(start, info, strlen(info)))))
                return 0;

        } else {

            if (!isdigit((unsigned char)*str))
                return 0;

            while (isdigit((unsigned char)*str))
                str++;
        }
    }

    if (0 != strncmp(str, "\n}\n", 3))
        return 0;

    return str + 3;
}

/*----------------------------------------------------------------------------*/

static int test_json_format(void) {

    int fh = log_file_open(CONTENT_FILE);
    testrun(0 < fh);

    ov_log_init();
    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh, .format = OV_LOG_JSON});

    /* Whatever is logged, the output is JSON: a quote within a message
     * ended the string, a line break is no part of a string. */

    struct {
        char const *message;
        char const *json;
    } cases[] = {
        {"plain", "plain"},
        {"quote \" in it", "quote \\\" in it"},
        {"backslash \\ in it", "backslash \\\\ in it"},
        {"line\nbreak", "line\\nbreak"},
        {"cr\rtab\t", "cr\\rtab\\t"},
        {"control \x01 \x1f \x7f", "control \\u0001 \\u001f \\u007f"},
        {"\",\n \"PRIO\" : 0, \"x\" : \"", "\\\",\\n \\\"PRIO\\\" : 0, "
                                           "\\\"x\\\" : \\\""},
        {"utf8 t\xc3\xb6pfer \xe2\x82\xac \xf0\x9f\x98\x80",
         "utf8 t\xc3\xb6pfer \xe2\x82\xac \xf0\x9f\x98\x80"},
        // no UTF-8: a lone continuation byte, a sequence which ends, an
        // overlong one, a surrogate
        {"bad \x80 x", "bad \\ufffd x"},
        {"bad \xc3", "bad \\ufffd"},
        {"bad \xc0\xaf x", "bad \\ufffd\\ufffd x"},
        {"bad \xed\xa0\x80 x", "bad \\ufffd\\ufffd\\ufffd x"},
        {"", ""},
    };

    size_t number = sizeof(cases) / sizeof(cases[0]);

    for (size_t i = 0; i < number; i++)
        testrun(ov_log_ng(OV_LOG_INFO, "file.c", "func", i, "%s",
                          cases[i].message));

    // file and function are strings as well
    testrun(ov_log_ng(OV_LOG_INFO, "fi\"le.c", "fu\nnc", 1, "x"));

    char *content = file_content(CONTENT_FILE);
    testrun(0 != content);

    char const *entry = content;

    for (size_t i = 0; i < number; i++) {

        entry = check_json_entry(entry, cases[i].json);
        testrun(0 != entry);
    }

    testrun(0 != strstr(entry, "\"FILE\" : \"fi\\\"le.c\""));
    testrun(0 != strstr(entry, "\"FUNC\" : \"fu\\nnc\""));

    entry = check_json_entry(entry, "x");
    testrun(0 != entry);
    testrun(0 == *entry);

    free(content);

    testrun(fh == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));
    close(fh);

    ov_log_close();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define ROTATE_FILE g_rotate_file

static bool file_exists(char const *path) {

    struct stat sb = {0};
    return 0 == stat(path, &sb);
}

/*----------------------------------------------------------------------------*/

static void remove_rotated_files(void) {

    unlink(ROTATE_FILE);

    for (size_t i = 1; i < OV_LOG_ROTATE_MAX_FILES; i++) {

        char path[PATH_MAX] = {0};
        snprintf(path, sizeof(path), "%s.%03zu", ROTATE_FILE, i);

        if (0 != unlink(path))
            break;
    }
}

/*----------------------------------------------------------------------------*/

static size_t lines_of(char const *path) {

    char *content = file_content(path);
    if (0 == content)
        return 0;

    size_t lines = count_of(content, "\n");
    free(content);
    return lines;
}

/*----------------------------------------------------------------------------*/

/* A descriptor which does not block takes whole records, or none of them */
static int check_write_rest(void) {

    int p[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(0 == fcntl(p[1], F_SETFL, O_NONBLOCK));

    static char big[1 << 20];
    memset(big, 'x', sizeof(big));

    // begun, and nobody reads: given up after a while
    testrun(!write_all(p[1], big, sizeof(big)));

    // not begun: at once
    struct timespec start = {0};
    struct timespec end = {0};
    testrun(0 == clock_gettime(CLOCK_MONOTONIC, &start));
    testrun(!write_all(p[1], big, sizeof(big)));
    testrun(0 == clock_gettime(CLOCK_MONOTONIC, &end));
    testrun(WRITE_REST_MSEC / 2 > (end.tv_sec - start.tv_sec) * 1000 +
                                      (end.tv_nsec - start.tv_nsec) / 1000000);

    /* Read again: the next record starts a new line, not within the one which
     * was cut, and the ones after it follow as usual */
    static char seen[sizeof(big)];
    testrun(0 == fcntl(p[0], F_SETFL, O_NONBLOCK));
    while (0 < read(p[0], seen, sizeof(seen))) {
    }

    testrun(write_all(p[1], "one\n", 4));
    testrun(write_all(p[1], "two\n", 4));
    memset(seen, 0, 16);
    testrun(9 == read(p[0], seen, 15));
    testrun(0 == strcmp("\none\ntwo\n", seen));

    close(p[0]);
    close(p[1]);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static atomic_bool g_signalled = false;

static void on_signal(int signum) {

    UNUSED(signum);
    atomic_store(&g_signalled, true);
}

struct slow_reader {

    int fd;
    pthread_t writer;
    size_t bytes;
};

/* Signals the writer once the pipe is full, and reads then. (No time is waited:
 * of a process which is slowed down 1 ms is 100 ms) */
static void *read_after_signal(void *arg) {

    static char seen[1 << 16];
    struct slow_reader *self = arg;

    for (int before = 0, now = 0, same = 0; same < 1000; before = now) {
        if (0 != ioctl(self->fd, FIONREAD, &now)) break;
        same = ((0 < now) && (before == now)) ? same + 1 : 0;
        sched_yield();
    }

    pthread_kill(self->writer, SIGALRM);
    while (!atomic_load(&g_signalled))
        sched_yield();

    for (ssize_t n = 0; 0 < (n = read(self->fd, seen, sizeof(seen)));)
        self->bytes += (size_t)n;

    return NULL;
}

/* @returns whether all was written, with a signal in between */
static bool write_with_signal(void) {

    static char big[200000];
    memset(big, 'x', sizeof(big));

    int p[2] = {-1, -1};
    if ((0 != pipe(p)) || (0 != fcntl(p[1], F_SETFL, O_NONBLOCK)))
        return false;

    atomic_store(&g_signalled, false);

    struct slow_reader reader = {.fd = p[0], .writer = pthread_self()};
    pthread_t thread;
    if (0 != pthread_create(&thread, NULL, read_after_signal, &reader))
        return false;

    const bool written = write_all(p[1], big, sizeof(big));
    close(p[1]);
    pthread_join(thread, NULL);
    close(p[0]);

    return written && (sizeof(big) == reader.bytes);
}

/*----------------------------------------------------------------------------*/

/* A signal while a slow reader is waited for (as of a child which ended) cuts
 * no record */
static int check_write_rest_signal(void) {

    struct sigaction action = {.sa_handler = on_signal};
    struct sigaction former = {0};
    sigemptyset(&action.sa_mask);
    testrun(0 == sigaction(SIGALRM, &action, &former));

    // more than one: the signal may have been there before the wait, and on a
    // busy host the reader may be too late
    size_t written = 0;
    for (size_t i = 0; (i < 20) && (written < 5); i++)
        if (write_with_signal()) written++;

    // a pipe of a later test may look like one whose reader was too late
    for (size_t i = 0; i < CUT_MAX; i++)
        if (0 != atomic_exchange(&g_cut[i], 0))
            atomic_fetch_sub(&g_cut_count, 1);
    testrun(0 == atomic_load(&g_cut_count));

    testrun(0 == sigaction(SIGALRM, &former, NULL));
    testrun(5 == written);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_rotation(void) {

    ov_log_init();
    remove_rotated_files();

    // (1) 10 messages per file, 3 files

    int fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE});

    for (size_t i = 0; i < 35; i++)
        ov_log_info("message %zu", i);

    char rot1[PATH_MAX], rot2[PATH_MAX], rot3[PATH_MAX];
    snprintf(rot1, sizeof(rot1), "%s.001", ROTATE_FILE);
    snprintf(rot2, sizeof(rot2), "%s.002", ROTATE_FILE);
    snprintf(rot3, sizeof(rot3), "%s.003", ROTATE_FILE);

    testrun(5 == lines_of(ROTATE_FILE));
    testrun(10 == lines_of(rot1));
    testrun(10 == lines_of(rot2));
    testrun(!file_exists(rot3));

    /* The file handle in use was opened by the rotation: it is not ours,
     * closed by the log and not returned. */

    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));

    remove_rotated_files();

    // (2) 0 files and too many files: the next number which is one.
    //     Nothing was rotated, the file grew without limit.

    fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 0,
                                      .log_rotation.path = ROTATE_FILE});

    testrun(1 == g_default_output.output.log_rotation.max_num_files);

    for (size_t i = 0; i < 35; i++)
        ov_log_info("message %zu", i);

    testrun(5 == lines_of(ROTATE_FILE));
    testrun(!file_exists(rot1));

    testrun(-1 == ov_log_set_output(
                      0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = 1,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 100000,
                                      .log_rotation.path = ROTATE_FILE}));

    testrun(OV_LOG_ROTATE_MAX_FILES ==
            g_default_output.output.log_rotation.max_num_files);

    remove_rotated_files();

    // (3) 0 messages per file is no rotation (it was one with each message)

    fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 0,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE});

    testrun(0 == g_default_output.output.log_rotation.path);

    for (size_t i = 0; i < 35; i++)
        ov_log_info("message %zu", i);

    testrun(35 == lines_of(ROTATE_FILE));
    testrun(!file_exists(rot1));

    testrun(fh == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));
    close(fh);
    remove_rotated_files();

    // (4) the new file cannot be opened: the log goes on with the file it
    //     has. Its file handle was closed, and nothing was logged any more.

    char gone_dir[PATH_MAX], gone[PATH_MAX];
    snprintf(gone_dir, sizeof(gone_dir), "%s/gone", g_temp_dir);
    snprintf(gone, sizeof(gone), "%s/log", gone_dir);

    testrun(0 == mkdir(gone_dir, S_IRWXU));

    fh = log_file_open(gone);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = gone});

    // keep the file to read it, drop its directory
    int keep = open(gone, O_RDONLY);
    testrun(0 < keep);
    testrun(0 == unlink(gone));
    testrun(0 == rmdir(gone_dir));

    for (size_t i = 0; i < 35; i++)
        testrun(ov_log_ng(OV_LOG_INFO, "file.c", "func", i, "message %zu", i));

    testrun(fh == g_default_output.output.filehandle);

    char buffer[8192] = {0};
    ssize_t bytes = read(keep, buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    testrun(35 == count_of(buffer, "\n"));
    close(keep);

    // (the complaints about the file went to stderr)
    testrun(!stderr_empty());
    testrun(stderr_clear());

    testrun(fh == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));
    close(fh);

    /* (4b) the same while there are older files: they are kept, however often
     *      it is tried. Each attempt renamed them, and deleted the oldest. */

    if (0 != geteuid()) {
        char ro_dir[PATH_MAX], ro_log[PATH_MAX], ro1[PATH_MAX], ro2[PATH_MAX];
        snprintf(ro_dir, sizeof(ro_dir), "%s/ro_rot", g_temp_dir);
        snprintf(ro_log, sizeof(ro_log), "%s/log", ro_dir);
        snprintf(ro1, sizeof(ro1), "%s.001", ro_log);
        snprintf(ro2, sizeof(ro2), "%s.002", ro_log);

        testrun(0 == mkdir(ro_dir, S_IRWXU));

        fh = log_file_open(ro_log);
        testrun(0 < fh);

        ov_log_set_output(0, 0, OV_LOG_INFO,
                          (ov_log_output){.filehandle = fh,
                                          .log_rotation.messages_per_file = 10,
                                          .log_rotation.max_num_files = 3,
                                          .log_rotation.path = ro_log});

        for (size_t i = 0; i < 25; i++)
            ov_log_info("message %zu", i);

        /* Make directory non-writable so mkstemp() fails */
        testrun(0 == chmod(ro_dir, S_IRUSR | S_IXUSR));

        for (size_t i = 0; i < 100; i++)
            ov_log_info("message %zu", i);

        testrun(105 == lines_of(ro_log));
        testrun(10 == lines_of(ro1));
        testrun(10 == lines_of(ro2));
        testrun(!stderr_empty());
        testrun(stderr_clear());

        // and rotated once it is possible
        testrun(0 == chmod(ro_dir, S_IRWXU));

        for (size_t i = 0; i < 10; i++)
            ov_log_info("message %zu", i);

        testrun(10 > lines_of(ro_log));
        testrun(100 < lines_of(ro1));
        testrun(10 == lines_of(ro2));
        testrun(stderr_empty());

        testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                        (ov_log_output){.filehandle = 1}));

        unlink(ro_log);
        unlink(ro1);
        unlink(ro2);
        rmdir(ro_dir);
    }

    // (5) the log files are no programs

    remove_rotated_files();

    fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 1,
                                      .log_rotation.max_num_files = 2,
                                      .log_rotation.path = ROTATE_FILE});

    ov_log_info("rotate");

    struct stat sb = {0};
    testrun(0 == stat(ROTATE_FILE, &sb));
    testrun(0 == (sb.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH | S_IWOTH)));

    // not inherited by the processes started
    int flags = fcntl(g_default_output.output.filehandle, F_GETFD);
    testrun(-1 != flags);
    testrun(0 != (flags & FD_CLOEXEC));

    testrun(!ov_log_rotate_files(0, 3));
    testrun(!ov_log_rotate_files(ROTATE_FILE, 0));
    testrun(!ov_log_rotate_files(ROTATE_FILE, OV_LOG_ROTATE_MAX_FILES + 1));

    ov_log_close();
    remove_rotated_files();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_set_output_without_init(void) {

    ov_log_close();

    /* The output of a module was created and lost without ov_log_init,
     * there was no table to keep it in. */

    int fh = log_file_open(CONTENT_FILE);
    testrun(0 < fh);

    testrun(1 == ov_log_set_output("ov_log_test.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = fh}));

    ov_log_info("for the module");

    char *content = file_content(CONTENT_FILE);
    testrun(0 != content);
    testrun(1 == count_of(content, "for the module\n"));
    free(content);

    // and of a function of it
    char func_file[PATH_MAX];
    snprintf(func_file, sizeof(func_file), "%s.func", CONTENT_FILE);
    int fh_func = log_file_open(func_file);
    testrun(0 < fh_func);

    testrun(1 == ov_log_set_output("ov_log_test.c", __FUNCTION__, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = fh_func}));

    ov_log_info("for the function");

    content = file_content(func_file);
    testrun(0 != content);
    testrun(1 == count_of(content, "for the function\n"));
    free(content);

    // twice is fine
    testrun(ov_log_init());
    testrun(ov_log_init());

    ov_log_info("still there");

    content = file_content(func_file);
    testrun(1 == count_of(content, "still there\n"));
    free(content);

    // closes both files
    testrun(ov_log_close());
    testrun(-1 == fcntl(fh, F_GETFD));
    testrun(-1 == fcntl(fh_func, F_GETFD));

    unlink(func_file);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#define THREADS 8
#define MESSAGES_PER_THREAD 2000

static void *log_thread(void *arg) {

    size_t id = (size_t)arg;

    // errors: anything less is dropped while test_threads mutes the log
    for (size_t i = 0; i < MESSAGES_PER_THREAD; i++)
        ov_log_ng(OV_LOG_ERR, "file.c", "func", i, "thread %zu message %zu end",
                  id, i);

    return 0;
}

/*----------------------------------------------------------------------------*/

static void *fd_thread(void *arg) {

    /* Opens and closes files all the time: the number of a log file which
     * was closed by a rotation is the number of one of these files at
     * once. Whatever is written to them is counted. */

    atomic_bool *stop = arg;
    size_t *written = calloc(1, sizeof(size_t));

    while (!atomic_load(stop)) {

        int fds[2] = {-1, -1};

        if (0 != pipe(fds))
            continue;

        fcntl(fds[0], F_SETFL, O_NONBLOCK);
        sched_yield();

        char buffer[512];
        ssize_t bytes = read(fds[0], buffer, sizeof(buffer));
        if (0 < bytes)
            *written += bytes;

        close(fds[0]);
        close(fds[1]);
    }

    return written;
}

/*----------------------------------------------------------------------------*/

static int test_threads(void) {

    /* The log is used by all threads of a process. A rotation closed the
     * file handle some other thread was writing to. */

    ov_log_init();
    remove_rotated_files();

    int fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 50,
                                      .log_rotation.max_num_files = 999,
                                      .log_rotation.path = ROTATE_FILE});

    atomic_bool stop = false;

    pthread_t fd_thread_id;
    testrun(0 == pthread_create(&fd_thread_id, 0, fd_thread, &stop));

    pthread_t threads[THREADS];

    for (size_t i = 0; i < THREADS; i++)
        testrun(0 == pthread_create(&threads[i], 0, log_thread, (void *)i));

    // outputs are changed while the threads log
    for (size_t i = 0; i < 200; i++) {

        ov_log_set_output("other.c", "func", OV_LOG_DEBUG,
                          (ov_log_output){.filehandle = 1});
        ov_log_mute();
        ov_log_unmute();
    }

    for (size_t i = 0; i < THREADS; i++)
        testrun(0 == pthread_join(threads[i], 0));

    atomic_store(&stop, true);

    void *written = 0;
    testrun(0 == pthread_join(fd_thread_id, &written));
    testrun(0 != written);

    // nothing of the log within some other file
    testrun(0 == *(size_t *)written);
    free(written);

    // each message once, as a whole, 50 per file
    size_t total = 0;
    size_t files = 0;

    for (size_t i = 0; i < OV_LOG_ROTATE_MAX_FILES; i++) {

        char path[PATH_MAX] = {0};

        if (0 == i) {
            snprintf(path, sizeof(path), "%s", ROTATE_FILE);
        } else {
            snprintf(path, sizeof(path), "%s.%03zu", ROTATE_FILE, i);
        }

        char *content = file_content(path);
        if (0 == content)
            break;

        size_t lines = count_of(content, "\n");

        testrun(lines == count_of(content, " end\n"));
        testrun(lines == count_of(content, " [error] - file.c:"));
        testrun(lines <= 50);

        // (the newest file is the one which is not full)
        if (0 != i)
            testrun(50 == lines);

        total += lines;
        files++;

        free(content);
    }

    testrun(THREADS * MESSAGES_PER_THREAD == total);
    testrun(1 + THREADS * MESSAGES_PER_THREAD / 50 == files);

    ov_log_close();
    remove_rotated_files();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_hashtable(void) {

    log_hashtable *table = log_hashtable_create(0);
    testrun(0 == table);

    table = log_hashtable_create(4);
    testrun(0 != table);

    testrun(0 == log_hashtable_get(table, "a"));
    testrun(0 == log_hashtable_get(table, 0));
    testrun(0 == log_hashtable_get(0, "a"));

    /* More keys than buckets, and more than 256: the hash was 8 bit */

    static int values[1000];

    for (size_t i = 0; i < 1000; i++) {

        char key[32] = {0};
        snprintf(key, sizeof(key), "module_%zu.c", i);
        values[i] = (int)i;

        testrun(0 == log_hashtable_set(table, key, &values[i]));
    }

    for (size_t i = 0; i < 1000; i++) {

        char key[32] = {0};
        snprintf(key, sizeof(key), "module_%zu.c", i);

        testrun(&values[i] == log_hashtable_get(table, key));
    }

    // replaced, the old value comes back
    testrun(&values[5] == log_hashtable_set(table, "module_5.c", &values[6]));
    testrun(&values[6] == log_hashtable_get(table, "module_5.c"));

    testrun(0 == log_hashtable_free(table));
    testrun(0 == log_hashtable_free(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool helper_vng(ov_log_level lvl, char const *file, char const *fn,
                       size_t line, char const *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static bool helper_vng(ov_log_level lvl, char const *file, char const *fn,
                       size_t line, char const *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    bool ok = ov_log_vng(lvl, file, fn, line, fmt, ap);
    va_end(ap);
    return ok;
}

/* ThreadSanitizer cannot fork while another thread logs: its runtime takes
 * its own locks around fork() and within the intercepted calls of the
 * logging thread, and the test never came back from fork(). */
#if defined(__SANITIZE_THREAD__)
#define TEST_WITH_TSAN 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define TEST_WITH_TSAN 1
#endif
#endif

#ifndef TEST_WITH_TSAN

static void *fork_bg_logger(void *arg) {
    atomic_bool *stop = arg;
    while (!atomic_load(stop)) {
        ov_log_info("bg logging during fork");
    }
    return NULL;
}

#endif

static int test_hardening_and_features(void) {

    ov_log_init();

    int fh = log_file_open(CONTENT_FILE);
    testrun(0 < fh);
    ov_log_set_output(0, 0, OV_LOG_INFO, (ov_log_output){.filehandle = fh});

    /* 1. ov_log_is_muted() and argument validation while muted */
    testrun(!ov_log_is_muted());
    ov_log_mute();
    testrun(ov_log_is_muted());

    errno = EAGAIN;
    testrun(!ov_log_ng(OV_LOG_INFO, 0, "fn", 1, "x"));
    testrun(EAGAIN == errno);
    testrun(!ov_log_ng(OV_LOG_INFO, "f.c", "fn", 1, 0));
    testrun(EAGAIN == errno);
    testrun(!ov_log_ng(OV_LOG_INVALID, "f.c", "fn", 1, "x"));
    testrun(EAGAIN == errno);
    testrun(ov_log_ng(OV_LOG_INFO, "f.c", "fn", 1, "muted_suppressed"));
    testrun(ov_log_ng(OV_LOG_ERR, "f.c", "fn", 1, "muted_error_kept"));

    ov_log_unmute();
    testrun(!ov_log_is_muted());

    {
        char *muted_out = file_content(CONTENT_FILE);
        testrun(NULL != muted_out);
        testrun(NULL == strstr(muted_out, "muted_suppressed"));
        testrun(NULL != strstr(muted_out, "muted_error_kept"));
        free(muted_out);
    }

    /* 2. errno preservation across filtered, emitted, invalid, and failing calls */
    errno = EAGAIN;
    testrun(ov_log_debug("filtered debug"));
    testrun(EAGAIN == errno);

    errno = ENOENT;
    testrun(ov_log_info("emitted info"));
    testrun(ENOENT == errno);

    errno = EPERM;
    testrun(!ov_log_ng(OV_LOG_INVALID, "f.c", "fn", 1, "bad"));
    testrun(EPERM == errno);

    /* Closed FD forces write() to fail with EBADF, caller errno must survive */
    int bad_fd = dup(fh);
    testrun(0 < bad_fd);
    close(bad_fd);
    ov_log_set_output("badfd.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = bad_fd});
    errno = EINVAL;
    testrun(!ov_log_ng(OV_LOG_INFO, "badfd.c", "fn", 1, "will fail"));
    testrun(EINVAL == errno);

    /* 3. ov_log_vng + size_t line > INT_MAX + C1 control escape */
    const size_t big_line = (size_t)INT_MAX + 777ULL;
    testrun(helper_vng(OV_LOG_INFO, "v.c", "vfn", big_line,
                       "vng %s \xc2\x9b" "31m", "ok"));

    char *content = file_content(CONTENT_FILE);
    testrun(NULL != content);
    char needle[64];
    snprintf(needle, sizeof(needle), "v.c:%zu (vfn): vng ok \\xC2\\x9B31m\n",
             big_line);
    testrun(NULL != strstr(content, needle));
    free(content);

    /* 4. Lock-free g_max_level tracking across raise & lower */
    ov_log_set_output(0, 0, OV_LOG_ERR, (ov_log_output){.filehandle = fh});
    ov_log_set_output("badfd.c", 0, OV_LOG_ERR,
                      (ov_log_output){.filehandle = -1});
    testrun(OV_LOG_ERR == atomic_load(&g_max_level));

    ov_log_set_output("mod_hi.c", 0, OV_LOG_DEV,
                      (ov_log_output){.filehandle = -1});
    testrun(OV_LOG_DEV == atomic_load(&g_max_level));

    ov_log_set_output("mod_hi.c", 0, OV_LOG_WARNING,
                      (ov_log_output){.filehandle = -1});
    testrun(OV_LOG_WARNING == atomic_load(&g_max_level));

    /* 5. Empty rotation path ignored cleanly */
    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 1,
                                      .log_rotation.max_num_files = 2,
                                      .log_rotation.path = ""});
    testrun(!g_default_output.output.log_rotation.use);
    testrun(NULL == g_default_output.output.log_rotation.path);

    /* 6. O_NOFOLLOW + O_EXCL refusal in create_log_file() */
    char target[PATH_MAX], sym[PATH_MAX];
    snprintf(target, sizeof(target), "%s/target_file", g_temp_dir);
    snprintf(sym, sizeof(sym), "%s/symlink_log", g_temp_dir);
    int tf = open(target, O_WRONLY | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
    testrun(0 < tf);
    testrun(4 == write(tf, "keep", 4));
    close(tf);
    testrun(0 == symlink(target, sym));
    complaint out = {0};
    testrun(-1 == create_log_file(sym, &out));
    testrun(0 != out.text[0]);
    testrun(stderr_empty());
    /* Pre-existing regular file must not be clobbered either */
    memset(&out, 0, sizeof(out));
    testrun(-1 == create_log_file(target, &out));
    testrun(0 != out.text[0]);
    char *kept = file_content(target);
    testrun(0 != kept);
    testrun(0 == strcmp("keep", kept));
    free(kept);
    unlink(sym);
    unlink(target);

#ifndef TEST_WITH_TSAN

    /* 7. Fork-safety under active background logging (pthread_atfork) */
    atomic_bool stop = false;
    pthread_t bg;
    testrun(0 == pthread_create(&bg, NULL, fork_bg_logger, &stop));
    usleep(5000);

    int pipefd[2] = {-1, -1};
    testrun(0 == pipe(pipefd));
    pid_t pid = fork();
    testrun(pid >= 0);
    if (0 == pid) {
        close(pipefd[0]);
        ov_log_set_output(0, 0, OV_LOG_INFO,
                          (ov_log_output){.filehandle = pipefd[1]});
        bool ok = ov_log_info("child alive after fork");
        close(pipefd[1]);
        _exit(ok ? 0 : 1);
    }
    close(pipefd[1]);

    char child_buf[512] = {0};
    ssize_t cr = read(pipefd[0], child_buf, sizeof(child_buf) - 1);
    close(pipefd[0]);

    int status = 0;
    testrun(waitpid(pid, &status, 0) == pid);
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));
    testrun(cr > 0);
    testrun(NULL != strstr(child_buf, "child alive after fork"));

    atomic_store(&stop, true);
    testrun(0 == pthread_join(bg, NULL));

#endif

    ov_log_close();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_output_routing_and_ownership(void) {

    ov_log_close();
    testrun(ov_log_init());
    remove_rotated_files();

    /* 1. The small helpers */
    testrun(0 == strdup_if_not_empty(0));
    testrun(0 == strdup_if_not_empty(""));

    char *copy = strdup_if_not_empty("x");
    testrun(0 != copy);
    testrun(0 == strcmp("x", copy));
    free(copy);

    testrun(0 == ov_log_level_to_string((ov_log_level)-1));
    testrun(0 == ov_log_level_to_string((ov_log_level)(OV_LOG_INVALID + 1)));
    testrun(0 == strcmp("invalid", ov_log_level_to_string(OV_LOG_INVALID)));
    testrun(0 == strcmp("emergency", ov_log_level_to_string(OV_LOG_EMERG)));

    complaint out = {0};
    char empty_tmpl[] = "";
    testrun(-1 == create_log_file(0, &out));
    testrun(-1 == create_log_file(empty_tmpl, &out));
    testrun(stderr_empty());

    /* 2. Levels which are none: nothing is logged with them, and an output
     *    set with one of them gets the default level */
    int fh = log_file_open(CONTENT_FILE);
    testrun(0 < fh);
    testrun(1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = fh}));

    testrun(!ov_log_ng((ov_log_level)-1, "lvl.c", "fn", 1, "no level"));
    testrun(!ov_log_ng(OV_LOG_INVALID, "lvl.c", "fn", 1, "no level"));
    testrun(
        !ov_log_ng((ov_log_level)(OV_LOG_INVALID + 5), "lvl.c", "fn", 1, "x"));

    ov_log_set_output("lvl.c", 0, (ov_log_level)-1,
                      (ov_log_output){.filehandle = fh});

    module_output *mout =
        log_hashtable_get(g_default_output.func_outputs, "lvl.c");
    testrun(0 != mout);
    testrun(DEFAULT_LEVEL == mout->level);
    testrun(mout->configured);

    ov_log_set_output("lvl.c", 0, OV_LOG_ERR,
                      (ov_log_output){.filehandle = fh});
    testrun(OV_LOG_ERR == mout->level);

    ov_log_set_output("lvl.c", 0, OV_LOG_INVALID,
                      (ov_log_output){.filehandle = fh});
    testrun(DEFAULT_LEVEL == mout->level);

    ov_log_set_output("lvl.c", "fn", (ov_log_level)(OV_LOG_INVALID + 5),
                      (ov_log_output){.filehandle = fh});

    module_output *fout = log_hashtable_get(mout->func_outputs, "fn");
    testrun(0 != fout);
    testrun(DEFAULT_LEVEL == fout->level);
    testrun(DEFAULT_LEVEL == atomic_load(&g_max_level));

    char *content = file_content(CONTENT_FILE);
    testrun(0 != content);
    testrun(0 == count_of(content, "no level"));
    free(content);

    /* 3. Rotation needs a path and a number of messages. The number of
     *    files is kept within its limits. */
    ov_log_set_output("lvl.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 0,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE});
    testrun(!mout->output.log_rotation.use);
    testrun(0 == mout->output.log_rotation.path);

    ov_log_set_output("lvl.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 5,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ""});
    testrun(!mout->output.log_rotation.use);
    testrun(0 == mout->output.log_rotation.path);

    ov_log_set_output("lvl.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 5,
                                      .log_rotation.max_num_files = 0,
                                      .log_rotation.path = ROTATE_FILE});
    testrun(mout->output.log_rotation.use);
    testrun(0 != mout->output.log_rotation.path);
    testrun(ROTATE_FILE != mout->output.log_rotation.path);
    testrun(0 == strcmp(ROTATE_FILE, mout->output.log_rotation.path));
    testrun(1 == mout->output.log_rotation.max_num_files);

    ov_log_set_output(
        "lvl.c", 0, OV_LOG_INFO,
        (ov_log_output){.filehandle = fh,
                        .log_rotation.messages_per_file = 5,
                        .log_rotation.max_num_files =
                            OV_LOG_ROTATE_MAX_FILES + 1,
                        .log_rotation.path = ROTATE_FILE});
    testrun(OV_LOG_ROTATE_MAX_FILES == mout->output.log_rotation.max_num_files);

    ov_log_set_output(
        "lvl.c", 0, OV_LOG_INFO,
        (ov_log_output){.filehandle = fh,
                        .log_rotation.messages_per_file = 5,
                        .log_rotation.max_num_files = OV_LOG_ROTATE_MAX_FILES,
                        .log_rotation.path = ROTATE_FILE});
    testrun(OV_LOG_ROTATE_MAX_FILES == mout->output.log_rotation.max_num_files);

    // the path is given up with the next output
    ov_log_set_output("lvl.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh});
    testrun(!mout->output.log_rotation.use);
    testrun(0 == mout->output.log_rotation.path);

    /* 4. An output for one function only: the other functions of its module
     *    (and whatever comes without function) log as everybody else */
    char func_file[PATH_MAX];
    snprintf(func_file, sizeof(func_file), "%s.func", CONTENT_FILE);
    int fh_func = log_file_open(func_file);
    testrun(0 < fh_func);

    testrun(1 == ov_log_set_output("fn_only.c", "special", OV_LOG_DEV,
                                   (ov_log_output){.filehandle = fh_func}));
    testrun(OV_LOG_DEV == atomic_load(&g_max_level));

    module_output *container =
        log_hashtable_get(g_default_output.func_outputs, "fn_only.c");
    testrun(0 != container);
    testrun(!container->configured);

    testrun(output_for("fn_only.c", "special") != &g_default_output);
    testrun(output_for("fn_only.c", "other") == &g_default_output);
    testrun(output_for("fn_only.c", 0) == &g_default_output);
    testrun(output_for("/some/path/fn_only.c", 0) == &g_default_output);
    testrun(output_for("unknown.c", 0) == &g_default_output);

    testrun(ov_log_ng(OV_LOG_DEV, "fn_only.c", "special", 1, "dev special"));
    testrun(ov_log_ng(OV_LOG_DEV, "fn_only.c", "other", 2, "dev other"));
    testrun(ov_log_ng(OV_LOG_INFO, "fn_only.c", "other", 3, "info other"));
    testrun(ov_log_ng(OV_LOG_INFO, "fn_only.c", 0, 4, "info nobody"));
    testrun(ov_log_ng(OV_LOG_DEV, "fn_only.c", 0, 5, "dev nobody"));

    content = file_content(func_file);
    testrun(0 != content);
    testrun(1 == count_of(content, "fn_only.c:1 (special): dev special\n"));
    testrun(1 == count_of(content, "\n"));
    free(content);

    content = file_content(CONTENT_FILE);
    testrun(0 != content);
    testrun(1 == count_of(content, "fn_only.c:3 (other): info other\n"));
    testrun(1 == count_of(content, "fn_only.c:4 (UNKNOWN): info nobody\n"));
    testrun(0 == count_of(content, "dev "));
    testrun(2 == count_of(content, "\n"));
    free(content);

    // The module gets an output of its own: used by all but `special`
    char mod_file[PATH_MAX];
    snprintf(mod_file, sizeof(mod_file), "%s.mod", CONTENT_FILE);
    int fh_mod = log_file_open(mod_file);
    testrun(0 < fh_mod);

    testrun(1 == ov_log_set_output("fn_only.c", 0, OV_LOG_ERR,
                                   (ov_log_output){.filehandle = fh_mod}));
    testrun(container->configured);
    testrun(OV_LOG_DEV == atomic_load(&g_max_level));

    testrun(output_for("fn_only.c", 0) == container);
    testrun(output_for("fn_only.c", "other") == container);
    testrun(output_for("fn_only.c", "special") != container);

    testrun(ov_log_ng(OV_LOG_ERR, "fn_only.c", 0, 6, "err nobody"));
    testrun(ov_log_ng(OV_LOG_ERR, "fn_only.c", "other", 7, "err other"));
    testrun(ov_log_ng(OV_LOG_INFO, "fn_only.c", "other", 8, "info dropped"));
    testrun(ov_log_ng(OV_LOG_INFO, "fn_only.c", 0, 9, "info dropped"));
    testrun(ov_log_ng(OV_LOG_INFO, "fn_only.c", "special", 10, "info special"));

    content = file_content(mod_file);
    testrun(0 != content);
    testrun(1 == count_of(content, "fn_only.c:6 (UNKNOWN): err nobody\n"));
    testrun(1 == count_of(content, "fn_only.c:7 (other): err other\n"));
    testrun(2 == count_of(content, "\n"));
    free(content);

    content = file_content(func_file);
    testrun(0 != content);
    testrun(1 == count_of(content, "fn_only.c:10 (special): info special\n"));
    testrun(2 == count_of(content, "\n"));
    free(content);

    content = file_content(CONTENT_FILE);
    testrun(0 != content);
    testrun(0 == count_of(content, "info dropped"));
    testrun(2 == count_of(content, "\n"));
    free(content);

    // The function logs less again: nothing asks for `dev` any more
    testrun(fh_func ==
            ov_log_set_output("fn_only.c", "special", OV_LOG_WARNING,
                              (ov_log_output){.filehandle = -1}));
    testrun(DEFAULT_LEVEL == atomic_load(&g_max_level));
    testrun(0 == close(fh_func));

    testrun(ov_log_ng(OV_LOG_ERR, "fn_only.c", "special", 11, "to nowhere"));

    /* 5. A file opened by the rotation belongs to the log: kept if it is
     *    set again, closed if it is replaced, never handed out */
    int fh_rot = log_file_open(ROTATE_FILE);
    testrun(0 < fh_rot);

    // fh is not handed back: lvl.c and its function still write to it
    testrun(-1 == ov_log_set_output(
                      0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh_rot,
                                      .log_rotation.messages_per_file = 2,
                                      .log_rotation.max_num_files = 2,
                                      .log_rotation.path = ROTATE_FILE}));
    testrun(!g_default_output.filehandle_owned);

    testrun(ov_log_ng(OV_LOG_INFO, "rot.c", "fn", 1, "first"));
    testrun(!g_default_output.filehandle_owned);
    testrun(fh_rot == g_default_output.output.filehandle);
    testrun(ov_log_ng(OV_LOG_INFO, "rot.c", "fn", 2, "second"));

    // rotated: our file was closed, a new one is in use
    testrun(g_default_output.filehandle_owned);
    int owned = g_default_output.output.filehandle;
    testrun(2 < owned);
    testrun(-1 == fcntl(fh_rot, F_GETFD));
    testrun(-1 != fcntl(owned, F_GETFD));

    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = owned}));
    testrun(g_default_output.filehandle_owned);
    testrun(owned == g_default_output.output.filehandle);
    testrun(-1 != fcntl(owned, F_GETFD));
    testrun(!g_default_output.output.log_rotation.use);

    testrun(ov_log_ng(OV_LOG_INFO, "rot.c", "fn", 3, "third"));
    testrun(1 == lines_of(ROTATE_FILE));

    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh}));
    testrun(!g_default_output.filehandle_owned);
    testrun(-1 == fcntl(owned, F_GETFD));

    // ours again: the same is not handed out, a replaced one is
    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh}));
    testrun(-1 != fcntl(fh, F_GETFD));

    /* 6. stdout .. stderr are never closed: not by a rotation ... */
    remove_rotated_files();
    testrun(stderr_clear());

    testrun(-1 == ov_log_set_output(
                      0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = STDERR_FILENO,
                                      .log_rotation.messages_per_file = 1,
                                      .log_rotation.max_num_files = 2,
                                      .log_rotation.path = ROTATE_FILE}));

    testrun(ov_log_ng(OV_LOG_INFO, "rot.c", "fn", 4, "to stderr"));
    testrun(!stderr_empty());
    testrun(stderr_clear());

    testrun(g_default_output.filehandle_owned);
    owned = g_default_output.output.filehandle;
    testrun(2 < owned);
    testrun(-1 != fcntl(STDERR_FILENO, F_GETFD));

    // ... nor if the log is told that one of them is its own
    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh}));
    testrun(-1 == fcntl(owned, F_GETFD));

    g_default_output.output.filehandle = STDERR_FILENO;
    g_default_output.filehandle_owned = true;

    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh}));
    testrun(!g_default_output.filehandle_owned);
    testrun(-1 != fcntl(STDERR_FILENO, F_GETFD));

    testrun(ov_log_close());
    testrun(-1 == fcntl(fh, F_GETFD));
    testrun(-1 == fcntl(fh_mod, F_GETFD));

    remove_rotated_files();
    unlink(func_file);
    unlink(mod_file);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_shared_filehandle(void) {

    /* One file descriptor set for several scopes: the rotation of one
     * scope closed it while the others went on writing to its number
     * (which the next open of the process gets), and ov_log_close closed
     * it once for each scope. */

    ov_log_close();
    testrun(ov_log_init());
    remove_rotated_files();

    int fh = log_file_open(ROTATE_FILE);
    testrun(2 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.path = ROTATE_FILE,
                                      .log_rotation.messages_per_file = 2,
                                      .log_rotation.max_num_files = 3});

    ov_log_set_output("shared.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh});
    ov_log_set_output("shared.c", "fn", OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh});

    testrun(3 == fd_users_nolock(fh));
    testrun(0 == fd_users_nolock(-1));
    testrun(0 == fd_users_nolock(fh + 1000));

    // the global scope rotates
    for (size_t i = 0; i < 3; i++) {
        testrun(ov_log_ng(OV_LOG_INFO, "other.c", "fn", 1, "global %zu", i));
    }

    testrun(g_default_output.filehandle_owned);
    testrun(fh != g_default_output.output.filehandle);

    /* The module and its function follow: they went on writing to the
     * renamed file, which is removed with one of the next rotations. */
    int rotated = g_default_output.output.filehandle;
    testrun(0 == fd_users_nolock(fh));
    testrun(3 == fd_users_nolock(rotated));
    testrun(-1 == fcntl(fh, F_GETFD));
    testrun(-1 != fcntl(rotated, F_GETFD));

    testrun(ov_log_ng(OV_LOG_INFO, "shared.c", "other", 1, "of module"));
    testrun(ov_log_ng(OV_LOG_INFO, "shared.c", "fn", 1, "of function"));

    char *content = file_content(ROTATE_FILE);
    testrun(0 != content);
    testrun(1 == count_of(content, "of module"));
    testrun(1 == count_of(content, "of function"));
    free(content);

    // opened by the rotation: never handed out, closed with its last user
    int fh_func = file_temp();
    testrun(2 < fh_func);
    testrun(-1 == ov_log_set_output("shared.c", "fn", OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_func}));
    testrun(2 == fd_users_nolock(rotated));
    testrun(-1 != fcntl(rotated, F_GETFD));

    int fh_mod = file_temp();
    testrun(2 < fh_mod);
    testrun(-1 == ov_log_set_output("shared.c", 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_mod}));
    testrun(1 == fd_users_nolock(rotated));
    testrun(-1 != fcntl(rotated, F_GETFD));

    /* A descriptor of the caller which is set for several scopes is
     * handed back by the last of them only: whoever closed what the
     * first one handed back took it from the others. */
    fh = file_temp();
    testrun(2 < fh);
    int fh_other = file_temp();
    testrun(2 < fh_other);

    testrun(1 == ov_log_set_output("own1.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = fh}));
    testrun(1 == ov_log_set_output("own2.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = fh}));

    testrun(-1 == ov_log_set_output("own1.c", 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_other}));
    testrun(1 == fd_users_nolock(fh));
    testrun(-1 != fcntl(fh, F_GETFD));

    testrun(fh == ov_log_set_output("own2.c", 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_other}));
    testrun(0 == fd_users_nolock(fh));
    testrun(-1 != fcntl(fh, F_GETFD));

    // and shared again, up to the close of all of them
    ov_log_set_output("shared.c", "fn2", OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh});
    ov_log_set_output("shared2.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh});

    testrun(ov_log_close());
    testrun(-1 == fcntl(fh, F_GETFD));
    testrun(-1 == fcntl(fh_other, F_GETFD));
    testrun(-1 == fcntl(fh_func, F_GETFD));
    testrun(-1 == fcntl(fh_mod, F_GETFD));
    testrun(-1 == fcntl(rotated, F_GETFD));

    remove_rotated_files();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_shared_filehandle_other_rotation_path(void) {

    /* One file descriptor set for several scopes which rotate different
     * files: the rotation of one scope took all of them into its new file,
     * so the entries of a scope ended in the file of another one. Only the
     * scopes without a file of their own and the ones with the same file
     * follow, the others keep the descriptor. */

    ov_log_close();
    testrun(ov_log_init());
    remove_rotated_files();

    char other[PATH_MAX] = {0};
    char other_rotated[PATH_MAX + 8] = {0};
    snprintf(other, sizeof(other), "%s/ov_log_test_other", g_temp_dir);
    snprintf(other_rotated, sizeof(other_rotated), "%s.001", other);
    unlink(other_rotated);

    int fh = log_file_open(other);
    testrun(2 < fh);

    testrun(1 == ov_log_set_output(
                     0, 0, OV_LOG_INFO,
                     (ov_log_output){.filehandle = fh,
                                     .log_rotation.path = ROTATE_FILE,
                                     .log_rotation.messages_per_file = 2,
                                     .log_rotation.max_num_files = 3}));

    ov_log_set_output("same.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.path = ROTATE_FILE,
                                      .log_rotation.messages_per_file = 100,
                                      .log_rotation.max_num_files = 3});
    ov_log_set_output("none.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh});
    ov_log_set_output("other.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.path = other,
                                      .log_rotation.messages_per_file = 100,
                                      .log_rotation.max_num_files = 3});

    testrun(4 == fd_users_nolock(fh));

    module_output *same =
        log_hashtable_get(g_default_output.func_outputs, "same.c");
    module_output *none =
        log_hashtable_get(g_default_output.func_outputs, "none.c");
    module_output *oth =
        log_hashtable_get(g_default_output.func_outputs, "other.c");
    testrun(same && none && oth);

    // the decision: same descriptor, and no other file to rotate
    testrun(follows_rotation(same, fh, ROTATE_FILE));
    testrun(follows_rotation(none, fh, ROTATE_FILE));
    testrun(!follows_rotation(oth, fh, ROTATE_FILE));
    testrun(follows_rotation(oth, fh, other));
    testrun(!follows_rotation(same, fh + 1, ROTATE_FILE));
    testrun(!follows_rotation(none, fh + 1, ROTATE_FILE));

    // the global scope rotates
    for (size_t i = 0; i < 3; i++) {
        testrun(ov_log_ng(OV_LOG_INFO, "x.c", "fn", 1, "global %zu", i));
    }

    int rotated = g_default_output.output.filehandle;
    testrun(fh != rotated);
    testrun(g_default_output.filehandle_owned);

    testrun(rotated == same->output.filehandle);
    testrun(same->filehandle_owned);
    testrun(rotated == none->output.filehandle);
    testrun(none->filehandle_owned);

    // still in use: not closed, and still the descriptor of the caller
    testrun(fh == oth->output.filehandle);
    testrun(!oth->filehandle_owned);
    testrun(1 == fd_users_nolock(fh));
    testrun(3 == fd_users_nolock(rotated));
    testrun(-1 != fcntl(fh, F_GETFD));

    testrun(ov_log_ng(OV_LOG_INFO, "other.c", "fn", 1, "of other"));
    testrun(ov_log_ng(OV_LOG_INFO, "same.c", "fn", 1, "of same"));
    testrun(ov_log_ng(OV_LOG_INFO, "none.c", "fn", 1, "of none"));

    char *content = file_content(ROTATE_FILE);
    testrun(0 != content);
    testrun(0 == count_of(content, "of other"));
    testrun(1 == count_of(content, "of same"));
    testrun(1 == count_of(content, "of none"));
    free(content);

    content = file_content(other);
    testrun(0 != content);
    testrun(1 == count_of(content, "of other"));
    testrun(0 == count_of(content, "of same"));
    free(content);

    /* -1 without an error leaves errno 0: here the descriptor was opened
     * by the rotation, and others use it */
    int fh_none = file_temp();
    testrun(2 < fh_none);
    errno = EINVAL;
    testrun(-1 == ov_log_set_output("none.c", 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_none}));
    testrun(0 == errno);

    // the last scope using the descriptor of the caller hands it back
    int fh_other = file_temp();
    testrun(2 < fh_other);
    errno = EINVAL;
    testrun(fh == ov_log_set_output("other.c", 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_other}));
    testrun(0 == errno);
    testrun(0 == fd_users_nolock(fh));
    testrun(-1 != fcntl(fh, F_GETFD));

    /* The other way round: the scope with the file of its own rotates.
     * A scope which rotates another file stays, the descriptor is closed
     * with the last scope which leaves it. */
    testrun(fh_other ==
            ov_log_set_output("other.c", 0, OV_LOG_INFO,
                              (ov_log_output){.filehandle = fh,
                                              .log_rotation.path = other,
                                              .log_rotation.messages_per_file = 1,
                                              .log_rotation.max_num_files = 3}));
    close(fh_other);
    ov_log_set_output("same.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.path = ROTATE_FILE,
                                      .log_rotation.messages_per_file = 100,
                                      .log_rotation.max_num_files = 3});

    testrun(2 == fd_users_nolock(fh));
    testrun(ov_log_ng(OV_LOG_INFO, "other.c", "fn", 1, "rotates"));

    testrun(fh != oth->output.filehandle);
    testrun(oth->filehandle_owned);
    testrun(fh == same->output.filehandle);
    testrun(!same->filehandle_owned);
    testrun(1 == fd_users_nolock(fh));
    testrun(-1 != fcntl(fh, F_GETFD));
    testrun(file_exists(other_rotated));

    int fh_same = file_temp();
    testrun(2 < fh_same);
    testrun(fh == ov_log_set_output("same.c", 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = fh_same}));
    testrun(-1 != fcntl(fh, F_GETFD));
    close(fh);

    int other_fd = oth->output.filehandle;

    testrun(ov_log_close());
    testrun(-1 == fcntl(rotated, F_GETFD));
    testrun(-1 == fcntl(other_fd, F_GETFD));
    testrun(-1 == fcntl(fh_none, F_GETFD));
    testrun(-1 == fcntl(fh_same, F_GETFD));

    remove_rotated_files();
    unlink(other);
    unlink(other_rotated);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_set_output_file(void) {

    /* Descriptors handed over to the log: one for each file */

    ov_log_close();
    testrun(ov_log_init());
    remove_rotated_files();

    char spelled[PATH_MAX + 8] = {0};
    snprintf(spelled, sizeof(spelled), "%s/./ov_log_test_rotate", g_temp_dir);

    int fh = log_file_open(ROTATE_FILE);
    int again = open(spelled, O_WRONLY | O_APPEND);
    testrun((2 < fh) && (2 < again));

    testrun(1 == ov_log_set_output_file(
                     0, 0, OV_LOG_INFO,
                     (ov_log_output){.filehandle = fh,
                                     .log_rotation.path = ROTATE_FILE,
                                     .log_rotation.messages_per_file = 2,
                                     .log_rotation.max_num_files = 2}));
    testrun(fh == g_default_output.output.filehandle);
    testrun(g_default_output.filehandle_owned);

    errno = EINVAL;
    testrun(1 == ov_log_set_output_file(
                     "spelled.c", 0, OV_LOG_INFO,
                     (ov_log_output){.filehandle = again,
                                     .log_rotation.path = spelled,
                                     .log_rotation.messages_per_file = 100,
                                     .log_rotation.max_num_files = 3}));
    testrun(0 == errno);
    testrun(2 == fd_users_nolock(fh));
    testrun(0 == fd_users_nolock(again));
    testrun(-1 == fcntl(again, F_GETFD));

    module_output *mout =
        log_hashtable_get(g_default_output.func_outputs, "spelled.c");
    testrun(mout);
    testrun(mout->filehandle_owned);

    // rotated by one scope, for both, and the most files are kept
    for (size_t i = 0; i < 6; i++) {
        testrun(ov_log_ng(OV_LOG_INFO, "x.c", "fn", 1, "global %zu", i));
    }

    int rotated = g_default_output.output.filehandle;
    testrun(rotated == mout->output.filehandle);
    testrun(2 == fd_users_nolock(rotated));

    char oldest[PATH_MAX + 8] = {0};
    snprintf(oldest, sizeof(oldest), "%s.002", ROTATE_FILE);
    testrun(file_exists(oldest));

    // owned: closed with the last scope, never handed back
    int other = file_temp();
    testrun(2 < other);
    testrun(-1 == ov_log_set_output_file("spelled.c", 0, OV_LOG_INFO,
                                         (ov_log_output){.filehandle = 1}));
    testrun(!mout->filehandle_owned);
    testrun(-1 != fcntl(rotated, F_GETFD));
    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = other}));
    testrun(-1 == fcntl(rotated, F_GETFD));

    /* A descriptor lent stays lent, also if a scope with one handed over
     * joins it: the last scope hands it back */
    again = dup(other);
    testrun(2 < again);
    testrun(1 == ov_log_set_output_file("spelled.c", 0, OV_LOG_INFO,
                                        (ov_log_output){.filehandle = again}));
    testrun(-1 == fcntl(again, F_GETFD));
    testrun(other == mout->output.filehandle);
    testrun(!mout->filehandle_owned);
    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));
    testrun(other == ov_log_set_output("spelled.c", 0, OV_LOG_INFO,
                                       (ov_log_output){.filehandle = 1}));
    testrun(-1 != fcntl(other, F_GETFD));
    close(other);

    testrun(ov_log_close());
    unlink(oldest);
    remove_rotated_files();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *failing_strdup(char const *str) {

    (void)str;
    return NULL;
}

static int check_rotation_path_without_memory(void) {

    /* The copy of the rotation path failed: rotation was off without a
     * word, the new descriptor set and errno 0 reported - success. */

    ov_log_init();
    remove_rotated_files();

    testrun(-1 == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));

    int fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    g_strdup = failing_strdup;

    errno = 0;
    testrun(-1 == ov_log_set_output(
                      0, 0, OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE}));
    testrun(ENOMEM == errno);

    g_strdup = strdup;

    // the output was not set
    testrun(1 == g_default_output.output.filehandle);
    testrun(OV_LOG_INFO == g_default_output.level);
    testrun(!g_default_output.output.log_rotation.use);
    testrun(0 == g_default_output.output.log_rotation.path);

    /* A function which could not be set logs as if it was never tried: to
     * its module or the global scope, with their level */
    g_strdup = failing_strdup;

    errno = 0;
    testrun(-1 == ov_log_set_output_file(
                      "nomem.c", "fn", OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE}));
    testrun(ENOMEM == errno);

    g_strdup = strdup;

    testrun(-1 != fcntl(fh, F_GETFD));
    testrun(0 == log_hashtable_get(g_default_output.func_outputs, "nomem.c"));
    testrun(output_for("nomem.c", "fn") == &g_default_output);

    /* Module-only allocation failure must also roll back its newly inserted node */
    g_strdup = failing_strdup;
    errno = 0;
    testrun(-1 == ov_log_set_output(
                      "nomem_mod.c", 0, OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE}));
    testrun(ENOMEM == errno);
    g_strdup = strdup;
    testrun(0 ==
            log_hashtable_get(g_default_output.func_outputs, "nomem_mod.c"));

    testrun(1 == ov_log_set_output("nomem.c", 0, OV_LOG_ERR,
                                   (ov_log_output){.filehandle = -1}));
    testrun(output_for("nomem.c", "fn") == output_for("nomem.c", 0));
    testrun(output_for("nomem.c", "fn") != &g_default_output);

    /* Function allocation failure under an existing module keeps the module
     * intact and rolls back only the newly inserted function node */
    g_strdup = failing_strdup;
    errno = 0;
    testrun(-1 == ov_log_set_output(
                      "nomem.c", "bad_fn", OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.messages_per_file = 10,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE}));
    testrun(ENOMEM == errno);
    g_strdup = strdup;
    {
        module_output *existing =
            log_hashtable_get(g_default_output.func_outputs, "nomem.c");
        testrun(0 != existing);
        testrun(existing->configured);
        testrun(0 == log_hashtable_get(existing->func_outputs, "bad_fn"));
    }

    // with memory it is
    errno = 0;
    testrun(1 == ov_log_set_output(
                     0, 0, OV_LOG_DEBUG,
                     (ov_log_output){.filehandle = fh,
                                     .log_rotation.messages_per_file = 10,
                                     .log_rotation.max_num_files = 3,
                                     .log_rotation.path = ROTATE_FILE}));
    testrun(0 == errno);
    testrun(fh == g_default_output.output.filehandle);
    testrun(g_default_output.output.log_rotation.use);

    testrun(fh == ov_log_set_output(0, 0, OV_LOG_INFO,
                                    (ov_log_output){.filehandle = 1}));
    close(fh);

    ov_log_close();
    remove_rotated_files();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Fills the pipe of the write end fd: the next write to it blocks */
static bool pipe_fill(int fd) {

    int flags = fcntl(fd, F_GETFL);
    if ((0 > flags) || (0 != fcntl(fd, F_SETFL, flags | O_NONBLOCK)))
        return false;

    char chunk[4096];
    memset(chunk, 'x', sizeof(chunk));

    while (0 < write(fd, chunk, sizeof(chunk)))
        ;

    // a pipe may still take less than a chunk
    while (0 < write(fd, chunk, 1))
        ;

    bool full = (EAGAIN == errno) || (EWOULDBLOCK == errno);

    return full && (0 == fcntl(fd, F_SETFL, flags));
}

/*----------------------------------------------------------------------------*/

/* Keeps the last bytes read in tail (a string, size bytes with its 0):
 * a line may come in two reads. */
static void tail_append(char *tail, size_t size, char const *data,
                        size_t length) {

    size_t keep = strlen(tail);

    if (length >= size - 1) {
        data += length - (size - 1);
        length = size - 1;
        keep = 0;
    } else if (keep > size - 1 - length) {
        memmove(tail, tail + keep - (size - 1 - length), size - 1 - length);
        keep = size - 1 - length;
    }

    memcpy(tail + keep, data, length);
    tail[keep + length] = 0;
}

/*----------------------------------------------------------------------------*/

struct logger {
    char const *module;
    atomic_bool done;
};

static void *logger_thread(void *arg) {

    struct logger *logger = arg;

    ov_log_ng(OV_LOG_INFO, logger->module, "fn", 1, "from %s", logger->module);
    atomic_store(&logger->done, true);

    return 0;
}

/*----------------------------------------------------------------------------*/

static bool wait_done(atomic_bool *done, size_t msecs) {

    for (size_t i = 0; (i < msecs) && !atomic_load(done); ++i) {
        usleep(1000);
    }

    return atomic_load(done);
}

/*----------------------------------------------------------------------------*/

/* The lock of the writes to fd, 0 if nobody writes to fd */
static fd_writer *writer_of(int fd) {

    for (fd_writer *w = g_writers; 0 != w; w = w->next) {
        if (fd == w->fd)
            return w;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

/* True once a thread holds the lock of the writes to fd: it is within its
 * write (or about to be), not before it */
static bool wait_writer_busy(int fd, size_t msecs) {

    for (size_t i = 0; i < msecs; ++i) {

        lock();

        fd_writer *w = writer_of(fd);
        bool busy = false;

        if (0 != w) {
            busy = (0 != pthread_mutex_trylock(&w->mutex));
            if (!busy)
                pthread_mutex_unlock(&w->mutex);
        }

        unlock();

        if (busy)
            return true;

        usleep(1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* True once done is set or users threads hold the lock of fd */
static bool wait_done_or_users(atomic_bool *done, int fd, size_t users,
                               size_t msecs) {

    for (size_t i = 0; i < msecs; ++i) {

        if (atomic_load(done))
            return true;

        lock();
        fd_writer *w = writer_of(fd);
        bool reached = (0 != w) && (users <= w->users);
        unlock();

        if (reached)
            return true;

        usleep(1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The number of descriptors open in the process */
static size_t open_fds(void) {

    long max = sysconf(_SC_OPEN_MAX);

    if ((0 > max) || (4096 < max))
        max = 4096;

    size_t count = 0;

    for (int fd = 0; fd < (int)max; ++fd) {
        if (-1 != fcntl(fd, F_GETFD))
            ++count;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

static int check_blocked_output_blocks_no_other(void) {

    /* The write to an output ran under the lock of the whole log: an
     * output which did not take any more (a pipe nobody reads, a slow
     * disk) stopped every thread which logged, to whatever output. */

    ov_log_close();
    testrun(ov_log_init());

    int blocked[2] = {-1, -1};
    int other[2] = {-1, -1};
    testrun(0 == pipe(blocked));
    testrun(0 == pipe(other));
    testrun(pipe_fill(blocked[1]));

    testrun(1 == ov_log_set_output("blocked.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = blocked[1]}));
    testrun(1 == ov_log_set_output("other.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = other[1]}));

    struct logger in_blocked = {.module = "blocked.c"};
    struct logger in_other = {.module = "other.c"};

    pthread_t blocked_thread;
    testrun(0 == pthread_create(&blocked_thread, 0, logger_thread,
                                &in_blocked));

    // within its write, which blocks
    testrun(wait_writer_busy(blocked[1], 3000));
    testrun(!atomic_load(&in_blocked.done));

    pthread_t other_thread;
    testrun(0 == pthread_create(&other_thread, 0, logger_thread, &in_other));

    bool other_done = wait_done(&in_other.done, 3000);

    // the blocked one goes on once the pipe is read (also if the check fails)
    testrun(0 == fcntl(blocked[0], F_SETFL, O_NONBLOCK));

    char buffer[4096];
    char tail[512] = {0};

    while (!atomic_load(&in_blocked.done)) {

        ssize_t bytes = read(blocked[0], buffer, sizeof(buffer));

        if (0 < bytes) {
            tail_append(tail, sizeof(tail), buffer, (size_t)bytes);
        } else {
            usleep(1000);
        }
    }

    testrun(0 == pthread_join(blocked_thread, 0));
    testrun(0 == pthread_join(other_thread, 0));

    testrun(other_done);

    // what was written to the blocked pipe once it was read
    ssize_t bytes = 0;
    while (0 < (bytes = read(blocked[0], buffer, sizeof(buffer))))
        tail_append(tail, sizeof(tail), buffer, (size_t)bytes);

    testrun(0 != strstr(tail, "from blocked.c\n"));

    bytes = read(other[0], buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    buffer[bytes] = 0;
    testrun(0 != strstr(buffer, "from other.c\n"));

    testrun(blocked[1] == ov_log_set_output("blocked.c", 0, OV_LOG_INFO,
                                            (ov_log_output){.filehandle = 1}));
    testrun(other[1] == ov_log_set_output("other.c", 0, OV_LOG_INFO,
                                          (ov_log_output){.filehandle = 1}));

    // no write lock left behind
    testrun(0 == g_writers);

    close(blocked[0]);
    close(blocked[1]);
    close(other[0]);
    close(other[1]);

    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_null_function_one_scope(void) {

    /* A call without function name was checked against the scope of the
     * module, but written to the scope of the function "UNKNOWN": with
     * another level or output there it was lost or went elsewhere. */

    ov_log_close();
    testrun(ov_log_init());

    int module[2] = {-1, -1};
    int unknown[2] = {-1, -1};
    testrun(0 == pipe(module));
    testrun(0 == pipe(unknown));
    testrun(0 == fcntl(module[0], F_SETFL, O_NONBLOCK));
    testrun(0 == fcntl(unknown[0], F_SETFL, O_NONBLOCK));

    ov_log_set_output("nofunc.c", 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = module[1]});
    ov_log_set_output("nofunc.c", "UNKNOWN", OV_LOG_ERR,
                      (ov_log_output){.filehandle = unknown[1]});

    testrun(ov_log_ng(OV_LOG_INFO, "nofunc.c", 0, 1, "without function"));

    char buffer[1024] = {0};
    ssize_t bytes = read(module[0], buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    buffer[bytes] = 0;
    // the name shown stays
    testrun(0 != strstr(buffer, "nofunc.c:1 (UNKNOWN): without function\n"));

    testrun(0 > read(unknown[0], buffer, sizeof(buffer)));

    ov_log_close();

    close(module[0]);
    close(unknown[0]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_copy_not_a_standard_stream(void) {

    /* The copy of the output descriptor took the lowest free number: with
     * stdin closed that was 0, it was not closed after the write (only
     * copies above 2 were), and stdin stayed the log file. */

    ov_log_close();
    testrun(ov_log_init());

    int p[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(0 == fcntl(p[0], F_SETFL, O_NONBLOCK));

    testrun(1 == ov_log_set_output("stdclosed.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = p[1]}));

    int saved = fcntl(0, F_DUPFD_CLOEXEC, 3);
    testrun(0 <= saved);

    close(0);
    bool logged = ov_log_ng(OV_LOG_INFO, "stdclosed.c", "fn", 1, "stdin closed");
    bool stdin_open = (-1 != fcntl(0, F_GETFD));

    // stdin back before any check may return
    if (stdin_open)
        close(0);
    testrun(0 == dup2(saved, 0));
    close(saved);

    testrun(logged);
    testrun(!stdin_open);

    char buffer[1024] = {0};
    ssize_t bytes = read(p[0], buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    buffer[bytes] = 0;
    testrun(0 != strstr(buffer, "stdin closed\n"));

    testrun(p[1] == ov_log_set_output("stdclosed.c", 0, OV_LOG_INFO,
                                      (ov_log_output){.filehandle = 1}));

    close(p[0]);
    close(p[1]);
    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_copies_closed(void) {

    /* Each message writes to a copy of the output descriptor: none of
     * them may stay open, also not where no copy could be made. */

    ov_log_close();
    testrun(ov_log_init());

    int p[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(0 == fcntl(p[0], F_SETFL, O_NONBLOCK));

    testrun(1 == ov_log_set_output("copies.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = p[1]}));

    char buffer[4096];

    for (size_t no_copy = 0; no_copy < 2; ++no_copy) {

        atomic_store(&g_copy_fails, 1 == no_copy);

        size_t before = open_fds();

        for (size_t i = 0; i < 50; ++i) {
            testrun(ov_log_ng(OV_LOG_INFO, "copies.c", "fn", 1, "%zu", i));
            // keeps the pipe from filling
            while (0 < read(p[0], buffer, sizeof(buffer)))
                ;
        }

        testrun(before == open_fds());
    }

    atomic_store(&g_copy_fails, false);

    testrun(0 == g_writers);

    testrun(p[1] == ov_log_set_output("copies.c", 0, OV_LOG_INFO,
                                      (ov_log_output){.filehandle = 1}));

    close(p[0]);
    close(p[1]);
    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_waited_line_follows_new_descriptor(void) {

    /* Without a descriptor left for a copy a line waits for the lock of the
     * output's descriptor. An output which got another descriptor meanwhile
     * (rotated) dropped the line: it goes to the new one. */

    ov_log_close();
    testrun(ov_log_init());

    int p[2] = {-1, -1};
    int q[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(0 == pipe(q));
    testrun(0 == fcntl(p[0], F_SETFL, O_NONBLOCK));
    testrun(0 == fcntl(q[0], F_SETFL, O_NONBLOCK));

    testrun(1 == ov_log_set_output("rotated.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = p[1]}));

    // as a thread within its write to p[1]
    lock();
    fd_writer *w = writer_acquire_nolock(p[1]);
    unlock();
    testrun(0 != w);
    pthread_mutex_lock(&w->mutex);

    atomic_store(&g_copy_fails, true);

    struct logger in_rotated = {.module = "rotated.c"};
    pthread_t thread;
    bool started = (0 == pthread_create(&thread, 0, logger_thread, &in_rotated));

    // waiting for the lock of p[1]
    bool reached =
        started && wait_done_or_users(&in_rotated.done, p[1], 2, 3000);
    bool done_early = atomic_load(&in_rotated.done);

    // meanwhile the output is another descriptor
    int previous = ov_log_set_output("rotated.c", 0, OV_LOG_INFO,
                                     (ov_log_output){.filehandle = q[1]});

    pthread_mutex_unlock(&w->mutex);

    if (started)
        pthread_join(thread, 0);

    atomic_store(&g_copy_fails, false);

    lock();
    writer_release_nolock(w);
    unlock();

    testrun(started);
    testrun(reached);
    testrun(!done_early);
    testrun(p[1] == previous);

    char buffer[1024] = {0};
    testrun(0 > read(p[0], buffer, sizeof(buffer) - 1));

    ssize_t bytes = read(q[0], buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    buffer[bytes] = 0;
    testrun(0 != strstr(buffer, "from rotated.c\n"));

    testrun(0 == g_writers);

    testrun(q[1] == ov_log_set_output("rotated.c", 0, OV_LOG_INFO,
                                      (ov_log_output){.filehandle = 1}));

    close(p[0]);
    close(p[1]);
    close(q[0]);
    close(q[1]);
    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_no_copy_waits_for_writer(void) {

    /* Without a descriptor left for a copy the line was written under
     * g_lock only, not under the lock of the descriptor: it went into the
     * middle of the line of a thread which wrote to a copy of the same
     * descriptor, partly written. */

    ov_log_close();
    testrun(ov_log_init());

    int p[2] = {-1, -1};
    int other[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(0 == pipe(other));
    testrun(0 == fcntl(p[0], F_SETFL, O_NONBLOCK));
    testrun(0 == fcntl(other[0], F_SETFL, O_NONBLOCK));

    testrun(1 == ov_log_set_output("nocopy.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = p[1]}));
    testrun(1 == ov_log_set_output("nocopyother.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = other[1]}));

    // as a thread within its write to p[1]
    lock();
    fd_writer *w = writer_acquire_nolock(p[1]);
    unlock();
    testrun(0 != w);
    pthread_mutex_lock(&w->mutex);

    atomic_store(&g_copy_fails, true);

    struct logger in_nocopy = {.module = "nocopy.c"};
    pthread_t thread;
    bool started = (0 == pthread_create(&thread, 0, logger_thread, &in_nocopy));

    // done (written regardless) or waiting for the lock of p[1]
    bool reached = started && wait_done_or_users(&in_nocopy.done, p[1], 2, 3000);
    bool done_early = atomic_load(&in_nocopy.done);

    char buffer[1024] = {0};
    ssize_t early = read(p[0], buffer, sizeof(buffer) - 1);

    // the thread which waits holds no g_lock: another output takes lines
    bool other_logged = ov_log_ng(OV_LOG_INFO, "nocopyother.c", "fn", 1, "other");

    pthread_mutex_unlock(&w->mutex);

    if (started)
        pthread_join(thread, 0);

    atomic_store(&g_copy_fails, false);

    lock();
    writer_release_nolock(w);
    unlock();

    testrun(started);
    testrun(reached);
    testrun(!done_early);
    testrun(0 > early);
    testrun(other_logged);

    ssize_t bytes = read(other[0], buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    buffer[bytes] = 0;
    testrun(0 != strstr(buffer, "other\n"));

    // written once the lock was free
    bytes = read(p[0], buffer, sizeof(buffer) - 1);
    testrun(0 < bytes);
    buffer[bytes] = 0;
    testrun(0 != strstr(buffer, "from nocopy.c\n"));

    testrun(0 == g_writers);

    testrun(p[1] == ov_log_set_output("nocopy.c", 0, OV_LOG_INFO,
                                      (ov_log_output){.filehandle = 1}));
    testrun(other[1] == ov_log_set_output("nocopyother.c", 0, OV_LOG_INFO,
                                          (ov_log_output){.filehandle = 1}));

    close(p[0]);
    close(p[1]);
    close(other[0]);
    close(other[1]);
    ov_log_close();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_rotation_with_stale_new_file(void) {

    ov_log_close();
    testrun(ov_log_init());
    remove_rotated_files();

    char stale_new[PATH_MAX] = {0};
    snprintf(stale_new, sizeof(stale_new), "%s.new", ROTATE_FILE);
    unlink(stale_new);

    /* Leave a stale <path>.new behind as if a prior crash interrupted rotation */
    int sfd = open(stale_new, O_WRONLY | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
    testrun(0 <= sfd);
    testrun(5 == write(sfd, "stale", 5));
    close(sfd);

    int fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);

    ov_log_set_output(0, 0, OV_LOG_INFO,
                      (ov_log_output){.filehandle = fh,
                                      .log_rotation.use = true,
                                      .log_rotation.messages_per_file = 2,
                                      .log_rotation.max_num_files = 3,
                                      .log_rotation.path = ROTATE_FILE});

    testrun(ov_log_info("msg 1"));
    testrun(ov_log_info("msg 2"));
    testrun(ov_log_info("msg 3"));
    testrun(ov_log_info("msg 4"));
    testrun(ov_log_info("msg 5"));

    char rot1[PATH_MAX] = {0};
    char rot2[PATH_MAX] = {0};
    snprintf(rot1, sizeof(rot1), "%s.001", ROTATE_FILE);
    snprintf(rot2, sizeof(rot2), "%s.002", ROTATE_FILE);
    testrun(file_exists(ROTATE_FILE));
    testrun(file_exists(rot1));
    testrun(file_exists(rot2));
    testrun(2 == lines_of(rot2));
    testrun(2 == lines_of(rot1));
    testrun(1 == lines_of(ROTATE_FILE));

    /* Verify FD_CLOEXEC and 0640 permissions on rotated filehandle */
    int cur_fd = g_default_output.output.filehandle;
    testrun(2 < cur_fd);
    int fd_flags = fcntl(cur_fd, F_GETFD, 0);
    testrun((0 <= fd_flags) && (0 != (fd_flags & FD_CLOEXEC)));
    struct stat st = {0};
    testrun(0 == fstat(cur_fd, &st));
    testrun(0 == (st.st_mode & 0117));

    /* Stale <path>.new was neither clobbered nor a permanent blocker */
    char *kept = file_content(stale_new);
    testrun(0 != kept);
    testrun(0 == strcmp("stale", kept));
    free(kept);

    ov_log_close();
    unlink(stale_new);
    remove_rotated_files();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_log_output rotated_output(int fh, size_t messages) {

    return (ov_log_output){.filehandle = fh,
                           .log_rotation.messages_per_file = messages,
                           .log_rotation.max_num_files = 3,
                           .log_rotation.path = ROTATE_FILE};
}

static size_t messages_of(char const *path, char const *what) {

    char *content = file_content(path);
    if (0 == content) return 0;

    size_t messages = count_of(content, what);
    free(content);
    return messages;
}

/* The messages were counted from 0 with each start: a service which starts
 * often never rotated its file */
static int check_rotation_with_many_starts(void) {

    char rot1[PATH_MAX] = {0};
    char rot2[PATH_MAX] = {0};
    snprintf(rot1, sizeof(rot1), "%s.001", ROTATE_FILE);
    snprintf(rot2, sizeof(rot2), "%s.002", ROTATE_FILE);

    // by both functions, in both formats: several lines each
    for (int variant = 0; variant < 4; ++variant) {

        const bool json = (0 != (variant & 2));
        char const *message = json ? "\"INFO\"" : "message ";

        ov_log_close();
        testrun(ov_log_init());
        remove_rotated_files();

        for (size_t start = 0; start < 6; ++start) {

            int fh = open(ROTATE_FILE, O_WRONLY | O_CREAT | O_APPEND, 0600);
            testrun(0 < fh);

            ov_log_output output = rotated_output(fh, 10);
            output.format = json ? OV_LOG_JSON : OV_LOG_TEXT;
            errno = 0;
            if (0 == (variant & 1)) {
                ov_log_set_output(0, 0, OV_LOG_INFO, output);
            } else {
                ov_log_set_output_file(0, 0, OV_LOG_INFO, output);
            }
            testrun(0 == errno);

            for (size_t i = 0; i < 4; ++i)
                testrun(ov_log_info("message %zu\nand one line more", i));

            ov_log_close();
        }

        testrun(10 == messages_of(rot2, message));
        testrun(10 == messages_of(rot1, message));
        testrun(4 == messages_of(ROTATE_FILE, message));
    }

    // more than there may be: rotated with the next message

    remove_rotated_files();
    int fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);
    for (int i = 0; i < 100; ++i) testrun(5 == write(fh, "line\n", 5));

    ov_log_output output = rotated_output(fh, 10);
    testrun(10 == messages_in_file(&output));
    ov_log_set_output(0, 0, OV_LOG_INFO, output);
    testrun(ov_log_info("the last one"));
    testrun(101 == lines_of(rot1));
    testrun(0 == lines_of(ROTATE_FILE));
    ov_log_close();

    // a large file is estimated by its first octets

    remove_rotated_files();
    fh = log_file_open(ROTATE_FILE);
    testrun(0 < fh);
    char line[1000] = {0};
    memset(line, 'x', sizeof(line));
    line[sizeof(line) - 1] = '\n';
    for (int i = 0; i < 200; ++i)
        testrun(sizeof(line) == write(fh, line, sizeof(line)));

    const size_t max_bytes = g_count_max_bytes;
    output = rotated_output(fh, 1000);
    testrun(200 == messages_in_file(&output));
    g_count_max_bytes = 20000;
    const size_t estimated = messages_in_file(&output);
    output.log_rotation.messages_per_file = 150;
    const size_t limited = messages_in_file(&output);
    g_count_max_bytes = max_bytes;
    testrun((190 < estimated) && (210 > estimated));
    testrun(150 == limited);

    // another file, no rotation, nothing to be read

    output.log_rotation.messages_per_file = 0;
    testrun(0 == messages_in_file(&output));
    output = rotated_output(1, 10);
    testrun(0 == messages_in_file(&output));
    output = rotated_output(fh, 10);
    output.log_rotation.path = "/no_such_file";
    testrun(0 == messages_in_file(&output));
    output.log_rotation.path = g_temp_dir;
    testrun(0 == messages_in_file(&output));

    close(fh);
    remove_rotated_files();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_rotation_without_g_lock(void) {

    /* The files of a rotation were created and renamed under g_lock: a slow
     * disk stopped every thread which logged, to whatever output. The
     * threads which log to the file rotated wait, each file keeps its
     * number of messages. */

    ov_log_close();
    testrun(ov_log_init());
    remove_rotated_files();

    int fh = open(ROTATE_FILE, O_CREAT | O_WRONLY | O_APPEND | O_CLOEXEC, 0600);
    testrun(-1 < fh);

    int other[2] = {-1, -1};
    testrun(0 == pipe(other));
    testrun(0 == fcntl(other[0], F_SETFL, O_NONBLOCK));

    testrun(ov_log_set_output("rot.c", 0, OV_LOG_INFO,
                              (ov_log_output){
                                  .filehandle = fh,
                                  .log_rotation.messages_per_file = 1,
                                  .log_rotation.max_num_files = 5,
                                  .log_rotation.path = ROTATE_FILE,
                              }));
    testrun(1 == ov_log_set_output("free.c", 0, OV_LOG_INFO,
                                   (ov_log_output){.filehandle = other[1]}));

    atomic_store(&g_hold_rotation, true);

    struct logger first = {.module = "rot.c"};
    struct logger second = {.module = "rot.c"};

    pthread_t first_thread;
    testrun(0 == pthread_create(&first_thread, 0, logger_thread, &first));

    for (size_t i = 0; (i < 3000) && !atomic_load(&g_in_rotation); ++i)
        usleep(1000);

    bool in_rotation = atomic_load(&g_in_rotation);

    // another output takes lines meanwhile
    bool other_logged = ov_log_ng(OV_LOG_INFO, "free.c", "fn", 1, "free");

    // the file rotated does not
    pthread_t second_thread;
    bool started =
        (0 == pthread_create(&second_thread, 0, logger_thread, &second));
    usleep(20000);
    bool second_waited = !atomic_load(&second.done);

    atomic_store(&g_hold_rotation, false);

    testrun(0 == pthread_join(first_thread, 0));
    if (started)
        testrun(0 == pthread_join(second_thread, 0));

    testrun(in_rotation);
    testrun(other_logged);
    testrun(started);
    testrun(second_waited);

    char buffer[256] = {0};
    testrun(0 < read(other[0], buffer, sizeof(buffer) - 1));
    testrun(0 != strstr(buffer, "free\n"));

    ov_log_close();

    // each message in a file of its own (one message per file)
    size_t total = 0;

    for (size_t i = 0; i < 5; i++) {

        char path[PATH_MAX] = {0};

        if (0 == i) {
            snprintf(path, sizeof(path), "%s", ROTATE_FILE);
        } else {
            snprintf(path, sizeof(path), "%s.%03zu", ROTATE_FILE, i);
        }

        char *content = file_content(path);
        if (0 == content)
            continue;

        size_t lines = count_of(content, "from rot.c\n");
        free(content);

        testrun(1 >= lines);
        total += lines;
    }

    testrun(2 == total);

    close(other[0]);
    close(other[1]);
    remove_rotated_files();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#if OV_ARCH == OV_LINUX

static uint_fast64_t msec_of(bool (*function)(int), int fd, bool *result) {

    const uint_fast64_t start = now_msec();
    *result = function(fd);
    return now_msec() - start;
}

static bool write_big(int fd) {

    static char big[1 << 16];
    memset(big, 'x', sizeof(big));
    return write_all(fd, big, sizeof(big));
}

/* stdout of a service is a socket to journald: one which hangs does not stop
 * who logs */
static int check_socket_nobody_reads(void) {

    int s[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, s));
    atomic_store(&g_socket_hold, 0);

    bool written = true;
    uint_fast64_t took = 0;
    for (int i = 0; written && (i < 1000); i++)
        took = msec_of(write_big, s[0], &written);

    testrun(!written);
    testrun(took < 10 * OUTPUT_WAIT_MSEC);

    // not waited for again
    took = msec_of(write_big, s[0], &written);
    testrun(!written);
    testrun(took < OUTPUT_WAIT_MSEC / 2);

    // read again: written again
    testrun(0 == fcntl(s[1], F_SETFL, O_NONBLOCK));
    static char seen[1 << 16];
    while (0 < read(s[1], seen, sizeof(seen))) {
    }
    testrun(write_all(s[0], "one\n", 4));
    memset(seen, 0, 16);
    testrun(5 == read(s[1], seen, 15));
    testrun(0 == strcmp("\none\n", seen));

    atomic_store(&g_socket_hold, 0);
    close(s[0]);
    close(s[1]);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool send_one(int unused) {

    UNUSED(unused);
    return log_to_systemd(OV_LOG_INFO, "file.c", "function", 42, "text\nmore");
}

/* The journal is a socket of the test */
static int check_journal(void) {

    char path[108] = {0};
    snprintf(path, sizeof(path), "/tmp/ov_log_journal_%li.sock", (long)getpid());
    unlink(path);

    char const *former = g_journal_path;
    g_journal_path = path;

    // none: nothing to tell
    testrun(send_one(0));

    int journal = socket(AF_UNIX, SOCK_DGRAM, 0);
    testrun(0 <= journal);
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);
    testrun(0 == bind(journal, (struct sockaddr *)&addr, sizeof(addr)));
    testrun(0 == fcntl(journal, F_SETFL, O_NONBLOCK));

    // the record, in the native protocol
    static char seen[OV_LOG_MESSAGE_MAX_CHARS + 2048];
    testrun(send_one(0));
    ssize_t n = recv(journal, seen, sizeof(seen), 0);
    const char expected[] = "MESSAGE\n\x1f\0\0\0\0\0\0\0"
                            "file.c:42 (function): text\nmore\n"
                            "PRIORITY\n\1\0\0\0\0\0\0\0"
                            "6\n"
                            "CODE_FILE\n\6\0\0\0\0\0\0\0"
                            "file.c\n";
    testrun((ssize_t)sizeof(expected) - 1 < n);
    testrun(0 == memcmp(expected, seen, sizeof(expected) - 1));

    // it hangs: waited for once
    bool sent = true;
    uint_fast64_t took = 0;
    for (int i = 0; sent && (i < 100000); i++)
        took = msec_of(send_one, 0, &sent);
    testrun(!sent);
    testrun(took < 10 * OUTPUT_WAIT_MSEC);
    took = msec_of(send_one, 0, &sent);
    testrun(!sent);
    testrun(took < OUTPUT_WAIT_MSEC / 2);

    // read again: what is missing is told
    while (0 < recv(journal, seen, sizeof(seen), 0)) {
    }
    testrun(send_one(0));
    testrun(0 < recv(journal, seen, sizeof(seen), 0));
    n = recv(journal, seen, sizeof(seen) - 1, 0);
    testrun(0 < n);
    testrun(memmem(seen, (size_t)n, "2 messages are missing", 22));
    testrun(0 == atomic_load(&g_journal_dropped));

    // somebody closed the socket
    close(atomic_load(&g_journal_fd));
    testrun(send_one(0));
    testrun(0 < recv(journal, seen, sizeof(seen), 0));

    /* stdout is the journal: the same text is not written there as well,
     * JSON is */
    int out = file_temp();
    testrun(0 <= out);
    struct stat st = {0};
    testrun(0 == fstat(out, &st));
    char stream[64] = {0};
    snprintf(stream, sizeof(stream), "%llu:%llu", (unsigned long long)st.st_dev,
             (unsigned long long)st.st_ino);

    for (int i = 0; i < 3; i++) {

        // journal and text; JSON; another stream
        testrun(0 == setenv("JOURNAL_STREAM", (2 == i) ? "1:1" : stream, 1));
        testrun(0 == ftruncate(out, 0));
        int before = ov_log_set_output(
            0, 0, OV_LOG_INFO,
            (ov_log_output){.use.systemd = true,
                            .filehandle = out,
                            .format = (1 == i) ? OV_LOG_JSON : OV_LOG_TEXT});
        ov_log_error("once");
        testrun(0 < recv(journal, seen, sizeof(seen), 0));
        testrun(0 == fstat(out, &st));
        testrun((0 == i) == (0 == st.st_size));
        testrun(out == ov_log_set_output(0, 0, OV_LOG_INFO,
                                         (ov_log_output){.filehandle = 1}));
        UNUSED(before);
    }

    unsetenv("JOURNAL_STREAM");
    close(out);
    close(journal);
    unlink(path);
    g_journal_path = former;
    atomic_store(&g_journal_hold, 0);
    return testrun_log_success();
}

#else

static int check_socket_nobody_reads(void) { return testrun_log_success(); }
static int check_journal(void) { return testrun_log_success(); }

#endif

/*----------------------------------------------------------------------------*/

static void *log_until_cancelled(void *data) {

    atomic_bool *begun = data;
    static char text[4000];
    memset(text, 'x', sizeof(text) - 1);

    atomic_store(begun, true);
    while (true) {
        ov_log_ng(OV_LOG_ERR, "cancel.c", "f", 1, "%s", text);
        pthread_testcancel();
    }
    return NULL;
}

/* A thread cancelled while it waits for an output nobody reads left it locked:
 * the next one which logged there waited for ever */
static int check_cancelled_thread(void) {

    int p[2] = {-1, -1};
    testrun(0 == pipe(p));
    testrun(0 == fcntl(p[0], F_SETFL, O_NONBLOCK));
    ov_log_set_output("cancel.c", NULL, OV_LOG_ERR,
                      (ov_log_output){.filehandle = p[1]});

    atomic_bool begun = false;
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, log_until_cancelled, &begun));
    while (!atomic_load(&begun)) usleep(1000);
    usleep(200000); // the pipe is full by now

    testrun(0 == pthread_cancel(thread));

    // read, until the thread has ended
    static char seen[1 << 16];
    void *result = NULL;
    for (int i = 0; i < 30; i++) {
        while (0 < read(p[0], seen, sizeof(seen))) {
        }
        usleep(10000);
    }
    testrun(0 == pthread_join(thread, &result));
    testrun(PTHREAD_CANCELED == result);
    while (0 < read(p[0], seen, sizeof(seen))) {
    }

    // (a lock which is left ends the test, instead of stopping it)
    alarm(20);
    testrun(ov_log_ng(OV_LOG_ERR, "cancel.c", "f", 1, "after"));
    alarm(0);
    testrun(0 < read(p[0], seen, sizeof(seen)));

    // and this one may be cancelled as before
    int state = PTHREAD_CANCEL_DISABLE;
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, &state);
    testrun(PTHREAD_CANCEL_ENABLE == state);

    ov_log_set_output("cancel.c", NULL, OV_LOG_ERR,
                      (ov_log_output){.filehandle = STDERR_FILENO});
    close(p[0]);
    close(p[1]);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    remove_tmp_dir();

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_log", init, test_ov_log, test_ov_log_level_from_string,
          test_ov_log_level_to_string, test_text_format, test_json_format,
          check_write_rest, check_write_rest_signal, test_rotation, test_set_output_without_init, test_threads,
          test_hashtable, test_hardening_and_features,
          test_output_routing_and_ownership, test_shared_filehandle,
          test_shared_filehandle_other_rotation_path,
          test_set_output_file, check_rotation_path_without_memory,
          check_blocked_output_blocks_no_other, check_null_function_one_scope,
          check_copy_not_a_standard_stream, check_copies_closed,
          check_no_copy_waits_for_writer,
          check_waited_line_follows_new_descriptor,
          check_rotation_with_many_starts,
          test_rotation_with_stale_new_file,
          check_rotation_without_g_lock, check_socket_nobody_reads,
          check_journal, check_cancelled_thread, tear_down);
