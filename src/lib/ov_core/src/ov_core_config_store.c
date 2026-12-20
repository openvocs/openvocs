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

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value.h>

/*----------------------------------------------------------------------------*/

#define MAGIC_BYTES 0xdbcc

/*----------------------------------------------------------------------------*/

struct ov_core_config_store {

    uint16_t magic_bytes;
    ov_core_config_store_config config;

    struct {

        ov_thread_lock lock;
        bool lock_init;
        ov_value *store;

    } data;

};

/*----------------------------------------------------------------------------*/

/* The configs of all daemons are within one file, which is written here only:
 * read with the limits for the input of others, one with more nodes than these
 * was taken for damaged, and all daemons were without configuration. */
#define FILE_MAX_BYTES (512ULL * 1024ULL * 1024ULL)

static ov_value *read_file(const char *path){

    if (!path || !path[0]) return NULL;

    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NULL;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) ||
        (st.st_size <= 0) || ((uint64_t)st.st_size > FILE_MAX_BYTES)) {
        close(fd);
        return NULL;
    }

    size_t size = (size_t)st.st_size;
    char *buf = malloc(size + 1);
    if (!buf) {
        close(fd);
        return NULL;
    }

    size_t off = 0;
    while (off < size) {
        ssize_t n = read(fd, buf + off, size - off);
        if (n < 0) {
            if (EINTR == errno) continue;
            ov_arch_explicit_bzero(buf, off);
            free(buf);
            close(fd);
            return NULL;
        }
        if (0 == n) break;
        off += (size_t)n;
    }

    close(fd);
    buf[off] = '\0';

    ov_value_config config = ov_value_config_default();
    config.limits.max_depth = OV_VALUE_MAX_DEPTH_LIMIT;
    config.limits.max_nodes = FILE_MAX_BYTES;
    config.limits.max_string_length = FILE_MAX_BYTES;
    config.limits.max_input_size = FILE_MAX_BYTES;

    ov_value *out = ov_value_json_parse(buf, off, config, NULL);
    ov_arch_explicit_bzero(buf, off);
    free(buf);
    return out;
}

/*----------------------------------------------------------------------------*/

/* Caller must hold self->data.lock */
static bool persist_config_locked(ov_core_config_store *self){

    char path[2 * PATH_MAX] = {0};
    char tmp_path[2 * PATH_MAX] = {0};
    char *serialized = NULL;
    FILE *fp = NULL;
    int fd = -1;

    if (!self || !self->data.store) goto error;

    const char *dir =
        (0 != self->config.path[0]) ? self->config.path : OV_CORE_CONFIG_STORE_PATH;

    int r = snprintf(path, sizeof(path), "%s/%s", dir, OV_CORE_CONFIG_STORE_FILE);
    if (r < 0 || (size_t)r >= sizeof(path)) goto error;

    r = snprintf(tmp_path, sizeof(tmp_path), "%s/.ov_pro_cfg_XXXXXX", dir);
    if (r < 0 || (size_t)r >= sizeof(tmp_path)) goto error;

    serialized = ov_value_json_encode(self->data.store);
    if (!serialized) goto error;

    // not a file which cannot be read again
    if (FILE_MAX_BYTES < strlen(serialized)) {
        ov_log_error("the configs of the daemons are too large to be stored");
        goto error;
    }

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

/* The next configuration stored replaces the file. One which cannot be read is
 * kept beside it, instead of losing the configurations of all daemons. */
static void keep_damaged(const char *path){

    char damaged[2 * PATH_MAX + 10] = {0};

    if (0 != access(path, F_OK)) return;

    int n = snprintf(damaged, sizeof(damaged), "%s.damaged", path);
    if ((n <= 0) || ((size_t)n >= sizeof(damaged))) {
        ov_log_error("configs of the daemons at %s not readable, starting "
                     "without", path);
        return;
    }

    if (0 == rename(path, damaged))
        ov_log_error("configs of the daemons not readable, starting without. "
                     "The file is kept as %s", damaged);
    else
        ov_log_error("configs of the daemons at %s not readable, starting "
                     "without", path);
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
    if (!ov_dir_tree_create(dir))
        ov_log_warning("configs of the daemons cannot be stored at %s", dir);

    if (!ov_thread_lock_init(&self->data.lock, config.limits.threadlock_timeout_usec))
        goto error;
    self->data.lock_init = true;

    self->data.store = read_file(path);
    if (self->data.store && !ov_value_is_object(self->data.store)) {
        self->data.store = ov_value_free(self->data.store);
    }
    if (!self->data.store)
        keep_damaged(path);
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

    // waits as long as it takes: a change is written to the disk meanwhile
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

bool ov_core_config_store_set(ov_core_config_store *self, 
    const char *type, const char *name, const ov_value *input){

    ov_value *data = NULL;
    ov_value *old = NULL;

    if (!self || !type || !name || !ov_value_is_object(input)) goto error;

    if (!ov_value_copy((void**)&data, input)) goto error;

    // waits as long as it takes: another set writes to the disk meanwhile
    if (!ov_thread_lock_lock(&self->data.lock)) goto error;

    ov_value *type_data = ov_value_object_get(self->data.store, type);

    if (!type_data) {
        type_data = ov_value_object();
        if (!type_data || !ov_value_object_set(self->data.store, type, type_data)) {
            ov_value_free(type_data);
            ov_thread_lock_unlock(&self->data.lock);
            goto error;
        }
    }

    const ov_value *current = ov_value_object_get(type_data, name);
    bool result = !current || ov_value_copy((void**)&old, current);

    result = result && ov_value_object_set(type_data, name, data);
    if (result) {
        data = NULL;
        result = persist_config_locked(self);

        // a config which is not stored is not used either
        if (!result && old && ov_value_object_set(type_data, name, old))
            old = NULL;
        else if (!result)
            ov_value_object_del(type_data, name);
    }

    ov_thread_lock_unlock(&self->data.lock);
    if (!result) goto error;

    ov_value_free(old);
    return true;

error:
    ov_value_free(old);
    ov_value_free(data);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_core_config_store_get_all(ov_core_config_store *self){

    ov_value *out = NULL;

    if (!ov_core_config_store_cast(self)) return NULL;

    // waits as long as it takes: a set writes to the disk meanwhile
    if (!ov_thread_lock_lock(&self->data.lock)) return NULL;

    if (!ov_value_copy((void**)&out, self->data.store))
        out = ov_value_free(out);

    ov_thread_lock_unlock(&self->data.lock);
    return out;
}
