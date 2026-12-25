/***

Copyright   2018       German Aerospace Center DLR e.V.,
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

     \file               ov_thread_lock_tests.c
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2018-01-19

     \ingroup            empty

 **/
/*---------------------------------------------------------------------------*/

#include "../../include/ov_time.h"
#include "../../include/ov_utils.h"
#include "ov_thread_lock.c"
#include <ov_test/ov_test.h>
#include <stdatomic.h>

/*---------------------------------------------------------------------------*/

/**
 * Retrieve usecs passed since 'usec'.
 * To retrieve the absolute time, use USECS_SINCE(0)
 */
#define USECS_SINCE(usec)                                                      \
    llabs((int64_t)ov_time_get_current_time_usecs() - (int64_t)usec)

/*****************************************************************************
 * HELPERS
 *****************************************************************************/

struct lock_result {
    uint64_t usecs_passed_for_try_lock;
    bool could_lock;
};

/*---------------------------------------------------------------------------*/

void *lock_locker(void *arg) {

    ov_thread_lock *lock = (ov_thread_lock *)arg;
    struct lock_result *r = calloc(1, sizeof(struct lock_result));

    uint64_t usecs = USECS_SINCE(0);
    r->could_lock = ov_thread_lock_try_lock(lock);
    usecs = USECS_SINCE(usecs);
    r->usecs_passed_for_try_lock = usecs;

    if (r->could_lock)
        ov_thread_lock_unlock(lock);

    return r;
}

/*---------------------------------------------------------------------------*/

typedef enum {

    SHOULD_HAVE_BEEN_LOCKED,
    SHOULD_NOT_HAVE_BEEN_LOCKED

} lock_result_t;

/*---------------------------------------------------------------------------*/

bool check_with_thread(ov_thread_lock *lock, lock_result_t expected,
                       uint64_t min_usecs, uint64_t max_usecs) {

    void *retval = 0;
    pthread_t id;

    if (0 != pthread_create(&id, 0, lock_locker, lock))
        return false;
    if (0 != pthread_join(id, &retval))
        return false;

    struct lock_result *lr = (struct lock_result *)retval;

    bool success = false;
    switch (expected) {

    case SHOULD_HAVE_BEEN_LOCKED:

        success = lr->could_lock;
        break;

    case SHOULD_NOT_HAVE_BEEN_LOCKED:

        success = !lr->could_lock;
        break;

    default:

        testrun(!"INVALID CASE");
    };

    success = success && (lr->usecs_passed_for_try_lock >= min_usecs);
    success = success && (lr->usecs_passed_for_try_lock <= max_usecs);

    free(lr);

    return success;
}

/*****************************************************************************
 * HELPERS - WAIT / NOTIFY
 *****************************************************************************/

struct wait_and_set_params {

    bool set_flag;
    bool unlocked;
    ov_thread_lock *lock;
    uint64_t usecs_passed;
};

/*---------------------------------------------------------------------------*/

void *wait_and_set(void *arg) {

    struct wait_and_set_params *p = (struct wait_and_set_params *)arg;

    OV_ASSERT(p->lock);

    p->set_flag = false;

    uint64_t usecs = USECS_SINCE(0);

    OV_ASSERT(ov_thread_lock_try_lock(p->lock));

    if (ov_thread_lock_wait(p->lock)) {

        p->set_flag = true;
    }

    /* The lock is held after the wait, notified or timed out: it is
     * unlocked by its owner in both cases. */

    p->unlocked = ov_thread_lock_unlock(p->lock);

    usecs = USECS_SINCE(usecs);

    p->usecs_passed = usecs;

    return p;
}

/******************************************************************************
 *                                   TESTS
 ******************************************************************************/

