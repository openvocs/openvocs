/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_e2e_password_dir.c

        ov_cc_mixer, ov_cc_ice_proxy, ov_cc_vad and ov_cc_merge send the password of a
        file named by ov_cc to their manager, and take a file below
        /etc/openvocs/services/ only (OV_MIXER_DAEMON_PASSWORD_DIR and the
        like, constants of the build). A test which starts the services as
        they are built, without being root, has no file there.

        This library is loaded into the services by the tests of
        scripts/smoke_test.py and scripts/e2e_test.py (LD_PRELOAD,
        DYLD_INSERT_LIBRARIES). It replaces the directory, and nothing else,
        with the one of the environment variable OV_E2E_PASSWORD_DIR: the
        check itself is the one of the library, and refuses a file which is
        not below that directory as well.

        Never part of an installation.

        ------------------------------------------------------------------------
*/
#define _GNU_SOURCE

#include <dlfcn.h>
#include <stdbool.h>
#include <stdlib.h>

bool ov_peer_login_path_allowed(const char *path, const char *dir);

/*----------------------------------------------------------------------------*/

static const char *directory(const char *dir) {

    const char *test = getenv("OV_E2E_PASSWORD_DIR");
    return (test && test[0]) ? test : dir;
}

/*----------------------------------------------------------------------------*/

#ifdef __APPLE__

/* dyld replaces the function for all but this library, which calls the one
 * of ov_app */

static bool path_allowed(const char *path, const char *dir) {

    return ov_peer_login_path_allowed(path, directory(dir));
}

__attribute__((used)) static struct {
    const void *replacement;
    const void *replaced;
} interpose[] __attribute__((section("__DATA,__interpose"))) = {
    {(const void *)path_allowed, (const void *)ov_peer_login_path_allowed}};

#else

/* Found before the one of ov_app, which is the next one */

bool ov_peer_login_path_allowed(const char *path, const char *dir) {

    bool (*original)(const char *, const char *) =
        (bool (*)(const char *, const char *))dlsym(
            RTLD_NEXT, "ov_peer_login_path_allowed");

    if (!original) return false;

    return original(path, directory(dir));
}

#endif
