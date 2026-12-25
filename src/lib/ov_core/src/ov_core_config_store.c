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
        @file           ov_core_config_store.c
        @author         Markus Töpfer

        @date           2026-11-20


        ------------------------------------------------------------------------
*/
#include "../include/ov_core_config_store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value.h>
#include <ov_vocs_db/ov_disk_format.h>

/*----------------------------------------------------------------------------*/

#define MAGIC_BYTES 0xdbcc

#define TMP_PREFIX ".ov_pro_cfg_"

/*----------------------------------------------------------------------------*/

struct ov_core_config_store {

    uint16_t magic_bytes;
    ov_core_config_store_config config;

    struct {

        ov_thread_lock lock; // the store in memory, held for no disk access
        bool lock_init;
        ov_value *store;
        uint64_t generation; // of the store, counted with each change

    } data;

    /* The file: one set at a time, from its change of the store in memory
     * to its end (written, or rolled back), outside data.lock. Thus the store
     * in memory is the file again after each set, and the config a failed
     * set rolls back to is the one in the file (not one of a concurrent set
     * whose write was still pending, or which failed too). Waits as long as
     * the disk takes, a get does not (data.lock is held for no disk access).
     * Lock order: file.lock before data.lock, never the other way. */
    struct {

        pthread_mutex_t lock;
        bool lock_init;
        uint64_t generation; // of the store in the file

    } file;

};

/*----------------------------------------------------------------------------*/

/* The configs of all daemons are within one file, which is written here only:
 * its limits are the ones of ov_disk_format.h. (With the ones for the input of
 * others one with more nodes than these was taken for damaged, and all daemons
 * were without configuration.) */

/* What became of a read of the file. Only a file which was read, and has no
 * configs in it, is damaged: one which could not be read (EIO, no memory, no
 * permission, a link, ...) may have the configs of all daemons. */
typedef enum {

    FILE_READ = 0,
    FILE_MISSING,
    FILE_DAMAGED,
    FILE_UNREADABLE // errno tells why

} file_result;

/* Why the file could not be read. A link is not followed (O_NOFOLLOW), which
 * open tells as "Too many levels of symbolic links". */
static const char *unreadable_reason(int error){

    static _Thread_local char buf[128];

    if (EINVAL == error) return "no regular file";
    if (ELOOP == error) return "a symbolic link, which is not followed";
    return ov_arch_strerror(error, buf, sizeof(buf));
}

static ov_value *read_file(const char *path, file_result *result){

    file_result ignored;
    if (!result) result = &ignored;

    *result = FILE_MISSING;
    if (!path || !path[0]) return NULL;

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        if ((ENOENT != errno) && (ENOTDIR != errno)) *result = FILE_UNREADABLE;
        return NULL;
    }

    *result = FILE_UNREADABLE;

    struct stat st = {0};
    if (0 != fstat(fd, &st)) {
        int error = errno;
        close(fd);
        errno = error;
        return NULL;
    }

    // a directory, a device, ...
    if (!S_ISREG(st.st_mode)) {
        close(fd);
        errno = EINVAL;
        return NULL;
    }

    if ((st.st_size <= 0) || ((uint64_t)st.st_size > OV_DISK_JSON_MAX_BYTES)) {
        close(fd);
        *result = FILE_DAMAGED;
        return NULL;
    }

    size_t size = (size_t)st.st_size;
    char *buf = malloc(size + 1);
    if (!buf) {
        close(fd);
        errno = ENOMEM;
        return NULL;
    }

    size_t off = 0;
    while (off < size) {
        ssize_t n = read(fd, buf + off, size - off);
        if (n < 0) {
            int error = errno;
            if (EINTR == error) continue;
            ov_arch_explicit_bzero(buf, off);
            free(buf);
            close(fd);
            errno = error;
            return NULL;
        }
        if (0 == n) break;
        off += (size_t)n;
    }

    close(fd);
    buf[off] = '\0';

    ov_value_error error = {0};
    ov_value *out =
        ov_value_json_parse(buf, off, ov_disk_json_limits(), &error);
    ov_arch_explicit_bzero(buf, off);
    free(buf);

    if (out && !ov_value_is_object(out)) {
        out = ov_value_free(out);
        *result = FILE_DAMAGED;
    } else if (out) {
        *result = FILE_READ;
    } else if (OV_VALUE_ERR_MEMORY == error.code) {
        errno = ENOMEM;
    } else {
        *result = FILE_DAMAGED;
    }

    return out;
}