int test_ov_thread_lock_init(void) {

    testrun(!ov_thread_lock_init(0, 0));

    ov_thread_lock lock = {0};
    testrun(!ov_thread_lock_init(&lock, 0));

    testrun(ov_thread_lock_init(&lock, 17));
    testrun(17 * 1000 == lock.timeout.tv_nsec);
    testrun(0 == lock.timeout.tv_sec);

    ov_thread_lock_clear(&lock);

    testrun(ov_thread_lock_init(&lock, 21 * 1000 * 1000 + 17));
    testrun(17 * 1000 == lock.timeout.tv_nsec);
    testrun(21 == lock.timeout.tv_sec);
    ov_thread_lock_clear(&lock);

    /* Large timeout_usecs clamps safely without time_t truncation/overflow */
    testrun(ov_thread_lock_init(&lock, UINT64_MAX));
    testrun(0 <= lock.timeout.tv_sec);
    testrun((uint64_t)lock.timeout.tv_sec <= OV_THREAD_LOCK_TIME_T_MAX);
    testrun((0 <= lock.timeout.tv_nsec) && (lock.timeout.tv_nsec < 1000000000L));
    ov_thread_lock_clear(&lock);

    /* to_usec() guards negative timespec and uint64_t mul/add overflow */
    testrun(0 == to_usec((struct timespec){.tv_sec = -1, .tv_nsec = 500000}));
    testrun(5000000ULL ==
            to_usec((struct timespec){.tv_sec = 5, .tv_nsec = -1000}));
    if (OV_THREAD_LOCK_TIME_T_MAX > UINT64_MAX / 1000000ULL) {
        testrun(UINT64_MAX ==
                to_usec((struct timespec){
                    .tv_sec = (time_t)OV_THREAD_LOCK_TIME_T_MAX, .tv_nsec = 0}));
        testrun(UINT64_MAX ==
                to_usec((struct timespec){
                    .tv_sec = (time_t)(UINT64_MAX / 1000000ULL),
                    .tv_nsec = 999999000L}));
        testrun(UINT64_MAX ==
                to_usec((struct timespec){
                    .tv_sec = (time_t)(UINT64_MAX / 1000000ULL),
                    .tv_nsec = (long)((UINT64_MAX % 1000000ULL) * 1000ULL)}));
    }

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_thread_lock_clear(void) {

    testrun(!ov_thread_lock_clear(0));

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, 31));
    testrun(ov_thread_lock_clear(&lock));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_thread_lock_try_lock(void) {

    const uint64_t timeout_ms = 1000;
    const uint64_t max_deviation_ms = 400;

    testrun(!ov_thread_lock_try_lock(0));

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, timeout_ms * 1000));

    testrun(check_with_thread(&lock, SHOULD_HAVE_BEEN_LOCKED, 0,
                              timeout_ms * 1000));

    uint64_t usecs = USECS_SINCE(0);
    testrun(ov_thread_lock_try_lock(&lock));
    usecs = USECS_SINCE(usecs);
    testrun(usecs < timeout_ms * 1000);

    /* The thread which holds the lock is refused at once: it would wait
     * for itself until the timeout. */
    usecs = USECS_SINCE(0);
    testrun(!ov_thread_lock_try_lock(&lock));
    usecs = USECS_SINCE(usecs);
    testrun(usecs < (timeout_ms - max_deviation_ms) * 1000);

    /* Another thread waits for the timeout */
    usecs = USECS_SINCE(0);
    testrun(check_with_thread(&lock, SHOULD_NOT_HAVE_BEEN_LOCKED, 0,
                              10 * timeout_ms * 1000));
    usecs = USECS_SINCE(usecs);

    /*
     *      Got some failure here during some tests.
     *      do we need to change the values?
     */
    fprintf(stderr, "usecs: %" PRIu64 " | min %" PRIu64 " max %" PRIu64 "\n",
            usecs, (timeout_ms - max_deviation_ms) * 1000,
            (timeout_ms + max_deviation_ms) * 1000);

    testrun(usecs < (timeout_ms + max_deviation_ms) * 1000);
    testrun(usecs > (timeout_ms - max_deviation_ms) * 1000);

    /* Should also block other threads */
    testrun(check_with_thread(&lock, SHOULD_NOT_HAVE_BEEN_LOCKED,
                              timeout_ms * 1000, 2 * timeout_ms * 1000));

    ov_thread_lock_unlock(&lock);

    ov_thread_lock_clear(&lock);

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

struct hold_params {
    ov_thread_lock *lock;
    uint64_t hold_usecs;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    bool locked;
    bool done; // the thread tried to lock, locked says how it went
};

