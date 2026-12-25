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
        @file           ov_timer_keep.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "../include/ov_timer_keep.h"

#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <time.h>

/* Time between two tries: twice as long after each without a timer, as the
 * loop logs an error for each */
#define RETRY_NSEC (50L * 1000 * 1000)
#define RETRY_MAX_NSEC (800L * 1000 * 1000)

typedef bool (*timer_callback)(uint32_t id, void *userdata);

typedef enum {

    KEPT_FREE = 0,
    KEPT_WAITING, // the loop had no timer
    KEPT_SET,     // set by the thread, its id is known here only
    KEPT_UNSET,   // about to be unset: the callback is not called
    KEPT_RUNNING  // its callback is at work, freed after it

} kept_state;

typedef struct {

    kept_state state;
    ov_event_loop *loop;
    void *userdata;
    timer_callback callback;
    uint64_t due_usec; // monotonic
    uint32_t id;       // of KEPT_SET and KEPT_UNSET
    pthread_t thread;  // of KEPT_RUNNING

} Kept;

/* A table, not a list: there may be no memory either. Entries are used by the
 * loop as userdata, the lock is never held while a timer is unset (which waits
 * for a callback at work), nor while a callback is called. */
static Kept g_kept[OV_TIMER_KEEP_MAX];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_done = PTHREAD_COND_INITIALIZER; // a callback
static bool g_thread_runs = false;

// entries not free: nothing is locked as long as there are none
static atomic_size_t g_used = 0;

/*----------------------------------------------------------------------------*/

static uint64_t monotonic_usec(void) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

/*----------------------------------------------------------------------------*/

static uint64_t due_at(uint64_t usec) {

    const uint64_t now = monotonic_usec();
    return (UINT64_MAX - now < usec) ? UINT64_MAX : now + usec;
}

/*----------------------------------------------------------------------------*/

/* With the lock held */
static void kept_free(Kept *entry) {

    *entry = (Kept){0};
    atomic_fetch_sub(&g_used, 1);
}

/*----------------------------------------------------------------------------*/

/* With the lock held: the one which waits, or was set by the thread */
static Kept *kept_find(const ov_event_loop *loop, const void *userdata,
                       timer_callback callback) {

    for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++) {

        Kept *entry = &g_kept[i];

        if (((KEPT_WAITING == entry->state) || (KEPT_SET == entry->state)) &&
            (loop == entry->loop) && (userdata == entry->userdata) &&
            (callback == entry->callback))
            return entry;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

/* With the lock held: whether another thread is within this callback */
static bool runs_elsewhere(const ov_event_loop *loop, const void *userdata,
                           timer_callback callback) {

    for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++) {

        const Kept *entry = &g_kept[i];

        if ((KEPT_RUNNING == entry->state) && (loop == entry->loop) &&
            (userdata == entry->userdata) && (callback == entry->callback) &&
            !pthread_equal(entry->thread, pthread_self()))
            return true;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* The timer of an entry. By the thread of the loop. */
static bool cb_kept(uint32_t id, void *data) {

    Kept *entry = data;

    pthread_mutex_lock(&g_lock);

    // (freed by whoever unsets it)
    if (KEPT_SET != entry->state) {
        pthread_mutex_unlock(&g_lock);
        return false;
    }

    timer_callback callback = entry->callback;
    void *userdata = entry->userdata;

    // not found by kept_find: the callback may set itself once more
    entry->state = KEPT_RUNNING;
    entry->thread = pthread_self();

    pthread_mutex_unlock(&g_lock);

    const bool result = callback(id, userdata);

    pthread_mutex_lock(&g_lock);
    kept_free(entry);
    pthread_cond_broadcast(&g_done);
    pthread_mutex_unlock(&g_lock);

    return result;
}

/*----------------------------------------------------------------------------*/

/* With the lock held: whether the loop had no timer for one before this one */
static bool loop_is_out(size_t pos) {

    for (size_t i = 0; i < pos; i++)
        if ((KEPT_WAITING == g_kept[i].state) &&
            (g_kept[i].loop == g_kept[pos].loop))
            return true;

    return false;
}

/*----------------------------------------------------------------------------*/

/* With the lock held. @returns number of the ones which wait still
 * @param any  set to whether one was set */
static size_t set_waiting(bool *any) {

    size_t waiting = 0;
    *any = false;

    for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++) {

        Kept *entry = &g_kept[i];
        if (KEPT_WAITING != entry->state) continue;

        if (loop_is_out(i)) {
            ++waiting;
            continue;
        }

        const uint64_t now = monotonic_usec();
        const uint64_t usec = (entry->due_usec > now) ? entry->due_usec - now : 1;

        /* (a loop which fires at once waits for the lock, see cb_kept) */
        entry->id =
            entry->loop->timer.set(entry->loop, usec, entry, cb_kept);

        if (OV_TIMER_INVALID == entry->id) {
            ++waiting;
        } else {
            entry->state = KEPT_SET;
            *any = true;
        }
    }

    return waiting;
}

/*----------------------------------------------------------------------------*/

static void *run(void *data) {

    UNUSED(data);

    long nsec = RETRY_NSEC;

    while (true) {

        const struct timespec wait = {.tv_nsec = nsec};
        nanosleep(&wait, NULL);

        bool any = false;

        pthread_mutex_lock(&g_lock);

        if (0 == set_waiting(&any)) {
            g_thread_runs = false;
            pthread_mutex_unlock(&g_lock);
            return NULL;
        }

        pthread_mutex_unlock(&g_lock);

        nsec = any ? RETRY_NSEC : 2 * nsec;
        if (RETRY_MAX_NSEC < nsec) nsec = RETRY_MAX_NSEC;
    }
}

/*----------------------------------------------------------------------------*/

/* With the lock held. @returns false if there is no thread: tried again with
 * the next timer which is set or unset anywhere */
static bool start_thread(void) {

    if (g_thread_runs) return true;

    // signals are for the threads which are there already
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);

    pthread_t thread;
    if (0 == pthread_create(&thread, NULL, run, NULL)) {
        pthread_detach(thread);
        g_thread_runs = true;
    }

    pthread_sigmask(SIG_SETMASK, &old, NULL);
    return g_thread_runs;
}

