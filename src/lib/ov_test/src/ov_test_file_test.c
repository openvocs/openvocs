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
*/
#include "../include/ov_test.h"
#include "ov_test_file.c"

/*----------------------------------------------------------------------------*/

static int test_ov_test_file_tmp_write(void) {

    char name[OV_TEST_FILE_TMP_PATH_LEN] = {0};
    uint8_t const content[] = {1, 2, 3};

    // Errors are -1 - 0 is a valid fd
    testrun(-1 == ov_test_file_tmp_write(0, 3, name));
    testrun(-1 == ov_test_file_tmp_write(content, 0, name));
    testrun(-1 == ov_test_file_tmp_write(content, 3, 0));

    int fd = ov_test_file_tmp_write(content, sizeof(content), name);
    testrun(0 <= fd);
    int fd_flags = fcntl(fd, F_GETFD, 0);
    testrun((0 <= fd_flags) && (0 != (fd_flags & FD_CLOEXEC)));
    close(fd);

    uint8_t read_back[4] = {0};
    fd = open(name, O_RDONLY);
    testrun(0 <= fd);
    testrun(3 == read(fd, read_back, sizeof(read_back)));
    testrun(0 == memcmp(content, read_back, 3));
    close(fd);
    testrun(0 == unlink(name));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int check_tmp_write_with_size(void) {

    char name[OV_TEST_FILE_TMP_PATH_LEN + 1] = {0};
    uint8_t const content[] = {1, 2, 3};

    // limit - 1: refused, the name untouched
    memset(name, 'a', sizeof(name));
    testrun(-1 == ov_test_file_tmp_write_checked(
                      content, 3, name, OV_TEST_FILE_TMP_PATH_LEN - 1));
    testrun('a' == name[0]);
    testrun(-1 == ov_test_file_tmp_write_checked(content, 3, name, 0));
    testrun(-1 == ov_test_file_tmp_write_checked(0, 3, name, sizeof(name)));
    testrun(-1 ==
            ov_test_file_tmp_write_checked(content, 0, name, sizeof(name)));
    testrun(-1 == ov_test_file_tmp_write_checked(content, 3, 0, sizeof(name)));

    // limit and limit + 1
    for (size_t size = OV_TEST_FILE_TMP_PATH_LEN;
         size <= OV_TEST_FILE_TMP_PATH_LEN + 1; size++) {

        memset(name, 'a', sizeof(name));
        int fd = ov_test_file_tmp_write_checked(content, 3, name, size);
        testrun(0 <= fd);
        close(fd);
        testrun(OV_TEST_FILE_TMP_PATH_LEN - 1 == strlen(name));
        testrun(0 == strncmp(name, "/tmp/openvocs", 13));
        testrun(0 == unlink(name));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_test_temp_dir(void) {

    char const *saved_tmpdir = getenv("TMPDIR");
    char *saved_copy = saved_tmpdir ? strdup(saved_tmpdir) : 0;

    /* With TMPDIR unset, falls back to /tmp */
    unsetenv("TMPDIR");
    char *dir = ov_test_temp_dir(0);
    testrun(0 != dir);
    testrun(0 == strncmp("/tmp/tmp.", dir, 9));

    struct stat st = {0};
    testrun(0 == stat(dir, &st));
    testrun(S_ISDIR(st.st_mode));

    /* With TMPDIR set, honors TMPDIR for both temp dir and tmp write */
    testrun(0 == setenv("TMPDIR", dir, 1));
    char *nested = ov_test_temp_dir(0);
    testrun(0 != nested);
    testrun(0 == strncmp(dir, nested, strlen(dir)));
    testrun(0 == rmdir(nested));
    free(nested);

    char big_name[PATH_MAX] = {0};
    uint8_t const content[] = {1, 2, 3};
    int fd = ov_test_file_tmp_write_checked(content, sizeof(content), big_name,
                                            sizeof(big_name));
    testrun(0 <= fd);
    int fd_flags = fcntl(fd, F_GETFD, 0);
    testrun((0 <= fd_flags) && (0 != (fd_flags & FD_CLOEXEC)));
    close(fd);
    testrun(0 == strncmp(dir, big_name, strlen(dir)));
    testrun(0 == unlink(big_name));

    testrun(0 == rmdir(dir));
    free(dir);

    if (saved_copy) {
        setenv("TMPDIR", saved_copy, 1);
        free(saved_copy);
    } else {
        unsetenv("TMPDIR");
    }

    char *too_long = calloc(1, PATH_MAX + 1);
    memset(too_long, 'a', PATH_MAX);
    testrun(0 == ov_test_temp_dir(too_long));
    free(too_long);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_test_file", test_ov_test_file_tmp_write,
            check_tmp_write_with_size, test_ov_test_temp_dir);
