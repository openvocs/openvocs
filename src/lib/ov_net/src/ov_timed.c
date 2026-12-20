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
        @file           ov_timed.c
        @author         Töpfer, Markus

        @date           2026-05-23


        ------------------------------------------------------------------------
*/
#include "../include/ov_timed.h"
#include <ov_base/ov_dict.h>
#include <ov_base/ov_string.h>
#include <ov_log/ov_log.h>
#include <time.h>

struct ov_timed {

    ov_timed_config config;

    ov_dict *dict;

};

/*----------------------------------------------------------------------------*/

typedef struct Callback {

    ov_timed *timed;
    ov_id id;
    uint32_t timer;
    uint64_t due_usecs; // wall clock (UTC, usecs since the epoch)
    void *userdata;
    void (*callback)(void *userdata, const char *uuid);

} Callback;

/*----------------------------------------------------------------------------*/

static void *callback_free(void *data){

    if (!data) return NULL;

    Callback *cb = (Callback*) data;
    
    if (0 != cb->timer)
        ov_event_loop_timer_unset(cb->timed->config.loop, cb->timer, NULL);

    data = ov_data_pointer_free(data);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_timed *ov_timed_create(ov_timed_config config){

    ov_timed *self = NULL;
    if (!config.loop) goto error;

    self = calloc(1, sizeof(ov_timed));
    if (!self) goto error;
    self->config = config;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = callback_free;

    self->dict = ov_dict_create(d_config);
    if (!self->dict) goto error;

    return self;
error:
    ov_timed_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_timed *ov_timed_free(ov_timed *self){

    if (!self) return self;

    self->dict = ov_dict_free(self->dict);
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The timers of the loop run on CLOCK_MONOTONIC, which a step of the wall
 * clock (NTP, a time set by hand) does not move: a timer of the whole delay
 * fired at the wrong wall-clock time. A timer is set for this long at most,
 * the wall clock is checked again then. */
#define TIMED_MAX_STEP_USECS (60ULL * 1000 * 1000)

/* Called when the wall clock is this close to its time, not waited for */
#define TIMED_SLACK_USECS (1000ULL)

/*----------------------------------------------------------------------------*/

static uint64_t wall_clock_usecs(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(CLOCK_REALTIME, &ts))
        return 0;

    return (uint64_t)ts.tv_sec * 1000ULL * 1000ULL +
           (uint64_t)ts.tv_nsec / 1000ULL;
}

// (replaced by tests)
static uint64_t (*timed_now_usecs)(void) = wall_clock_usecs;

/*----------------------------------------------------------------------------*/

/* usecs until the wall clock reaches due, at most TIMED_MAX_STEP_USECS,
 * 0 if it is reached (or no clock) */
static uint64_t time_left_usecs(uint64_t due_usecs) {

    uint64_t now = timed_now_usecs();

    if ((0 == now) || (now + TIMED_SLACK_USECS >= due_usecs))
        return 0;

    uint64_t left = due_usecs - now;
    return (left > TIMED_MAX_STEP_USECS) ? TIMED_MAX_STEP_USECS : left;
}

/*----------------------------------------------------------------------------*/

static bool cb_timed(uint32_t timer, void *userdata){

    UNUSED(timer);

    Callback *cb = (Callback*) userdata;
    if (!cb) return false;

    // the timer fired and is consumed, it must not be unset any more
    cb->timer = 0;

    /* Not yet at its wall-clock time (the delay was longer than one step,
     * or the wall clock was set back): waited for the rest. A loop without
     * a timer left fires it now, rather than never. */

    uint64_t left = time_left_usecs(cb->due_usecs);

    if (0 != left) {

        cb->timer =
            ov_event_loop_timer_set(cb->timed->config.loop, left, cb, cb_timed);
        if (OV_TIMER_INVALID != cb->timer)
            return true;

        cb->timer = 0;
        ov_log_error("timed callback %s: no timer left, called early", cb->id);
    }

    /* Take the entry out of the dict BEFORE calling back. The callback may
     * re-add (ov_timed_add) or delete (ov_timed_del) the same id, which
     * would otherwise free cb while it is still in use here, and the
     * ov_dict_del afterwards would drop the newly added entry. */

    if (cb == ov_dict_get(cb->timed->dict, cb->id))
        ov_dict_remove(cb->timed->dict, cb->id);

    if (cb->callback)
        cb->callback(cb->userdata, cb->id);

    callback_free(cb);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Seconds from now until time (both UTC).
 *
 * year, month and day 0 mean today. Without any date the time is a daily
 * time of day: if it is now or already passed, the next day is used, so a
 * callback re-adding the same time of day does not fire again at once.
 * hour, minute and second are used as given, 0 is midnight / full hour. */
static bool delay_secs(ov_time time, ov_time now, uint64_t *out) {

    if (!out) return false;

    bool daily = (0 == time.year) && (0 == time.month) && (0 == time.day);

    if (0 == time.year)
        time.year = now.year;

    if (0 == time.month)
        time.month = now.month;

    if (0 == time.day)
        time.day = now.day;

    uint64_t epoch_now = ov_time_to_epoch(now);
    uint64_t epoch_new = ov_time_to_epoch(time);

    if ((0 == epoch_now) || (0 == epoch_new))
        return false;

    if ((epoch_new < epoch_now) || (daily && (epoch_new == epoch_now)))
        epoch_new += 86400;

    if (epoch_new < epoch_now)
        return false;

    *out = epoch_new - epoch_now;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_timed_add(
    ov_timed *self, 
    ov_time time, 
    const ov_id id,
    void *userdata, 
    void (*callback)(void *userdata,const char *uuid)){

    if (!self || !id) goto error;

    ov_time now = ov_timestamp_create();

    uint64_t rel_timeout_secs = 0;
    if (!delay_secs(time, now, &rel_timeout_secs))
        goto error;

    uint64_t due_secs = ov_time_to_epoch(now) + rel_timeout_secs;
    if ((due_secs < rel_timeout_secs) ||
        (due_secs > UINT64_MAX / (1000ULL * 1000ULL)))
        goto error;

    /* The wall-clock time it is due at: the timer is set for a part of the
     * delay, see cb_timed */
    uint64_t due_usecs = due_secs * 1000ULL * 1000ULL;
    uint64_t rel_timeout_usecs = time_left_usecs(due_usecs);

    Callback *cb = calloc(1, sizeof(Callback));
    if (!cb) goto error;
    cb->userdata = userdata;
    cb->callback = callback;
    cb->timed = self;
    cb->due_usecs = due_usecs;

    /* The entry is found again by the id stored in it. An id which is no
     * valid ov_id (e.g. longer than 36 characters) was not stored, but
     * the entry was added: the timer freed it, the dict kept it and freed
     * it again. */

    if (!ov_id_set(cb->id, id)) {
        free(cb);
        goto error;
    }

    char *key = ov_string_dup(id);

    if (!key || !ov_dict_set(self->dict, key, cb, NULL)){
        free(key);
        free(cb);
        goto error;
    }

    cb->timer = ov_event_loop_timer_set(self->config.loop,
        rel_timeout_usecs,
        cb,
        cb_timed);

    if (0 == cb->timer){
        // drop the entry again, frees cb
        ov_dict_del(self->dict, id);
        goto error;
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_timed_del(
    ov_timed *self,
    const ov_id id){

    if (!self) return false;
    return ov_dict_del(self->dict, id);
}