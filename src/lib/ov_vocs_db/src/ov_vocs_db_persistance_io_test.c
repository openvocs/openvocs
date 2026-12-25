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
        @file           ov_vocs_db_persistance_io_test.c
        @author         Markus

        @date           2026-12-22

        Unit tests for ov_vocs_db_persistance_io.c.

        ------------------------------------------------------------------------
*/
#include <errno.h>
#include <sys/stat.h>

/* The first mkdir fails with this error, 0: none does */
static int g_mkdir_errno = 0;

static int test_mkdir(const char *path, mode_t mode) {

    if (0 != g_mkdir_errno) {
        errno = g_mkdir_errno;
        g_mkdir_errno = 0;
        return -1;
    }

    return mkdir(path, mode);
}

#define IMPL_MKDIR test_mkdir

#include "../include/ov_vocs_db.h"

/* The next eject fails without memory */
static bool g_eject_fails = false;

static ov_value *test_eject(ov_vocs_db *db, ov_vocs_db_type type) {

    if (g_eject_fails) {
        g_eject_fails = false;
        errno = ENOMEM;
        return NULL;
    }

    return ov_vocs_db_eject(db, type);
}

#define ov_vocs_db_eject test_eject
#include "ov_vocs_db_persistance_io.c"

#include <ov_test/ov_test_file.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

/* An entity whose directory cannot be made under its id is saved to another
 * one. The log told each time that the id is taken for another one, also of a
 * name the file system refuses. */
int check_other_directory(void) {

    char root[PATH_MAX] = "/tmp/ov_vocs_db_persistance_io_test_XXXXXX";
    testrun(mkdtemp(root));

    char name[PATH_MAX] = {0};
    testrun(path_join(name, sizeof(name), root, "log"));
    int fd = open(name, O_RDWR | O_CREAT | O_TRUNC, 0600);
    testrun(-1 != fd);
    ov_log_set_output("ov_vocs_db_persistance_io.c", NULL, OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = fd});

    const char *taken = "takes the id for another one";
    const char *refused = "refuses the id as name of a directory";

    const struct {
        int error;
        const char *text;
        const char *other;
    } expect[] = {
        {EEXIST, taken, refused},
        {EINVAL, refused, taken},
        {EILSEQ, refused, taken},
        {ENAMETOOLONG, refused, taken},
    };

    for (size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {

        testrun(0 == ftruncate(fd, 0));
        testrun(0 == lseek(fd, 0, SEEK_SET));

        char path[PATH_MAX] = {0};
        char wanted[PATH_MAX] = {0};
        char plain[20] = {0};
        snprintf(plain, sizeof(plain), "~%zu-Xy", i + 1);
        testrun(path_join(wanted, sizeof(wanted), root, plain));

        g_mkdir_errno = expect[i].error;
        testrun(make_entity_dir(path, sizeof(path), root, "X y"));
        testrun(0 == strcmp(wanted, path));

        char content[4096] = {0};
        testrun(0 < pread(fd, content, sizeof(content) - 1, 0));
        testrun(strstr(content, expect[i].text));
        testrun(!strstr(content, expect[i].other));
    }

    // another error is one of the save
    char path[PATH_MAX] = {0};
    g_mkdir_errno = ENOSPC;
    testrun(!make_entity_dir(path, sizeof(path), root, "X y"));

    ov_log_set_output("ov_vocs_db_persistance_io.c", NULL, OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = STDERR_FILENO});
    close(fd);
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What the parser refuses is not written */
int check_limits(void) {

    char name[] = "/tmp/ov_vocs_db_persistance_io_test_XXXXXX";
    int fd = mkstemp(name);
    testrun(-1 != fd);

    char *text = malloc(OV_DISK_JSON_MAX_STRING + 2);
    testrun(text);
    memset(text, 'a', OV_DISK_JSON_MAX_STRING + 1);
    text[OV_DISK_JSON_MAX_STRING + 1] = 0;

    ov_value *value = ov_value_object();
    testrun(ov_value_object_set(value, "a", ov_value_string(text)));
    testrun(!write_json_fd(fd, value, false)); // (closes it)

    struct stat st = {0};
    testrun(0 == stat(name, &st));
    testrun(0 == st.st_size);

    text[OV_DISK_JSON_MAX_STRING] = 0;
    testrun(ov_value_object_set(value, "a", ov_value_string(text)));
    fd = open(name, O_WRONLY | O_CLOEXEC);
    testrun(-1 != fd);
    testrun(write_json_fd(fd, value, false));
    ov_value *read = read_regular_json_file(name);
    testrun(read);
    testrun(ov_value_equals(read, value));

    ov_value_free(read);
    ov_value_free(value);
    free(text);
    unlink(name);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The state could not be taken out of the DB for want of memory: this was told
 * as saved, and authenticators registered were gone with the next start */
int check_state_without_memory(void) {

    char root[PATH_MAX] = "/tmp/ov_vocs_db_persistance_io_test_XXXXXX";
    testrun(mkdtemp(root));

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 10, .max.timers = 10});
    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    testrun(loop && db);

    ov_vocs_db_persistance_config config = {.loop = loop, .db = db};
    snprintf(config.path, sizeof(config.path), "%s", root);
    ov_vocs_db_persistance *self = ov_vocs_db_persistance_create(config);
    testrun(self);

    // nothing to save is no failure
    testrun(persist_state(self, false));

    g_eject_fails = true;
    testrun(!persist_state(self, false));
    testrun(!g_eject_fails);
    testrun(persist_state(self, false));

    testrun(NULL == ov_vocs_db_persistance_free(self));
    testrun(NULL == ov_vocs_db_free(db));
    testrun(NULL == ov_event_loop_free(loop));
    testrun(ov_dir_tree_remove(root));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(check_limits);
    testrun_test(check_other_directory);
    testrun_test(check_state_without_memory);

    return testrun_counter;
}

/*----------------------------------------------------------------------------*/

testrun_run(all_tests);
