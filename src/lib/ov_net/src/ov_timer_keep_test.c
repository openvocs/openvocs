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
        @file           ov_timer_keep_test.c
        @author         Markus Töpfer
        @date           2026-12-22

        ------------------------------------------------------------------------
*/
#include "ov_timer_keep.c"
#include <ov_test/testrun.h>

#include <ov_base/ov_time.h>

#include <unistd.h>

#define WAIT_USEC (10ULL * 1000 * 1000)

// a loop which has no timer as long as g_fail is set
static atomic_bool g_fail = false;
static atomic_size_t g_tries = 0;
static uint32_t (*g_set)(ov_event_loop *, uint64_t, void *,
                         bool (*)(uint32_t, void *));

static uint32_t set_failing(ov_event_loop *self, uint64_t usec, void *data,
                            bool (*callback)(uint32_t, void *)) {

    if (atomic_load(&g_fail)) {
        atomic_fetch_add(&g_tries, 1);
        return OV_TIMER_INVALID;
    }
    return g_set(self, usec, data, callback);
}

static ov_event_loop *loop_create(void) {

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 1000});

    if (loop) {
        g_set = loop->timer.set;
        loop->timer.set = set_failing;
    }

    atomic_store(&g_fail, false);
    return loop;
}

struct job {

    ov_event_loop *loop;
    uint32_t timer;
    size_t called;
    bool again;
};

static bool cb_job(uint32_t id, void *userdata) {

    struct job *job = userdata;
    job->called++;
    if (OV_TIMER_INVALID == id) job->called += 1000;
    if (job->again)
        ov_timer_keep_set(job->loop, 1000, job, cb_job, &job->timer);
    return true;
}

static bool wait_called(struct job *job, size_t count) {

    const uint64_t start = ov_time_get_current_time_usecs();

    while ((job->called < count) &&
           (ov_time_get_current_time_usecs() - start < WAIT_USEC))
        ov_event_loop_run(job->loop, 10000);

    return job->called >= count;
}

static bool wait_waiting(kept_state state) {

    const uint64_t start = ov_time_get_current_time_usecs();
    bool found = false;

    while (!found && (ov_time_get_current_time_usecs() - start < WAIT_USEC)) {

        pthread_mutex_lock(&g_lock);
        for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++)
            if (state == g_kept[i].state) found = true;
        pthread_mutex_unlock(&g_lock);
        if (!found) usleep(1000);
    }

    return found;
}

/*----------------------------------------------------------------------------*/

