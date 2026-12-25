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
*//**
        @file           ov_app_test_plugin_trust.h
        @author         Markus Töpfer
        @date           2026-12-21

        For the tests (of ov_vocs, ov_core) which load ov_app_test_plugin
        from the build tree: whether ov_app_plugins would load it there at
        all. A plugin is loaded only if it and each directory up to / belongs
        to root or this user and nobody else may write to it. A build under
        umask 002, or below a directory such as /tmp, cannot load it: the
        tests skip what needs the plugin instead of failing. What the test
        expects of the place it runs in, taken apart from the code under test.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_test_plugin_trust_h
#define ov_app_test_plugin_trust_h

#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ov_test/testrun.h>

/**
    Whether a file or directory is as ov_app_plugins wants it: owned by
    root or this user, and neither group nor others may write to it.

    @param st       result of lstat of the file or directory
*/
static inline bool ov_app_test_plugin_owned_safely(const struct stat *st) {

    return (0 == (st->st_mode & (S_IWGRP | S_IWOTH))) &&
           ((0 == st->st_uid) || (geteuid() == st->st_uid));
}

/**
    Whether ov_app_plugins would load the plugin name in directory, as far
    as file modes and owners go: the plugin and each directory up to /.
    Logs why not.

    @param directory    directory of the plugin
    @param name         name of the plugin, without .so
    @param test         name of the test which is skipped, for the log
*/
static inline bool ov_app_test_plugin_loadable(const char *directory,
                                               const char *name,
                                               const char *test) {

    char file[PATH_MAX] = {0};
    char path[PATH_MAX] = {0};
    struct stat st = {0};

    int n = snprintf(file, sizeof(file), "%s/%s.so", directory, name);
    if ((0 > n) || ((size_t)n >= sizeof(file)) || !realpath(file, path) ||
        (0 != lstat(path, &st)) || !S_ISREG(st.st_mode) ||
        !ov_app_test_plugin_owned_safely(&st)) {
        testrun_log("%s skipped: %s is missing, or no regular file of root "
                    "or this user, or others may write to it",
                    test, file);
        return false;
    }

    char *slash = strrchr(path, '/');

    while (slash) {

        if (slash == path) {
            slash[1] = 0;
        } else {
            *slash = 0;
        }

        if ((0 != lstat(path, &st)) || !S_ISDIR(st.st_mode) ||
            !ov_app_test_plugin_owned_safely(&st)) {
            testrun_log("%s skipped: %s cannot be loaded, %s is no directory "
                        "of root or this user, or others may write to it",
                        test, file, path);
            return false;
        }

        if (0 == strcmp(path, "/")) break;
        slash = strrchr(path, '/');
    }

    return true;
}

#endif /* ov_app_test_plugin_trust_h */
