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
        @file           ov_source_file.c
        @author         Markus Toepfer

        @date           2020-02-10

        @brief          Simple tool to generate

                        Some new module files:

                                include/ov_*.h
                                src/ov_*.c
                                src/ov_*_test.c

                        Or some new module projects, using @see ov_source_file

        ------------------------------------------------------------------------
*/

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <ov_source_file/ov_source_file.h>

static bool help_or_version_requested(int argc, char *argv[]) {

    for (int i = 1; i < argc; ++i) {

        if (0 == strcmp(argv[i], "--"))
            break;

        if ((0 == strcmp(argv[i], "-h")) || (0 == strcmp(argv[i], "--help")) ||
            (0 == strcmp(argv[i], "-v")) || (0 == strcmp(argv[i], "--version")))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

int main(int argc, char *argv[]) {

    size_t size = 1000;
    char buffer[size];
    memset(buffer, 0, size);

    char path[PATH_MAX];
    memset(path, 0, PATH_MAX);

    ov_source_file_config config = {0};

    if (!ov_source_file_read_user_input(argc, argv, &config,
                                        OV_SOURCE_FILE_NAME)) {

        /* The help and the version were printed as asked for, but the exit
         * was a failure */
        if (help_or_version_requested(argc, argv))
            return EXIT_SUCCESS;

        fprintf(stderr, "Failed to read user input - see %s --help\n", argv[0]);
        goto error;
    }

    /* These were silently replaced by the openvocs settings below */
    if (config.copyright.owner || config.copyright.note || config.project.url)
        fprintf(stderr, "Ignoring owner, note and webpage given: openvocs "
                        "sources use fixed ones\n");

    if (!config.copyright.author) {

        if (!ov_source_file_get_git_author(buffer, size))
            goto error;

        /* The newline of the git output became part of the author */
        buffer[strcspn(buffer, "\r\n")] = 0;

        config.copyright.author = buffer;
    }

    if (!config.project.path) {

        if (!getcwd(path, PATH_MAX))
            goto error;

        config.project.path = path;
    }

    /* ... override openvocs specific settings */

    config.project.url = "https://openvocs.org";
    config.copyright.owner = "Spacecomms GmbH";
    config.copyright.note = "This file is part of the openvocs project. "
                            "https://openvocs.org";

    if (!config.project.create) {

        if (!ov_source_file_create_source_files(&config))
            goto error;
    } else {

        if (!ov_source_file_create_project(&config))
            goto error;
    }

    return EXIT_SUCCESS;
error:
    return EXIT_FAILURE;
}