/*----------------------------------------------------------------------------*/

/* The store as JSON, NULL if it is too large to be stored.
 * Caller must hold self->data.lock */
static char *encode_store_locked(ov_core_config_store *self){

    if (!self || !self->data.store) return NULL;

    char *serialized = ov_value_json_encode(self->data.store);
    if (!serialized) return NULL;

    // not a file which cannot be read again
    if (!ov_disk_json_fits(self->data.store, strlen(serialized) + 1)) {
        ov_log_error("the configs of the daemons are too large to be stored");
        ov_arch_explicit_bzero(serialized, strlen(serialized));
        return ov_data_pointer_free(serialized);
    }

    return serialized;
}

/* Replaces the file by serialized (wiped and freed here).
 * Caller must hold self->file.lock, not self->data.lock */
static bool write_store_file(ov_core_config_store *self, char *serialized){

    char path[2 * PATH_MAX] = {0};
    char tmp_path[2 * PATH_MAX] = {0};
    FILE *fp = NULL;
    int fd = -1;

    if (!self || !serialized) goto error;

    const char *dir =
        (0 != self->config.path[0]) ? self->config.path : OV_CORE_CONFIG_STORE_PATH;

    int r = snprintf(path, sizeof(path), "%s/%s", dir, OV_CORE_CONFIG_STORE_FILE);
    if (r < 0 || (size_t)r >= sizeof(path)) goto error;

    r = snprintf(tmp_path, sizeof(tmp_path), "%s/" TMP_PREFIX "XXXXXX", dir);
    if (r < 0 || (size_t)r >= sizeof(tmp_path)) goto error;

    // (used by a later version meanwhile)
    if (!ov_disk_format_check(dir, "Configs of the daemons")) goto error;
    ov_disk_format_write(dir);

    fd = mkstemp(tmp_path);
    if (fd < 0) goto error;
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);

    if (0 != fchmod(fd, 0600)) {
        close(fd);
        unlink(tmp_path);
        goto error;
    }
    fp = fdopen(fd, "wb");
    if (!fp) {
        close(fd);
        unlink(tmp_path);
        goto error;
    }

    size_t len = strlen(serialized);
    bool write_ok = (len == fwrite(serialized, 1, len, fp));
    if (0 != fflush(fp) || 0 != fsync(fileno(fp)))
        write_ok = false;
    if (0 != fclose(fp))
        write_ok = false;
    fp = NULL;

    ov_arch_explicit_bzero(serialized, len);
    serialized = ov_data_pointer_free(serialized);

    if (!write_ok || (0 != rename(tmp_path, path))) {
        unlink(tmp_path);
        goto error;
    }

    // replaced already: nothing to be undone if this fails
    if (!ov_dir_sync(dir))
        ov_log_warning("failed to sync directory %s", dir);

    return true;
error:
    if (fp) {
        fclose(fp);
        unlink(tmp_path);
    }
    if (serialized) {
        ov_arch_explicit_bzero(serialized, strlen(serialized));
        ov_data_pointer_free(serialized);
    }
    return false;
}

/* Temporary files of a write which never ended (crash, power loss) are
 * removed at start: only one store writes in its directory. */
static size_t remove_stale_temps(const char *dir){

    size_t removed = 0;
    DIR *d = opendir(dir);
    if (!d) return 0;

    struct dirent *entry = NULL;
    while (NULL != (entry = readdir(d))) {

        if (0 != strncmp(entry->d_name, TMP_PREFIX, strlen(TMP_PREFIX)))
            continue;

        struct stat st = {0};
        if ((0 != fstatat(dirfd(d), entry->d_name, &st, AT_SYMLINK_NOFOLLOW)) ||
            !S_ISREG(st.st_mode))
            continue;

        if (0 == unlinkat(dirfd(d), entry->d_name, 0)) {
            ov_log_warning("removed stale temporary file %s/%s", dir,
                           entry->d_name);
            removed++;
        }
    }

    closedir(d);
    return removed;
}

/*----------------------------------------------------------------------------*/

/* The next configuration stored replaces the file. One without configs in it is
 * kept beside it (see ov_disk_keep_aside), instead of losing the
 * configurations of all daemons. */
