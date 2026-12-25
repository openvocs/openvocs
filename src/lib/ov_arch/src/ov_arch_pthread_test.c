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
        @file           ov_arch_pthread_test.c

        @date           2026-12-10

        Unit tests of ov_arch_pthread.c

        ------------------------------------------------------------------------
*/

// before any header, as in ov_arch_pthread.c
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "../include/testrun.h"
#include "ov_arch_pthread.c"

#include <stdint.h>

/*----------------------------------------------------------------------------*/

static struct timespec now_plus(time_t secs, long nsecs) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);

    ts.tv_sec += secs;
    ts.tv_nsec += nsecs;

    while (1000000000L <= ts.tv_nsec) {
        ts.tv_nsec -= 1000000000L;
        ts.tv_sec += 1;
    }

    return ts;
}

/*----------------------------------------------------------------------------*/

static bool is_locked(pthread_mutex_t *mutex) {

    int retval = pthread_mutex_trylock(mutex);

    if (0 == retval) {
        pthread_mutex_unlock(mutex);
        return false;
    }

    return EBUSY == retval;
}

/*----------------------------------------------------------------------------*/

struct trylock_arg {
    pthread_mutex_t *mutex;
    int result;
};

static void *trylock_and_release(void *arg) {

    struct trylock_arg *trylock = arg;

    trylock->result = pthread_mutex_trylock(trylock->mutex);

    if (0 == trylock->result) {
        pthread_mutex_unlock(trylock->mutex);
    }

    return 0;
}

/* Result of pthread_mutex_trylock from another thread (which releases the
 * mutex again if it got it): EBUSY while any thread holds it, even for a
 * recursive mutex held by the calling thread. */
static int trylock_in_other_thread(pthread_mutex_t *mutex) {

    struct trylock_arg trylock = {.mutex = mutex, .result = -1};
    pthread_t thread;

    if (0 != pthread_create(&thread, 0, trylock_and_release, &trylock)) {
        return -1;
    }

    if (0 != pthread_join(thread, 0)) {
        return -1;
    }

    return trylock.result;
}

/*----------------------------------------------------------------------------*/

static bool deadline_passed(const struct timespec *abstime) {
    struct timespec unused = {0};
    return !remaining_until(CLOCK_REALTIME, abstime, &unused);
}

/*----------------------------------------------------------------------------*/

