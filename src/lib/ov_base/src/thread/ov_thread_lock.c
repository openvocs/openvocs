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

     \file               ov_thread_lock.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-19

     \ingroup            ov_base

     \brief              Implementation of ov_thread_lock.

  */
/*---------------------------------------------------------------------------*/

#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_pthread.h>
#include <ov_log/ov_log.h>

#include "../../include/ov_thread_lock.h"
#include <errno.h>
#include <string.h>

#if defined(__APPLE__)

#include <stdatomic.h>

// (only the thread itself sets or clears its own id)
#define OWNER_SET(lock) atomic_store(&(lock)->owner, pthread_self())
#define OWNER_CLEAR(lock) atomic_store(&(lock)->owner, (pthread_t)0)
#define IS_OWNER(lock) (pthread_self() == atomic_load(&(lock)->owner))

#else

#define OWNER_SET(lock)
#define OWNER_CLEAR(lock)
#define IS_OWNER(lock) false

#endif

#define OV_THREAD_LOCK_TIME_T_MAX                                              \
    ((uint64_t)(((uint64_t)1 << (sizeof(time_t) * 8 - 1)) - 1))

static uint64_t to_usec(struct timespec time) {

    if (time.tv_sec < 0)
        return 0;

    uint64_t secs = (uint64_t)time.tv_sec;
    uint64_t nsec_usec =
        (time.tv_nsec > 0) ? ((uint64_t)time.tv_nsec / 1000ULL) : 0;

    if (secs > UINT64_MAX / 1000000ULL)
        return UINT64_MAX;

    uint64_t sec_usec = secs * 1000000ULL;

    if (nsec_usec > UINT64_MAX - sec_usec)
        return UINT64_MAX;

    return sec_usec + nsec_usec;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_init(ov_thread_lock *lock, uint64_t timeout_usecs) {

    if (!lock) {

        ov_log_error("Got 0 pointer");
        goto error;
    }

    if (0 == timeout_usecs) {

        ov_log_error("Refusing to create lock with a default timeout "
                     "of 0");
        goto error;
    }

    /* An error checking mutex: the unlock of a lock which is not locked,
     * or which another thread locked, is undefined for the default mutex -
     * on Linux it "succeeds". Here it fails, as does a second lock by the
     * thread which holds the lock (at once, not after the timeout). */

    pthread_mutexattr_t attr;

    if (0 != pthread_mutexattr_init(&attr)) {

        ov_log_error("Could not initialize mutex attributes");
        goto error;
    }

    bool mutex_ok =
        (0 == pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK)) &&
        (0 == pthread_mutex_init(&lock->mutex, &attr));

    pthread_mutexattr_destroy(&attr);

    if (!mutex_ok) {

        ov_log_error("Could not initialize mutex");
        goto error;
    }

    if (0 != ov_arch_pthread_cond_init(&lock->cond)) {

        ov_log_error("Could not initialize condition variable");
        pthread_mutex_destroy(&lock->mutex);
        goto error;
    }

    OWNER_CLEAR(lock);

    uint64_t secs = timeout_usecs / 1000000ULL;
    uint64_t rem_usec = timeout_usecs % 1000000ULL;

    if (secs > OV_THREAD_LOCK_TIME_T_MAX) {
        secs = OV_THREAD_LOCK_TIME_T_MAX;
        rem_usec = 999999ULL;
    }

    lock->timeout.tv_sec = (time_t)secs;
    lock->timeout.tv_nsec = (long)(rem_usec * 1000ULL);

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_clear(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        goto error;
    }

    if (0 != pthread_cond_destroy(&lock->cond)) {

        ov_log_error("Could not destroy condition");
        goto error;
    }

    if (0 != pthread_mutex_destroy(&lock->mutex)) {

        /* Try not to leave the lock in an undefined state ... */
        ov_log_error("Could not destroy mutex");
        ov_arch_pthread_cond_init(&lock->cond);
        goto error;
    }

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_try_lock(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        errno = EINVAL;
        goto error;
    }

    // (Linux: EDEADLK of the error checking mutex)
    int retval = IS_OWNER(lock)
                     ? EDEADLK
                     : ov_arch_pthread_mutex_lock_usec(&lock->mutex,
                                                       to_usec(lock->timeout));

    if (0 != retval) {
        char errbuf[128] = {0};
        ov_log_warning("Could not acquire lock: %s",
                       ov_arch_strerror(retval, errbuf, sizeof(errbuf)));
        errno = retval;
        goto error;
    }

    OWNER_SET(lock);

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_lock(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        errno = EINVAL;
        goto error;
    }

    if (IS_OWNER(lock)) {

        ov_log_error("Lock already held by this thread");
        errno = EDEADLK;
        goto error;
    }

    /* the warnings come once per timeout, at least each second */
    uint64_t timeout = to_usec(lock->timeout);
    if (0 == timeout)
        timeout = 1000000;

    for (uint64_t rounds = 1;; ++rounds) {

        int retval = ov_arch_pthread_mutex_lock_usec(&lock->mutex, timeout);

        if (0 == retval) {

            OWNER_SET(lock);

            if (rounds > 1)
                ov_log_warning("Got a lock after %" PRIu64 " timeouts",
                               rounds - 1);

            return true;
        }

        if (ETIMEDOUT != retval) {
            char errbuf[128] = {0};
            // (Linux: EDEADLK of the error checking mutex)
            ov_log_error("Could not acquire lock: %s",
                         ov_arch_strerror(retval, errbuf, sizeof(errbuf)));
            errno = retval;
            goto error;
        }

        ov_log_warning("Waiting for a lock since %" PRIu64
                       " timeouts - a deadlock?",
                       rounds);
    }

error:

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_unlock(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        goto error;
    }

    if (IS_OWNER(lock)) {
        OWNER_CLEAR(lock);
    }

    int retval = pthread_mutex_unlock(&lock->mutex);

    if (0 != retval) {
        char errbuf[128] = {0};
        ov_log_error("Could not unlock mutex: %s",
                     ov_arch_strerror(retval, errbuf, sizeof(errbuf)));
        goto error;
    }

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_wait(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        return false;
    }

    /* Assert: lock->mutex locked! */

    /* (not until a time of the clock: it may be set meanwhile) */
    const uint64_t usec = to_usec(lock->timeout);

    bool was_owner = IS_OWNER(lock);

    if (was_owner) {
        OWNER_CLEAR(lock);
    }

    int retval =
        ov_arch_pthread_cond_wait_usec(&lock->cond, &lock->mutex, usec);

    // locked again, after a timeout as well
    if (was_owner) {
        OWNER_SET(lock);
    }

    /* Assert: lock->mutex locked, pthread_cond_timedwait takes the mutex
     * again before it returns, with ETIMEDOUT too. The caller unlocks. */

    return (0 == retval);
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_notify(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        goto error;
    }

    int retval = pthread_cond_signal(&lock->cond);

    if (0 != retval) {
        char errbuf[128] = {0};
        ov_log_error("Could not notify: %s",
                     ov_arch_strerror(retval, errbuf, sizeof(errbuf)));
        goto error;
    }

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/

bool ov_thread_lock_notify_all(ov_thread_lock *lock) {

    if (!lock) {

        ov_log_error("Called with 0 pointer");
        goto error;
    }

    int retval = pthread_cond_broadcast(&lock->cond);

    if (0 != retval) {
        char errbuf[128] = {0};
        ov_log_error("Could not broadcast notify: %s",
                     ov_arch_strerror(retval, errbuf, sizeof(errbuf)));
        goto error;
    }

    return true;

error:

    return false;
}

/*---------------------------------------------------------------------------*/
