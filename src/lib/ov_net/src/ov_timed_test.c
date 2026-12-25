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
        @file           ov_timed_test.c
        @author         Töpfer, Markus

        @date           2026-05-23


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>
#include "ov_timed.c"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_timed_create(void){
    
    ov_event_loop *loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(loop);

    ov_timed *timed = ov_timed_create((ov_timed_config){.loop = loop});
    testrun(timed);

    timed = ov_timed_free(timed);
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct dummy {

    ov_id id;
};

/*----------------------------------------------------------------------------*/

static void callback(void *userdata, const char *uuid){

    ov_log_debug("CALLBACK CALLED");

    struct dummy *dummy = (struct dummy*) userdata;
    ov_id_set(dummy->id, uuid);
    return;
}

/*----------------------------------------------------------------------------*/

int test_ov_timed_add(void){

    struct dummy dummy = {0};
    
    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_timed *timed = ov_timed_create((ov_timed_config){.loop = loop});
    testrun(timed);

    ov_id id = {0};
    ov_id_fill_with_uuid(id);

    ov_time time = ov_timestamp_create();
    time.second += 2;

    testrun(ov_timed_add(timed, time, id, &dummy, callback));

    /* Should not have fired immediately */
    ov_event_loop_run(loop, 200 * 1000);
    testrun(0 == dummy.id[0]);

    /* Wait via event loop until fired (at most 5 s) */
    for (size_t i = 0; (i < 50) && (0 == dummy.id[0]); i++) {
        ov_event_loop_run(loop, 100 * 1000);
    }
    testrun(0 != dummy.id[0]);

    timed = ov_timed_free(timed);
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------*/

struct readd {

    ov_timed *timed;
    size_t called;
    bool readd;
    bool del;
};

/*----------------------------------------------------------------------------*/

static void readd_callback(void *userdata, const char *uuid){

    struct readd *r = (struct readd*) userdata;
    r->called++;

    if (r->readd){

        // typical re-schedule of the same id, far in the future
        ov_time time = ov_timestamp_create();
        time.minute += 30;
        ov_timed_add(r->timed, time, uuid, r, readd_callback);
    }

    if (r->del)
        ov_timed_del(r->timed, uuid);
}

/*----------------------------------------------------------------------------*/

static bool run_until_called(ov_event_loop *loop, struct readd *r){

    // the timer is set 1 second ahead with second resolution
    for (size_t i = 0; (i < 40) && (0 == r->called); i++){
        ov_event_loop_run(loop, 100 * 1000);
    }

    return 0 != r->called;
}

/*----------------------------------------------------------------------------*/

int test_ov_timed_callback_readd_del(void){

    /* Run under ASan: re-adding or deleting the own id from within the
     * callback used to free the entry while cb_timed still used it. */

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});
    testrun(loop);

    ov_timed *timed = ov_timed_create((ov_timed_config){.loop = loop});
    testrun(timed);

    ov_id id = {0};
    ov_id_fill_with_uuid(id);

    // re-add from within the callback: the new entry must survive
    struct readd r = {.timed = timed, .readd = true};
    ov_time time = ov_timestamp_create();
    time.second += 1;

    testrun(ov_timed_add(timed, time, id, &r, readd_callback));
    testrun(run_until_called(loop, &r));
    testrun(1 == r.called);

    Callback *cb = ov_dict_get(timed->dict, id);
    testrun(cb);
    testrun(0 != cb->timer);
    testrun(0 == strcmp(cb->id, id));

    testrun(ov_timed_del(timed, id));
    testrun(NULL == ov_dict_get(timed->dict, id));

    // delete from within the callback
    r = (struct readd){.timed = timed, .del = true};
    time = ov_timestamp_create();
    time.second += 1;

    testrun(ov_timed_add(timed, time, id, &r, readd_callback));
    testrun(run_until_called(loop, &r));
    testrun(1 == r.called);
    testrun(NULL == ov_dict_get(timed->dict, id));

    // plain expiry removes the entry
    r = (struct readd){.timed = timed};
    time = ov_timestamp_create();
    time.second += 1;

    testrun(ov_timed_add(timed, time, id, &r, readd_callback));
    testrun(run_until_called(loop, &r));
    testrun(1 == r.called);
    testrun(NULL == ov_dict_get(timed->dict, id));

    timed = ov_timed_free(timed);
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_add_invalid_id(void) {

    /* An id which is no valid ov_id was not stored within the entry, but
     * the entry was added under it: the timer could not take it out of the
     * dict and freed it, the dict freed it again. */

    struct dummy dummy = {0};

    ov_event_loop *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    ov_timed *timed = ov_timed_create((ov_timed_config){.loop = loop});
    testrun(timed);

    ov_time time = ov_timestamp_create();
    time.second += 1;

    const char *id_long = "0123456789012345678901234567890123456789";
    testrun(40 == strlen(id_long));

    testrun(!ov_timed_add(timed, time, id_long, &dummy, callback));
    ov_id id_empty = {0};
    testrun(!ov_timed_add(timed, time, id_empty, &dummy, callback));
    testrun(0 == ov_dict_count(timed->dict));

    // 36 characters are the longest id
    const char *id_max = "012345678901234567890123456789012345";
    testrun(36 == strlen(id_max));
    testrun(ov_timed_add(timed, time, id_max, &dummy, callback));
    testrun(1 == ov_dict_count(timed->dict));

    for (size_t i = 0; (i < 40) && (0 == dummy.id[0]); i++)
        ov_event_loop_run(loop, 100 * 1000);

    testrun(0 == strcmp(dummy.id, id_max));
    testrun(0 == ov_dict_count(timed->dict));

    timed = ov_timed_free(timed);
    loop = ov_event_loop_free(loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_delay_secs(void) {

    ov_time now = {2023, 1, 31, 12, 0, 0};
    uint64_t d = 0;

    testrun(!delay_secs(now, now, NULL));

    // time of day later today
    testrun(delay_secs((ov_time){0, 0, 0, 13, 0, 0}, now, &d));
    testrun(3600 == d);

    // 00:00:00 is midnight, not "now" (used to become the current time)
    testrun(delay_secs((ov_time){0, 0, 0, 0, 0, 0}, now, &d));
    testrun(12 * 3600 == d);

    // 12:00:00 is not 12:<current minute>:<current second>
    ov_time later = {2023, 1, 31, 11, 30, 15};
    testrun(delay_secs((ov_time){0, 0, 0, 12, 0, 0}, later, &d));
    testrun(29 * 60 + 45 == d);

    // daily time equal to now runs tomorrow (used to fire again at once)
    testrun(delay_secs((ov_time){0, 0, 0, 12, 0, 0}, now, &d));
    testrun(86400 == d);

    // daily time passed today runs tomorrow, across the month end
    testrun(delay_secs((ov_time){0, 0, 0, 11, 59, 59}, now, &d));
    testrun(86400 - 1 == d);

    // explicit full date
    testrun(delay_secs((ov_time){2023, 2, 1, 12, 0, 0}, now, &d));
    testrun(86400 == d);
    testrun(delay_secs((ov_time){2023, 1, 31, 12, 0, 5}, now, &d));
    testrun(5 == d);
    testrun(delay_secs(now, now, &d));
    testrun(0 == d);

    // explicit date in the past: one day later, or rejected
    testrun(delay_secs((ov_time){2023, 1, 31, 11, 0, 0}, now, &d));
    testrun(86400 - 3600 == d);
    testrun(!delay_secs((ov_time){2023, 1, 29, 12, 0, 0}, now, &d));

    // out of range fields are normalized
    testrun(delay_secs((ov_time){2023, 1, 31, 12, 0, 65}, now, &d));
    testrun(65 == d);

    // invalid now
    testrun(!delay_secs((ov_time){0, 0, 0, 13, 0, 0}, (ov_time){0}, &d));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A loop which records its timers instead of running them. */

static struct {

    size_t set_calls;
    uint64_t usec;
    void *data;
    bool (*callback)(uint32_t id, void *data);
    uint32_t result;

    size_t unset_calls;
    uint32_t unset_id;

} timer_mock = {0};

static uint32_t timer_mock_set(ov_event_loop *self, uint64_t relative_usec,
                               void *data,
                               bool (*cb)(uint32_t id, void *data)) {

    UNUSED(self);
    timer_mock.set_calls++;
    timer_mock.usec = relative_usec;
    timer_mock.data = data;
    timer_mock.callback = cb;
    return timer_mock.result;
}

static bool timer_mock_unset(ov_event_loop *self, uint32_t id,
                             void **userdata) {

    UNUSED(self);
    UNUSED(userdata);
    timer_mock.unset_calls++;
    timer_mock.unset_id = id;
    return true;
}

struct counted {

    size_t called;
    ov_id id;
};

static void counted_callback(void *userdata, const char *uuid) {

    struct counted *counted = userdata;
    counted->called++;
    ov_id_set(counted->id, uuid);
}

/*----------------------------------------------------------------------------*/

static uint64_t mock_now = 0;

static uint64_t mock_now_usecs(void) { return mock_now; }

static uint64_t far_future_usecs(void) { return UINT64_MAX / 2; }

/*----------------------------------------------------------------------------*/

int check_timers_of_entries(void) {

    memset(&timer_mock, 0, sizeof(timer_mock));

    ov_event_loop loop = {
        .timer.set = timer_mock_set,
        .timer.unset = timer_mock_unset,
    };

    struct counted counted = {0};

    // no loop, nothing to free
    testrun(NULL == ov_timed_create((ov_timed_config){0}));
    testrun(NULL == ov_timed_free(NULL));
    testrun(NULL == callback_free(NULL));
    testrun(!cb_timed(1, NULL));

    ov_timed *timed = ov_timed_create((ov_timed_config){.loop = &loop});
    testrun(timed);
    testrun(&loop == timed->config.loop);

    const char *id_one = "11111111-1111-1111-1111-111111111111";
    const char *id_two = "22222222-2222-2222-2222-222222222222";

    // one day ahead
    ov_time time = ov_timestamp_create();
    time.day += 1;

    // arguments
    testrun(!ov_timed_add(NULL, time, id_one, &counted, counted_callback));
    testrun(!ov_timed_add(timed, time, NULL, &counted, counted_callback));
    testrun(0 == timer_mock.set_calls);
    testrun(0 == ov_dict_count(timed->dict));

    testrun(!ov_timed_del(NULL, id_one));

    // (deleting what is not there is fine for the dict)
    testrun(ov_timed_del(timed, id_one));
    testrun(0 == timer_mock.unset_calls);

    // a date which is gone
    ov_time gone = {2001, 2, 3, 4, 5, 6};
    testrun(!ov_timed_add(timed, gone, id_one, &counted, counted_callback));
    testrun(0 == timer_mock.set_calls);
    testrun(0 == ov_dict_count(timed->dict));

    // the loop has no timer left: no entry is kept
    timer_mock.result = OV_TIMER_INVALID;
    testrun(!ov_timed_add(timed, time, id_one, &counted, counted_callback));
    testrun(1 == timer_mock.set_calls);
    testrun(0 == ov_dict_count(timed->dict));
    testrun(NULL == ov_dict_get(timed->dict, id_one));

    // ... and no timer is unset for it
    testrun(0 == timer_mock.unset_calls);

    /* Added: a timer of the delay in usec, with the entry as its data. */

    timer_mock.result = 17;
    testrun(ov_timed_add(timed, time, id_one, &counted, counted_callback));
    testrun(2 == timer_mock.set_calls);
    testrun(cb_timed == timer_mock.callback);
    testrun(1 == ov_dict_count(timed->dict));

    // (a day ahead: the wall clock is checked again after one step)
    testrun(TIMED_MAX_STEP_USECS == timer_mock.usec);

    Callback *entry = timer_mock.data;
    testrun(entry);
    testrun(entry == ov_dict_get(timed->dict, id_one));
    testrun(17 == entry->timer);
    testrun(timed == entry->timed);
    testrun(&counted == entry->userdata);
    testrun(counted_callback == entry->callback);
    testrun(0 == strcmp(id_one, entry->id));

    // a time of day only: within a day
    ov_time daily = {0, 0, 0, 23, 59, 59};
    timer_mock.result = 18;
    testrun(ov_timed_add(timed, daily, id_two, NULL, NULL));
    testrun(3 == timer_mock.set_calls);
    testrun(timer_mock.usec <= TIMED_MAX_STEP_USECS);
    testrun(0 < timer_mock.usec);
    testrun(2 == ov_dict_count(timed->dict));

    Callback *second = timer_mock.data;
    testrun(second != entry);
    testrun(18 == second->timer);
    testrun(NULL == second->callback);

    /* Deleted: the timer of the entry is unset. */

    testrun(0 == timer_mock.unset_calls);
    testrun(ov_timed_del(timed, id_one));
    testrun(1 == timer_mock.unset_calls);
    testrun(17 == timer_mock.unset_id);
    testrun(1 == ov_dict_count(timed->dict));
    testrun(0 == counted.called);

    testrun(ov_timed_del(timed, id_one));
    testrun(1 == timer_mock.unset_calls);
    testrun(1 == ov_dict_count(timed->dict));

    /* The timer fires: the entry is gone, no timer is unset, and an entry
     * without callback is fine. (The wall clock is past all times.) */

    timed_now_usecs = far_future_usecs;

    testrun(cb_timed(18, second));
    testrun(0 == ov_dict_count(timed->dict));
    testrun(1 == timer_mock.unset_calls);
    testrun(0 == counted.called);

    // with callback
    timer_mock.result = 19;
    testrun(ov_timed_add(timed, time, id_one, &counted, counted_callback));
    entry = timer_mock.data;

    testrun(cb_timed(19, entry));
    testrun(1 == counted.called);
    testrun(0 == strcmp(id_one, counted.id));
    testrun(0 == ov_dict_count(timed->dict));
    testrun(1 == timer_mock.unset_calls);

    /* Added again under the same id: the former entry and its timer are
     * replaced. */

    timer_mock.result = 20;
    testrun(ov_timed_add(timed, time, id_one, &counted, counted_callback));
    timer_mock.result = 21;
    testrun(ov_timed_add(timed, time, id_one, &counted, counted_callback));
    testrun(1 == ov_dict_count(timed->dict));
    testrun(2 == timer_mock.unset_calls);
    testrun(20 == timer_mock.unset_id);

    entry = ov_dict_get(timed->dict, id_one);
    testrun(entry == timer_mock.data);
    testrun(21 == entry->timer);

    /* Freed with entries: their timers are unset, nothing is called. */

    timer_mock.result = 22;
    testrun(ov_timed_add(timed, time, id_two, &counted, counted_callback));
    testrun(2 == ov_dict_count(timed->dict));

    testrun(NULL == ov_timed_free(timed));
    testrun(4 == timer_mock.unset_calls);
    testrun(1 == counted.called);

    timed_now_usecs = wall_clock_usecs;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_wall_clock_steps(void) {

    /* The callback runs at the time of the wall clock: a timer of the
     * monotonic clock is set for a part of the delay, the wall clock is
     * checked again when it fires */

    memset(&timer_mock, 0, sizeof(timer_mock));

    ov_event_loop loop = {
        .timer.set = timer_mock_set,
        .timer.unset = timer_mock_unset,
    };

    struct counted counted = {0};
    const char *id = "11111111-1111-1111-1111-111111111111";

    ov_timed *timed = ov_timed_create((ov_timed_config){.loop = &loop});
    testrun(timed);

    ov_time time = ov_timestamp_create();
    time.hour += 2;

    timer_mock.result = 1;
    testrun(ov_timed_add(timed, time, id, &counted, counted_callback));
    Callback *entry = timer_mock.data;
    testrun(entry);
    testrun(TIMED_MAX_STEP_USECS == timer_mock.usec);

    const uint64_t due = entry->due_usecs;
    testrun(due >= wall_clock_usecs() + 7190ULL * 1000 * 1000);
    testrun(due <= wall_clock_usecs() + 7201ULL * 1000 * 1000);
    testrun(0 == due % (1000 * 1000));

    timed_now_usecs = mock_now_usecs;

    // fired, 30 s before the time: the rest is waited for
    mock_now = due - 30ULL * 1000 * 1000;
    timer_mock.result = 2;
    testrun(cb_timed(1, entry));
    testrun(0 == counted.called);
    testrun(2 == timer_mock.set_calls);
    testrun(30ULL * 1000 * 1000 == timer_mock.usec);
    testrun(2 == entry->timer);
    testrun(entry == ov_dict_get(timed->dict, id));

    // the wall clock was set back an hour: a step more
    mock_now = due - 3600ULL * 1000 * 1000;
    timer_mock.result = 3;
    testrun(cb_timed(2, entry));
    testrun(0 == counted.called);
    testrun(TIMED_MAX_STEP_USECS == timer_mock.usec);
    testrun(3 == entry->timer);

    // (deleted, the timer set last is unset)
    testrun(0 == timer_mock.unset_calls);

    // the wall clock was set forward, past the time: called
    mock_now = due + 5ULL * 1000 * 1000;
    testrun(cb_timed(3, entry));
    testrun(1 == counted.called);
    testrun(3 == timer_mock.set_calls);
    testrun(0 == ov_dict_count(timed->dict));
    testrun(0 == timer_mock.unset_calls);

    /* half a millisecond early: not called. It was, and a daily callback
     * which added itself again was due in the same second again. */
    timer_mock.result = 4;
    mock_now = 0;
    timed_now_usecs = wall_clock_usecs;
    testrun(ov_timed_add(timed, time, id, &counted, counted_callback));
    entry = timer_mock.data;
    timed_now_usecs = mock_now_usecs;
    mock_now = entry->due_usecs - 500;
    timer_mock.result = 6;
    testrun(cb_timed(4, entry));
    testrun(1 == counted.called);
    testrun(500 == timer_mock.usec);
    testrun(6 == entry->timer);

    mock_now = entry->due_usecs;
    testrun(cb_timed(6, entry));
    testrun(2 == counted.called);

    // no timer left for the rest: called now, rather than never
    timer_mock.result = 5;
    timed_now_usecs = wall_clock_usecs;
    testrun(ov_timed_add(timed, time, id, &counted, counted_callback));
    entry = timer_mock.data;
    timed_now_usecs = mock_now_usecs;
    mock_now = entry->due_usecs - 10ULL * 1000 * 1000;
    timer_mock.result = OV_TIMER_INVALID;
    testrun(cb_timed(5, entry));
    testrun(3 == counted.called);
    testrun(0 == ov_dict_count(timed->dict));

    timed_now_usecs = wall_clock_usecs;
    testrun(NULL == ov_timed_free(timed));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_delay_of_dates(void) {

    ov_time now = {2024, 2, 28, 23, 59, 50};
    uint64_t d = 77;

    // parts of a date: what is not set is of today
    testrun(delay_secs((ov_time){0, 0, 29, 0, 0, 0}, now, &d));
    testrun(10 == d);

    testrun(delay_secs((ov_time){0, 3, 0, 23, 59, 50}, now, &d));
    testrun(29 * 86400 == d);

    testrun(delay_secs((ov_time){2025, 0, 0, 23, 59, 50}, now, &d));
    testrun(366 * 86400 == d);

    // a day set which is today is no daily time: now is now
    testrun(delay_secs((ov_time){0, 0, 28, 23, 59, 50}, now, &d));
    testrun(0 == d);

    // ... and a second ago is tomorrow
    testrun(delay_secs((ov_time){0, 0, 28, 23, 59, 49}, now, &d));
    testrun(86400 - 1 == d);

    // more than a day ago: never
    d = 77;
    testrun(!delay_secs((ov_time){0, 0, 27, 23, 59, 49}, now, &d));
    testrun(77 == d);
    testrun(!delay_secs((ov_time){2023, 0, 0, 23, 59, 50}, now, &d));
    testrun(!delay_secs((ov_time){0, 1, 0, 0, 0, 0}, now, &d));
    testrun(77 == d);

    // exactly a day ago is now
    testrun(delay_secs((ov_time){0, 0, 27, 23, 59, 50}, now, &d));
    testrun(0 == d);

    // daily time over the end of the year
    ov_time silvester = {2023, 12, 31, 23, 0, 0};
    testrun(delay_secs((ov_time){0, 0, 0, 1, 0, 0}, silvester, &d));
    testrun(2 * 3600 == d);

    // no out, whatever the times are
    testrun(!delay_secs((ov_time){0}, (ov_time){0}, NULL));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_ov_timed_create);
    testrun_test(test_ov_timed_add);
    testrun_test(test_ov_timed_callback_readd_del);
    testrun_test(test_delay_secs);
    testrun_test(check_add_invalid_id);
    testrun_test(check_timers_of_entries);
    testrun_test(check_delay_of_dates);
    testrun_test(check_wall_clock_steps);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
