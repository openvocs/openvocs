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
#include <grp.h>
#include <pwd.h>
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

#if defined(__linux__)
#include <sys/prctl.h>
#endif

/* The blocks read_fd frees, to check they were wiped */
static void *read_fd_malloc(size_t size);
static void read_fd_free(void *ptr);
#define malloc read_fd_malloc
#define free read_fd_free

/* The users and the group of the process, to be replaced */
static struct passwd *test_getpwent(void);
static int test_getgrgid_r(gid_t gid, struct group *grp, char *buf,
                           size_t size, struct group **out);
#define getpwent test_getpwent
#define getgrgid_r test_getgrgid_r
#include "ov_config.c"
#undef getpwent
#undef getgrgid_r
#undef malloc
#undef free

/* on: any group has no members, and the only user is the one of the process
 * (listed as often as set), then comes the end or an error */
static struct {
    bool on;
    size_t at;
    size_t users;   // listed before the end
    int end_errno;  // errno at the end
} fake_users;

static struct passwd *test_getpwent(void) {

    if (!fake_users.on)
        return getpwent();

    static char name[] = "user";
    static struct passwd user;

    if (fake_users.at >= fake_users.users) {
        if (0 != fake_users.end_errno)
            errno = fake_users.end_errno;
        return NULL;
    }

    fake_users.at++;
    user = (struct passwd){
        .pw_name = name, .pw_uid = geteuid(), .pw_gid = getegid()};
    return &user;
}

static int test_getgrgid_r(gid_t gid, struct group *grp, char *buf,
                           size_t size, struct group **out) {

    if (!fake_users.on)
        return getgrgid_r(gid, grp, buf, size, out);

    *grp = (struct group){.gr_gid = gid};
    *out = grp;
    return 0;
}

static void fake_users_set(size_t users, int end_errno) {

    fake_users.on = true;
    fake_users.at = 0;
    fake_users.users = users;
    fake_users.end_errno = end_errno;
}

#define READ_FD_TRACK_MAX 64

static struct {
    bool on;
    size_t count;
    void *ptr[READ_FD_TRACK_MAX];
    size_t size[READ_FD_TRACK_MAX];
    size_t freed;
    size_t freed_not_wiped;
} read_fd_track;

static void *read_fd_malloc(size_t size) {

    void *ptr = malloc(size);
    if (ptr && read_fd_track.on && (read_fd_track.count < READ_FD_TRACK_MAX)) {
        read_fd_track.ptr[read_fd_track.count] = ptr;
        read_fd_track.size[read_fd_track.count] = size;
        read_fd_track.count++;
    }
    return ptr;
}

static void read_fd_free(void *ptr) {

    for (size_t i = 0; ptr && read_fd_track.on && (i < read_fd_track.count);
         i++) {

        if (ptr != read_fd_track.ptr[i]) continue;

        read_fd_track.freed++;
        const unsigned char *bytes = ptr;
        for (size_t j = 0; j < read_fd_track.size[i]; j++) {
            if (0 != bytes[j]) {
                read_fd_track.freed_not_wiped++;
                break;
            }
        }
        read_fd_track.ptr[i] = NULL;
    }
    free(ptr);
}


/******************************************************************************
 *                                  HELPERS
 ******************************************************************************/

/* A copy of the resource, of the user who runs the test: root (sudo make)
 * trusts no config of the user the checkout belongs to */
static char g_resource[64] = {0};

static void resource_remove(void) {

    unlink(g_resource);
}

static char *resource_path(void) {

    if (0 != g_resource[0])
        return g_resource;

    char data[4096] = {0};
    FILE *from = fopen(OV_TEST_RESOURCE_DIR "JSON/json.ok1", "r");
    if (!from)
        return NULL;
    size_t size = fread(data, 1, sizeof(data), from);
    bool ok = (0 < size) && (size < sizeof(data));
    fclose(from);

    char path[] = "/tmp/ov_config_test_XXXXXX.ok1";
    int fd = ok ? mkstemps(path, 4) : -1;
    if (0 > fd)
        return NULL;

    ok = ((ssize_t)size == write(fd, data, size));
    close(fd);

    snprintf(g_resource, sizeof(g_resource), "%s", path);
    atexit(resource_remove);
    return ok ? g_resource : NULL;
}

