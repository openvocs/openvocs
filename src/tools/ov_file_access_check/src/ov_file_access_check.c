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
        @file           ov_file_access_check.c
        @author         Markus Töpfer

        @date           2021-11-04


        ------------------------------------------------------------------------
*/

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ov_net/ov_config.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_utils.h>
#include <ov_io/ov_domain.h>

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    struct stat statbuf = {0};
    errno = 0;

    const char *path = ov_config_path_from_command_line(argc, argv);

    // -v: the version was all that was asked for
    if (path == VERSION_REQUEST_ONLY)
        return EXIT_SUCCESS;

    /* The sentinels were checked as paths (e.g. a file
     * "VERSION_REQUEST_ONLY"), no path failed without a word. */
    if (path == OV_CONFIG_ARGS_INVALID)
        goto error;

    if (!path) {
        fprintf(stderr, "usage: %s -c <file> [-v]\n", argv[0]);
        goto error;
    }

    if (access(path, F_OK) == -1) {
        fprintf(stdout, "access failed errno %i|%s\n", errno, strerror(errno));
        goto error;
    }

    if (0 != stat(path, &statbuf)) {
        fprintf(stdout, "stat failed errno %i|%s\n", errno, strerror(errno));
        goto error;
    }

    mode_t mode = statbuf.st_mode & S_IFMT;

    if (mode == S_IFDIR) {
        fprintf(stdout, "mode is dir\n");
        goto error;
    }

    if (mode == S_IFSOCK) {

        /* A socket cannot be opened (ENXIO): each socket failed. */
        if (0 != access(path, R_OK | W_OK)) {
            fprintf(stdout, "access to socket failed errno %i|%s\n", errno,
                    strerror(errno));
            goto error;
        }

    } else if ((mode == S_IFIFO) || (mode == S_IFREG)) {

        /* A FIFO without writer was waited for, for ever. */
        int fd = -1;
        fd = open(path, O_RDONLY | O_NONBLOCK);

        if (0 > fd) {
            fprintf(stdout, "open failed errno %i|%s\n", errno,
                    strerror(errno));
            goto error;
        }

        close(fd);
    }

    fprintf(stdout, "OK %s\n", path);
    return EXIT_SUCCESS;

error:
    return EXIT_FAILURE;
}