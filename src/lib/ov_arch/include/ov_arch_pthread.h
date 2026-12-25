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

        @file           ov_arch_pthread.h
        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/
#ifndef OV_ARCH_PTHREAD_H
#define OV_ARCH_PTHREAD_H
/*----------------------------------------------------------------------------*/

#include "ov_arch.h"
#include <pthread.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * pthread_mutex_timedlock is not available on all platforms.
 * Therefore, abstract it here and provide a portable surrogate if necessary.
 */
#define OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(m, t)                                  \
    INTERNAL_OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(m, t)

/**
 * Portable surrogate for pthread_mutex_timedlock(3) built on
 * pthread_mutex_trylock(3).
 * Same return values as pthread_mutex_timedlock:
 * 0 on success, ETIMEDOUT if abstime passed, EINVAL on invalid arguments,
 * any other error returned by pthread_mutex_trylock otherwise.
 *
 * It polls: trylock, then sleeps up to 1 ms and tries again. A waiter is
 * not queued, under contention another thread may take the mutex first
 * again and again, and the lock is taken up to 1 ms after it was released.
 *
 * abstime is a CLOCK_REALTIME time as for pthread_mutex_timedlock. It is
 * turned into a CLOCK_MONOTONIC deadline once at the call: setting the
 * clock during the wait does not shorten or lengthen it. Waits longer than
 * about 68 years are cut to that.
 */
int ov_arch_pthread_mutex_timedlock(pthread_mutex_t *restrict mutex,
                                    const struct timespec *restrict abstime);

/**
 * Lock mutex, wait at most usec. Counted on a clock which is not set: with
 * pthread_mutex_timedlock the wait grows if the clock is set back meanwhile.
 * (That one is used with a C library without pthread_mutex_clocklock.) Waits
 * longer than about 68 years are cut to that.
 * @returns as pthread_mutex_timedlock
 */
int ov_arch_pthread_mutex_lock_usec(pthread_mutex_t *mutex, uint64_t usec);

/**
 * Initialize cond for ov_arch_pthread_cond_wait_usec, 0 on success.
 * It must not be used with pthread_cond_timedwait.
 */
int ov_arch_pthread_cond_init(pthread_cond_t *cond);

/**
 * As pthread_cond_timedwait, but waits for a time instead of until a time of
 * CLOCK_REALTIME: setting the clock does not change how long it waits. Waits
 * longer than about 68 years are cut to that.
 * @param cond  initialized by ov_arch_pthread_cond_init (CLOCK_MONOTONIC
 *              except on macOS). A cond of pthread_cond_init(cond, NULL)
 *              (CLOCK_REALTIME) times out at once on Linux: ETIMEDOUT is
 *              returned before usec passed, with a warning written to stderr
 *              once per process. Such a wait is not continued internally,
 *              which could lose a signal: the caller checks its predicate
 *              (as after any return) and must not take ETIMEDOUT as proof
 *              that usec passed. On macOS any cond waits for usec.
 * @param mutex locked by the caller, as for pthread_cond_timedwait
 * @param usec  time to wait at most
 */
int ov_arch_pthread_cond_wait_usec(pthread_cond_t *restrict cond,
                                   pthread_mutex_t *restrict mutex,
                                   uint64_t usec);

/******************************************************************************
 *                                 INTERNALS
 ******************************************************************************/

#if OV_ARCH == OV_LINUX

/** Internal platform dispatch for OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK (Linux). */
#define INTERNAL_OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(m, t)                         \
    pthread_mutex_timedlock(m, t)

#endif

/*----------------------------------------------------------------------------*/

#ifndef INTERNAL_OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK

/** Internal platform dispatch for OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK (portable). */
#define INTERNAL_OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(m, t)                         \
    ov_arch_pthread_mutex_timedlock(m, t)

#endif

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