int test_deadline_passed(void) {

    struct timespec past = {0};
    testrun(deadline_passed(&past));

    past = now_plus(-1, 0);
    testrun(deadline_passed(&past));

    past = now_plus(-3600, 0);
    past.tv_nsec = 999999999L;
    testrun(deadline_passed(&past));

    // A deadline is passed as soon as it is reached
    struct timespec now = now_plus(0, 0);
    testrun(deadline_passed(&now));

    struct timespec future = now_plus(3600, 0);
    testrun(!deadline_passed(&future));

    future.tv_nsec = 0;
    testrun(!deadline_passed(&future));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool ts_is(const struct timespec *ts, time_t sec, long nsec) {
    return (sec == ts->tv_sec) && (nsec == ts->tv_nsec);
}

/* The deadline as a host with a time_t of 32 bit has it */
static bool deadline32(const struct timespec *abstime,
                       const struct timespec *real_now,
                       const struct timespec *mono_now,
                       struct timespec *deadline) {

    return monotonic_deadline_within(abstime, real_now, mono_now, deadline,
                                     MAX_WAIT_SECS);
}

int check_monotonic_deadline(void) {

    /* The deadline is counted on CLOCK_MONOTONIC, taken from the realtime
     * clock once: setting the realtime clock does not change the wait.
     * The limits as with a time_t of 32 bit (deadline32). */

    struct timespec real = {.tv_sec = 1000, .tv_nsec = 500};
    struct timespec mono = {.tv_sec = 7, .tv_nsec = 999999999L};
    struct timespec abstime = {.tv_sec = 1002, .tv_nsec = 400};
    struct timespec deadline = {0};

    testrun(!monotonic_deadline(NULL, &real, &mono, &deadline));
    testrun(!monotonic_deadline(&abstime, NULL, &mono, &deadline));
    testrun(!monotonic_deadline(&abstime, &real, NULL, &deadline));
    testrun(!monotonic_deadline(&abstime, &real, &mono, NULL));

    // 1 s 999999900 ns ahead
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, 9, 999999899L));

    // reached and passed: no deadline; 1 ns ahead: one
    abstime = real;
    testrun(!deadline32(&abstime, &real, &mono, &deadline));
    abstime.tv_nsec = 499;
    testrun(!deadline32(&abstime, &real, &mono, &deadline));
    abstime.tv_nsec = 501;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, 8, 0));

    /* The latest deadline of 32 bit is MAX_WAIT_SECS on the monotonic
     * clock, the largest time_t of 32 bit: mono_now + MAX_WAIT_SECS
     * overflowed it.
     * One second less, at it, and one more. */
    mono = (struct timespec){.tv_sec = 100, .tv_nsec = 0};
    real = (struct timespec){.tv_sec = 1000, .tv_nsec = 0};
    abstime = (struct timespec){.tv_sec = 1000 + MAX_WAIT_SECS - 100 - 1};
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS - 1, 0));
    abstime.tv_sec = 1000 + MAX_WAIT_SECS - 100;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    abstime.tv_sec = 1000 + MAX_WAIT_SECS - 100 + 1;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));

    // nanoseconds carried just below the limit, and cut at it
    mono.tv_nsec = 999999999L;
    abstime = (struct timespec){.tv_sec = 1000 + MAX_WAIT_SECS - 100 - 2,
                                .tv_nsec = 1};
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS - 1, 0));
    abstime.tv_sec += 1;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    abstime.tv_sec += 1;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    // carry when sec == left - 1 and mono_now.tv_nsec + nsec > 1e9 must clamp
    // to {limit, 0} rather than overshooting with tv_nsec > 0
    abstime = (struct timespec){.tv_sec = 1000 + MAX_WAIT_SECS - 100 - 1,
                                .tv_nsec = 500};
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    abstime.tv_nsec = 999999999L;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    {
        struct timespec mono_lim = {.tv_sec = 100, .tv_nsec = 700000000L};
        struct timespec real_lim = {.tv_sec = 1000, .tv_nsec = 0};
        struct timespec abs_under = {.tv_sec = 1099, .tv_nsec = 299999999L};
        struct timespec abs_over = {.tv_sec = 1099, .tv_nsec = 800000000L};
        testrun(monotonic_deadline_within(&abs_under, &real_lim, &mono_lim,
                                          &deadline, 200));
        testrun(ts_is(&deadline, 199, 999999999L));
        testrun(monotonic_deadline_within(&abs_over, &real_lim, &mono_lim,
                                          &deadline, 200));
        testrun(ts_is(&deadline, 200, 0));
    }
    mono.tv_nsec = 0;
    abstime.tv_nsec = 0;

    // far in the future, and before 1970: no overflow
    const uint64_t time_max =
        ((uint64_t)1 << (sizeof(time_t) * 8 - 1)) - 1; // signed time_t

    abstime.tv_sec = (time_t)time_max;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));

    real.tv_sec = -(time_t)time_max - 1;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));

    // a monotonic clock at the limit already: no wait beyond it
    mono.tv_sec = MAX_WAIT_SECS;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    mono.tv_sec = 100;

    real.tv_sec = -10;
    abstime.tv_sec = 10;
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, 120, 0));

    /* No valid monotonic time: the longest wait from 0, but the limit was
     * ignored there. Limits below, at and above MAX_WAIT_SECS. */
    mono = (struct timespec){.tv_sec = -1, .tv_nsec = 0};
    testrun(monotonic_deadline_within(&abstime, &real, &mono, &deadline, 1000));
    testrun(ts_is(&deadline, 1000, 0));
    testrun(monotonic_deadline_within(&abstime, &real, &mono, &deadline,
                                      MAX_WAIT_SECS - 1));
    testrun(ts_is(&deadline, MAX_WAIT_SECS - 1, 0));
    testrun(deadline32(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));
    mono = (struct timespec){.tv_sec = 100, .tv_nsec = 1000000000L};
    testrun(monotonic_deadline(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, MAX_WAIT_SECS, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_monotonic_deadline_after_2_31(void) {

    /* The deadline was cut to the largest time_t of 32 bit also where
     * time_t has 64 bit: once the monotonic clock passed 2^31 s (a clock
     * which does not start at boot, a time namespace), each timed lock
     * timed out at once. */

    if (sizeof(time_t) <= 4)
        return testrun_log_success();

    const time_t past_32 = (time_t)0x7fffffff + 5;

    struct timespec real = {.tv_sec = 1000, .tv_nsec = 0};
    struct timespec mono = {.tv_sec = past_32, .tv_nsec = 0};
    struct timespec abstime = {.tv_sec = 1002, .tv_nsec = 0};
    struct timespec deadline = {0};

    testrun(monotonic_deadline(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, past_32 + 2, 0));

    // far in the future: the longest wait, from now
    const uint64_t time_max =
        ((uint64_t)1 << (sizeof(time_t) * 8 - 1)) - 1; // signed time_t

    abstime.tv_sec = (time_t)time_max;
    testrun(monotonic_deadline(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, past_32 + MAX_WAIT_SECS, 0));

    // a monotonic clock close to the largest time_t: cut, no wrap
    mono.tv_sec = (time_t)time_max - 1;
    testrun(monotonic_deadline(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, (time_t)time_max, 0));

    abstime.tv_sec = 1001;
    testrun(monotonic_deadline(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, (time_t)time_max, 0));

    mono.tv_sec = (time_t)time_max - 2;
    testrun(monotonic_deadline(&abstime, &real, &mono, &deadline));
    testrun(ts_is(&deadline, (time_t)time_max - 1, 0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_arch_pthread_mutex_timedlock_invalid(void) {

    pthread_mutex_t mutex;
    testrun(0 == pthread_mutex_init(&mutex, 0));

    struct timespec future = now_plus(3600, 0);

    testrun(EINVAL == ov_arch_pthread_mutex_timedlock(0, 0));
    testrun(EINVAL == ov_arch_pthread_mutex_timedlock(0, &future));
    testrun(EINVAL == ov_arch_pthread_mutex_timedlock(&mutex, 0));

    // Nanoseconds out of range - as pthread_mutex_timedlock

    struct timespec invalid = future;

    invalid.tv_nsec = -1;
    testrun(EINVAL == ov_arch_pthread_mutex_timedlock(&mutex, &invalid));

    invalid.tv_nsec = 1000000000L;
    testrun(EINVAL == ov_arch_pthread_mutex_timedlock(&mutex, &invalid));

    invalid.tv_nsec = 2000000000L;
    testrun(EINVAL == ov_arch_pthread_mutex_timedlock(&mutex, &invalid));

    // Nothing of that took the lock
    testrun(!is_locked(&mutex));

    // The limits of the valid range are fine

    struct timespec valid = future;

    valid.tv_nsec = 0;
    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &valid));
    testrun(is_locked(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));

    valid.tv_nsec = 999999999L;
    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &valid));
    testrun(is_locked(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));

    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_arch_pthread_mutex_timedlock_free_mutex(void) {

    pthread_mutex_t mutex;
    testrun(0 == pthread_mutex_init(&mutex, 0));

    // Deadline in the future

    struct timespec future = now_plus(3600, 0);

    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &future));
    testrun(is_locked(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(!is_locked(&mutex));

    // A mutex which is free is locked even if the deadline passed already -
    // as pthread_mutex_timedlock does

    struct timespec past = {0};

    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &past));
    testrun(is_locked(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));

    // lock / unlock repeatedly

    for (size_t i = 0; i < 10; ++i) {
        testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &future));
        testrun(is_locked(&mutex));
        testrun(0 == pthread_mutex_unlock(&mutex));
    }

    testrun(!is_locked(&mutex));
    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_arch_pthread_mutex_timedlock_timeout(void) {

    pthread_mutex_t mutex;
    testrun(0 == pthread_mutex_init(&mutex, 0));
    testrun(0 == pthread_mutex_lock(&mutex));

    // Deadline passed already: no waiting at all

    struct timespec past = {0};
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_timedlock(&mutex, &past));

    past = now_plus(-1, 0);
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_timedlock(&mutex, &past));

    // Deadline ahead: we get back when it passed, not before, without
    // clobbering caller errno
    errno = EACCES;
    struct timespec deadline = now_plus(0, 20 * 1000 * 1000);
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_timedlock(&mutex, &deadline));
    testrun(EACCES == errno);
    testrun(deadline_passed(&deadline));

    // The mutex is still held by us, and by us only
    testrun(is_locked(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(!is_locked(&mutex));

    // ... and can be locked again
    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &past));
    testrun(0 == pthread_mutex_unlock(&mutex));

    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_arch_pthread_mutex_timedlock_mutex_types(void) {

    pthread_mutexattr_t attr;
    pthread_mutex_t mutex;

    struct timespec past = {0};
    struct timespec future = now_plus(3600, 0);

    // Recursive: whatever pthread_mutex_trylock says is handed on, the
    // owner gets the lock once more

    testrun(0 == pthread_mutexattr_init(&attr));
    testrun(0 == pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE));
    testrun(0 == pthread_mutex_init(&mutex, &attr));
    testrun(0 == pthread_mutexattr_destroy(&attr));

    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &future));
    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &future));
    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &past));

    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));
    // still held once: busy for another thread
    testrun(EBUSY == trylock_in_other_thread(&mutex));
    testrun(0 == pthread_mutex_unlock(&mutex));
    // not locked any more: one unlock per lock. Checked from another thread,
    // not by unlocking once more: unlocking an unlocked mutex is an error
    // ThreadSanitizer reports (gcc 13)
    testrun(0 == trylock_in_other_thread(&mutex));

    testrun(0 == pthread_mutex_destroy(&mutex));

    // Error checking: locked by ourselves is busy, hence a timeout

    testrun(0 == pthread_mutexattr_init(&attr));
    testrun(0 == pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK));
    testrun(0 == pthread_mutex_init(&mutex, &attr));
    testrun(0 == pthread_mutexattr_destroy(&attr));

    testrun(0 == ov_arch_pthread_mutex_timedlock(&mutex, &future));
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_timedlock(&mutex, &past));
    testrun(0 == pthread_mutex_unlock(&mutex));

    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct holder {

    pthread_mutex_t *mutex;

    /* closed by the holder as soon as it holds the mutex */
    int locked_fd;
    /* The holder releases the mutex when it can read from here */
    int release_fd;

    int lock_result;
    int unlock_result;
};