/*----------------------------------------------------------------------------*/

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

/* The group of the process has no other user: no member but us, no other
 * user with it as primary group */
static bool egid_is_user_private_group(void) {

    struct group *grp = getgrgid(getegid());
    if (!grp)
        return false;

    for (size_t i = 0; grp->gr_mem && grp->gr_mem[i]; ++i) {
        struct passwd *pw = getpwnam(grp->gr_mem[i]);
        if (!pw || (pw->pw_uid != geteuid()))
            return false;
    }

    bool alone = true;
    setpwent();
    struct passwd *pw = NULL;
    while ((pw = getpwent())) {
        if ((pw->pw_gid == getegid()) && (pw->pw_uid != geteuid())) {
            alone = false;
            break;
        }
    }
    endpwent();
    return alone;
}

/*----------------------------------------------------------------------------*/

int test_ov_config_load(void) {

    const char *path = resource_path();
    testrun(path);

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

    /* writable by its group: refused (the packages never make it so),
     * unless of the user and the group of the process, which has no other
     * user (a checkout with umask 002 of a user private group: warned
     * only). A group of more ("staff" of macOS) is refused. */
    bool private_group = egid_is_user_private_group();
    testrun_log("egid %u is %s user private group", (unsigned)getegid(),
                private_group ? "a" : "no");

    testrun(0 == chown(tmp, (uid_t)-1, getegid()));
    testrun(0 == chmod(tmp, 0664));
    value = ov_config_load(tmp);
    testrun(private_group == (NULL != value));
    value = ov_value_free(value);

    testrun(0 == chmod(tmp, 0660));
    value = ov_config_load(tmp);
    testrun(private_group == (NULL != value));
    value = ov_value_free(value);

    // the same check for a descriptor, of a file or a directory
    fd = open(tmp, O_RDONLY);
    testrun(0 <= fd);
    testrun(private_group == ov_config_fd_trusted(fd, tmp, false));
    testrun(0 == chmod(tmp, 0640));
    testrun(ov_config_fd_trusted(fd, tmp, false));
    testrun(!ov_config_fd_trusted(fd, tmp, true));
    testrun(!ov_config_fd_trusted(fd, NULL, true));
    testrun(0 == chmod(tmp, 0642));
    testrun(!ov_config_fd_trusted(fd, tmp, false));
    close(fd);
    testrun(!ov_config_fd_trusted(-1, tmp, false));

    char dir[] = "/tmp/ov_config_test_dir_XXXXXX";
    testrun(mkdtemp(dir));
    fd = open(dir, O_RDONLY | O_DIRECTORY);
    testrun(0 <= fd);
    testrun(ov_config_fd_trusted(fd, dir, true));
    testrun(!ov_config_fd_trusted(fd, dir, false));
    testrun(0 == chmod(dir, 0703));
    testrun(!ov_config_fd_trusted(fd, dir, true));
    testrun(0 == chown(dir, (uid_t)-1, getegid()));
    testrun(0 == chmod(dir, 0770));
    testrun(private_group == ov_config_fd_trusted(fd, dir, true));
    close(fd);
    testrun(0 == rmdir(dir));

    // another group of the user (if there is one)
    gid_t groups[64] = {0};
    int ngroups = getgroups(64, groups);
    gid_t other = getegid();
    for (int g = 0; g < ngroups; g++) {
        if (groups[g] != getegid()) {
            other = groups[g];
            break;
        }
    }

    if (other != getegid()) {
        testrun(0 == chown(tmp, (uid_t)-1, other));
        testrun(0 == chmod(tmp, 0664));
        testrun(NULL == ov_config_load(tmp));
        testrun(0 == chmod(tmp, 0640));
        value = ov_config_load(tmp);
        testrun(value);
        value = ov_value_free(value);
        testrun(0 == chown(tmp, (uid_t)-1, getegid()));
    } else {
        testrun_log("no other group: group-writable of another group "
                    "not tested");
    }

    /* of another user than root and the one running it: refused (was
     * warned only). As root only: of root it is used, of another not. */
    if (0 == geteuid()) {
        testrun(0 == chmod(tmp, 0644));
        testrun(0 == chown(tmp, 1, (gid_t)-1));
        testrun(NULL == ov_config_load(tmp));
        testrun(0 == chown(tmp, 0, (gid_t)-1));
        value = ov_config_load(tmp);
        testrun(value);
        value = ov_value_free(value);
    } else {
        testrun_log("not root: config of another user not tested");
    }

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

    char *path = resource_path();
    testrun(path);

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

    char *path = resource_path();
    testrun(path);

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

/* read_fd grows its buffer (copied to a new one, the old one wiped): all of
 * the file is read, across each growth, and no more than max */
static int check_config_read_fd(void) {

    char path[] = "/tmp/ov_config_read_fd_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    const size_t length = 3 * 4096 + 17;
    char *data = malloc(length);
    testrun(data);
    for (size_t i = 0; i < length; i++)
        data[i] = (char)('a' + (i % 26));

    testrun((ssize_t)length == write(fd, data, length));

    size_t size = 0;
    testrun(0 == lseek(fd, 0, SEEK_SET));
    char *content = read_fd(path, fd, length, &size);
    testrun(content);
    testrun(length == size);
    testrun(0 == memcmp(content, data, length));
    free(content);

    // larger than max
    size = 0;
    testrun(0 == lseek(fd, 0, SEEK_SET));
    testrun(0 == read_fd(path, fd, 4096, &size));
    testrun(0 == size);

    // empty
    testrun(0 == ftruncate(fd, 0));
    testrun(0 == lseek(fd, 0, SEEK_SET));
    content = read_fd(path, fd, length, &size);
    testrun(content);
    testrun(0 == size);
    free(content);

    free(data);
    close(fd);
    unlink(path);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char *read_fd_tracked(const char *path, size_t max, size_t *size) {

    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;

    memset(&read_fd_track, 0, sizeof(read_fd_track));
    read_fd_track.on = true;
    char *buf = read_fd(path, fd, max, size);
    read_fd_track.on = false;

    close(fd);
    return buf;
}

/* read_fd grows its buffer without leaving a copy of the config in a block
 * freed (realloc did, up to 4.6.6) */
int check_read_fd_wipes_blocks(void) {

    char path[] = "/tmp/ov_config_read_fd_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    char data[20000];
    memset(data, 'A', sizeof(data));
    testrun(sizeof(data) == (size_t)write(fd, data, sizeof(data)));
    close(fd);

    size_t size = 0;
    char *buf = read_fd_tracked(path, 100000, &size);
    testrun(buf);
    testrun(sizeof(data) == size);
    testrun(0 == memcmp(buf, data, size));
    testrun(3 <= read_fd_track.freed);
    testrun(0 == read_fd_track.freed_not_wiped);
    ov_arch_explicit_bzero(buf, size);
    free(buf);

    // too large: each block wiped
    testrun(NULL == read_fd_tracked(path, 10000, &size));
    testrun(3 <= read_fd_track.freed);
    testrun(0 == read_fd_track.freed_not_wiped);

    unlink(path);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A group is one of its user alone only if all of the users were listed:
 * getpwent returned NULL for an error as for the end, which was taken for
 * "no other user" */
static int check_config_users_not_listed(void) {

    char path[] = "/tmp/ov_config_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    testrun(0 == fchown(fd, (uid_t)-1, getegid()));
    testrun(0 == fchmod(fd, 0660));

    // the end of the users, with errno 0 and the ENOENT of some systems
    fake_users_set(3, 0);
    testrun(ov_config_fd_trusted(fd, path, false));
    testrun(3 == fake_users.at);
    fake_users_set(3, ENOENT);
    testrun(ov_config_fd_trusted(fd, path, false));

    // errno of something else before is no error of getpwent
    fake_users_set(3, 0);
    errno = EIO;
    testrun(group_of_user_alone(getegid(), geteuid()));

    const int errors[] = {EIO, EMFILE, ENFILE, EINTR, ENOMEM, ERANGE};
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        for (size_t users = 0; users < 3; users++) {
            fake_users_set(users, errors[i]);
            testrun(!ov_config_fd_trusted(fd, path, false));
        }
    }

    // nobody at all: not listed
    fake_users_set(0, 0);
    testrun(!ov_config_fd_trusted(fd, path, false));
    fake_users_set(0, ENOENT);
    testrun(!ov_config_fd_trusted(fd, path, false));

    // another user of the group
    fake_users_set(3, 0);
    testrun(!group_of_user_alone(getegid(), geteuid() + 1));

    fake_users.on = false;
    close(fd);
    unlink(path);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#if defined(__linux__)

#define TEST_ACL_MAX 8

typedef struct {
    uint16_t tag;
    uint16_t perm;
    uint32_t id;
} test_acl_entry;

static size_t test_acl(uint8_t *out, const test_acl_entry *entries,
                       size_t count) {

    size_t at = 0;
    const uint8_t header[] = {ACL_XATTR_VERSION, 0, 0, 0};
    memcpy(out, header, sizeof(header));
    at += sizeof(header);

    for (size_t i = 0; i < count; i++) {
        out[at++] = (uint8_t)(entries[i].tag & 0xff);
        out[at++] = (uint8_t)(entries[i].tag >> 8);
        out[at++] = (uint8_t)(entries[i].perm & 0xff);
        out[at++] = (uint8_t)(entries[i].perm >> 8);
        for (size_t b = 0; b < 4; b++)
            out[at++] = (uint8_t)(entries[i].id >> (8 * b));
    }

    return at;
}

/*----------------------------------------------------------------------------*/

static bool acl_grants_write(const uint8_t *acl, size_t size, uid_t owner) {

    acl_rights rights = {0};
    return !acl_parse(acl, size, owner, &rights) ||
           ((rights.others | rights.own_groups) & S_IWOTH);
}

/*----------------------------------------------------------------------------*/

/* The effective user (another one than the owner), and groups */
static int check_acl_parse(void) {

    const uint32_t none = UINT32_MAX;
    const uint32_t self = (uint32_t)geteuid();
    const uid_t owner = (uid_t)(self + 1);
    const uint32_t other = self + 2;
    const uint32_t own_group = (uint32_t)getegid();

    const struct {

        test_acl_entry named;
        uint16_t group;
        uint16_t mask;
        acl_rights expected;

    } cases[] = {
        {{ACL_TAG_USER, 6, self}, 4, 6, {0, 0, 4}},
        {{ACL_TAG_USER, 6, self + 1}, 6, 6, {0, 0, 6}},
        {{ACL_TAG_USER, 6, other}, 4, 6, {6, 0, 4}},
        {{ACL_TAG_USER, 6, other}, 4, 4, {4, 0, 4}},
        {{ACL_TAG_USER, 4, other}, 0, 0, {0, 0, 0}},
        {{ACL_TAG_GROUP, 4, own_group}, 0, 4, {0, 4, 0}},
        {{ACL_TAG_GROUP, 6, own_group}, 0, 6, {0, 6, 0}},
        {{ACL_TAG_GROUP, 4, UINT32_MAX - 7}, 0, 4, {4, 0, 0}},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        const test_acl_entry entries[] = {
            {ACL_TAG_USER_OBJ, 6, none},
            cases[i].named,
            {ACL_TAG_GROUP_OBJ, cases[i].group, none},
            {ACL_TAG_MASK, cases[i].mask, none},
            {ACL_TAG_OTHER, 0, none}};

        uint8_t acl[ACL_XATTR_HEADER + TEST_ACL_MAX * ACL_XATTR_ENTRY];
        size_t size = test_acl(acl, entries, 5);

        acl_rights out = {0};
        testrun(acl_parse(acl, size, owner, &out));
        testrun(cases[i].expected.others == out.others);
        testrun(cases[i].expected.own_groups == out.own_groups);
        testrun(cases[i].expected.group == out.group);
    }

    if (0 != geteuid())
        return testrun_log_skipped("a config of root with an ACL for the "
                                   "effective user (no root)");

    // of root, the service runs as user 1
    char path[] = "/tmp/ov_config_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    const test_acl_entry entries[] = {{ACL_TAG_USER_OBJ, 6, none},
                                      {ACL_TAG_USER, 6, 1},
                                      {ACL_TAG_GROUP_OBJ, 4, none},
                                      {ACL_TAG_MASK, 6, none},
                                      {ACL_TAG_OTHER, 0, none}};
    uint8_t acl[ACL_XATTR_HEADER + TEST_ACL_MAX * ACL_XATTR_ENTRY];
    size_t size = test_acl(acl, entries, 5);

    if (0 != fsetxattr(fd, ACL_XATTR_NAME, acl, size, 0)) {
        testrun(ENOTSUP == errno);
        close(fd);
        unlink(path);
        return testrun_log_skipped("no ACLs in /tmp");
    }

    testrun(0 == seteuid(1));
    bool trusted = ov_config_fd_trusted(fd, path, false);
    testrun(0 == seteuid(0));
    testrun(trusted);

    // of another one which runs it that is somebody else
    testrun(0 == seteuid(2));
    trusted = ov_config_fd_trusted(fd, path, false);
    testrun(0 == seteuid(0));

    // seteuid made the process undumpable: LeakSanitizer could not look at
    // it at the exit, without CAP_SYS_PTRACE (as in a container)
    testrun(0 == prctl(PR_SET_DUMPABLE, 1, 0, 0, 0));
    testrun(!trusted);

    close(fd);
    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An ACL which lets others write: with it the bits of the group are its
 * mask, so user:nobody:rw looked like a user private group */
static int check_config_acl(void) {

    const uint32_t none = UINT32_MAX;
    const uint32_t nobody = 65534;
    const uint32_t self = (uint32_t)geteuid();

    const struct {

        test_acl_entry named;
        uint16_t mask;
        bool trusted;

    } cases[] = {
        {{ACL_TAG_USER, 6, nobody}, 6, false},
        {{ACL_TAG_USER, 2, nobody}, 6, false},
        {{ACL_TAG_GROUP, 6, nobody}, 6, false},
        {{ACL_TAG_USER, 4, nobody}, 4, true},
        {{ACL_TAG_GROUP, 4, nobody}, 4, true},
        {{ACL_TAG_USER, 4, nobody}, 6, true},  // nobody writes but the mask
        {{ACL_TAG_USER, 6, nobody}, 4, true},  // the mask takes the write
        {{ACL_TAG_USER, 6, self}, 6, true},    // the owner
        {{ACL_TAG_USER, 6, 0}, 6, true},       // root
    };

    for (int directory = 0; directory < 2; directory++) {

        char path[] = "/tmp/ov_config_test_XXXXXX";
        if (directory) {
            testrun(mkdtemp(path));
        } else {
            int tmp = mkstemp(path);
            testrun(0 <= tmp);
            close(tmp);
        }

        int fd = open(path, O_RDONLY);
        testrun(0 <= fd);
        testrun(0 == fchown(fd, (uid_t)-1, getegid()));

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

            const uint16_t x = directory ? 1 : 0;
            const test_acl_entry entries[] = {
                {ACL_TAG_USER_OBJ, (uint16_t)(6 | x), none},
                cases[i].named,
                {ACL_TAG_GROUP_OBJ, 0, none},
                {ACL_TAG_MASK, cases[i].mask, none},
                {ACL_TAG_OTHER, 0, none}};

            // (a named group follows the group of the owner)
            test_acl_entry sorted[5];
            memcpy(sorted, entries, sizeof(sorted));
            if (ACL_TAG_GROUP == cases[i].named.tag) {
                sorted[1] = entries[2];
                sorted[2] = entries[1];
            }

            uint8_t acl[ACL_XATTR_HEADER + TEST_ACL_MAX * ACL_XATTR_ENTRY];
            size_t size = test_acl(acl, sorted, 5);

            if (0 != fsetxattr(fd, ACL_XATTR_NAME, acl, size, 0)) {
                testrun(ENOTSUP == errno);
                testrun_log("no ACLs in /tmp: not tested");
                break;
            }

            fake_users_set(1, 0);
            testrun(cases[i].trusted ==
                    ov_config_fd_trusted(fd, path, directory));
        }

        fake_users.on = false;
        close(fd);
        testrun(0 == (directory ? rmdir(path) : unlink(path)));
    }

    // one which is not understood is refused, whatever it grants
    uint8_t acl[ACL_XATTR_HEADER + TEST_ACL_MAX * ACL_XATTR_ENTRY];
    const test_acl_entry plain[] = {{ACL_TAG_USER_OBJ, 6, none},
                                    {ACL_TAG_GROUP_OBJ, 4, none},
                                    {ACL_TAG_OTHER, 0, none}};
    size_t size = test_acl(acl, plain, 3);
    testrun(!acl_grants_write(acl, size, self));
    testrun(!acl_grants_write(acl, ACL_XATTR_HEADER, self));
    for (size_t cut = 0; cut < size; cut++) {
        testrun((ACL_XATTR_HEADER != cut % ACL_XATTR_ENTRY) ==
                acl_grants_write(acl, cut, self));
    }
    acl[0] = 3;
    testrun(acl_grants_write(acl, size, self));
    acl[0] = ACL_XATTR_VERSION;
    acl[ACL_XATTR_HEADER] = 0x40;
    testrun(acl_grants_write(acl, size, self));

    // named entries without a mask
    const test_acl_entry unmasked[] = {{ACL_TAG_USER, 2, nobody}};
    size = test_acl(acl, unmasked, 1);
    testrun(acl_grants_write(acl, size, self));

    return testrun_log_success();
}

#elif defined(__APPLE__)

static bool chmod_acl(const char *path, const char *how, const char *entry) {

    char command[256] = {0};
    snprintf(command, sizeof(command), "/bin/chmod %s '%s' %s", how, entry,
             path);
    return 0 == system(command);
}

static int check_acl_parse(void) {

    // an ACL of the effective user, who is not the owner
    acl_rights rights = {0};
    char path[] = "/tmp/ov_config_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    const struct passwd *self = getpwuid(geteuid());
    testrun(self);
    char entry[128] = {0};
    snprintf(entry, sizeof(entry), "user:%s allow read,write", self->pw_name);
    testrun(chmod_acl(path, "+a", entry));

    struct stat st = {0};
    testrun(0 == fstat(fd, &st));
    st.st_uid = geteuid() + 1;
    testrun(fd_acl_rights(fd, &st, &rights));
    testrun(0 == rights.others);

    close(fd);
    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The mode shows nothing of an ACL here */
static int check_config_acl(void) {

    const struct {

        const char *entry;
        bool trusted;

    } cases[] = {
        {"user:nobody allow write", false},
        {"group:nobody allow append", false},
        {"group:everyone allow writesecurity", false},
        {"user:nobody allow chown", false},
        {"user:nobody allow read", true},
        {"group:everyone deny delete", true},
        {"group:everyone deny write", true},
        {"user:root allow write", true},
    };

    for (int directory = 0; directory < 2; directory++) {

        char path[] = "/tmp/ov_config_test_XXXXXX";
        if (directory) {
            testrun(mkdtemp(path));
        } else {
            int tmp = mkstemp(path);
            testrun(0 <= tmp);
            close(tmp);
        }

        int fd = open(path, O_RDONLY);
        testrun(0 <= fd);

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            testrun(chmod_acl(path, "+a", cases[i].entry));
            testrun(cases[i].trusted ==
                    ov_config_fd_trusted(fd, path, directory));
            testrun(chmod_acl(path, "-a", cases[i].entry));
            testrun(ov_config_fd_trusted(fd, path, directory));
        }

        close(fd);
        testrun(0 == (directory ? rmdir(path) : unlink(path)));
    }

    return testrun_log_success();
}

#else

static int check_config_acl(void) {
    return testrun_log_skipped("no ACLs of this system are known");
}

static int check_acl_parse(void) {
    return testrun_log_skipped("no ACLs of this system are known");
}

#endif

/*----------------------------------------------------------------------------*/

static int check_fd_acl_is_private(void) {

    testrun(!ov_config_fd_acl_is_private(-1));

    char path[] = "/tmp/ov_config_test_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    testrun(ov_config_fd_acl_is_private(fd));

#if defined(__linux__)

    const uint32_t none = UINT32_MAX;
    const struct {
        test_acl_entry named;
        bool private;
    } cases[] = {{{ACL_TAG_USER, 4, 65534}, false},
                 {{ACL_TAG_USER, 4, (uint32_t)geteuid()}, true},
                 {{ACL_TAG_GROUP, 4, (uint32_t)getegid()}, true},
                 {{ACL_TAG_GROUP, 6, (uint32_t)getegid()}, false}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        const bool group = (ACL_TAG_GROUP == cases[i].named.tag);
        const test_acl_entry own = {ACL_TAG_GROUP_OBJ, 0, none};
        const test_acl_entry entries[] = {
            {ACL_TAG_USER_OBJ, 6, none},
            group ? own : cases[i].named,
            group ? cases[i].named : own,
            {ACL_TAG_MASK, 6, none},
            {ACL_TAG_OTHER, 0, none}};

        uint8_t acl[ACL_XATTR_HEADER + TEST_ACL_MAX * ACL_XATTR_ENTRY];
        size_t size = test_acl(acl, entries, 5);

        if (0 != fsetxattr(fd, ACL_XATTR_NAME, acl, size, 0)) {
            testrun(ENOTSUP == errno);
            close(fd);
            unlink(path);
            return testrun_log_skipped("no ACLs in /tmp");
        }

        testrun(cases[i].private == ov_config_fd_acl_is_private(fd));
    }

#elif defined(__APPLE__)

    const struct {
        const char *entry;
        bool private;
    } cases[] = {{"user:nobody allow read", false},
                 {"group:staff allow read", false},
                 {"user:nobody allow write", false},
                 {"user:nobody deny read", true},
                 {"user:nobody allow readattr", true},
                 {"user:root allow read", true}};

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        testrun(chmod_acl(path, "+a", cases[i].entry));
        testrun(cases[i].private == ov_config_fd_acl_is_private(fd));
        testrun(chmod_acl(path, "-a", cases[i].entry));
    }

#endif

    close(fd);
    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_config", test_ov_config_default_config_file_for,
            check_config_users_not_listed, check_config_acl,
            check_acl_parse, check_fd_acl_is_private,
            test_ov_config_load, test_ov_config_load_formats,
            test_ov_config_path_from_command_line,
            test_ov_config_from_command_line, test_ov_config_double_or_default,
            test_ov_config_u32_or_default, test_ov_config_u64_or_default,
            test_ov_config_bool_or_default,
            check_config_limits, check_config_values,
            check_config_command_line_refused, check_config_read_fd,
            check_read_fd_wipes_blocks);
