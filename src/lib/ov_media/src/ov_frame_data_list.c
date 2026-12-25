/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/
/*----------------------------------------------------------------------------*/

#include <ov_base/ov_utils.h>

#include <ov_base/ov_constants.h>
#include <ov_base/ov_registered_cache.h>
#include <ov_base/ov_time.h>
#include <stdatomic.h>

#include "../include/ov_frame_data_list.h"
#include "ov_frame_data_internal.h"

/*----------------------------------------------------------------------------*/

#define OV_FRAME_DATA_LIST_MAX_ENTRIES 65536

static _Atomic(ov_registered_cache *) g_frame_list_cache = 0;

/*----------------------------------------------------------------------------*/

#define FRAME_DATA_LIST_MAGIC_BYTES 0xb34d

/*----------------------------------------------------------------------------*/

/* A frame whose SSID is in the list already, and a frame for a full list,
 * got a message each: whoever sends the frames decides how many there are.
 * The first one is logged, further ones at most once per interval, with
 * the number of those without message.
 *
 * Atomic: lists are used by several threads, the state is one for all. */
#define LOG_INTERVAL_USEC (10ULL * 1000 * 1000)

typedef struct {
    _Atomic uint64_t next_usec;
    _Atomic uint64_t suppressed;
} log_limit;

static log_limit g_log_duplicate_ssid;
static log_limit g_log_list_full;

/* true: log the event at now_usec, *suppressed is the number of events
 * without message since the last one. */
static bool log_due(log_limit *limit, uint64_t now_usec,
                    uint64_t *suppressed) {

    if ((0 == limit) || (0 == suppressed)) {
        return false;
    }

    uint64_t next_usec = atomic_load(&limit->next_usec);

    /* Too early - unless the clock was set back by more than an interval:
     * the messages were gone until the clock got there again otherwise. */
    if ((now_usec < next_usec) &&
        (next_usec - now_usec <= LOG_INTERVAL_USEC)) {
        atomic_fetch_add(&limit->suppressed, 1);
        return false;
    }

    uint64_t new_next_usec = UINT64_MAX;

    if (now_usec <= UINT64_MAX - LOG_INTERVAL_USEC) {
        new_next_usec = now_usec + LOG_INTERVAL_USEC;
    }

    /* Another thread was faster: that one logs */
    if (!atomic_compare_exchange_strong(&limit->next_usec, &next_usec,
                                        new_next_usec)) {
        atomic_fetch_add(&limit->suppressed, 1);
        return false;
    }

    *suppressed = atomic_exchange(&limit->suppressed, 0);

    return true;
}

static ov_frame_data_list *as_frame_data_list(void *vptr) {

    if (0 == vptr)
        return 0;

    if (FRAME_DATA_LIST_MAGIC_BYTES != ov_magic_u16(vptr))
        return 0;

    return (ov_frame_data_list *)vptr;
}

/*----------------------------------------------------------------------------*/