/*----------------------------------------------------------------------------*/

/* With the lock held: whether some timer waits without a thread */
static void wake_waiting(void) {

    if (g_thread_runs) return;

    for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++) {
        if (KEPT_WAITING == g_kept[i].state) {
            start_thread();
            return;
        }
    }
}

/*----------------------------------------------------------------------------*/

/* The loop has no timer: wait for one
 * @param thread  set to whether there is a thread which tries to set it
 * @returns false if there is no room for one more */
static bool keep(ov_event_loop *loop, uint64_t usec, void *userdata,
                 timer_callback callback, bool *thread) {

    const uint64_t due = due_at(usec);

    pthread_mutex_lock(&g_lock);

    Kept *entry = kept_find(loop, userdata, callback);

    if (entry) {

        // (one which is set already fires at its own time)
        if (KEPT_WAITING == entry->state) entry->due_usec = due;

    } else {

        for (size_t i = 0; !entry && (i < OV_TIMER_KEEP_MAX); i++)
            if (KEPT_FREE == g_kept[i].state) entry = &g_kept[i];

        if (entry) {
            *entry = (Kept){.state = KEPT_WAITING,
                            .loop = loop,
                            .userdata = userdata,
                            .callback = callback,
                            .due_usec = due,
                            .id = OV_TIMER_INVALID};
            atomic_fetch_add(&g_used, 1);
        }
    }

    *thread = entry && start_thread();
    pthread_mutex_unlock(&g_lock);

    return NULL != entry;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_timer_keep_set(ov_event_loop *loop, uint64_t usec, void *userdata,
                       bool (*callback)(uint32_t id, void *userdata),
                       uint32_t *id) {

    if (!id) return false;
    *id = OV_TIMER_INVALID;

    if (!loop || !loop->timer.set || !callback) return false;

    if (0 < atomic_load(&g_used)) {

        pthread_mutex_lock(&g_lock);

        /* No second one, and none is unset here: that waits for a callback
         * at work, which may wait for a lock of the caller */
        Kept *entry = kept_find(loop, userdata, callback);

        if (entry && (KEPT_WAITING == entry->state))
            entry->due_usec = due_at(usec);

        wake_waiting();
        pthread_mutex_unlock(&g_lock);

        if (entry) return true;
    }

    *id = loop->timer.set(loop, usec, userdata, callback);
    if (OV_TIMER_INVALID != *id) return true;

    bool thread = false;

    if (!keep(loop, usec, userdata, callback, &thread)) {
        ov_log_error("the event loop has no timer left, and %d wait for one "
                     "already: a job of the service is not done any more",
                     OV_TIMER_KEEP_MAX);
        return false;
    }

    if (!thread)
        ov_log_error("the event loop has no timer left, and no thread can be "
                     "started to wait for one: tried again with the next timer");
    else
        ov_log_warning("the event loop has no timer left (too few file "
                       "descriptors, or timers of its configuration): set as "
                       "soon as it has one");

    return true;
}

/*----------------------------------------------------------------------------*/

void ov_timer_keep_unset(ov_event_loop *loop, uint32_t id, void *userdata,
                         bool (*callback)(uint32_t id, void *userdata)) {

    if (!loop || !loop->timer.unset) return;

    if (OV_TIMER_INVALID != id) loop->timer.unset(loop, id, NULL);

    if (0 == atomic_load(&g_used)) return;

    pthread_mutex_lock(&g_lock);

    // as the loop does for the timers it knows
    while (runs_elsewhere(loop, userdata, callback))
        pthread_cond_wait(&g_done, &g_lock);

    Kept *entry = kept_find(loop, userdata, callback);

    if (entry && (KEPT_WAITING == entry->state)) {
        kept_free(entry);
        entry = NULL;
    }

    if (entry) entry->state = KEPT_UNSET;
    const uint32_t kept_id = entry ? entry->id : OV_TIMER_INVALID;

    wake_waiting();
    pthread_mutex_unlock(&g_lock);

    if (!entry) return;

    // waits for cb_kept, which finds it unset
    loop->timer.unset(loop, kept_id, NULL);

    pthread_mutex_lock(&g_lock);
    kept_free(entry);
    pthread_mutex_unlock(&g_lock);
}
