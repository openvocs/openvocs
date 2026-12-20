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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "log_assert.h"
#include "ov_log_rotate.c"
#include <ov_arch/testrun.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

#define BIN_NUMBER_TO_CHAR(x) ((char)(30 + x))

/*----------------------------------------------------------------------------*/

static bool create_file(char const *path, size_t id) {

    LOG_ASSERT(0 != path);

    int fh = open(path, O_RDWR | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
    if (0 > fh)
        return false;

    char n = BIN_NUMBER_TO_CHAR(id);

    if (1 != write(fh, &n, 1)) {
        close(fh);
        return false;
    }

    close(fh);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool file_contains(char const *path, size_t id) {

    LOG_ASSERT(0 != path);

    int fh = open(path, O_RDONLY);
    if (0 > fh)
        return false;

    char n = BIN_NUMBER_TO_CHAR(id);
    char r = 0;

    if (1 != read(fh, &r, 1)) {
        close(fh);
        return false;
    }

    close(fh);
    return r == n;
}

/*----------------------------------------------------------------------------*/

static bool file_exists(char const *path) {

    struct stat sbuf = {0};
    return (0 == lstat(path, &sbuf));
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_rotate_files(void) {

    char dir_tmpl[] = "/tmp/ov_log_rotate_XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    testrun(NULL != dir);

    char f0[PATH_MAX], f1[PATH_MAX], f2[PATH_MAX], f3[PATH_MAX], f4[PATH_MAX];
    snprintf(f0, sizeof(f0), "%s/rotate.log", dir);
    snprintf(f1, sizeof(f1), "%s/rotate.log.001", dir);
    snprintf(f2, sizeof(f2), "%s/rotate.log.002", dir);
    snprintf(f3, sizeof(f3), "%s/rotate.log.003", dir);
    snprintf(f4, sizeof(f4), "%s/rotate.log.004", dir);

    testrun(create_file(f0, 0));
    testrun(file_contains(f0, 0));
    testrun(!file_exists(f1));
    testrun(!file_exists(f2));
    testrun(!file_exists(f3));
    testrun(!file_exists(f4));

    /* Invalid arguments */
    testrun(!ov_log_rotate_files(0, 0));
    testrun(!ov_log_rotate_files(0, 2));
    testrun(!ov_log_rotate_files("", 2));
    testrun(!ov_log_rotate_files(f0, 0));
    testrun(!ov_log_rotate_files(f0, OV_LOG_ROTATE_MAX_FILES + 1));

    char slash_path[PATH_MAX];
    snprintf(slash_path, sizeof(slash_path), "%s/", dir);
    testrun(!ov_log_rotate_files(slash_path, 2));

    /* Rotate with max bound */
    testrun(ov_log_rotate_files(f0, OV_LOG_ROTATE_MAX_FILES));
    testrun(!file_contains(f0, 0));
    testrun(file_contains(f1, 0));
    testrun(!file_exists(f0));
    testrun(file_exists(f1));
    testrun(!file_exists(f2));

    /* Shift 0 -> 1 with limit 2 */
    testrun(create_file(f0, 1));
    testrun(ov_log_rotate_files(f0, 2));
    testrun(file_contains(f1, 1));
    testrun(!file_exists(f0));
    testrun(!file_exists(f2));

    /* Again with limit 2: no .002 created */
    testrun(create_file(f0, 2));
    testrun(ov_log_rotate_files(f0, 2));
    testrun(file_contains(f1, 2));
    testrun(!file_exists(f0));
    testrun(!file_exists(f2));

    /* Limit raised to 3: 1 -> 2, 0 -> 1 */
    testrun(create_file(f0, 3));
    testrun(ov_log_rotate_files(f0, 3));
    testrun(file_contains(f1, 3));
    testrun(file_contains(f2, 2));
    testrun(!file_exists(f0));
    testrun(!file_exists(f3));

    /* max_num_files == 1 removes active file */
    testrun(create_file(f0, 4));
    testrun(ov_log_rotate_files(f0, 1));
    testrun(!file_exists(f0));

    /* Cleanup */
    unlink(f0);
    unlink(f1);
    unlink(f2);
    unlink(f3);
    unlink(f4);
    rmdir(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_rotate_security_guards(void) {

    char dir_tmpl[] = "/tmp/ov_log_rotsec_XXXXXX";
    char *dir = mkdtemp(dir_tmpl);
    testrun(NULL != dir);

    char target[PATH_MAX], link_path[PATH_MAX], sub_dir[PATH_MAX],
        rot_link[PATH_MAX], base_file[PATH_MAX];
    snprintf(target, sizeof(target), "%s/precious", dir);
    snprintf(link_path, sizeof(link_path), "%s/sym.log", dir);
    snprintf(sub_dir, sizeof(sub_dir), "%s/adir", dir);
    snprintf(base_file, sizeof(base_file), "%s/base.log", dir);
    snprintf(rot_link, sizeof(rot_link), "%s/base.log.001", dir);

    testrun(create_file(target, 7));

    /* Symlink as active log path must be refused and target kept intact */
    testrun(0 == symlink(target, link_path));
    testrun(!ov_log_rotate_files(link_path, 2));
    testrun(file_contains(target, 7));
    testrun(file_exists(link_path));

    /* Symlink at rotated target (.001) must also be refused */
    testrun(create_file(base_file, 5));
    testrun(0 == symlink(target, rot_link));
    testrun(!ov_log_rotate_files(base_file, 2));
    testrun(file_contains(target, 7));
    testrun(file_contains(base_file, 5));

    /* Directory as active log path must be refused */
    testrun(0 == mkdir(sub_dir, S_IRWXU));
    testrun(!ov_log_rotate_files(sub_dir, 2));
    testrun(file_exists(sub_dir));

    /* Something else in between: nothing is lost, with each attempt */
    unlink(rot_link);
    char oldest[PATH_MAX];
    snprintf(oldest, sizeof(oldest), "%s/base.log.003", dir);
    testrun(0 == mkdir(rot_link, S_IRWXU));
    testrun(create_file(oldest, 9));
    testrun(!ov_log_rotate_files(base_file, 4));
    testrun(file_contains(oldest, 9));
    testrun(file_contains(base_file, 5));
    unlink(oldest);
    rmdir(rot_link);

    unlink(rot_link);
    unlink(base_file);
    unlink(link_path);
    unlink(target);
    rmdir(sub_dir);
    rmdir(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_get_numerated_file_name(void) {

    // without path there is no name
    testrun(0 == get_numerated_file_name(0, 0));
    testrun(0 == get_numerated_file_name(0, 1));
    testrun(0 == get_numerated_file_name("", 0));
    testrun(0 == get_numerated_file_name("", 1));

    // 0 is the file itself
    char *name = get_numerated_file_name("/tmp/a.log", 0);
    testrun(0 != name);
    testrun(0 == strcmp("/tmp/a.log", name));
    free(name);

    // 3 digits, always
    name = get_numerated_file_name("/tmp/a.log", 1);
    testrun(0 != name);
    testrun(0 == strcmp("/tmp/a.log.001", name));
    free(name);

    name = get_numerated_file_name("a", 42);
    testrun(0 != name);
    testrun(0 == strcmp("a.042", name));
    free(name);

    name = get_numerated_file_name("a", OV_LOG_ROTATE_MAX_FILES - 1);
    testrun(0 != name);
    testrun(0 == strcmp("a.999", name));
    free(name);

    // ... so there are no more files than these
    testrun(0 == get_numerated_file_name("a", OV_LOG_ROTATE_MAX_FILES));
    testrun(0 == get_numerated_file_name("a", OV_LOG_ROTATE_MAX_FILES + 1));
    testrun(0 == get_numerated_file_name("a", SIZE_MAX));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_log_rotate", test_ov_log_rotate_files,
          test_ov_log_rotate_security_guards, test_get_numerated_file_name);

/*----------------------------------------------------------------------------*/