int test_ov_timer_keep_set(void) {

    ov_event_loop *loop = loop_create();
    testrun(loop);

    struct job job = {.loop = loop};
    uint32_t id = 7;

    testrun(!ov_timer_keep_set(NULL, 1, &job, cb_job, &id));
    testrun(OV_TIMER_INVALID == id);
    testrun(!ov_timer_keep_set(loop, 1, &job, NULL, &id));
    testrun(!ov_timer_keep_set(loop, 1, &job, cb_job, NULL));
    testrun(0 == atomic_load(&g_used));

    // as the one of the loop
    testrun(ov_timer_keep_set(loop, 1000, &job, cb_job, &job.timer));
    testrun(OV_TIMER_INVALID != job.timer);
    testrun(0 == atomic_load(&g_used));
    testrun(wait_called(&job, 1));
    testrun(1 == job.called);

    // set once the loop has one: a job which repeats itself goes on
    job = (struct job){.loop = loop, .again = true};
    atomic_store(&g_fail, true);
    testrun(ov_timer_keep_set(loop, 1000, &job, cb_job, &job.timer));
    testrun(OV_TIMER_INVALID == job.timer);
    testrun(1 == atomic_load(&g_used));

    // no second one
    testrun(ov_timer_keep_set(loop, 1000, &job, cb_job, &job.timer));
    testrun(1 == atomic_load(&g_used));

    ov_event_loop_run(loop, 10000);
    testrun(0 == job.called);

    atomic_store(&g_fail, false);
    testrun(wait_called(&job, 10));
    testrun(1000 > job.called);
    testrun(0 == atomic_load(&g_used));
    testrun(OV_TIMER_INVALID != job.timer);

    ov_timer_keep_unset(loop, job.timer, &job, cb_job);
    size_t called = job.called;
    ov_event_loop_run(loop, 50000);
    testrun(called == job.called);

    // more than there is room for: told
    atomic_store(&g_fail, true);
    static struct job jobs[OV_TIMER_KEEP_MAX + 1];
    for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++)
        testrun(ov_timer_keep_set(loop, 1000, &jobs[i], cb_job, &id));
    testrun(!ov_timer_keep_set(loop, 1000, &jobs[OV_TIMER_KEEP_MAX], cb_job,
                               &id));

    /* One try for all of a loop, less and less often: the loop logs an error for
     * each. (All of them each 50 ms were 5000 in a second) */
    atomic_store(&g_tries, 0);
    ov_event_loop_run(loop, 1000 * 1000);
    testrun(20 >= atomic_load(&g_tries));

    atomic_store(&g_fail, false);
    const uint64_t start = ov_time_get_current_time_usecs();
    size_t done = 0;
    while ((done < OV_TIMER_KEEP_MAX) &&
           (ov_time_get_current_time_usecs() - start < WAIT_USEC)) {
        ov_event_loop_run(loop, 10000);
        for (done = 0; (done < OV_TIMER_KEEP_MAX) && jobs[done].called;) ++done;
    }
    testrun(OV_TIMER_KEEP_MAX == done);
    for (size_t i = 0; i < OV_TIMER_KEEP_MAX; i++) testrun(1 == jobs[i].called);
    testrun(0 == atomic_load(&g_used));

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_timer_keep_unset(void) {

    ov_event_loop *loop = loop_create();
    testrun(loop);

    struct job job = {.loop = loop};
    struct job other = {.loop = loop};
    uint32_t id = OV_TIMER_INVALID;

    // nothing to unset
    ov_timer_keep_unset(NULL, 1, &job, cb_job);
    ov_timer_keep_unset(loop, OV_TIMER_INVALID, &job, cb_job);

    // one of the loop
    testrun(ov_timer_keep_set(loop, 1000, &job, cb_job, &id));
    ov_timer_keep_unset(loop, id, &job, cb_job);

    // one which waits
    atomic_store(&g_fail, true);
    testrun(ov_timer_keep_set(loop, 1000, &job, cb_job, &id));
    testrun(ov_timer_keep_set(loop, 1000, &other, cb_job, &id));
    ov_timer_keep_unset(loop, OV_TIMER_INVALID, &job, cb_job);
    testrun(1 == atomic_load(&g_used));
    atomic_store(&g_fail, false);
    testrun(wait_called(&other, 1));
    testrun(0 == job.called);

    // one which was set by the thread
    atomic_store(&g_fail, true);
    testrun(ov_timer_keep_set(loop, 1000, &job, cb_job, &id));
    atomic_store(&g_fail, false);
    testrun(wait_waiting(KEPT_SET));
    ov_timer_keep_unset(loop, OV_TIMER_INVALID, &job, cb_job);
    testrun(0 == atomic_load(&g_used));
    ov_event_loop_run(loop, 50000);
    testrun(0 == job.called);

    testrun(NULL == ov_event_loop_free(loop));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct slow {

    ov_event_loop *loop;
    atomic_int state; // 1: the callback is at work, 2: done
    atomic_bool stop;
    bool unset_self;
};

static bool cb_slow(uint32_t id, void *userdata) {

    UNUSED(id);
    struct slow *slow = userdata;
    atomic_store(&slow->state, 1);

    // by the thread of the loop: not waited for itself
    if (slow->unset_self)
        ov_timer_keep_unset(slow->loop, OV_TIMER_INVALID, slow, cb_slow);

    usleep(200 * 1000);
    atomic_store(&slow->state, 2);
    return true;
}

static void *run_loop(void *userdata) {

    struct slow *slow = userdata;
    while (!atomic_load(&slow->stop)) ov_event_loop_run(slow->loop, 10000);
    return NULL;
}

/* A callback at work is waited for, also of a timer which was set late */
int test_unset_waits_for_callback(void) {

    for (int i = 0; i < 2; i++) {

        ov_event_loop *loop = loop_create();
        testrun(loop);

        struct slow slow = {.loop = loop, .unset_self = (1 == i)};
        uint32_t id = 0;

        atomic_store(&g_fail, true);
        testrun(ov_timer_keep_set(loop, 1000, &slow, cb_slow, &id));
        testrun(OV_TIMER_INVALID == id);
        atomic_store(&g_fail, false);

        pthread_t thread;
        testrun(0 == pthread_create(&thread, NULL, run_loop, &slow));

        for (int n = 0; (n < 5000) && (0 == atomic_load(&slow.state)); n++)
            usleep(1000);
        testrun(1 == atomic_load(&slow.state));

        ov_timer_keep_unset(loop, id, &slow, cb_slow);
        testrun(2 == atomic_load(&slow.state));

        atomic_store(&slow.stop, true);
        testrun(0 == pthread_join(thread, NULL));
        testrun(0 == atomic_load(&g_used));
        testrun(NULL == ov_event_loop_free(loop));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_timer_keep_set);
    testrun_test(test_ov_timer_keep_unset);
    testrun_test(test_unset_waits_for_callback);

    return testrun_counter;
}

testrun_run(all_tests);
