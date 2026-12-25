/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_callback.c
        @author         Markus Töpfer

        @date           2023-03-29


        ------------------------------------------------------------------------
*/
#include "../include/ov_callback.h"
#include <ov_net/ov_timer_keep.h>
#include <ov_base/ov_utils.h>

#define OV_CALLBACK_REGISTRY_MAGIC_BYTES 0x734d

#include <ov_base/ov_data_function.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_time.h>

static ov_registered_cache *g_ov_callback_data_cache = 0;

/*----------------------------------------------------------------------------*/

struct ov_callback_registry {

    uint16_t magic_bytes;
    ov_callback_registry_config config;

    ov_dict *data;

    uint32_t timer_id;

    /* see ov_callback_registry_set_timeout_callback */
    struct {

        void *userdata;
        ov_callback_timeout_function function;

    } timeout;

    /* Within the check for timeouts. A registry freed by a timeout
     * notification is freed once the check is done (free_deferred). (No
     * check runs within another: the loop refuses to run within one of its
     * callbacks.) */
    bool checking;
    bool free_deferred;

    /* given to each callback registered, see TimedOut */
    uint64_t generation;
};

/*----------------------------------------------------------------------------*/

typedef struct ov_callback_data {

    uint64_t created_usec;
    uint64_t timeout_usec;
    uint64_t generation;

    ov_callback cb;

} ov_callback_data;

/*----------------------------------------------------------------------------*/

/* A callback timed out: its key, and which callback of the key it was. A
 * notification may register a key of the list again - the callback
 * registered then is not the one which timed out. (The data of callbacks
 * is reused, so its pointer does not tell them apart.) */
typedef struct TimedOut {

    uint64_t generation;
    char key[];

} TimedOut;

/*----------------------------------------------------------------------------*/

static void *ov_callback_data_cache(void *self) {

    if (!self)
        return NULL;

    ov_callback_data *data = (ov_callback_data *)self;
    data->created_usec = 0;
    data->timeout_usec = 0;
    data->generation = 0;
    data->cb.userdata = NULL;
    data->cb.function = NULL;

    self = ov_registered_cache_put(g_ov_callback_data_cache, self);
    return ov_data_pointer_free(self);
}

/*----------------------------------------------------------------------------*/

struct container {

    ov_list *list;
    uint64_t now;
};

/*----------------------------------------------------------------------------*/

