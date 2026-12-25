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
        @file           ov_timed.h
        @author         Töpfer, Markus

        @date           2026-05-23


        ------------------------------------------------------------------------
*/
#ifndef ov_timed_h
#define ov_timed_h

#include <ov_base/ov_time.h>
#include "ov_event_loop.h"
#include <ov_base/ov_id.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque wall-clock UTC callback scheduler. */
typedef struct ov_timed ov_timed;

/**
 * Configuration for creating an ov_timed scheduler instance.
 */
typedef struct ov_timed_config{

    ov_event_loop *loop; /**< Event loop used to drive scheduled callbacks. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_timed_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_timed scheduler bound to the configured event loop. */
ov_timed *ov_timed_create(ov_timed_config config);
/** Cancel pending callbacks and free an ov_timed instance. Returns NULL on success. */
ov_timed *ov_timed_free(ov_timed *self);

/*----------------------------------------------------------------------------*/

/**
 *  add a one time callback at time (UTC)
 *
 *  year, month and day 0 mean today. With no date at all, time is a time
 *  of day: if it is now or already passed, the callback runs the next day.
 *  hour, minute and second are used as given, so 00:00:00 is midnight.
 *
 *  A time with a date that already passed is moved one day later; if that
 *  is still in the past, adding fails.
 *
 *  Adding an id which is already set replaces the pending callback.
 *
 *  The callback runs at the time of the wall clock (CLOCK_REALTIME): it is
 *  checked at least each minute, so a step of the wall clock (NTP, a time
 *  set by hand) moves the callback with it, up to a minute late.
 */
bool ov_timed_add(
    ov_timed *self, 
    ov_time time, 
    const ov_id id,
    void *userdata, 
    void (*callback)(void *userdata, const char *uuid));

/*----------------------------------------------------------------------------*/

/** Cancel and remove a pending scheduled callback by its id. */
bool ov_timed_del(
    ov_timed *self,
    const ov_id id);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_timed_h */
