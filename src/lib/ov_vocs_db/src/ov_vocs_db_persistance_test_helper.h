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
        @file           ov_vocs_db_persistance_test_helper.h
        @author         Markus

        @date           2022-07-26

        Shared temporary-directory and disk-check helpers for the split
        ov_vocs_db_persistance test suites.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_db_persistance_test_helper_h
#define ov_vocs_db_persistance_test_helper_h

#include "ov_vocs_db_persistance_internal.h"
#include <ov_test/testrun.h>
#include <ov_base/ov_time.h>
#include "../include/ov_vocs_test_db.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <unistd.h>

#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif

static inline void pathf(char *out, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static inline void pathf(char *out, const char *fmt, ...) {

    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, PATH_MAX, fmt, ap);
    va_end(ap);
}

/*----------------------------------------------------------------------------*/

static inline bool make_tmp_dir(char *out) {

    pathf(out, "/tmp/ov_vocs_db_persistance_test.XXXXXX");
    return NULL != mkdtemp(out);
}

/*----------------------------------------------------------------------------*/

static inline bool path_exists(const char *path) {

    struct stat st = {0};
    return 0 == lstat(path, &st);
}

/*----------------------------------------------------------------------------*/

static inline mode_t path_mode(const char *path) {

    struct stat st = {0};
    if (0 != lstat(path, &st))
        return 0;
    return st.st_mode & 07777;
}

/*----------------------------------------------------------------------------*/

static inline size_t count_entries_with_prefix(const char *dir_path,
                                        const char *prefix) {

    size_t count = 0;
    DIR *dir = opendir(dir_path);
    if (!dir)
        return 0;

    struct dirent *entry = NULL;
    while ((entry = readdir(dir)) != NULL) {
        if (0 == strncmp(entry->d_name, prefix, strlen(prefix)))
            count++;
    }

    closedir(dir);
    return count;
}

/*----------------------------------------------------------------------------*/

/**
    Load the DB of the resources. Test programs run in parallel, and a DB is
    used by one process only: wait until no other one has it.
*/
static inline bool load_resources(ov_vocs_db_persistance *self) {

    for (size_t i = 0; i < 500; i++) {

        if (ov_vocs_db_persistance_load(self))
            return true;

        // (something else is wrong)
        if (-1 < self->lock_fd)
            return false;

        usleep(20 * 1000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/**
    Load the test resources (read only) into db and save them to root.
    Returns the persistance instance, its path is root afterwards.
*/
static inline ov_vocs_db_persistance *setup_copy(ov_event_loop *loop, ov_vocs_db *db,
                                          const char *root) {

    ov_vocs_db_persistance *self =
        ov_vocs_db_persistance_create((ov_vocs_db_persistance_config){
            .loop = loop, .db = db, .path = OV_TEST_RESOURCE_DIR});

    if (!self)
        return NULL;

    if (!load_resources(self))
        goto error;

    memset(self->config.path, 0, PATH_MAX);
    strncpy(self->config.path, root, PATH_MAX - 1);

    if (!ov_vocs_db_persistance_save(self))
        goto error;

    return self;
error:
    ov_vocs_db_persistance_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/**
    Load root into a new DB and check whether project@localhost and the
    user admin of localhost are there.
*/
static inline bool disk_has_test_data(ov_event_loop *loop, const char *root) {

    bool result = false;

    ov_vocs_db *db = ov_vocs_db_create((ov_vocs_db_config){0});
    ov_vocs_db_persistance_config c =
        (ov_vocs_db_persistance_config){.loop = loop, .db = db};
    strncpy(c.path, root, PATH_MAX - 1);

    ov_vocs_db_persistance *p = ov_vocs_db_persistance_create(c);
    if (!p)
        goto done;

    /* (what is on disk, also while another persistance holds the root:
     * without its lock) */
    if (!ov_vocs_db_persistance_i_load_unlocked(p))
        goto done;

    ov_value *auth = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);

    result =
        (NULL != ov_value_pointer_get(auth, "/localhost/projects/project@localhost")) &&
        (NULL != ov_value_pointer_get(auth, "/localhost/users/admin"));

    ov_value_free(auth);

done:
    ov_vocs_db_persistance_free(p);
    ov_vocs_db_free(db);
    return result;
}

/*----------------------------------------------------------------------------*/

static inline bool load_root_into(ov_event_loop *loop, ov_vocs_db *db,
                           const char *root) {

    ov_vocs_db_persistance_config c =
        (ov_vocs_db_persistance_config){.loop = loop, .db = db};
    strncpy(c.path, root, PATH_MAX - 1);

    ov_vocs_db_persistance *p = ov_vocs_db_persistance_create(c);
    if (!p)
        return false;

    // (without the lock, see disk_has_test_data)
    bool result = ov_vocs_db_persistance_i_load_unlocked(p);
    ov_vocs_db_persistance_free(p);
    return result;
}


#endif /* ov_vocs_db_persistance_test_helper_h */
