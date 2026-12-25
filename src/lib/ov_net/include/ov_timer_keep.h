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
        @file           ov_timer_keep.h
        @author         Markus Töpfer
        @date           2026-12-22

        Timers of jobs which must not end.

        A timer of ov_event_loop is one shot: a job which is done again and
        again sets it once more within its callback. The loop may have none for
        a moment (each one is a file descriptor with epoll, or the table of the
        timers is full). The job was done never again then, until the service
        was started anew.

        ov_timer_keep_set() does not lose it: if the loop has no timer, a thread
        of its own tries to set it until it is set. There is no such thread as
        long as each timer can be set.

        The callback is called by the thread of the loop only, as with a timer
        of the loop.

            // at the end of cb_job
            ov_timer_keep_set(loop, usec, self, cb_job, &self->timer);

            // to stop it, whatever self->timer is
            ov_timer_keep_unset(loop, self->timer, self, cb_job);
            self->timer = OV_TIMER_INVALID;

        ------------------------------------------------------------------------
*/
#ifndef ov_timer_keep_h
#define ov_timer_keep_h

#include "ov_event_loop.h"

#include <stdbool.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Timers without a timer of the loop at most, of the whole process. */
#define OV_TIMER_KEEP_MAX 256

/**
    Set a timer, now or as soon as the loop has one. By any thread.

    A timer which waits for the loop is known by loop, userdata and callback:
    there is one of them at most. Set once more there is no second one, the one
    which waits gets the new time (one which was set meanwhile keeps its own).

    @param loop     loop of the timer. Not to be freed before the timer fired,
                    or was unset
    @param usec     time from now
    @param userdata given to the callback
    @param callback called once, by the thread of the loop
    @param id       set to the id of the timer. OV_TIMER_INVALID if the loop has
                    none: it is set later (logged), and has no id
    @returns true if callback is called, now or later. False without loop, timer
    functions, callback or id, or if OV_TIMER_KEEP_MAX wait already (logged as
    error).
*/
bool ov_timer_keep_set(ov_event_loop *loop, uint64_t usec, void *userdata,
                       bool (*callback)(uint32_t id, void *userdata),
                       uint32_t *id);

/**
    Unset a timer of ov_timer_keep_set(). To be called before userdata or loop
    are freed, also if id is OV_TIMER_INVALID: the timer may wait still.

    By another thread than the one of the loop: a callback at work is waited
    for. If it sets the timer once more meanwhile, that one has another id,
    which is not unset here: it fires with userdata which may be freed. Whoever
    unsets has to prevent it: tell the callback beforehand to set none (a flag
    both use under a lock or as atomic), or unset the id the callback stored
    once more afterwards. Within the thread of the loop there is no such case.

    Do not hold a lock which callback takes when this is called by another
    thread than the one of the loop: both wait for each other then.

    @param loop     as of ov_timer_keep_set()
    @param id       id returned, or OV_TIMER_INVALID
    @param userdata as of ov_timer_keep_set()
    @param callback as of ov_timer_keep_set()
*/
void ov_timer_keep_unset(ov_event_loop *loop, uint32_t id, void *userdata,
                         bool (*callback)(uint32_t id, void *userdata));

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_timer_keep_h */