static bool clear_frame_data_list_nocheck(ov_frame_data_list *list) {

    OV_ASSERT(0 != list);

    for (size_t i = 0; i < list->capacity; ++i) {

        if (0 == list->frames[i]) {
            continue;
        }

        list->frames[i] = ov_frame_data_free(list->frames[i]);

        OV_ASSERT(0 == list->frames[i]);
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void *free_frame_data_list(void *vptr) {

    ov_frame_data_list *list = as_frame_data_list(vptr);

    if (0 == list) {
        return 0;
    }

    clear_frame_data_list_nocheck(list);

    OV_ASSERT(0 != list->frames);

    free(list->frames);
    list->frames = 0;
    list->magic_bytes = 0;
    free(list);

    list = 0;

    return list;
}

/*----------------------------------------------------------------------------*/

void ov_frame_data_list_enable_caching(size_t capacity) {

    ov_registered_cache_config cfg = {

        .capacity = capacity,
        .item_free = free_frame_data_list,

    };

    // (NULL: the one which is there stays)
    ov_registered_cache *cache =
        ov_registered_cache_extend("frame_data_list", cfg);
    if (cache)
        atomic_store_explicit(&g_frame_list_cache, cache, memory_order_release);
}

/*----------------------------------------------------------------------------*/

ov_frame_data_list *ov_frame_data_list_create(size_t num_entries) {

    if ((0 == num_entries) || (OV_FRAME_DATA_LIST_MAX_ENTRIES < num_entries)) {
        ov_log_error("Invalid frame data list capacity %zu", num_entries);
        goto error;
    }

    ov_frame_data_list *list = ov_registered_cache_get(
        atomic_load_explicit(&g_frame_list_cache, memory_order_acquire));

    if (0 == list) {
        list = calloc(1, sizeof(ov_frame_data_list));
        if (0 == list)
            goto error;
        list->magic_bytes = FRAME_DATA_LIST_MAGIC_BYTES;
        list->frames = calloc(num_entries, sizeof(ov_frame_data *));
        if (0 == list->frames) {
            free(list);
            goto error;
        }
        list->capacity = num_entries;
    }

    OV_ASSERT(0 != list);
    OV_ASSERT(0 != list->frames);
    OV_ASSERT(FRAME_DATA_LIST_MAGIC_BYTES == list->magic_bytes);

    if (num_entries != list->capacity) {

        if (num_entries > (SIZE_MAX / sizeof(ov_frame_data *))) {
            free_frame_data_list(list);
            goto error;
        }

        size_t alloc_bytes = num_entries * sizeof(ov_frame_data *);
        ov_frame_data **new_frames = realloc(list->frames, alloc_bytes);
        if (0 == new_frames) {
            free_frame_data_list(list);
            goto error;
        }
        list->frames = new_frames;

        memset(list->frames, 0, alloc_bytes);

        list->capacity = num_entries;
    }

    OV_ASSERT(0 != list);
    OV_ASSERT(num_entries == list->capacity);

    return list;

error:

    return 0;
}

/*----------------------------------------------------------------------------*/

ov_frame_data_list *ov_frame_data_list_free(ov_frame_data_list *list) {

    if (0 == as_frame_data_list(list)) {
        return list;
    }

    clear_frame_data_list_nocheck(list);

    list = ov_registered_cache_put(
        atomic_load_explicit(&g_frame_list_cache, memory_order_acquire), list);

    if (0 != list) {
        free_frame_data_list(list);
    }

    list = 0;

    return list;
}

/*----------------------------------------------------------------------------*/

ov_frame_data *ov_frame_data_list_push_data(ov_frame_data_list *list,
                                            ov_frame_data *data) {

    if ((0 == as_frame_data_list(list)) || (0 == as_frame_data(data))) {
        goto error;
    }

    OV_ASSERT(0 != list->frames);

    /* The very frame is in the list already: nothing changes. Handing it
     * back would make the caller free a frame the list still holds. */
    for (size_t i = 0; i < list->capacity; ++i) {
        if (data == list->frames[i]) {
            return 0;
        }
    }

    ssize_t index_to_insert = -1;

    for (size_t i = 0; i < list->capacity; ++i) {

        if (0 == list->frames[i]) {
            index_to_insert = (ssize_t)i;
            continue;
        }

        if (data->ssid == list->frames[i]->ssid) {

            uint64_t suppressed = 0;

            if (log_due(&g_log_duplicate_ssid,
                        ov_time_get_current_time_usecs(), &suppressed)) {
                ov_log_warning("Frame with SSID %" PRIu32
                               " already there (%" PRIu64
                               " more without message)",
                               data->ssid, suppressed);
            }
            index_to_insert = (ssize_t)i;
            break;
        }
    }

    if (-1 < index_to_insert) {

        ov_frame_data *old = list->frames[index_to_insert];
        list->frames[index_to_insert] = data;
        data = old;
    }

    if (0 > index_to_insert) {

        uint64_t suppressed = 0;

        if (log_due(&g_log_list_full, ov_time_get_current_time_usecs(),
                    &suppressed)) {
            ov_log_error("Frame data list full (%" PRIu64
                         " more without message)",
                         suppressed);
        }
    }

error:

    return data;
}

/*----------------------------------------------------------------------------*/

ov_frame_data *ov_frame_data_list_pop_data(ov_frame_data_list *list,
                                           uint32_t sid) {

    if (0 == as_frame_data_list(list))
        goto error;

    for (size_t i = 0; i < list->capacity; ++i) {

        if (0 == list->frames[i])
            continue;

        if (sid == list->frames[i]->ssid) {

            ov_frame_data *data = list->frames[i];
            list->frames[i] = 0;

            return data;
        }
    }

error:

    return 0;
}
