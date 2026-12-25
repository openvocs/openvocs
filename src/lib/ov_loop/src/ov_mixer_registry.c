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
        @file           ov_mixer_registry.c
        @author         Töpfer, Markus

        @date           2026-01-14


        ------------------------------------------------------------------------
*/
#include "../include/ov_mixer_registry.h"

#include <ov_base/ov_dict.h>
#include <ov_base/ov_id.h>
#include <ov_net/ov_socket.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_log/ov_log.h>
#include <ov_base/ov_utils.h>

#define OV_MIXER_REGISTRY_MAGIC_BYTES 0x3106
#define OV_MIXER_REGISTRY_MAX 4096

struct ov_mixer_registry {

    uint16_t magic_bytes;

    ov_thread_lock lock;
    bool lock_init;
    ov_dict *users;
    ov_dict *sockets;
};

/*----------------------------------------------------------------------------*/

static ov_mixer_registry *mixer_registry_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_MIXER_REGISTRY_MAGIC_BYTES)
        return NULL;

    return (ov_mixer_registry *)data;
}

/*----------------------------------------------------------------------------*/

/* The lock is waited for (ov_thread_lock warns each timeout), it fails on
 * an error only (e.g. a call while the thread holds it): the caller then
 * returns what it returns for no mixer, which is logged here */
static bool registry_lock(ov_mixer_registry *self, const char *function) {

    if (ov_thread_lock_lock(&self->lock))
        return true;

    ov_log_warning("mixer registry: %s: lock not acquired - answered as "
                   "without mixer",
                   function);
    return false;
}

/*----------------------------------------------------------------------------*/

