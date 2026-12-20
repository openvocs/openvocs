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
*/
#include <stddef.h>

/* The datagrams sent by ov_test_multicast_delivered */
static size_t g_sent = 0;
#define OV_TEST_MULTICAST_SENT() (++g_sent)

#include "../include/ov_test.h"
#include "../include/ov_test_multicast.h"

#include <time.h>

/*----------------------------------------------------------------------------*/

static double now_secs(void) {

    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/*----------------------------------------------------------------------------*/

static int lowest_free_fd(void) {

    // stdin may be closed: no dup(0)
    int fd = open("/dev/null", O_RDONLY);
    if (0 <= fd)
        close(fd);
    return fd;
}

/*----------------------------------------------------------------------------*/

static int check_multicast_delivered(void) {

    /* Whether multicast is delivered depends on the host: the answer is
     * not checked, only that it is given in bounded time, kept, and the
     * sockets of the check are closed again. */

    int free_fd = lowest_free_fd();
    testrun(0 <= free_fd);

    double start = now_secs();
    bool delivered = ov_test_multicast_delivered();
    double first = now_secs() - start;

    /* 20 tries of 100 ms: 2 s. The bound only tells a bounded wait from
     * an endless one, a loaded host may take longer than 2 s. */
    testrun(30.0 > first);
    testrun(free_fd == lowest_free_fd());

    // 1 to 20 datagrams sent (none only if there were no sockets)
    const size_t sent = g_sent;
    testrun(20 >= sent);
    testrun(!delivered || (1 <= sent));

    /* kept for the process: the same answer, without sending again.
     * Counted, not timed: where multicast is delivered, a check sent again
     * took as long as a cached answer. */
    for (size_t i = 0; i < 10; i++)
        testrun(delivered == ov_test_multicast_delivered());
    testrun(sent == g_sent);
    testrun(free_fd == lowest_free_fd());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_test_multicast", check_multicast_delivered);