static bool search_timedout(const void *key, void *val, void *data) {

    if (!key)
        return true;
    ov_callback_data *d = (ov_callback_data *)val;
    struct container *c = (struct container *)data;

    if (!d)
        return true;

    /* created + timeout overflows for OV_CALLBACK_TIMEOUT_UNLIMITED and
     * any other huge timeout: such a callback was dropped at the first
     * check. Compare the age of the callback instead. */

    if (OV_CALLBACK_TIMEOUT_UNLIMITED == d->timeout_usec)
        return true;

    if (c->now <= d->created_usec)
        return true;

    if ((c->now - d->created_usec) > d->timeout_usec) {

        /* A copy: the key of the dict is gone once a timeout notification
         * unregistered the callback */
        size_t len = strlen((const char *)key);
        TimedOut *copy = calloc(1, sizeof(TimedOut) + len + 1);
        if (!copy)
            return true;

        copy->generation = d->generation;
        memcpy(copy->key, key, len);

        if (!ov_list_push(c->list, copy))
            copy = ov_data_pointer_free(copy);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool delete_timedout(void *val, void *data) {

    ov_callback_registry *self = (ov_callback_registry *)data;
    TimedOut *timedout = (TimedOut *)val;

    if (!self || !timedout)
        return true;

    const char *key = timedout->key;

    /* (freed by a notification: nothing left to remove) */
    if (self->free_deferred)
        goto done;

    /* Gone, or registered again by a notification (or a check within
     * one): not the callback which timed out */
    ov_callback_data *d = ov_dict_get(self->data, key);
    if (!d || (d->generation != timedout->generation))
        goto done;

    /* Removed before the notification is called: the notification may
     * register the key again */
    d = ov_dict_remove(self->data, key);
    if (!d)
        goto done;

    ov_callback cb = d->cb;
    d = ov_callback_data_cache(d);

    if (self->timeout.function)
        self->timeout.function(self->timeout.userdata, key, cb);

done:
    timedout = ov_data_pointer_free(timedout);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool cb_check_timeout(uint32_t id, void *data) {

    UNUSED(id);
    ov_callback_registry *self = ov_callback_registry_cast(data);
    if (!self)
        goto error;

    ov_timer_keep_set(self->config.loop, self->config.timeout_usec, self,
                      cb_check_timeout, &self->timer_id);

    ov_list *timedout = ov_linked_list_create((ov_list_config){0});
    if (!timedout)
        goto error;

    struct container c = (struct container){

        .list = timedout, .now = ov_time_get_current_time_usecs()

    };

    self->checking = true;

    ov_dict_for_each(self->data, &c, search_timedout);
    ov_list_for_each(timedout, self, delete_timedout);

    self->checking = false;

    timedout = ov_list_free(timedout);

    if (self->free_deferred) {
        self->free_deferred = false;
        ov_callback_registry_free(self);
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_callback_registry *
ov_callback_registry_create(ov_callback_registry_config config) {

    ov_callback_registry *registry = NULL;

    if (!config.loop)
        goto error;
    if (0 == config.timeout_usec)
        config.timeout_usec = OV_CALLBACK_TIMEOUT_DEFAULT_USEC;

    if (0 == config.cache_size)
        config.cache_size = OV_CALLBACK_DEFAULT_CACHE_SIZE;

    registry = calloc(1, sizeof(ov_callback_registry));
    if (!registry)
        goto error;

    registry->magic_bytes = OV_CALLBACK_REGISTRY_MAGIC_BYTES;
    registry->config = config;

    registry->timer_id = config.loop->timer.set(
        config.loop, config.timeout_usec, registry, cb_check_timeout);

    if (OV_TIMER_INVALID == registry->timer_id)
        goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_callback_data_cache;

    registry->data = ov_dict_create(d_config);
    if (!registry->data)
        goto error;

    ov_registered_cache_config cfg = {

        .capacity = config.cache_size,
        .item_free = ov_data_pointer_free,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache =
        ov_registered_cache_extend("ov_callback_data_registry", cfg);
    if (cache)
        g_ov_callback_data_cache = cache;

    return registry;
error:
    ov_callback_registry_free(registry);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_callback_registry *ov_callback_registry_free(ov_callback_registry *self) {

    if (!ov_callback_registry_cast(self))
        return self;

    /* Freed by a timeout notification: the check for timeouts still uses
     * the registry, it frees it when it is done. No notification is
     * called any more. */
    if (self->checking) {
        self->free_deferred = true;
        return NULL;
    }

    self->data = ov_dict_free(self->data);

    ov_timer_keep_unset(self->config.loop, self->timer_id, self,
                        cb_check_timeout);
    self->timer_id = OV_TIMER_INVALID;

    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_callback_registry *ov_callback_registry_cast(const void *self) {

    if (!self)
        goto error;

    if (ov_magic_u16(self) == OV_CALLBACK_REGISTRY_MAGIC_BYTES)
        return (ov_callback_registry *)self;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_callback_registry_set_timeout_callback(
    ov_callback_registry *self, void *userdata,
    ov_callback_timeout_function function) {

    if (!ov_callback_registry_cast(self))
        return false;

    self->timeout.userdata = userdata;
    self->timeout.function = function;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_callback_registry_register(ov_callback_registry *self, const char *key,
                                   const ov_callback callback,
                                   uint64_t timeout) {

    if (!self || !key || (0 == timeout))
        goto error;

    ov_callback_data *data = ov_registered_cache_get(g_ov_callback_data_cache);

    if (!data)
        data = calloc(1, sizeof(ov_callback_data));

    if (!data)
        goto error;

    data->created_usec = ov_time_get_current_time_usecs();
    data->timeout_usec = timeout;
    data->generation = ++self->generation;
    data->cb = callback;

    char *k = strdup(key);

    if (!k || !ov_dict_set(self->data, k, data, NULL)) {
        k = ov_data_pointer_free(k);
        data = ov_data_pointer_free(data);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_callback ov_callback_registry_unregister(ov_callback_registry *self,
                                            const char *key) {

    ov_callback cb = {0};

    if (!self || !key)
        goto error;

    ov_callback_data *data = ov_dict_remove(self->data, key);
    if (!data)
        goto error;

    cb = data->cb;
    data = ov_callback_data_cache(data);

error:
    return cb;
}

/*----------------------------------------------------------------------------*/

ov_callback ov_callback_registry_get(ov_callback_registry *self,
                                     const char *key) {

    ov_callback cb = {0};

    if (!self || !key)
        goto error;

    ov_callback_data *data = ov_dict_get(self->data, key);
    if (!data)
        goto error;

    return data->cb;

error:
    return cb;
}
