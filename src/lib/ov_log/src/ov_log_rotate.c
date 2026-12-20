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
        @file           ov_log_rotate.c
        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/

#include "../include/ov_log_rotate.h"
#include "log_assert.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static bool entry_is_safe_file_or_missing(int dfd, char const *name) {

    struct stat st = {0};

    if (0 != fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW)) {
        return (ENOENT == errno);
    }

    /* Refuse to unlink or rename symbolic links or directories */
    return S_ISREG(st.st_mode);
}

/*----------------------------------------------------------------------------*/

static char *get_numerated_file_name(char const *path, size_t num) {

    char *numerated_path = 0;

    if ((0 == path) || (0 == path[0])) {
        goto error;
    }

    if (0 == num) {
        return strdup(path);
    }

    if (OV_LOG_ROTATE_MAX_FILES <= num) {
        goto error;
    }

    size_t path_len = strlen(path);
    if (path_len > SIZE_MAX - 5) {
        goto error;
    }

    /* path + "." + "xxx" + '\0' */
    size_t length_numerated_path = path_len + 5;

    numerated_path = calloc(1, length_numerated_path);

    if (0 == numerated_path) {
        goto error;
    }

    int printed =
        snprintf(numerated_path, length_numerated_path, "%s.%03zu", path, num);

    if ((0 > printed) || ((size_t)printed >= length_numerated_path)) {
        goto error;
    }

    return numerated_path;

error:

    if (0 != numerated_path) {
        free(numerated_path);
        numerated_path = 0;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

bool ov_log_rotate_files(char const *path, size_t max_num_files) {

    char *dir_buf = 0;
    char *fname_1 = 0;
    char *fname_2 = 0;
    int dfd = -1;

    if ((0 == path) || (0 == path[0]) || (0 == max_num_files) ||
        (OV_LOG_ROTATE_MAX_FILES < max_num_files)) {
        goto error;
    }

    size_t path_len = strlen(path);
    if ('/' == path[path_len - 1]) {
        goto error;
    }

    char const *slash = strrchr(path, '/');
    char const *dir_path = ".";
    char const *base = path;

    if (0 != slash) {
        base = slash + 1;
        if (slash == path) {
            dir_path = "/";
        } else {
            size_t dir_len = (size_t)(slash - path);
            dir_buf = calloc(1, dir_len + 1);
            if (0 == dir_buf) {
                goto error;
            }
            memcpy(dir_buf, path, dir_len);
            dir_path = dir_buf;
        }
    }

    if ((0 == base[0]) || (0 == strcmp(".", base)) ||
        (0 == strcmp("..", base))) {
        goto error;
    }

    dfd = open(dir_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (0 > dfd) {
        goto error;
    }

    if (!entry_is_safe_file_or_missing(dfd, base)) {
        goto error;
    }

    /* All of them, before the oldest one is removed: each attempt lost one
     * more file if there was something else in between */
    for (size_t num = 1; num < max_num_files; ++num) {

        fname_1 = get_numerated_file_name(base, num);

        if ((0 == fname_1) || !entry_is_safe_file_or_missing(dfd, fname_1)) {
            goto error;
        }

        free(fname_1);
        fname_1 = 0;
    }

    fname_2 = get_numerated_file_name(base, max_num_files - 1);

    if (0 == fname_2) {
        goto error;
    }

    if (!entry_is_safe_file_or_missing(dfd, fname_2)) {
        goto error;
    }

    if ((0 != unlinkat(dfd, fname_2, 0)) && (ENOENT != errno)) {
        goto error;
    }

    for (size_t num = max_num_files - 1; num >= 1; --num) {

        LOG_ASSERT(num > 0);

        fname_1 = get_numerated_file_name(base, num - 1);

        if (0 == fname_1) {
            goto error;
        }

        if (!entry_is_safe_file_or_missing(dfd, fname_1)) {
            free(fname_1);
            fname_1 = 0;
            goto error;
        }

        if ((0 != renameat(dfd, fname_1, dfd, fname_2)) && (ENOENT != errno)) {
            free(fname_1);
            fname_1 = 0;
            goto error;
        }

        free(fname_2);
        fname_2 = fname_1;
        fname_1 = 0;
    }

    free(fname_2);
    free(dir_buf);
    close(dfd);

    return true;

error:

    if (0 <= dfd) {
        close(dfd);
    }

    if (0 != dir_buf) {
        free(dir_buf);
    }

    if (0 != fname_2) {
        free(fname_2);
    }

    if (0 != fname_1) {
        free(fname_1);
    }

    return false;
}