ov_mixer_registry *ov_mixer_registry_create(ov_mixer_registry_config config) {

    if (0 == config.limits.threadlock_timeout_usec)
        config.limits.threadlock_timeout_usec = 100000;

    ov_mixer_registry *self = calloc(1, sizeof(ov_mixer_registry));
    if (!self)
        goto error;

    self->magic_bytes = OV_MIXER_REGISTRY_MAGIC_BYTES;

    self->users = ov_dict_create(ov_dict_string_key_config(255));
    if (!self->users)
        goto error;

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    self->sockets = ov_dict_create(d_config);
    if (!self->sockets)
        goto error;

    if (!ov_thread_lock_init(&self->lock,
                             config.limits.threadlock_timeout_usec))
        goto error;
    self->lock_init = true;

    return self;
error:
    /* Not by ov_mixer_registry_free, which checks what it is: the analyzer
     * cannot tell it and saw a leak */
    if (self) {
        if (self->lock_init)
            ov_thread_lock_clear(&self->lock);
        ov_dict_free(self->users);
        ov_dict_free(self->sockets);
        free(self);
    }
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mixer_registry *ov_mixer_registry_free(ov_mixer_registry *self) {

    if (!self)
        return NULL;

    if (!mixer_registry_cast(self))
        return self;

    if (self->lock_init) {
        if (!registry_lock(self, __func__))
            return self;
        self->users = ov_dict_free(self->users);
        self->sockets = ov_dict_free(self->sockets);
        self->magic_bytes = 0;
        ov_thread_lock_unlock(&self->lock);
        ov_thread_lock_clear(&self->lock);
    } else {
        self->users = ov_dict_free(self->users);
        self->sockets = ov_dict_free(self->sockets);
        self->magic_bytes = 0;
    }

    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_registry_register_mixer(ov_mixer_registry *self, int socket,
                                      const ov_socket_data *remote) {

    if (!mixer_registry_cast(self) || !remote || (0 >= socket))
        goto error;

    if (!registry_lock(self, __func__))
        goto error;

    /* A mixer registered again is some new mixer: the user of the former
     * one is not the user of this one. Save old user before mutating sockets
     * so an OOM failure in ov_dict_set leaves users and sockets consistent. */

    char old_user[OV_HOST_NAME_MAX] = {0};
    ov_mixer_data *old = ov_dict_get(self->sockets, (void *)(intptr_t)socket);

    if (!old && (ov_dict_count(self->sockets) >= OV_MIXER_REGISTRY_MAX)) {
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    ov_mixer_data *val = calloc(1, sizeof(ov_mixer_data));
    if (!val) {
        ov_thread_lock_unlock(&self->lock);
        goto error;
    }

    if (old && (0 != old->user[0])) {
        snprintf(old_user, sizeof(old_user), "%s", old->user);
    }

    val->socket = socket;
    val->remote = *remote;
    memset(val->user, 0, OV_HOST_NAME_MAX);

    bool result =
        ov_dict_set(self->sockets, (void *)(intptr_t)socket, val, NULL);

    if (result && (0 != old_user[0])) {
        ov_dict_del(self->users, old_user);
    }

    ov_thread_lock_unlock(&self->lock);

    if (!result)
        val = ov_data_pointer_free(val);

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_registry_unregister_mixer(ov_mixer_registry *self, int socket) {

    if (!mixer_registry_cast(self) || (0 >= socket))
        goto error;

    if (!registry_lock(self, __func__))
        goto error;

    ov_mixer_data *data = ov_dict_get(self->sockets, (void *)(intptr_t)socket);
    if (data && (0 != data->user[0])) {
        ov_dict_del(self->users, data->user);
    }

    bool result = ov_dict_del(self->sockets, (void *)(intptr_t)socket);

    ov_thread_lock_unlock(&self->lock);

    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container {

    int slot;
    int user;
};

/*----------------------------------------------------------------------------*/

static bool find_unused_mixer(const void *key, void *val, void *data) {

    if (!key)
        return true;

    struct container *container = (struct container *)data;
    if (container->slot != 0)
        return false;

    ov_mixer_data *mixer = (ov_mixer_data *)val;

    if (0 == strlen(mixer->user)) {

        container->slot = (int)((intptr_t)key);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_mixer_data ov_mixer_registry_acquire_user(ov_mixer_registry *self,
                                             const char *uuid) {

    ov_mixer_data data = {0};

    if (!mixer_registry_cast(self) || !uuid)
        goto error;

    // the uuid is stored with its terminating zero
    if ((0 == uuid[0]) || (OV_HOST_NAME_MAX <= strlen(uuid)))
        goto error;

    struct container container = (struct container){.slot = 0};
    bool result = false;

    if (!registry_lock(self, __func__))
        goto error;

    /* A user who acquired some mixer already got another one, the first
     * one was never released: it stayed in use without a user reachable
     * until the mixer unregistered. The user keeps the mixer it has. */

    if (ov_dict_is_set(self->users, uuid)) {

        intptr_t acquired = (intptr_t)ov_dict_get(self->users, uuid);

        ov_mixer_data *mixer = ov_dict_get(self->sockets, (void *)acquired);

        if (mixer && (0 == strcmp(mixer->user, uuid))) {
            data = *mixer;
            goto done;
        }

        // some entry without mixer
        ov_dict_del(self->users, uuid);
    }

    result = ov_dict_for_each(self->sockets, &container, find_unused_mixer);

    if (0 == container.slot)
        goto done;

    ov_mixer_data *val =
        ov_dict_get(self->sockets, (void *)(intptr_t)container.slot);
    if (!val)
        goto done;

    strncpy(val->user, uuid, OV_HOST_NAME_MAX - 1);
    val->user[OV_HOST_NAME_MAX - 1] = 0;

    char *key = ov_string_dup(val->user);
    result = (NULL != key) &&
             ov_dict_set(self->users, key, (void *)(intptr_t)container.slot,
                         NULL);

    if (result) {
        data = *val;
    } else {
        // not acquired
        key = ov_data_pointer_free(key);
        memset(val->user, 0, sizeof(val->user));
    }
done:
    ov_thread_lock_unlock(&self->lock);
    return data;
error:
    return data;
}

/*----------------------------------------------------------------------------*/

ov_mixer_data ov_mixer_registry_get_user(ov_mixer_registry *self,
                                         const char *uuid) {

    ov_mixer_data data = {0};

    if (!mixer_registry_cast(self) || !uuid)
        goto error;

    if (OV_HOST_NAME_MAX <= strlen(uuid))
        goto error;

    if (!registry_lock(self, __func__))
        goto error;

    // a user unknown is not the user of the mixer at socket 0
    if (ov_dict_is_set(self->users, uuid)) {

        intptr_t socket = (intptr_t)ov_dict_get(self->users, uuid);

        ov_mixer_data *val = ov_dict_get(self->sockets, (void *)socket);

        if (val)
            data = *val;
    }

    ov_thread_lock_unlock(&self->lock);
    return data;
error:
    return data;
}

/*----------------------------------------------------------------------------*/

ov_mixer_data ov_mixer_registry_get_socket(ov_mixer_registry *self,
                                           int socket) {

    ov_mixer_data data = {0};

    if (!mixer_registry_cast(self) || (0 >= socket))
        goto error;

    if (!registry_lock(self, __func__))
        goto error;

    ov_mixer_data *val = ov_dict_get(self->sockets, (void *)(intptr_t)socket);

    if (val)
        data = *val;

    ov_thread_lock_unlock(&self->lock);
    return data;
error:
    return data;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_registry_release_user(ov_mixer_registry *self, const char *uuid) {

    if (!mixer_registry_cast(self) || !uuid)
        goto error;

    if (OV_HOST_NAME_MAX <= strlen(uuid))
        goto error;

    if (!registry_lock(self, __func__))
        goto error;

    if (ov_dict_is_set(self->users, uuid)) {

        intptr_t socket = (intptr_t)ov_dict_get(self->users, uuid);
        ov_mixer_data *data = ov_dict_get(self->sockets, (void *)socket);

        // the user is some array of OV_HOST_NAME_MAX, 256 bytes were set
        if (data && (0 == strcmp(data->user, uuid)))
            memset(data->user, 0, sizeof(data->user));

        ov_dict_del(self->users, uuid);
    }

    ov_thread_lock_unlock(&self->lock);
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool count_sockets(const void *key, void *val, void *data) {

    if (!key)
        return true;

    struct container *container = (struct container *)data;

    ov_mixer_data *mixer = (ov_mixer_data *)val;

    container->slot++;

    if (0 != mixer->user[0])
        container->user++;

    return true;
}

/*----------------------------------------------------------------------------*/

ov_mixer_registry_count
ov_mixer_registry_count_mixers(ov_mixer_registry *self) {

    if (!mixer_registry_cast(self))
        goto error;

    struct container container = (struct container){.slot = 0, .user = 0};

    if (!registry_lock(self, __func__))
        goto error;

    ov_dict_for_each(self->sockets, &container, count_sockets);

    ov_thread_lock_unlock(&self->lock);

    return (ov_mixer_registry_count){.mixers = (size_t)container.slot,
                                     .used = (size_t)container.user};

error:
    return (ov_mixer_registry_count){0};
}