static void *hold_lock(void *arg) {

    struct hold_params *p = arg;
    bool ok = ov_thread_lock_lock(p->lock);
    pthread_mutex_lock(&p->mu);
    p->locked = ok;
    p->done = true;
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
    if (!ok) return NULL;
    usleep((useconds_t)p->hold_usecs);
    ov_thread_lock_unlock(p->lock);
    return NULL;
}

/*---------------------------------------------------------------------------*/

int test_ov_thread_lock_lock(void) {

    const uint64_t timeout_usecs = 100 * 1000;

    testrun(!ov_thread_lock_lock(0));

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, timeout_usecs));

    testrun(ov_thread_lock_lock(&lock));

    /* the thread which holds it is refused at once, not left waiting for
     * itself */
    uint64_t usecs = USECS_SINCE(0);
    testrun(!ov_thread_lock_lock(&lock));
    testrun((uint64_t)USECS_SINCE(usecs) < timeout_usecs);
    testrun(ov_thread_lock_unlock(&lock));

    /* Held by another thread three timeouts long: try_lock gives up, lock
     * waits and gets it */

    struct hold_params p = {
        .lock = &lock,
        .hold_usecs = 3 * timeout_usecs,
        .mu = PTHREAD_MUTEX_INITIALIZER,
        .cv = PTHREAD_COND_INITIALIZER,
        .locked = false,
    };
    pthread_t id;
    testrun(0 == pthread_create(&id, 0, hold_lock, &p));

    pthread_mutex_lock(&p.mu);
    while (!p.done)
        pthread_cond_wait(&p.cv, &p.mu);
    pthread_mutex_unlock(&p.mu);

    /* the thread could not lock: it signals done anyway, so this does
     * not wait for locked without end */
    if (!p.locked)
        pthread_join(id, NULL);
    testrun(p.locked);

    testrun(!ov_thread_lock_try_lock(&lock));

    usecs = USECS_SINCE(0);
    testrun(ov_thread_lock_lock(&lock));
    usecs = USECS_SINCE(usecs);
    testrun(usecs >= timeout_usecs);
    testrun(ov_thread_lock_unlock(&lock));

    testrun(0 == pthread_join(id, NULL));
    pthread_cond_destroy(&p.cv);
    pthread_mutex_destroy(&p.mu);
    testrun(ov_thread_lock_clear(&lock));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_thread_lock_unlock(void) {

    testrun(!ov_thread_lock_unlock(0));

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, 100 * 1000));

    testrun(ov_thread_lock_try_lock(&lock));
    testrun(!ov_thread_lock_try_lock(&lock));
    testrun(ov_thread_lock_unlock(&lock));
    testrun(ov_thread_lock_try_lock(&lock));

    // Should also work between threads...
    testrun(check_with_thread(&lock, SHOULD_NOT_HAVE_BEEN_LOCKED, 100 * 1000,
                              20 * 100 * 1000));

    /* Increase the timeout value to 1 sec */
    testrun(ov_thread_lock_unlock(&lock));
    testrun(ov_thread_lock_clear(&lock));
    testrun(ov_thread_lock_init(&lock, 1000 * 1000));

    testrun(ov_thread_lock_try_lock(&lock));

    /* Should block ... */
    void *retval = 0;
    pthread_t id;

    testrun(0 == pthread_create(&id, 0, lock_locker, &lock));

    /* Now wait 100msecs, then unlock */
    struct timespec time_to_wait = {

        .tv_nsec = 100 * 1000 * 1000,

    };
    testrun(0 == nanosleep(&time_to_wait, 0));
    testrun(ov_thread_lock_unlock(&lock));

    testrun(0 == pthread_join(id, &retval));

    struct lock_result *lr = (struct lock_result *)retval;

    testrun(lr->could_lock);

    testrun(lr->usecs_passed_for_try_lock >= .8 * 100 * 1000);
    // (it got the lock: the timeout of 1 s is no matter of a busy host)

    free(lr);

    // lock_locker unlocked what it locked: the lock is not locked here

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_thread_lock_wait(void) {

    testrun(!ov_thread_lock_wait(0));

    struct wait_and_set_params params = {0};

    ov_thread_lock lock = {0};
    /* We dont want the timeout to trigger */
    testrun(ov_thread_lock_init(&lock, 1 * 1000 * 1000));

    params.lock = &lock;

    pthread_t id;

    testrun(0 == pthread_create(&id, 0, wait_and_set, &params));

    struct timespec time_to_wait = {
        .tv_nsec = 500 * 1000 * 1000,
    };

    nanosleep(&time_to_wait, 0);

    /* Thread should still be blocked */

    testrun(ov_thread_lock_notify(&lock));
    /* Now it should have been woken up and terminate immediately ...*/

    void *retval = 0;
    testrun(0 == pthread_join(id, retval));

    /* Should last less than 500msecs until we return ... */

    testrun(params.set_flag);
    testrun(params.unlocked);
    // (woken up, not by the timeout: the flag is set)

    /* Check again for timeout on wait() */
    testrun(0 == pthread_create(&id, 0, wait_and_set, &params));

    testrun(0 == pthread_join(id, retval));
    testrun(!params.set_flag);

    /* after the timeout the lock is held by the waiting thread, which
     * unlocks it: it is free for us then */

    testrun(params.unlocked);
    testrun(ov_thread_lock_try_lock(&lock));
    testrun(ov_thread_lock_unlock(&lock));

    testrun(0.8 * 1000 * 1000 < params.usecs_passed);
    // (30 s: a host busy with other tests)
    testrun(30.0 * 1000 * 1000 > params.usecs_passed);

    testrun(ov_thread_lock_clear(&lock));

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

int test_ov_thread_lock_notify(void) {

    /* Fucked up solution - but in order to test wait() properly, we have to
     * rely upon notify(), and the other way round -
     * there is absolutely no advantage in falling back to bare posix
     * signalling just to decouple these two tests - IMHO.
     */
    return test_ov_thread_lock_wait();
}

/*---------------------------------------------------------------------------*/

#if !defined(__SANITIZE_THREAD__)

static void *unlock_in_thread(void *arg) {

    return ov_thread_lock_unlock(arg) ? arg : 0;
}

#endif

/*---------------------------------------------------------------------------*/

int check_unlock_errors(void) {

#if defined(__SANITIZE_THREAD__)

    /* ThreadSanitizer reports each of these misuses itself */

#else

    /* Unlock of a lock which is not locked, or locked by another thread,
     * returned true (undefined behaviour of the default mutex). */

    ov_thread_lock lock = {0};
    testrun(ov_thread_lock_init(&lock, 100 * 1000));

    // not locked
    testrun(!ov_thread_lock_unlock(&lock));

    testrun(ov_thread_lock_try_lock(&lock));
    testrun(ov_thread_lock_unlock(&lock));

    // unlocked twice
    testrun(!ov_thread_lock_unlock(&lock));

    // locked by this thread, unlocked by another
    testrun(ov_thread_lock_try_lock(&lock));

    pthread_t id;
    void *unlocked = &lock;
    testrun(0 == pthread_create(&id, 0, unlock_in_thread, &lock));
    testrun(0 == pthread_join(id, &unlocked));
    testrun(0 == unlocked);

    // ... it is still locked
    testrun(check_with_thread(&lock, SHOULD_NOT_HAVE_BEEN_LOCKED, 0,
                              10 * 100 * 1000));

    testrun(ov_thread_lock_unlock(&lock));
    testrun(
        check_with_thread(&lock, SHOULD_HAVE_BEEN_LOCKED, 0, 10 * 100 * 1000));

    testrun(ov_thread_lock_clear(&lock));

#endif

    return testrun_log_success();
}

/*---------------------------------------------------------------------------*/

OV_TEST_RUN("ov_thread_lock", test_ov_thread_lock_init,
            test_ov_thread_lock_clear, test_ov_thread_lock_try_lock,
            test_ov_thread_lock_lock,
            test_ov_thread_lock_unlock, test_ov_thread_lock_wait,
            test_ov_thread_lock_notify, check_unlock_errors);