static void *hold_mutex(void *arg) {

    struct holder *holder = arg;

    holder->lock_result = pthread_mutex_lock(holder->mutex);

    close(holder->locked_fd);

    char c = 0;
    while ((-1 == read(holder->release_fd, &c, 1)) && (EINTR == errno)) {
    }

    holder->unlock_result = pthread_mutex_unlock(holder->mutex);

    return 0;
}

/*----------------------------------------------------------------------------*/

struct waiter {

    pthread_mutex_t *mutex;
    struct timespec deadline;

    int result;
};

static void *wait_for_mutex(void *arg) {

    struct waiter *waiter = arg;

    waiter->result =
        ov_arch_pthread_mutex_timedlock(waiter->mutex, &waiter->deadline);

    if (0 == waiter->result) {
        pthread_mutex_unlock(waiter->mutex);
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

int test_ov_arch_pthread_mutex_timedlock_other_thread(void) {

    pthread_mutex_t mutex;
    testrun(0 == pthread_mutex_init(&mutex, 0));

    int locked[2] = {-1, -1};
    int release[2] = {-1, -1};

    testrun(0 == pipe(locked));
    testrun(0 == pipe(release));

    struct holder holder = {
        .mutex = &mutex,
        .locked_fd = locked[1],
        .release_fd = release[0],
        .lock_result = -1,
        .unlock_result = -1,
    };

    pthread_t holder_thread;
    testrun(0 == pthread_create(&holder_thread, 0, hold_mutex, &holder));

    // EOF as soon as the other thread holds the mutex
    char c = 0;
    ssize_t got = -1;
    while ((-1 == (got = read(locked[0], &c, 1))) && (EINTR == errno)) {
    }
    testrun(0 == got);

    // Held by another thread: no lock for us

    struct timespec past = {0};
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_timedlock(&mutex, &past));

    struct timespec deadline = now_plus(0, 5 * 1000 * 1000);
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_timedlock(&mutex, &deadline));

    // Somebody waits for the mutex while it is released: gets it.
    // The deadline is far away - it only limits the test if it fails.

    struct waiter waiter = {
        .mutex = &mutex,
        .deadline = now_plus(60, 0),
        .result = -1,
    };

    pthread_t waiter_thread;
    testrun(0 == pthread_create(&waiter_thread, 0, wait_for_mutex, &waiter));

    testrun(1 == write(release[1], "r", 1));

    testrun(0 == pthread_join(holder_thread, 0));
    testrun(0 == pthread_join(waiter_thread, 0));

    testrun(0 == holder.lock_result);
    testrun(0 == holder.unlock_result);
    testrun(0 == waiter.result);

    // All released again
    testrun(!is_locked(&mutex));

    close(locked[0]);
    close(release[0]);
    close(release[1]);

    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_arch_pthread_mutex_lock_usec(void) {

    pthread_mutex_t mutex;
    testrun(0 == pthread_mutex_init(&mutex, 0));

    testrun(EINVAL == ov_arch_pthread_mutex_lock_usec(NULL, 1));

    testrun(0 == ov_arch_pthread_mutex_lock_usec(&mutex, 0));
    testrun(is_locked(&mutex));
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_lock_usec(&mutex, 0));

    struct timespec before = {0};
    struct timespec after = {0};
    testrun(0 == clock_gettime(CLOCK_MONOTONIC, &before));
    testrun(ETIMEDOUT == ov_arch_pthread_mutex_lock_usec(&mutex, 30 * 1000));
    testrun(0 == clock_gettime(CLOCK_MONOTONIC, &after));
    testrun(29 * 1000000L <= (after.tv_sec - before.tv_sec) * 1000000000L +
                                 after.tv_nsec - before.tv_nsec);

    testrun(0 == pthread_mutex_unlock(&mutex));

    // no overflow
    testrun(0 == ov_arch_pthread_mutex_lock_usec(&mutex, UINT64_MAX));
    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(void) {

    /* Whatever the macro resolves to on this platform - it behaves alike */

    pthread_mutex_t mutex;
    testrun(0 == pthread_mutex_init(&mutex, 0));

    struct timespec future = now_plus(3600, 0);
    struct timespec past = {0};

    testrun(0 == OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(&mutex, &future));
    testrun(is_locked(&mutex));

    testrun(ETIMEDOUT == OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(&mutex, &past));

    struct timespec deadline = now_plus(0, 5 * 1000 * 1000);
    testrun(ETIMEDOUT == OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(&mutex, &deadline));

    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(!is_locked(&mutex));

    testrun(0 == pthread_mutex_destroy(&mutex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void *signal_soon(void *data) {

    void **args = data;
    usleep(50000);
    pthread_mutex_lock(args[1]);
    pthread_cond_signal(args[0]);
    pthread_mutex_unlock(args[1]);
    return NULL;
}

int test_ov_arch_pthread_cond_wait_usec(void) {

    pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cond;

    testrun(EINVAL == ov_arch_pthread_cond_init(NULL));
    testrun(0 == ov_arch_pthread_cond_init(&cond));
    testrun(EINVAL == ov_arch_pthread_cond_wait_usec(NULL, &mutex, 1));
    testrun(EINVAL == ov_arch_pthread_cond_wait_usec(&cond, NULL, 1));

    struct timespec start = {0};
    struct timespec end = {0};

    testrun(0 == pthread_mutex_lock(&mutex));
    clock_gettime(CLOCK_MONOTONIC, &start);

    int result = 0; // (may be woken without any signal)
    while (0 == result)
        result = ov_arch_pthread_cond_wait_usec(&cond, &mutex, 100000);

    clock_gettime(CLOCK_MONOTONIC, &end);
    testrun(ETIMEDOUT == result);
    testrun(95 <= (end.tv_sec - start.tv_sec) * 1000 +
                      (end.tv_nsec - start.tv_nsec) / 1000000);

    // signaled, with a time which is too long
    void *args[] = {&cond, &mutex};
    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, signal_soon, args));
    testrun(0 ==
            ov_arch_pthread_cond_wait_usec(&cond, &mutex, UINT64_MAX));
    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(0 == pthread_join(thread, NULL));

    testrun(0 == pthread_cond_destroy(&cond));

    /* a cond of CLOCK_REALTIME (not of ov_arch_pthread_cond_init): on
     * macOS it waits for the time, on Linux it times out at once (and does
     * not wait again internally, which could lose a signal) */
    testrun(0 == pthread_cond_init(&cond, NULL));
    testrun(0 == pthread_mutex_lock(&mutex));
    clock_gettime(CLOCK_MONOTONIC, &start);

    result = 0;
    while (0 == result)
        result = ov_arch_pthread_cond_wait_usec(&cond, &mutex, 2000000);

    clock_gettime(CLOCK_MONOTONIC, &end);
    testrun(0 == pthread_mutex_unlock(&mutex));
    testrun(ETIMEDOUT == result);
    int64_t waited_ms = (end.tv_sec - start.tv_sec) * 1000 +
                        (end.tv_nsec - start.tv_nsec) / 1000000;
#if defined(__APPLE__)
    testrun(1995 <= waited_ms);
#else
    testrun(1000 > waited_ms);
    // and it was said
    testrun(atomic_flag_test_and_set(&g_cond_clock_warned));
#endif

    /* a signal of a waiting thread is never lost: the waiter returns at
     * once on Linux (ETIMEDOUT), or on the signal; it never sleeps all of
     * the 2 s after the signal came */
    for (size_t i = 0; i < 20; ++i) {

        testrun(0 == pthread_mutex_lock(&mutex));
        testrun(0 == pthread_create(&thread, NULL, signal_soon, args));
        clock_gettime(CLOCK_MONOTONIC, &start);
        result = ov_arch_pthread_cond_wait_usec(&cond, &mutex, 2000000);
        clock_gettime(CLOCK_MONOTONIC, &end);
        testrun(0 == pthread_mutex_unlock(&mutex));
        testrun(0 == pthread_join(thread, NULL));
        testrun((0 == result) || (ETIMEDOUT == result));
        waited_ms = (end.tv_sec - start.tv_sec) * 1000 +
                    (end.tv_nsec - start.tv_nsec) / 1000000;
        testrun(1000 > waited_ms);
    }

    testrun(0 == pthread_cond_destroy(&cond));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_add_usec_clamped(void) {

    /* Normal addition with nanosecond carry */
    struct timespec ts = {.tv_sec = 100, .tv_nsec = 800000000L};
    add_usec_clamped(&ts, 1500000ULL);
    testrun(ts_is(&ts, 102, 300000000L));

    /* Negative base tv_sec must not trigger signed overflow UB in clamping */
    ts = (struct timespec){.tv_sec = -5, .tv_nsec = 500000000L};
    add_usec_clamped(&ts, 600000ULL);
    testrun(ts_is(&ts, -4, 100000000L));

    ts = (struct timespec){.tv_sec = -10, .tv_nsec = 0};
    add_usec_clamped(&ts, UINT64_MAX);
    testrun(ts_is(&ts, MAX_WAIT_SECS - 10, (long)(UINT64_MAX % 1000000) * 1000));

    /* Near MAX_DEADLINE_SECS: clamped without signed time_t overflow */
    ts = (struct timespec){.tv_sec = MAX_DEADLINE_SECS - 1, .tv_nsec = 900000000L};
    add_usec_clamped(&ts, 2000000ULL);
    testrun(ts_is(&ts, MAX_DEADLINE_SECS, 999999999L));

    ts = (struct timespec){.tv_sec = MAX_DEADLINE_SECS - 1, .tv_nsec = 900000000L};
    add_usec_clamped(&ts, 500000ULL);
    testrun(ts_is(&ts, MAX_DEADLINE_SECS, 400000000L));

    /* At MAX_DEADLINE_SECS already with carry: clamped, never goes backwards */
    ts = (struct timespec){.tv_sec = MAX_DEADLINE_SECS, .tv_nsec = 500000000L};
    add_usec_clamped(&ts, 600000ULL);
    testrun(ts_is(&ts, MAX_DEADLINE_SECS, 999999999L));

    ts = (struct timespec){.tv_sec = MAX_DEADLINE_SECS, .tv_nsec = 500000000L};
    add_usec_clamped(&ts, UINT64_MAX);
    testrun(ts_is(&ts, MAX_DEADLINE_SECS, 999999999L));

    /* remaining_until with far-future MAX_DEADLINE_SECS abstime caps slice */
    struct timespec far = {.tv_sec = MAX_DEADLINE_SECS, .tv_nsec = 999999999L};
    struct timespec rem = {0};
    testrun(remaining_until(CLOCK_MONOTONIC, &far, &rem));
    testrun(ts_is(&rem, 0, 1000000L));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_poll_slice(void) {

    struct timespec req = {.tv_sec = 0, .tv_nsec = 1000000L};
    long slice = POLL_SLICE_MIN_NSEC;

    slice = poll_slice(&req, slice);
    testrun(ts_is(&req, 0, 50000L));
    testrun(100000L == slice);

    req = (struct timespec){.tv_sec = 0, .tv_nsec = 1000000L};
    slice = poll_slice(&req, slice);
    testrun(ts_is(&req, 0, 100000L));
    testrun(200000L == slice);

    /* shorter remaining time is kept */
    req = (struct timespec){.tv_sec = 0, .tv_nsec = 1000L};
    slice = poll_slice(&req, slice);
    testrun(ts_is(&req, 0, 1000L));
    testrun(400000L == slice);

    slice = poll_slice(&req, slice);
    testrun(800000L == slice);
    slice = poll_slice(&req, slice);
    testrun(POLL_SLICE_MAX_NSEC == slice);
    slice = poll_slice(&req, slice);
    testrun(POLL_SLICE_MAX_NSEC == slice);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_arch_pthread", test_deadline_passed, test_poll_slice, check_monotonic_deadline,
          check_monotonic_deadline_after_2_31, test_add_usec_clamped,
          test_ov_arch_pthread_mutex_timedlock_invalid,
          test_ov_arch_pthread_mutex_timedlock_free_mutex,
          test_ov_arch_pthread_mutex_timedlock_timeout,
          test_ov_arch_pthread_mutex_timedlock_mutex_types,
          test_ov_arch_pthread_mutex_timedlock_other_thread,
          test_OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK,
          test_ov_arch_pthread_mutex_lock_usec,
          test_ov_arch_pthread_cond_wait_usec);

/*----------------------------------------------------------------------------*/
