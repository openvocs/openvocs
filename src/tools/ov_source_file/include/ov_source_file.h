/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_source_file.h
        @author         Markus Toepfer

        @date           2019-02-10

        @brief          Function set to create ov_* module files and
                        sub project folders.

        ------------------------------------------------------------------------
*/

#ifndef ov_source_file_h
#define ov_source_file_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

typedef struct ov_source_file_config ov_source_file_config;

#include <stdio.h>
#include <stdlib.h>

#include "ov_copyright.h"
#include <ov_base/ov_version.h>

/** Default subdirectory name for generated public header files. */
#define OV_SOURCE_FILE_FOLDER_INCLUDE "include"
/** Default subdirectory name for generated C source and test files. */
#define OV_SOURCE_FILE_FOLDER_SOURCE "src"
/** Tag name used for author metadata in generated headers. */
#define OV_SOURCE_FILE_TAG_AUTHOR "author"
/** Default module name identifier for ov_source_file. */
#define OV_SOURCE_FILE_NAME "ov_source_file"

/*----------------------------------------------------------------------------*/

/** Configuration for generating openvocs module source files or subprojects. */
struct ov_source_file_config {

    struct {

        const char *name; /**< Module or subproject name. */
        const char *path; /**< Target directory path. */
        const char *url;  /**< Optional project URL to include in headers. */

        bool create; /**< If true, create a full subproject directory tree. */

    } project; /**< Target project settings. */

    ov_copyright_config copyright; /**< Copyright and license header settings. */
};

/*----------------------------------------------------------------------------*/

/**
        Read input from commandline for an ov_source_file_config.

        @note @p config MUST be zero-initialized before the first call (or
              previously populated by this function). Any heap-allocated
              `copyright.gpl_parameter` stored in @p config is owned by
              @p config and MUST be released via ov_source_file_config_clear()
              when no longer needed.

        @param argc     argument count
        @param argv     argument vector
        @param config   config to fill (zero-initialized before first call)
        @param app_name name of the implementation binary, using the functions
*/
bool ov_source_file_read_user_input(int argc, char *argv[],
                                    ov_source_file_config *config,
                                    const char *app_name);

/*----------------------------------------------------------------------------*/

/**
        Release any heap allocations owned by @p config (such as
        `config->copyright.gpl_parameter` allocated by
        ov_source_file_read_user_input()) and zero-initialize @p config.

        @param config   config to clear (NULL is ignored)
*/
void ov_source_file_config_clear(ov_source_file_config *config);

/*----------------------------------------------------------------------------*/

/**
        Read the git author from the environment,
        and write to buffer of size.
*/
bool ov_source_file_get_git_author(char *buffer, size_t size);

/*----------------------------------------------------------------------------*/

/**
        Create the source files include/NAME.h src/NAME.c src/NAME_test.c
        using the config provided.
*/
bool ov_source_file_create_source_files(ov_source_file_config *config);

/*----------------------------------------------------------------------------*/

/**
        Create a new subproject with form:

        NAME
        |
        |- include
        |   | - NAME.h
        |
        |- src
        |   | NAME.c
        |   | NAME_test.c
        |
        |- makefile
*/
bool ov_source_file_create_project(ov_source_file_config *config);

/*----------------------------------------------------------------------------*/

/**
        Write some intro and outro around some text lines.
*/
char *ov_source_file_insert_at_each_line(const char *text, const char *intro,
                                         const char *outro);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_source_file_h */