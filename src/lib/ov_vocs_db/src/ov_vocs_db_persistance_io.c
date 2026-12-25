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
        @file           ov_vocs_db_persistance_io.c
        @author         Markus

        @date           2022-07-26

        Atomic filesystem persistence (save, swap_in, leftover cleanup and load).

        ------------------------------------------------------------------------
*/
#include "ov_vocs_db_persistance_internal.h"

#include <ctype.h>
#include <sys/file.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_data_function.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <stdint.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      FILE HELPERS
 *
 *      ------------------------------------------------------------------------
 */

static bool path_join(char *out, size_t size, const char *a, const char *b) {

    /* snprintf returns the length it would have written, a truncation is
     * >= size (it was checked for == PATH_MAX only) */
    int r = snprintf(out, size, "%s/%s", a, b);
    if ((r < 0) || ((size_t)r >= size)) {
        ov_log_error("path too long %s/%s", a, b);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool sync_dir(const char *path) {

    int fd = IMPL_OPEN(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (-1 == fd) {
        ov_log_error("failed to open directory %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
        return false;
    }

    bool ok = (0 == fsync(fd));
    if (!ok)
        ov_log_error("failed to sync directory %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));

    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool write_all(int fd, const char *buffer, size_t size) {

    size_t done = 0;

    while (done < size) {

        ssize_t r = write(fd, buffer + done, size - done);

        if (r < 0) {

            if (EINTR == errno)
                continue;

            return false;
        }

        if (0 == r)
            return false;

        done += (size_t)r;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
    Write value to fd and sync it, fd is closed in any case. Pretty is for
    the files somebody edits: the state of 1000 users and loops is 4 times as
    large with it.
*/
static bool write_json_fd(int fd, const ov_value *value, bool pretty) {

    char *buffer = NULL;
    size_t len = 0;
    bool ok = false;

    if (-1 == fd)
        goto done;

    buffer = pretty ? ov_value_json_encode_pretty(value, 2)
                    : ov_value_json_encode(value);
    if (!buffer)
        goto done;

    len = strlen(buffer);

    // (with the newline: as the one which is read)
    if (!ov_disk_json_fits(value, len + 1)) {
        ov_log_error("DB file of %zu bytes not saved: it could not be loaded",
                     len);
        goto done;
    }

    if (!write_all(fd, buffer, len) || !write_all(fd, "\n", 1))
        goto done;

    if (0 != fsync(fd))
        goto done;

    ok = true;

done:
    if (-1 != fd) {
        if (0 != close(fd))
            ok = false;
    }

    if (buffer && len > 0)
        ov_arch_explicit_bzero(buffer, len);
    free(buffer);
    return ok;
}

/*----------------------------------------------------------------------------*/

/**
    Create a new file at path (which must not exist) with mode 0600 and
    write value to it.
*/
static bool write_json_new_file(const char *path, const ov_value *value) {

    int fd =
        IMPL_OPEN(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                  IMPL_FILE_MODE);

    if (-1 == fd) {
        ov_log_error("failed to create %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
        return false;
    }

    if (!write_json_fd(fd, value, true)) {
        ov_log_error("failed to write %s", path);
        unlink(path);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
    Make sure the root directory exists, a new one is created with mode
    0700 (its parents with the defaults).
*/
static bool root_dir_ensure(const char *path) {

    struct stat st = {0};
    char parent[PATH_MAX] = {0};

    if (0 == stat(path, &st)) {

        if (S_ISDIR(st.st_mode))
            return true;

        ov_log_error("%s is no directory", path);
        return false;
    }

    if (ENOENT != errno) {
        ov_log_error("cannot access %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
        return false;
    }

    size_t len = strnlen(path, PATH_MAX);
    if ((0 == len) || (len >= PATH_MAX))
        return false;

    memcpy(parent, path, len);

    while ((len > 1) && ('/' == parent[len - 1]))
        parent[--len] = 0;

    char *slash = strrchr(parent, '/');

    if (slash && (slash != parent)) {

        *slash = 0;

        if (!ov_dir_access_to_path(parent) && !ov_dir_tree_create(parent)) {
            ov_log_error("failed to create directory %s", parent);
            return false;
        }
    }

    if (0 != IMPL_MKDIR(path, IMPL_DIR_MODE)) {

        if (EEXIST != errno) {
            ov_log_error("failed to create directory %s: %s", path,
                         ov_arch_strerror(errno, (char[128]){0}, 128));
            return false;
        }

        struct stat existing = {0};
        if ((0 != stat(path, &existing)) || !S_ISDIR(existing.st_mode)) {
            ov_log_error("%s exists and is not a directory", path);
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/**
    Leftovers of an interrupted save at root (auth.new.*, auth.old.*).

    If auth exists, all of them are removed. If auth does not exist but an
    auth.old.* does, a save was interrupted between its two renames: the
    data is in auth.old.*, nothing is removed and false is returned.
*/
static bool cleanup_leftovers(const char *root, bool auth_exists) {

    char sub[PATH_MAX] = {0};
    bool ok = true;

    DIR *dir = opendir(root);
    if (!dir) {
        ov_log_error("failed to open directory %s", root);
        return false;
    }

    struct dirent *entry = NULL;

    if (!auth_exists) {

        while ((entry = readdir(dir)) != NULL) {

            if (0 == strncmp(entry->d_name, IMPL_AUTH_OLD_PREFIX,
                             strlen(IMPL_AUTH_OLD_PREFIX))) {

                ov_log_error("%s/%s exists without %s/" IMPL_AUTH_DIR
                             " - a save was interrupted, restore it "
                             "manually",
                             root, entry->d_name, root);
                ok = false;
            }
        }

        rewinddir(dir);

        if (!ok)
            goto done;
    }

    while ((entry = readdir(dir)) != NULL) {

        bool is_auth_leftover =
            (0 == strncmp(entry->d_name, IMPL_AUTH_NEW_PREFIX,
                          strlen(IMPL_AUTH_NEW_PREFIX))) ||
            (0 == strncmp(entry->d_name, IMPL_AUTH_OLD_PREFIX,
                          strlen(IMPL_AUTH_OLD_PREFIX)));
        bool is_state_leftover =
            (0 == strncmp(entry->d_name, IMPL_STATE_TMP_PREFIX,
                          strlen(IMPL_STATE_TMP_PREFIX)));

        if (!is_auth_leftover && !is_state_leftover)
            continue;

        if (!path_join(sub, sizeof(sub), root, entry->d_name))
            continue;

        ov_log_warning("removing leftover of an interrupted save %s", sub);

        if (is_state_leftover) {
            if (0 != unlink(sub))
                ov_log_error("failed to remove %s: %s", sub, ov_arch_strerror(errno, (char[128]){0}, 128));
        } else if (!ov_dir_tree_remove(sub)) {
            ov_log_error("failed to remove %s", sub);
        }
    }

done:
    closedir(dir);
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SAVE
 *
 *      ------------------------------------------------------------------------
 */



/*
 *  The directory of an entity (domain or project) within parent, a new one
 *  of the tree being written: path/<key> if the file system takes it.
 *
 *  Ids are compared exactly, the file system may not: on one which ignores
 *  case or normalization (APFS, HFS+, NTFS, ...) "P" and "p" are the same
 *  name, mkdir of the second failed with EEXIST and with it every save of
 *  auth, of all domains, until one of them was deleted. A name the file
 *  system refuses (EILSEQ of an id which is no UTF-8 there, ...) failed
 *  each save the same way.
 *
 *  The id is the "id" of config.json, the name of the directory is not
 *  read (auth_load_domain): such an entity is written to another name,
 *  "~<n>-<the letters and digits of the id>", the first n free.
 */
#define IMPL_ENTITY_DIR_ALT_MAX 100000

static bool make_entity_dir(char *path, size_t size, const char *parent,
                            const char *key) {

    if (!path_join(path, size, parent, key))
        return false;

    if (0 == IMPL_MKDIR(path, IMPL_DIR_MODE))
        return true;

    int err = errno;

    if ((EEXIST != err) && (EILSEQ != err) && (EINVAL != err) &&
        (ENAMETOOLONG != err)) {
        ov_log_error("failed to create directory %s: %s", path,
                     ov_arch_strerror(err, (char[128]){0}, 128));
        return false;
    }

    char plain[65] = {0};
    size_t len = 0;

    for (const char *c = key; *c && (len + 1 < sizeof(plain)); ++c) {

        if (isalnum((unsigned char)*c) || ('-' == *c) || ('_' == *c))
            plain[len++] = *c;
    }

    for (unsigned n = 1; n <= IMPL_ENTITY_DIR_ALT_MAX; ++n) {

        char name[96] = {0};
        snprintf(name, sizeof(name), "~%u-%s", n, plain);

        if (!path_join(path, size, parent, name))
            return false;

        if (0 == IMPL_MKDIR(path, IMPL_DIR_MODE)) {

            // only EEXIST is about another entity
            ov_log_warning("entity %s of %s saved as %s: the file system %s "
                           "(%s)",
                           ov_string_sanitize(key), parent, name,
                           (EEXIST == err)
                               ? "takes the id for another one"
                               : "refuses the id as name of a directory",
                           ov_arch_strerror(err, (char[128]){0}, 128));
            return true;
        }

        if (EEXIST != errno)
            break;
    }

    ov_log_error("failed to create a directory for %s in %s: %s",
                 ov_string_sanitize(key), parent,
                 ov_arch_strerror(errno, (char[128]){0}, 128));
    return false;
}

/*
 *  Write some entity (domain or project) to path/<key>:
 *
 *      {
 *          "<key>" :               // domain id
 *          {
 *              "id" : ...
 *              "users" : {}, "roles" : {}, "loops" : {},
 *              "projects" : {}
 *          }
 *      }
 *
 *  becomes path/<key>/config.json (the entity without projects) and a
 *  directory path/<key>/<project id> for each of the projects.
 */
bool ov_vocs_db_persistance_i_save_config(const char *key, ov_value *item, void *data) {

    ov_value *copy = NULL;
    char path[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};

    if (!key)
        return true;

    struct container_write *container = (struct container_write *)data;
    ov_value *entity = ov_value_cast(item);

    if (!entity || !container)
        goto error;

    if (!id_is_safe_path_component((const char *)key)) {

        ov_log_error("refusing to save entity with id \"%s\" - not usable "
                     "as name of a directory",
                     (const char *)key);
        goto error;
    }

    if (!make_entity_dir(path, sizeof(path), container->path,
                         (const char *)key) ||
        !path_join(file, sizeof(file), path,
                   OV_VOCS_DB_PERSISTANCE_CONFIG_FILE))
        goto error;

    if (!ov_value_copy((void **)&copy, entity))
        goto error;

    if (!container->is_project)
        ov_value_object_del(copy, OV_KEY_PROJECTS);

    if (!write_json_new_file(file, copy))
        goto error;

    copy = ov_value_free(copy);

    if (!container->is_project) {

        ov_value *projects = ov_value_object_get(entity, OV_KEY_PROJECTS);

        if (projects) {

            if (!ov_value_is_object(projects))
                goto error;

            struct container_write sub = {.path = path, .is_project = true};

            if (!ov_value_object_for_each(projects, &sub, ov_vocs_db_persistance_i_save_config))
                goto error;
        }
    }

    return sync_dir(path);

error:
    ov_value_free(copy);
    return false;
}

/*----------------------------------------------------------------------------*/

#if defined(__linux__) && defined(SYS_renameat2)
#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE (1 << 1)
#endif
#define IMPL_HAVE_RENAME_EXCHANGE 1

/* Swap a and b atomically, may be replaced by a test */
#ifndef IMPL_RENAME_EXCHANGE
#define IMPL_RENAME_EXCHANGE(a, b)                                             \
    syscall(SYS_renameat2, AT_FDCWD, (a), AT_FDCWD, (b), RENAME_EXCHANGE)
#endif

#elif defined(__APPLE__) && defined(RENAME_SWAP)
#define IMPL_HAVE_RENAME_EXCHANGE 1

#ifndef IMPL_RENAME_EXCHANGE
#define IMPL_RENAME_EXCHANGE(a, b) renamex_np((a), (b), RENAME_SWAP)
#endif

#endif

/**
    Replace auth with the complete tree at tmp. On error auth is unchanged
    (the caller removes tmp).
*/
static bool swap_in(const char *root, const char *auth, const char *tmp) {

    struct stat st = {0};
    char old[PATH_MAX] = {0};

    if (0 != lstat(auth, &st)) {

        if (ENOENT != errno)
            goto error;

        if (0 != rename(tmp, auth))
            goto error;

        return sync_dir(root);
    }

#ifdef IMPL_HAVE_RENAME_EXCHANGE

    if (0 == IMPL_RENAME_EXCHANGE(tmp, auth)) {

        /* tmp is the old tree now */

        sync_dir(root);

        if (!ov_dir_tree_remove(tmp))
            ov_log_error("failed to remove the old tree %s", tmp);

        return true;
    }

    if ((EINVAL != errno) && (ENOSYS != errno) && (EOPNOTSUPP != errno) &&
        (ENOTSUP != errno))
        goto error;

#endif

    /* Two renames: auth -> auth.old.XXXXXX, tmp -> auth. Between them there
     * is no auth, cleanup_leftovers refuses to remove auth.old.* then. */

    if (!path_join(old, sizeof(old), root, IMPL_AUTH_OLD_PREFIX "XXXXXX"))
        goto error;

    if (!mkdtemp(old))
        goto error;

    /* reserved a unique name, auth may be no directory */
    rmdir(old);

    if (0 != rename(auth, old))
        goto error;

    if (0 != rename(tmp, auth)) {

        int e = errno;

        if (0 != rename(old, auth))
            ov_log_error("failed to restore %s from %s", auth, old);

        errno = e;
        goto error;
    }

    sync_dir(root);

    if (!ov_dir_tree_remove(old))
        ov_log_error("failed to remove the old tree %s", old);

    return true;

error:
    ov_log_error("failed to replace %s with %s: %s", auth, tmp,
                 ov_arch_strerror(errno, (char[128]){0}, 128));
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_lock_root(ov_vocs_db_persistance *self,
                                       bool create) {

    OV_ASSERT(self);

    const char *root = self->config.path;

    if ((-1 < self->lock_fd) && (0 == strcmp(self->lock_path, root)))
        return true;

    // the root changed: the lock is the one of the root
    if (-1 < self->lock_fd) {
        close(self->lock_fd);
        self->lock_fd = -1;
        self->lock_path[0] = 0;
    }

    struct stat st = {0};
    if (!create && (0 != stat(root, &st)))
        return true; // nothing to load, taken by the first save

    if (create && !root_dir_ensure(root))
        return false;

    /* The root dir itself is locked (no file is created for it, a DB of
     * the resources is loaded too) */
    int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (-1 == fd) {
        ov_log_error("DB failed to open %s: %s", root, ov_arch_strerror(errno, (char[128]){0}, 128));
        return false;
    }

    if (0 != flock(fd, LOCK_EX | LOCK_NB)) {
        ov_log_error("DB %s is used by another process (%s): the snapshots "
                     "of both would replace each other's changes",
                     root, ov_arch_strerror(errno, (char[128]){0}, 128));
        close(fd);
        return false;
    }

    self->lock_fd = fd;
    snprintf(self->lock_path, sizeof(self->lock_path), "%s", root);
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_vocs_db *db_acquire(ov_vocs_db_persistance *self) {

    if (!self)
        return NULL;

    if (!self->ref_lock_init)
        return self->config.db;

    pthread_mutex_lock(&self->ref_lock);
    ov_vocs_db *db = self->config.db;
    if (db)
        self->active_db_ops++;
    pthread_mutex_unlock(&self->ref_lock);
    return db;
}

static void db_release(ov_vocs_db_persistance *self, ov_vocs_db *db) {

    if (!self || !db || !self->ref_lock_init)
        return;

    pthread_mutex_lock(&self->ref_lock);
    if (self->active_db_ops > 0)
        self->active_db_ops--;
    if (0 == self->active_db_ops)
        pthread_cond_broadcast(&self->ref_cond);
    pthread_mutex_unlock(&self->ref_lock);
}

/*----------------------------------------------------------------------------*/

/* SHA-256 of auth or state as JSON. The JSON contains secrets: wiped. */
static bool json_digest(const ov_value *value, uint8_t out[32]) {

    char *str = ov_value_json_encode(value);
    if (!str)
        return false;

    size_t len = strlen(str);
    unsigned int size = 0;
    uint8_t md[EVP_MAX_MD_SIZE] = {0};

    bool ok = (1 == EVP_Digest(str, len, md, &size, EVP_sha256(), NULL)) &&
              (32 == size);

    if (ok)
        memcpy(out, md, 32);

    OPENSSL_cleanse(str, len);
    str = ov_data_pointer_free(str);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* First step of a save of auth: the data to write, taken out of the DB.
 *
 * The mark of a change which is not saved yet (auth_dirty) is taken BEFORE
 * the data is: whoever changes auth and marks from now on keeps its mark.
 * Cleared after the write, the mark of a change made in between (by a
 * thread which did not get the lock) was lost with a save which does not
 * contain the change.
 *
 * @param was_dirty     the mark taken, to be set again if the save fails
 * @returns NULL if there is no data */
static ov_value *auth_eject(ov_vocs_db_persistance *self, bool *was_dirty) {

    *was_dirty = false;

    ov_vocs_db *db = db_acquire(self);
    if (!db) {
        ov_log_error("DB no auth data to save (detached)");
        return NULL;
    }

    if (self->ref_lock_init) {
        pthread_mutex_lock(&self->ref_lock);
        *was_dirty = self->auth_dirty;
        self->auth_dirty = false;
        pthread_mutex_unlock(&self->ref_lock);
    }

    ov_value *out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_AUTH);
    db_release(self, db);

    if (!out)
        ov_log_error("DB no auth data to save");

    return out;
}

/*----------------------------------------------------------------------------*/

/* Second step: write what was taken out (auth_eject) */
static bool auth_write(ov_vocs_db_persistance *self, const ov_value *out,
                       bool skip_unchanged) {

    bool result = false;
    bool created = false;

    char auth[PATH_MAX] = {0};
    char tmp[PATH_MAX] = {0};

    const char *root = self->config.path;

    if (!root_dir_ensure(root) || !ov_disk_format_check(root, "DB"))
        goto done;

    if (!path_join(auth, sizeof(auth), root, IMPL_AUTH_DIR) ||
        !path_join(tmp, sizeof(tmp), root, IMPL_AUTH_NEW_PREFIX "XXXXXX"))
        goto done;

    struct stat st = {0};
    bool auth_exists = false;
    if (0 == lstat(auth, &st)) {
        auth_exists = true;
    } else if (ENOENT != errno) {
        ov_log_error("failed to stat %s: %s", auth, ov_arch_strerror(errno, (char[128]){0}, 128));
        goto done;
    }

    /* Nothing changed since the last write to this very place, and what
     * was written is still there: nothing to write. */
    uint8_t digest[32] = {0};
    bool has_digest = json_digest(out, digest);

    if (skip_unchanged && auth_exists && has_digest && self->saved_auth_set &&
        (0 == strcmp(self->saved_auth_path, root)) &&
        (0 == memcmp(self->saved_auth_digest, digest, sizeof(digest)))) {
        result = true;
        goto done;
    }

    if (!cleanup_leftovers(root, auth_exists))
        goto done;

    ov_disk_format_write(root);

    /* mkdtemp creates the directory with mode 0700 */
    if (!mkdtemp(tmp)) {
        ov_log_error("failed to create directory %s: %s", tmp, ov_arch_strerror(errno, (char[128]){0}, 128));
        goto done;
    }

    created = true;

    struct container_write container = {.path = tmp, .is_project = false};

    if (!ov_value_object_for_each(out, &container, ov_vocs_db_persistance_i_save_config))
        goto done;

    if (!sync_dir(tmp))
        goto done;

    if (!swap_in(root, auth, tmp))
        goto done;

    created = false;
    result = true;

    // what is on disk now, see saved_auth_digest
    self->auth_writes++;
    self->saved_auth_set = has_digest;
    memcpy(self->saved_auth_digest, digest, sizeof(digest));
    snprintf(self->saved_auth_path, sizeof(self->saved_auth_path), "%s", root);

done:

    if (created && !ov_dir_tree_remove(tmp))
        ov_log_error("failed to remove %s", tmp);

    return result;
}

/*----------------------------------------------------------------------------*/

static bool wipe_item(size_t index, ov_value *item, void *userdata);

/* Zeroes each string of a tree in place: the copy of auth taken out of
 * the DB holds the password hashes, which were left in freed memory. */
static bool wipe_strings(const char *key, ov_value *value, void *userdata) {

    UNUSED(key);
    UNUSED(userdata);

    if (ov_value_is_object(value))
        return ov_value_object_for_each(value, NULL, wipe_strings);

    if (ov_value_is_array(value))
        return ov_value_array_for_each(value, NULL, wipe_item);

    const char *str = ov_value_get_string(value);
    size_t len = ov_value_get_string_len(value);

    if (str && (len > 0))
        wipe((void *)str, len);

    return true;
}

static bool wipe_item(size_t index, ov_value *item, void *userdata) {

    UNUSED(index);
    return wipe_strings(NULL, item, userdata);
}

/*----------------------------------------------------------------------------*/

static bool persist_auth(ov_vocs_db_persistance *self, bool skip_unchanged) {

    OV_ASSERT(self);

    // one process per DB, see lock_fd
    if (!ov_vocs_db_persistance_i_lock_root(self, true))
        return false;

    if (self->save_blocked) {

        ov_log_error("DB refusing to save auth to %s: the last load failed, "
                     "the data on disk is kept",
                     self->config.path);
        return false;
    }

    bool was_dirty = false;
    ov_value *out = auth_eject(self, &was_dirty);

    bool result = out && auth_write(self, out, skip_unchanged);

    // not saved: what was left to save is left still
    if (!result && was_dirty)
        ov_vocs_db_persistance_i_set_auth_dirty(self, true);

    wipe_strings(NULL, out, NULL);
    out = ov_value_free(out);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_persist_auth(ov_vocs_db_persistance *self) {

    return persist_auth(self, false);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_snapshot_auth(ov_vocs_db_persistance *self) {

    return persist_auth(self, true);
}

/*----------------------------------------------------------------------------*/

/* A state is never on disk without auth: a load takes that for a DB which
 * lost its auth. If nothing was saved yet, auth is saved now, it may have
 * its first snapshot later than the state. */
static bool auth_saved_once(ov_vocs_db_persistance *self) {

    char auth[PATH_MAX] = {0};
    struct stat st = {0};

    if (!path_join(auth, sizeof(auth), self->config.path, IMPL_AUTH_DIR))
        return false;

    if (0 == lstat(auth, &st))
        return true;

    return (ENOENT == errno) && ov_vocs_db_persistance_i_persist_auth(self);
}

/*----------------------------------------------------------------------------*/

/**
    Write state.json via a temporary file, after auth if there is none yet.

    If the DB has no state (eject returns NULL with errno 0) there is nothing
    to save, which is success: an existing state.json is kept as it is.
*/
static bool persist_state(ov_vocs_db_persistance *self, bool skip_unchanged) {

    OV_ASSERT(self);

    // one process per DB, see lock_fd
    if (!ov_vocs_db_persistance_i_lock_root(self, true))
        return false;

    bool result = false;

    char path[PATH_MAX] = {0};
    char tmp[PATH_MAX] = {0};

    ov_value *out = NULL;

    if (self->save_blocked || self->state_save_blocked) {

        ov_log_error("DB refusing to save state to %s: the last load failed, "
                     "the data on disk is kept",
                     self->config.path);
        goto done;
    }

    ov_vocs_db *db = db_acquire(self);
    if (!db)
        goto done;

    out = ov_vocs_db_eject(db, OV_VOCS_DB_TYPE_STATE);
    const int err = out ? 0 : errno;
    db_release(self, db);

    // there is a state, but no memory to take it out: it is not saved
    if (0 != err) {
        ov_log_error("DB failed to save state to %s: %s", self->config.path,
                     ov_arch_strerror(err, (char[128]){0}, 128));
        goto done;
    }

    if (!out)
        return true;

    const char *root = self->config.path;

    if (!root_dir_ensure(root) || !ov_disk_format_check(root, "DB"))
        goto done;

    if (!auth_saved_once(self))
        goto done;

    if (!path_join(path, sizeof(path), root, IMPL_STATE_FILE) ||
        !path_join(tmp, sizeof(tmp), root, IMPL_STATE_TMP_PREFIX "XXXXXX"))
        goto done;

    // (as for auth, see auth_write)
    struct stat st = {0};
    uint8_t digest[32] = {0};
    bool has_digest = json_digest(out, digest);

    if (skip_unchanged && has_digest && self->saved_state_set &&
        (0 == lstat(path, &st)) &&
        (0 == strcmp(self->saved_state_path, root)) &&
        (0 == memcmp(self->saved_state_digest, digest, sizeof(digest)))) {
        result = true;
        goto done;
    }

    ov_disk_format_write(root);

    /* mkstemp creates the file with mode 0600 */
    int fd = mkstemp(tmp);
    if (-1 == fd) {
        ov_log_error("failed to create %s: %s", tmp, ov_arch_strerror(errno, (char[128]){0}, 128));
        goto done;
    }
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    if (!write_json_fd(fd, out, false)) {
        ov_log_error("failed to write %s", tmp);
        unlink(tmp);
        goto done;
    }

    if (0 != rename(tmp, path)) {
        ov_log_error("failed to rename %s to %s: %s", tmp, path,
                     ov_arch_strerror(errno, (char[128]){0}, 128));
        unlink(tmp);
        goto done;
    }

    result = sync_dir(root);

    self->state_writes++;
    self->saved_state_set = result && has_digest;
    memcpy(self->saved_state_digest, digest, sizeof(digest));
    snprintf(self->saved_state_path, sizeof(self->saved_state_path), "%s",
             root);

done:
    out = ov_value_free(out);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_persist_state(ov_vocs_db_persistance *self) {

    return persist_state(self, false);
}

/*----------------------------------------------------------------------------*/

bool ov_vocs_db_persistance_i_snapshot_state(ov_vocs_db_persistance *self) {

    return persist_state(self, true);
}


/*
 *      ------------------------------------------------------------------------
 *
 *      LOAD
 *
 *      ------------------------------------------------------------------------
 */

/**
    Entries of a directory to load: dot entries (., .., .git) are ignored,
    as are entries which are no directories. Links are ignored, a dangling
    link made the whole load fail and a link may point anywhere.

    @returns 1 for a directory to load, 0 to skip, -1 on error
*/
static int entry_is_dir_to_load(const char *path, const char *name) {

    struct stat st = {0};

    if ('.' == name[0])
        return 0;

    if (0 != lstat(path, &st)) {
        ov_log_error("cannot access %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
        return -1;
    }

    if (S_ISLNK(st.st_mode)) {
        ov_log_warning("ignoring link %s", path);
        return 0;
    }

    if (!S_ISDIR(st.st_mode)) {
        return 0;
    }

    return 1;
}

/*----------------------------------------------------------------------------*/

/**
    Read path/config.json, which must contain an id.
*/
static ov_value *read_regular_json_file(const char *path) {

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (-1 == fd) {
        ov_log_error("failed to open %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
        return NULL;
    }

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode)) {
        ov_log_error("%s is not a regular file", path);
        close(fd);
        return NULL;
    }

    if ((st.st_size < 0) || ((uint64_t)st.st_size > OV_DISK_JSON_MAX_BYTES)) {
        ov_log_error("%s exceeds maximum allowed size", path);
        close(fd);
        return NULL;
    }

    size_t size = (size_t)st.st_size;
    char *buf = malloc(size + 1);
    if (!buf) {
        close(fd);
        return NULL;
    }

    size_t done = 0;
    while (done < size) {
        ssize_t r = read(fd, buf + done, size - done);
        if (r < 0) {
            if (EINTR == errno)
                continue;
            ov_arch_explicit_bzero(buf, done);
            free(buf);
            close(fd);
            return NULL;
        }
        if (0 == r)
            break;
        done += (size_t)r;
    }
    close(fd);
    buf[done] = '\0';

    /* Written by this DB: with the limits for input of others it saved what
     * it did not load again (100000 nodes are a state of 100 users with 10
     * roles and 35 loops each). */
    ov_value *val = ov_value_json_parse(buf, done, ov_disk_json_limits(), NULL);
    ov_arch_explicit_bzero(buf, done);
    free(buf);
    return val;
}

static ov_value *read_entity_config(const char *path, const char **id) {

    char file[PATH_MAX] = {0};

    if (!path_join(file, sizeof(file), path,
                   OV_VOCS_DB_PERSISTANCE_CONFIG_FILE))
        return NULL;

    ov_value *val = read_regular_json_file(file);
    if (!val) {
        ov_log_error("failed to read %s", file);
        return NULL;
    }

    *id = ov_value_get_string(ov_value_object_get(val, OV_KEY_ID));

    if (!*id || !ov_value_is_object(val)) {
        ov_log_error("%s without id", file);
        return ov_value_free(val);
    }

    return val;
}

/*----------------------------------------------------------------------------*/

static bool auth_load_domain(ov_value *data, const char *path) {

    /* We expect to be at some domain folder, each sub folder is a project
     * folder. Whatever fails, fails the domain (a missing project made the
     * domain load as success without the project). */

    OV_ASSERT(data);
    OV_ASSERT(path);

    char sub[PATH_MAX] = {0};

    ov_value *config = NULL;
    ov_value *projects = NULL;
    ov_value *project = NULL;
    DIR *dir = NULL;

    const char *id = NULL;

    config = read_entity_config(path, &id);
    if (!config)
        goto error;

    projects = ov_value_object();
    if (!projects)
        goto error;

    dir = opendir(path);
    if (!dir) {
        ov_log_error("failed to open directory %s", path);
        goto error;
    }

    struct dirent *entry = NULL;

    for (;;) {

        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (0 != errno) {
                ov_log_error("readdir failed on %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
                goto error;
            }
            break;
        }

        if ('.' == entry->d_name[0])
            continue;

        if (!path_join(sub, sizeof(sub), path, entry->d_name))
            goto error;

        int r = entry_is_dir_to_load(sub, entry->d_name);
        if (r < 0)
            goto error;
        if (r == 0)
            continue;

        const char *project_id = NULL;
        project = read_entity_config(sub, &project_id);
        if (!project)
            goto error;

        if (ov_value_object_get(projects, project_id)) {
            ov_log_error("project %s twice in %s", project_id, path);
            goto error;
        }

        if (!ov_value_object_set(projects, project_id, project))
            goto error;

        project = NULL;
    }

    closedir(dir);
    dir = NULL;

    if (ov_value_object_get(data, id)) {
        ov_log_error("domain %s twice, again at %s", id, path);
        goto error;
    }

    if (!ov_value_object_set(config, OV_KEY_PROJECTS, projects))
        goto error;

    projects = NULL;

    if (!ov_value_object_set(data, id, config))
        goto error;

    return true;
error:
    if (dir)
        closedir(dir);
    ov_value_free(project);
    ov_value_free(config);
    ov_value_free(projects);
    return false;
}

/*----------------------------------------------------------------------------*/

/**
    Load all domains at path. If any of them fails, all of it fails: a
    partial result was injected as success, and the next save deleted the
    domains which failed to load.
*/
static ov_value *load_auth_from_path(const char *path) {

    char sub[PATH_MAX] = {0};

    ov_value *out = ov_value_object();
    DIR *dir = NULL;

    if (!out)
        goto error;

    dir = opendir(path);
    if (!dir) {
        ov_log_error("failed to open directory %s", path);
        goto error;
    }

    struct dirent *entry = NULL;

    for (;;) {

        errno = 0;
        entry = readdir(dir);
        if (!entry) {
            if (0 != errno) {
                ov_log_error("readdir failed on %s: %s", path, ov_arch_strerror(errno, (char[128]){0}, 128));
                goto error;
            }
            break;
        }

        if ('.' == entry->d_name[0])
            continue;

        if (!path_join(sub, sizeof(sub), path, entry->d_name))
            goto error;

        int r = entry_is_dir_to_load(sub, entry->d_name);
        if (r < 0)
            goto error;
        if (r == 0)
            continue;

        if (!auth_load_domain(out, sub)) {
            ov_log_error("failed to load domain at %s", sub);
            goto error;
        }
    }

    closedir(dir);
    return out;
error:
    if (dir)
        closedir(dir);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Without auth: whether there is nothing of a DB at root, so that nothing
 * is lost if one is saved there. false if there is something which no DB
 * without auth has (the auth of an interrupted save, a state), or if root
 * cannot be read. */
static bool root_is_unused(const char *root) {

    struct stat st = {0};

    // (a link to nowhere is not missing)
    if ((0 != lstat(root, &st)) && (ENOENT == errno))
        return true;

    DIR *dir = opendir(root);
    if (!dir) {
        ov_log_error("DB cannot read %s: %s", root, ov_arch_strerror(errno, (char[128]){0}, 128));
        return false;
    }

    bool unused = true;
    struct dirent *entry = NULL;

    errno = 0;

    while ((entry = readdir(dir)) != NULL) {

        if ((0 == strcmp(entry->d_name, IMPL_STATE_FILE)) ||
            (0 == strncmp(entry->d_name, IMPL_AUTH_OLD_PREFIX,
                          strlen(IMPL_AUTH_OLD_PREFIX)))) {

            ov_log_error("DB %s/%s exists without %s/" IMPL_AUTH_DIR
                         ", restore it manually",
                         root, entry->d_name, root);
            unused = false;
        }

        errno = 0;
    }

    if (0 != errno) {
        ov_log_error("DB cannot read %s: %s", root, ov_arch_strerror(errno, (char[128]){0}, 128));
        unused = false;
    }

    closedir(dir);
    return unused;
}

/*----------------------------------------------------------------------------*/

ov_vocs_db_load_result
ov_vocs_db_persistance_i_load_unlocked(ov_vocs_db_persistance *self) {

    char auth[PATH_MAX] = {0};
    char state[PATH_MAX] = {0};
    struct stat st = {0};

    ov_value *val = NULL;

    const char *root = self->config.path;

    if (!path_join(auth, sizeof(auth), root, IMPL_AUTH_DIR) ||
        !path_join(state, sizeof(state), root, IMPL_STATE_FILE))
        goto blocked;

    // one of a later version may be anything, also one without auth
    if (!ov_disk_format_check(root, "DB"))
        goto blocked;

    if (0 != lstat(auth, &st)) {

        if (ENOENT != errno) {
            ov_log_error("DB cannot access %s: %s", auth, ov_arch_strerror(errno, (char[128]){0}, 128));
            goto blocked;
        }

        if (!root_is_unused(root))
            goto blocked;

        self->save_blocked = false;
        self->state_save_blocked = false;

        ov_log_warning("DB nothing saved yet at %s", root);
        return OV_VOCS_DB_LOAD_EMPTY;
    }

    if (!S_ISDIR(st.st_mode)) {
        ov_log_error("DB %s is not a directory", auth);
        goto blocked;
    }

    val = load_auth_from_path(auth);
    if (!val)
        goto blocked;

    /* inject takes val on success only */
    ov_vocs_db *db = db_acquire(self);
    bool injected = db && ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_AUTH, val);
    db_release(self, db);
    if (!injected) {
        ov_log_error("DB refused the data loaded from %s: the error above "
                     "tells the id. Correct it in "
                     "%s/<domain>/" OV_VOCS_DB_PERSISTANCE_CONFIG_FILE
                     " (of a project: %s/<domain>/<project>/"
                     OV_VOCS_DB_PERSISTANCE_CONFIG_FILE ")",
                     auth, auth, auth);
        val = ov_value_free(val);
        goto blocked;
    }

    val = NULL;
    self->save_blocked = false;

    ov_log_debug("DB load auth from %s", auth);

    if (0 != lstat(state, &st)) {
        if (ENOENT == errno) {
            self->state_save_blocked = false;
            ov_log_debug("DB no state at %s", state);
            return OV_VOCS_DB_LOAD_OK;
        }
        ov_log_error("DB cannot access state %s: %s", state, ov_arch_strerror(errno, (char[128]){0}, 128));
        self->state_save_blocked = true;
        return OV_VOCS_DB_LOAD_NO_STATE;
    }

    val = read_regular_json_file(state);

    db = db_acquire(self);
    injected = val && db && ov_vocs_db_inject(db, OV_VOCS_DB_TYPE_STATE, val);
    db_release(self, db);
    if (!injected) {

        ov_log_error("DB failed to load state from %s", state);
        val = ov_value_free(val);
        self->state_save_blocked = true;
        return OV_VOCS_DB_LOAD_NO_STATE;
    }

    self->state_save_blocked = false;
    ov_log_debug("DB load state from %s", state);
    return OV_VOCS_DB_LOAD_OK;

blocked:
    ov_log_error("DB failed to load from %s - saving is refused until a "
                 "load succeeds",
                 root);
    self->save_blocked = true;
    self->state_save_blocked = true;
    return OV_VOCS_DB_LOAD_FAILED;
}

