/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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

        @author         Michael J. Beer, DLR/GSOC

        ------------------------------------------------------------------------
*/
/*----------------------------------------------------------------------------*/

#include <unistd.h>
#include <math.h>
#include "ov_counter.c"
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

bool ov_counter_reset(ov_counter *self);

int test_ov_counter_reset(void) {

    testrun(!ov_counter_reset(0));

    ov_counter counter = {0};

    double now_usecs = ov_time_get_current_time_usecs();
    testrun(ov_counter_reset(&counter));
    testrun(0 == counter.counter);
    testrun(now_usecs <= counter.since_usecs);

    counter.counter = 314;
    counter.since_usecs = 18;

    now_usecs = ov_time_get_current_time_usecs();
    testrun(ov_counter_reset(&counter));
    testrun(0 == counter.counter);
    testrun(now_usecs <= counter.since_usecs);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_counter_increase(void) {

    ov_counter counter = {0};
    ov_counter_reset(&counter);

    uint64_t usecs = counter.since_usecs;

    ov_counter_increase(counter, 1);
    testrun(1 == counter.counter);

    ov_counter_increase(counter, 17);
    testrun(18 == counter.counter);

    ov_counter_increase(counter, 17);
    testrun(35 == counter.counter);

    ov_counter_increase(counter, UINT32_MAX - 34);
    testrun(0 == counter.counter);
    testrun(usecs <= counter.since_usecs);
    usecs = counter.since_usecs;

    ov_counter_increase(counter, 23);
    testrun(23 == counter.counter);

    ov_counter_increase(counter, UINT32_MAX - counter.counter);
    testrun(0 == counter.counter);
    testrun(usecs <= counter.since_usecs);
    usecs = counter.since_usecs;

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_counter_average_per_sec(void) {

    ov_counter counter = {0};

    testrun(0.0 == ov_counter_average_per_sec(counter));

    counter.counter = 132;

    double now_usecs = ov_time_get_current_time_usecs();
    double avg_secs = ov_counter_average_per_sec(counter);
    double after_usecs = ov_time_get_current_time_usecs();

    testrun(133.0f * 1000.0f * 1000.0f / now_usecs > avg_secs);
    testrun(131.0f * 1000.0f * 1000.0f / after_usecs < avg_secs);

    /* Set since_usecs 2 ms in the past so elapsed time is strictly positive
     * without sleeping. */
    counter.since_usecs = ov_time_get_current_time_usecs() - 2000;

    now_usecs = ov_time_get_current_time_usecs();
    avg_secs = ov_counter_average_per_sec(counter);
    after_usecs = ov_time_get_current_time_usecs();

    testrun(133.0f * 1000.0f * 1000.0f / (now_usecs - counter.since_usecs) >=
            avg_secs);
    testrun(131.0f * 1000.0f * 1000.0f / (after_usecs - counter.since_usecs) <=
            avg_secs);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_average_without_time(void) {

    /* An average within the microsecond of the reset: no division by a
     * time of 0. */

    for (size_t i = 0; i < 1000; i++) {

        ov_counter counter = {
            .counter = 5,
            .since_usecs = ov_time_get_current_time_usecs(),
        };

        double average = ov_counter_average_per_sec(counter);
        testrun(isfinite(average));
        testrun(0 <= average);

        counter.counter = 0;
        counter.since_usecs = ov_time_get_current_time_usecs();
        average = ov_counter_average_per_sec(counter);
        testrun(isfinite(average));
        testrun(0 == average);
    }

    // a start which is not reached yet
    ov_counter counter = {
        .counter = 5,
        .since_usecs = ov_time_get_current_time_usecs() + 1000 * 1000,
    };

    testrun(0 == ov_counter_average_per_sec(counter));

    // one second ago
    counter.since_usecs = ov_time_get_current_time_usecs() - 1000 * 1000;
    double average = ov_counter_average_per_sec(counter);
    testrun(average > 4);
    testrun(average <= 5);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_counter", test_ov_counter_reset, test_ov_counter_increase,
            test_ov_counter_average_per_sec, check_average_without_time);
