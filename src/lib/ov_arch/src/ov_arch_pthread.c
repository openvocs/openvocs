/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)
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

        @author         Markus Töpfer
        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // pthread_mutex_clocklock
#endif

#include "../include/ov_arch_pthread.h"

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

/* Longest wait counted on the monotonic clock, the largest time_t of 32
 * bit (about 68 years, the wait is still "for good"): a deadline further
 * away is cut to it. */
#define MAX_WAIT_SECS ((time_t)0x7fffffff)

/* Latest deadline on the monotonic clock: the largest time_t. Cut to the
 * one of 32 bit where time_t has 64 bit, each timed lock timed out at once
 * once the monotonic clock passed 2^31 s (a clock which does not start at
 * boot, a time namespace). */
#define MAX_DEADLINE_SECS                                                      \
    ((time_t)(((uint64_t)1 << (sizeof(time_t) * 8 - 1)) - 1))

/* Translates the deadline abstime on CLOCK_REALTIME into a deadline on
 * CLOCK_MONOTONIC, given the time on both clocks at one point, the
 * deadline at most limit (MAX_DEADLINE_SECS, the tests give the one of
 * 32 bit on a host with 64 bit).
 *
 * The surrogate polled CLOCK_REALTIME: setting the clock (ntp, by hand)
 * during the wait made it end early or wait for hours. The deadline is
 * taken from the realtime clock once and then counted on a clock which is
 * not set.
 *
 * Returns false if abstime is reached at real_now already. */