static void keep_damaged(const char *dir, const char *path){

    char damaged[NAME_MAX + 1] = {0};

    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    if (ov_disk_keep_aside(dfd, OV_CORE_CONFIG_STORE_FILE, damaged,
                           sizeof(damaged)))
        ov_log_error("configs of the daemons not readable, starting without. "
                     "The file is kept as %s/%s", dir, damaged);
    else
        ov_log_error("configs of the daemons at %s not readable, starting "
                     "without", path);

    if (0 <= dfd) close(dfd);
}

/*----------------------------------------------------------------------------*/

static bool init_config(ov_core_config_store_config *config){

    if (!config || !config->loop) goto error;

    if (0 == config->limits.threadlock_timeout_usec)
        config->limits.threadlock_timeout_usec = 1000000;

    return true;
error:
    return false;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static ov_core_config_store *config_store_destroy(ov_core_config_store *self);

ov_core_config_store *ov_core_config_store_create(ov_core_config_store_config config){

    ov_core_config_store *self = NULL;
    if (!init_config(&config)) goto error;

    self = calloc(1, sizeof(ov_core_config_store));
    if (!self) goto error;

    self->magic_bytes = MAGIC_BYTES;
    self->config = config;

    char path[2 * PATH_MAX] = {0};
    const char *dir =
        (0 != self->config.path[0]) ? self->config.path : OV_CORE_CONFIG_STORE_PATH;

    int r = snprintf(path, sizeof(path), "%s/%s", dir, OV_CORE_CONFIG_STORE_FILE);
    if (r < 0 || (size_t)r >= sizeof(path)) goto error;

    // the configs are not kept then, but there is no reason not to start
    const bool dir_ok = ov_dir_tree_create(dir);
    if (!dir_ok)
        ov_log_warning("configs of the daemons cannot be stored at %s", dir);

    if (!ov_thread_lock_init(&self->data.lock, config.limits.threadlock_timeout_usec))
        goto error;
    self->data.lock_init = true;

    if (0 != pthread_mutex_init(&self->file.lock, NULL)) goto error;
    self->file.lock_init = true;

    // of a later version: neither read nor changed
    if (dir_ok && !ov_disk_format_check(dir, "Configs of the daemons"))
        goto error;

    (void)remove_stale_temps(dir);

    file_result result = FILE_MISSING;
    self->data.store = read_file(path, &result);

    if (FILE_DAMAGED == result) keep_damaged(dir, path);

    if (dir_ok && (FILE_UNREADABLE == result)) {

        /* Not without them: the daemons had no configuration, and the next one
         * stored replaced the file. The next start reads it, or somebody has
         * to look at it. */
        ov_log_error("configs of the daemons at %s cannot be read (%s), not "
                     "starting without. The file is left as it is.", path,
                     unreadable_reason(errno));
        goto error;
    }

    if (!self->data.store)
        self->data.store = ov_value_object();
    if (!self->data.store) goto error;

    return self;
error:
    config_store_destroy(self);
    return NULL;

}

/*----------------------------------------------------------------------------*/

/* Frees it without the magic-bytes check, used by create and free (the
 * analyzer cannot follow the magic bytes through ov_magic_u16 and would
 * report the partly created instance as leaked) */
static ov_core_config_store *config_store_destroy(ov_core_config_store *self){

    if (!self) return NULL;

    if (self->data.lock_init) {
        ov_thread_lock_clear(&self->data.lock);
        self->data.lock_init = false;
    }

    if (self->file.lock_init) {
        pthread_mutex_destroy(&self->file.lock);
        self->file.lock_init = false;
    }
    self->data.store = ov_value_free(self->data.store);

    return ov_data_pointer_free(self);
}

/*----------------------------------------------------------------------------*/

ov_core_config_store *ov_core_config_store_free(ov_core_config_store *self){

    if (!ov_core_config_store_cast(self)) return self;

    return config_store_destroy(self);
}

/*----------------------------------------------------------------------------*/

ov_core_config_store *ov_core_config_store_cast(const void *self){

    if (!self) goto error;

    if (ov_magic_u16(self) == MAGIC_BYTES) return (ov_core_config_store *)self;
error:
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      CONFIG FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_value *ov_core_config_store_get(ov_core_config_store *self, 
    const char *type, const char *name){

    ov_value *out = NULL;

    if (!self || !type || !name) goto error;

    /* Waits as long as it takes (ov_thread_lock_lock warns each
     * threadlock_timeout_usec, it does not give up), but not for the disk:
     * a set writes the file outside the lock. For an error the daemon asks
     * again (cb_retry of ov_core_client). */
    if (!ov_thread_lock_lock(&self->data.lock)) goto error;

    ov_value *type_data = ov_value_object_get(self->data.store, type);
    if (!type_data) goto done;

    ov_value *data = ov_value_object_get(type_data, name);
    if (!data) goto done;

    if (!ov_value_copy((void**)&out, data)) {
        ov_thread_lock_unlock(&self->data.lock);
        goto error;
    }

done:
    ov_thread_lock_unlock(&self->data.lock);
    if (!out) out = ov_value_object();
    return out;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Sets the config of type and name to value (taken), or deletes it for NULL.
 * Caller holds self->data.lock */
static bool store_put_locked(ov_core_config_store *self, const char *type,
                             const char *name, ov_value *value){

    ov_value *type_data = ov_value_object_get(self->data.store, type);

    if (!type_data) {

        if (!value) return true;

        type_data = ov_value_object();
        if (!type_data ||
            !ov_value_object_set(self->data.store, type, type_data)) {
            ov_value_free(type_data);
            ov_value_free(value);
            return false;
        }
    }

    if (!value) {
        ov_value_object_del(type_data, name);
        return true;
    }

    if (!ov_value_object_set(type_data, name, value)) {
        ov_value_free(value);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_core_config_store_set(ov_core_config_store *self, 
    const char *type, const char *name, const ov_value *input){

    ov_value *data = NULL;
    ov_value *old = NULL;
    char *serialized = NULL;
    bool result = false;

    if (!self || !type || !name || !ov_value_is_object(input)) goto error;

    if (!ov_value_copy((void**)&data, input)) goto error;

    /* One set at a time until it is written or rolled back (see file.lock):
     * the store in memory is the file when it starts. */
    pthread_mutex_lock(&self->file.lock);

    /* The change and its JSON under data.lock (waits as long as it takes,
     * see ov_core_config_store_get), the file is written outside it */
    if (!ov_thread_lock_lock(&self->data.lock)) {
        pthread_mutex_unlock(&self->file.lock);
        goto error;
    }

    const ov_value *current = ov_value_object_get(
        ov_value_object_get(self->data.store, type), name);

    result = !current || ov_value_copy((void **)&old, current);

    bool changed = false;

    if (result) {
        changed = store_put_locked(self, type, name, data);
        data = NULL; // taken (freed on failure)
        if (changed) ++self->data.generation;
        serialized = changed ? encode_store_locked(self) : NULL;
        result = (NULL != serialized);
    }

    if (changed && !result) {

        /* Set, but not serializable/oversize: rolled back immediately under
         * data.lock so no reader observes it */
        if (!store_put_locked(self, type, name, old))
            ov_log_error("config of %s %s not stored, but kept until "
                         "the next change", type, name);
        old = NULL;
        self->data.generation = self->file.generation;
    }

    ov_thread_lock_unlock(&self->data.lock);

    if (result) {

        result = write_store_file(self, serialized);
        serialized = NULL;

        if (result) {

            self->file.generation = self->data.generation;

        } else if (ov_thread_lock_lock(&self->data.lock)) {

            /* A config which is not stored is not used either: the one
             * before (which is the one in the file) is restored. */
            if (!store_put_locked(self, type, name, old))
                ov_log_error("config of %s %s not stored, but kept until "
                             "the next change", type, name);
            old = NULL;
            self->data.generation = self->file.generation;
            ov_thread_lock_unlock(&self->data.lock);

        } else {

            ov_log_error("config of %s %s not stored, but kept until the "
                         "next change", type, name);
        }
    }

    pthread_mutex_unlock(&self->file.lock);

    if (!result) goto error;

    ov_value_free(old);
    return true;

error:
    if (old) ov_value_free(old);
    ov_value_free(data);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_core_config_store_get_all(ov_core_config_store *self){

    ov_value *out = NULL;

    if (!ov_core_config_store_cast(self)) return NULL;

    // waits as long as it takes, not for the disk: see ov_core_config_store_get
    if (!ov_thread_lock_lock(&self->data.lock)) return NULL;

    if (!ov_value_copy((void**)&out, self->data.store))
        out = ov_value_free(out);

    ov_thread_lock_unlock(&self->data.lock);
    return out;
}
