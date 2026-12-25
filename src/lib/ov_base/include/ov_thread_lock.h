/***

Copyright   2018        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_thread_lock.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-19

     @ingroup        ov_base

     \brief              empty


    Provides locks with wait/notify functionality.

  */
/*---------------------------------------------------------------------------*/
#ifndef ov_thread_lock_h
#define ov_thread_lock_h
/*---------------------------------------------------------------------------*/
#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *
 *  TYPEDEFS
 *
 ******************************************************************************/

/** Mutex and condition-variable lock with timeout and wait/notify support. */
struct ov_thread_lock_struct {

    const uint8_t lock_type; /**< Internal lock type identifier. */
    pthread_mutex_t mutex;   /**< Underlying POSIX mutex. */
    pthread_cond_t cond;     /**< Underlying POSIX condition variable. */
    struct timespec timeout; /**< Relative timeout duration for timed lock/wait operations. */

#if defined(__APPLE__)
    /** The thread which holds the lock, or 0. There is no
     * pthread_mutex_timedlock on macOS, and pthread_mutex_trylock does not
     * tell whether the lock is held by the calling thread. */
    _Atomic(pthread_t) owner;
#endif
};
/* The layout is frozen: no member is added to it. */

typedef struct ov_thread_lock_struct ov_thread_lock;

/******************************************************************************
 *
 *  FUNCTIONS
 *
 ******************************************************************************/

/**
 * Initializes a new lock
 */
bool ov_thread_lock_init(ov_thread_lock *lock, uint64_t timeout_usecs);

/**
 * Clears a lock.
 * YOU need to ENSURE that the lock is not used any further and NOT LOCKED!
 */
bool ov_thread_lock_clear(ov_thread_lock *lock);

/**
 * Waits up to the timeout given to ov_thread_lock_init() for the lock.
 *
 * For what may be skipped when the lock is busy - a timer which comes again,
 * a frame of audio. A caller which needs the lock uses ov_thread_lock_lock():
 * a timeout here is no error of the caller, the work is just not done.
 *
 * @return true if acquisition was successful.
 */
bool ov_thread_lock_try_lock(ov_thread_lock *lock);

/**
 * Waits for the lock as long as it takes.
 *
 * Each timeout given to ov_thread_lock_init() which passed logs a warning
 * (some other thread holds the lock that long: a deadlock?), then it goes on
 * waiting. Unlike ov_thread_lock_try_lock(), a busy lock never makes the
 * caller fail: what must be done under the lock is done.
 *
 * @return false only for a misuse: no lock, or the lock already held by the
 *         calling thread (which would wait for itself forever).
 */
bool ov_thread_lock_lock(ov_thread_lock *lock);

/**
 * Unlocks a lock.
 */
bool ov_thread_lock_unlock(ov_thread_lock *lock);

/**
 * Waits for notification.
 * Thread will be suspended until someone calls ov_thread_lock_notify()
 * on the lock or the timeout given to ov_thread_lock_init() has expired.
 *
 * In order to perform a wait, you need to lock the lock first.
 *
 * While waiting, the lock is available for locking again.
 * A different thread might then lock the lock and perform an
 * ov_thread_lock_notify().
 *
 * The lock is locked by the caller again after return, whatever is
 * returned: after a notification as well as after the timeout. The caller
 * MUST unlock it in both cases.
 *
 * @return true if notified, false if the timeout has passed without a
 *         notification (or lock is a null pointer, the only case in which
 *         nothing is locked).
 */
bool ov_thread_lock_wait(ov_thread_lock *lock);

/**
 * Notifies a thread waiting on this lock.
 * The lock needs not to be locked to notify.
 */
bool ov_thread_lock_notify(ov_thread_lock *lock);

/**
 * Wakes all threads waiting on the lock's condition variable.
 */
bool ov_thread_lock_notify_all(ov_thread_lock *lock);

/*---------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_thread_lock.h */