static bool monotonic_deadline_within(const struct timespec *abstime,
                                      const struct timespec *real_now,
                                      const struct timespec *mono_now,
                                      struct timespec *deadline,
                                      time_t limit) {

    if (!abstime || !real_now || !mono_now || !deadline)
        return false;

    if ((real_now->tv_sec > abstime->tv_sec) ||
        ((real_now->tv_sec == abstime->tv_sec) &&
         (real_now->tv_nsec >= abstime->tv_nsec))) {
        return false;
    }

    /* abstime > real_now: the difference is positive and smaller than
     * abstime, no wrap. Both tv_nsec are in [0, 1e9). */
    time_t sec = 0;
    long nsec = abstime->tv_nsec - real_now->tv_nsec;

    if (0 <= real_now->tv_sec) {
        sec = abstime->tv_sec - real_now->tv_sec;
    } else if (abstime->tv_sec <= MAX_WAIT_SECS + real_now->tv_sec) {
        // real_now < 0, abstime close to it: no wrap either
        sec = abstime->tv_sec - real_now->tv_sec;
    } else {
        // further than the longest wait (MAX_WAIT_SECS + 1 wraps 32 bit)
        sec = MAX_WAIT_SECS;
    }

    if (0 > nsec) {
        sec -= 1;
        nsec += 1000000000L;
    }

    if (sec > MAX_WAIT_SECS) {
        sec = MAX_WAIT_SECS;
        nsec = 0;
    }

    /* Cut the deadline to limit. mono_now and sec, each in range, still
     * overflowed a time_t in their sum. */
    if ((0 > mono_now->tv_sec) || (0 > mono_now->tv_nsec) ||
        (1000000000L <= mono_now->tv_nsec)) {
        // no valid monotonic time: wait the longest from 0, at most limit
        deadline->tv_sec = (limit < MAX_WAIT_SECS) ? limit : MAX_WAIT_SECS;
        deadline->tv_nsec = 0;
        return true;
    }

    if (mono_now->tv_sec >= limit) {
        // at the limit already: no wait beyond it
        deadline->tv_sec = limit;
        deadline->tv_nsec = 0;
        return true;
    }

    // mono_now in [0, limit): no wrap
    const time_t left = limit - mono_now->tv_sec;

    if (sec >= left) {
        deadline->tv_sec = limit;
        deadline->tv_nsec = 0;
        return true;
    }

    // sec < left: the sum is below limit, a carry may reach or overshoot it
    deadline->tv_sec = mono_now->tv_sec + sec;
    deadline->tv_nsec = mono_now->tv_nsec + nsec;

    if (1000000000L <= deadline->tv_nsec) {
        deadline->tv_sec += 1;
        deadline->tv_nsec -= 1000000000L;
    }

    if (deadline->tv_sec >= limit) {
        deadline->tv_sec = limit;
        deadline->tv_nsec = 0;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool monotonic_deadline(const struct timespec *abstime,
                               const struct timespec *real_now,
                               const struct timespec *mono_now,
                               struct timespec *deadline) {

    return monotonic_deadline_within(abstime, real_now, mono_now, deadline,
                                     MAX_DEADLINE_SECS);
}

/*----------------------------------------------------------------------------*/

static bool remaining_until(clockid_t clock, const struct timespec *abstime,
                            struct timespec *remaining) {

    struct timespec now = {0};

    if (0 != clock_gettime(clock, &now)) {
        return false;
    }

    if ((now.tv_sec > abstime->tv_sec) ||
        ((now.tv_sec == abstime->tv_sec) &&
         (now.tv_nsec >= abstime->tv_nsec))) {
        return false;
    }

    /* Cap each poll slice to at most 1 ms; guard against signed overflow when
     * now.tv_sec is at MAX_DEADLINE_SECS or abstime->tv_sec is far ahead. */
    if ((now.tv_sec < MAX_DEADLINE_SECS) &&
        ((abstime->tv_sec > now.tv_sec + 1) ||
         ((abstime->tv_sec == now.tv_sec + 1) &&
          (abstime->tv_nsec >= now.tv_nsec)))) {
        remaining->tv_sec = 0;
        remaining->tv_nsec = 1000000L;
        return true;
    }

    time_t sec = abstime->tv_sec - now.tv_sec;
    long nsec = abstime->tv_nsec - now.tv_nsec;
    if (0 > nsec) {
        sec -= 1;
        nsec += 1000000000L;
    }

    if ((0 < sec) || (1000000L < nsec)) {
        remaining->tv_sec = 0;
        remaining->tv_nsec = 1000000L;
    } else {
        remaining->tv_sec = 0;
        remaining->tv_nsec = nsec;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int ov_arch_pthread_mutex_timedlock(pthread_mutex_t *restrict mutex,
                                    const struct timespec *restrict abstime) {

    if ((0 == mutex) || (0 == abstime) || (0 > abstime->tv_nsec) ||
        (1000000000L <= abstime->tv_nsec)) {

        return EINVAL;
    }

    /*
     *      pthread_mutex_trylock is POSIX 1 ISO/IEC 9945-1:1996
     */

    int saved_errno = errno;

    /* The free mutex is taken even if the deadline passed, as
     * pthread_mutex_timedlock does: tried before the deadline is checked */

    int retval = pthread_mutex_trylock(mutex);

    if (EBUSY != retval) {
        errno = saved_errno;
        return retval;
    }

    struct timespec real_now = {0};
    struct timespec mono_now = {0};
    struct timespec deadline = {0};

    if ((0 != clock_gettime(CLOCK_REALTIME, &real_now)) ||
        (0 != clock_gettime(CLOCK_MONOTONIC, &mono_now)) ||
        !monotonic_deadline(abstime, &real_now, &mono_now, &deadline)) {
        errno = saved_errno;
        return ETIMEDOUT;
    }

    for (;;) {

        struct timespec sleep_req = {0};

        if (!remaining_until(CLOCK_MONOTONIC, &deadline, &sleep_req)) {
            errno = saved_errno;
            return ETIMEDOUT;
        }

        struct timespec rem = sleep_req;
        while ((-1 == nanosleep(&rem, &rem)) && (EINTR == errno)) {
            if (!remaining_until(CLOCK_MONOTONIC, &deadline, &rem)) {
                retval = pthread_mutex_trylock(mutex);
                errno = saved_errno;
                return (EBUSY != retval) ? retval : ETIMEDOUT;
            }
        }

        retval = pthread_mutex_trylock(mutex);

        if (EBUSY != retval) {
            /* Either locked (0) or a real error */
            errno = saved_errno;
            return retval;
        }
    }
}

/*----------------------------------------------------------------------------*/

/* ThreadSanitizer of older compilers does not know pthread_mutex_clocklock: it
 * took each unlock for one of a mutex which is not locked. */
#if defined(__SANITIZE_THREAD__)
#define NO_MUTEX_CLOCKLOCK
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define NO_MUTEX_CLOCKLOCK
#endif
#endif

// (the macro is there with glibc only: not within the same #if)
#if defined(__GLIBC__) && !defined(NO_MUTEX_CLOCKLOCK)
#if __GLIBC_PREREQ(2, 30)
#define HAVE_MUTEX_CLOCKLOCK
#endif
#endif

#if defined(HAVE_MUTEX_CLOCKLOCK)
#define LOCK_CLOCK CLOCK_MONOTONIC
#define LOCK_UNTIL(m, t) pthread_mutex_clocklock(m, CLOCK_MONOTONIC, t)
#else
#define LOCK_CLOCK CLOCK_REALTIME
#define LOCK_UNTIL(m, t) OV_ARCH_PTHREAD_MUTEX_TIMEDLOCK(m, t)
#endif

/* Add usec to ts without signed time_t overflow UB, clamping to
 * {MAX_DEADLINE_SECS, 999999999L} if the resulting deadline would exceed
 * MAX_DEADLINE_SECS. */
static void add_usec_clamped(struct timespec *ts, uint64_t usec) {

    uint64_t seconds = usec / 1000000;
    long nsec = (long)(usec % 1000000) * 1000;

    if (seconds > (uint64_t)MAX_WAIT_SECS)
        seconds = (uint64_t)MAX_WAIT_SECS;

    if (ts->tv_nsec < 0)
        ts->tv_nsec = 0;

    long total_nsec = ts->tv_nsec + nsec;
    if (total_nsec >= 1000000000L) {
        total_nsec -= 1000000000L;
        if (seconds < (uint64_t)MAX_WAIT_SECS)
            seconds++;
    }

    if (ts->tv_sec < 0) {
        /* ts->tv_sec <= -1 and seconds <= MAX_WAIT_SECS <= MAX_DEADLINE_SECS,
         * so ts->tv_sec + (time_t)seconds cannot overflow. */
        ts->tv_sec += (time_t)seconds;
        ts->tv_nsec = total_nsec;
    } else if ((time_t)seconds > MAX_DEADLINE_SECS - ts->tv_sec) {
        ts->tv_sec = MAX_DEADLINE_SECS;
        ts->tv_nsec = 999999999L;
    } else {
        ts->tv_sec += (time_t)seconds;
        ts->tv_nsec = total_nsec;
    }
}

/*----------------------------------------------------------------------------*/

int ov_arch_pthread_mutex_lock_usec(pthread_mutex_t *mutex, uint64_t usec) {

    if (!mutex) return EINVAL;

    struct timespec until = {0};
    if (0 != clock_gettime(LOCK_CLOCK, &until)) return errno;

    add_usec_clamped(&until, usec);

    return LOCK_UNTIL(mutex, &until);
}

/*----------------------------------------------------------------------------*/

int ov_arch_pthread_cond_init(pthread_cond_t *cond) {

    if (!cond) return EINVAL;

#if defined(__APPLE__)

    // pthread_cond_timedwait_relative_np uses no clock which is set
    return pthread_cond_init(cond, NULL);

#else

    pthread_condattr_t attributes;

    int result = pthread_condattr_init(&attributes);
    if (0 != result) return result;

    result = pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
    if (0 == result) result = pthread_cond_init(cond, &attributes);

    pthread_condattr_destroy(&attributes);
    return result;

#endif
}

/*----------------------------------------------------------------------------*/

int ov_arch_pthread_cond_wait_usec(pthread_cond_t *restrict cond,
                                   pthread_mutex_t *restrict mutex,
                                   uint64_t usec) {

    if (!cond || !mutex) return EINVAL;

#if defined(__APPLE__)

    uint64_t seconds = usec / 1000000;
    if (seconds > (uint64_t)MAX_WAIT_SECS) seconds = (uint64_t)MAX_WAIT_SECS;

    struct timespec time = {.tv_sec = (time_t)seconds,
                            .tv_nsec = (long)(usec % 1000000) * 1000};

    return pthread_cond_timedwait_relative_np(cond, mutex, &time);

#else

    struct timespec until = {0};
    if (0 != clock_gettime(CLOCK_MONOTONIC, &until)) return errno;

    add_usec_clamped(&until, usec);

    return pthread_cond_timedwait(cond, mutex, &until);

#endif
}
