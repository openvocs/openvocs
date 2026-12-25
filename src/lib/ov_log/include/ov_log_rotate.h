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
        @file           ov_log_rotate.h
        @author         Michael J. Beer, DLR/GSOC
        @copyright      (c) 2022 German Aerospace Center DLR e.V. (GSOC)

        @brief          Numbered log file rotation helper.

        ------------------------------------------------------------------------
*/
#ifndef OV_LOG_ROTATE_H
#define OV_LOG_ROTATE_H

#include <stdbool.h>
#include <stdlib.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Upper bound on the number of rotated log files kept (inclusive). */
#define OV_LOG_ROTATE_MAX_FILES 1000

/*----------------------------------------------------------------------------*/

/**
 * Rename path to path.001, path.001 to path.002 and so on, removing file
 * number max_num_files - 1 so at most max_num_files files are kept (including
 * the new active log file at path, which does not exist after the call).
 *
 * With max_num_files == 1 the active file at path is removed. Refuses to
 * rotate empty paths, paths ending with '/', symbolic links, or directories.
 *
 * @param path           base path of the active log file
 * @param max_num_files  maximum number of files to keep (1..OV_LOG_ROTATE_MAX_FILES)
 * @return               true on success, false on invalid arguments or I/O error
 */
bool ov_log_rotate_files(char const *path, size_t max_num_files);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
