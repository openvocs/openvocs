/***
        ------------------------------------------------------------------------

        Copyright (c) 2019 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_loop_test_interface.h
        @author         Markus Toepfer
        @author         Michael Beer

        @date           2019-04-05

        @ingroup        ov_event_loop_test_interface

        @brief          Definition of interface tests for ov_event_loop


        ------------------------------------------------------------------------
*/
#ifndef ov_event_loop_test_interface_h
#define ov_event_loop_test_interface_h

#include "ov_event_loop.h"
#include <errno.h>
#include <ov_test/testrun.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Factory function pointer used by interface tests to create the event loop under test. */
extern ov_event_loop *(*event_loop_creator)(ov_event_loop_config config);

/** Run the full ov_event_loop interface test suite against the given constructor. */
#define OV_EVENT_LOOP_PERFORM_INTERFACE_TESTS(create)                          \
    do {                                                                       \
                                                                               \
        event_loop_creator = create;                                           \
                                                                               \
        testrun_log("test_interface will run for several seconds "             \
                    "!!!");                                                    \
        testrun_test(test_impl_event_loop_free);                               \
        testrun_test(test_impl_event_loop_is_running);                         \
        testrun_test(test_impl_event_loop_stop);                               \
        testrun_test(test_impl_event_loop_run);                                \
                                                                               \
        testrun_test(test_impl_event_loop_callback_set);                       \
        testrun_test(test_impl_event_loop_callback_unset);                     \
        testrun_test(test_impl_event_loop_input_before_close);                 \
                                                                               \
        testrun_test(test_impl_event_loop_timer_set);                          \
        testrun_test(test_impl_event_loop_timer_unset);                        \
                                                                               \
    } while (0)

/*
 *      ------------------------------------------------------------------------
 *
 *      TESTS
 *
 *      ------------------------------------------------------------------------
 */

/** Interface test verifying ov_event_loop::is_running behavior. */
int test_impl_event_loop_is_running(void);
/** Interface test verifying ov_event_loop::stop behavior. */
int test_impl_event_loop_stop(void);
/** Interface test verifying ov_event_loop::run behavior. */
int test_impl_event_loop_run(void);
/** Interface test verifying ov_event_loop::free behavior. */
int test_impl_event_loop_free(void);

/** Interface test verifying ov_event_loop::callback.set behavior. */
int test_impl_event_loop_callback_set(void);
/** Interface test verifying ov_event_loop::callback.unset behavior. */
int test_impl_event_loop_callback_unset(void);
/** Interface test: a callback which reads all there is gets the input a
 *  peer sent before its end, then the end, with each loop. */
int test_impl_event_loop_input_before_close(void);
/** Test of the epoll, kqueue and poll loops (not in the interface tests:
 *  the poll of some system may report a half close as IN only): a peer done
 *  sending is reported as CLOSE and the socket released once no input is
 *  left. */
int test_impl_event_loop_half_close(void);

/** Interface test verifying ov_event_loop::timer.set behavior. */
int test_impl_event_loop_timer_set(void);
/** Interface test verifying ov_event_loop::timer.unset behavior. */
int test_impl_event_loop_timer_unset(void);

/** Sets a timer of loop with an absolute deadline (in the clock of
 *  ov_time_get_current_time_usecs), a seam of the test of each loop. */
typedef uint32_t (*ov_event_loop_timer_set_at)(
    ov_event_loop *loop, uint64_t absolute_usec, void *data,
    bool (*callback)(uint32_t id, void *data));

/** The timers of loop (max_timers of them, none set) against a model:
 *  random sets and unsets (fixed seed), the order in which they fire,
 *  timers which set or unset timers from their callback, max_timers - 1 /
 *  max_timers / max_timers + 1. */
int ov_event_loop_test_timer_model(ov_event_loop *loop, uint32_t max_timers,
                                   ov_event_loop_timer_set_at set_at);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_event_loop_test_interface_h */
