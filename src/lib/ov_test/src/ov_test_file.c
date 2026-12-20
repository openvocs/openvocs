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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/

#include "../include/ov_test_file.h"

/*----------------------------------------------------------------------------*/

#include <stdint.h>
#include <string.h>
#include <unistd.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>

/*----------------------------------------------------------------------------*/

#define TEST_UNUSED(x)                                                         \
    do {                                                                       \
        (void)(x);                                                             \
    } while (0)

/*----------------------------------------------------------------------------*/

int ov_test_file_tmp_write(uint8_t const *content, size_t length,
                           char *file_name) {

    return ov_test_file_tmp_write_checked(content, length, file_name,
                                          OV_TEST_FILE_TMP_PATH_LEN);
}

/*----------------------------------------------------------------------------*/

#define TEMP_PATTERN "/tmp/openvocsXXXXXX"

_Static_assert(sizeof(TEMP_PATTERN) <= OV_TEST_FILE_TMP_PATH_LEN,
               "OV_TEST_FILE_TMP_PATH_LEN too small for the pattern");

static size_t format_tmpdir_template(char *buf, size_t buf_size,
                                     char const *suffix) {

    char const *tmpdir = getenv("TMPDIR");
    if ((0 != tmpdir) && (0 != tmpdir[0])) {
        size_t dir_len = strlen(tmpdir);
        while ((1 < dir_len) && ('/' == tmpdir[dir_len - 1])) {
            --dir_len;
        }
        char const *sep = ((1 == dir_len) && ('/' == tmpdir[0])) ? "" : "/";
        int n = snprintf(buf, buf_size, "%.*s%s%s", (int)dir_len, tmpdir, sep,
                         suffix);
        if ((0 < n) && ((size_t)n < buf_size)) {
            return (size_t)n;
        }
    }

    int n = snprintf(buf, buf_size, "/tmp/%s", suffix);
    if ((0 < n) && ((size_t)n < buf_size)) {
        return (size_t)n;
    }

    return 0;
}

int ov_test_file_tmp_write_checked(uint8_t const *content, size_t length,
                                   char *file_name, size_t file_name_size) {

    if ((0 == content) || (0 == file_name) || (0 == length) ||
        (sizeof(TEMP_PATTERN) > file_name_size)) {

        return -1;
    }

    if (0 == format_tmpdir_template(file_name, file_name_size,
                                    "openvocsXXXXXX")) {
        return -1;
    }

    int fd = mkstemp(file_name);

    if (0 > fd) {
        return -1;
    }

    if (0 != fcntl(fd, F_SETFD, FD_CLOEXEC)) {
        close(fd);
        unlink(file_name);
        return -1;
    }

    size_t written_total = 0;

    while (written_total < length) {

        ssize_t bytes_written =
            write(fd, content + written_total, length - written_total);

        if ((bytes_written < 0) && (EINTR == errno)) {
            continue;
        }

        if (bytes_written <= 0) {
            close(fd);
            unlink(file_name);
            return -1;
        }

        written_total += (size_t)bytes_written;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

char *ov_test_temp_dir(char const *prefix) {

    char temp_path[PATH_MAX] = {0};

    if (0 == prefix) {
        if (0 == format_tmpdir_template(temp_path, sizeof(temp_path),
                                        "tmp.XXXXXX")) {
            return 0;
        }
    } else {
        ssize_t written = snprintf(temp_path, PATH_MAX, "%s.XXXXXX", prefix);

        if ((0 > written) || (PATH_MAX <= written)) {

            return 0;
        }
    }

    if (0 == mkdtemp(temp_path)) {

        return 0;
    }

    return strdup(temp_path);
}

/*----------------------------------------------------------------------------*/

#undef TEST_UNUSED
