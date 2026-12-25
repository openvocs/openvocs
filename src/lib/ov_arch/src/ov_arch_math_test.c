/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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

#include "../include/testrun.h"
#include "ov_arch_math.c"
#include <limits.h>

/*----------------------------------------------------------------------------*/

static int test_OV_MIN(void) {

    testrun(3 == OV_MIN(3, 4));
    testrun(3 == OV_MIN(4, 3));

    int x = 12;
    int y = 43;

    testrun(x == OV_MIN(x, y));
    testrun(x == OV_MIN(y, x));

    testrun(-4 == OV_MIN(-3, -4));
    testrun(-4 == OV_MIN(-4, -3));

    x = -12;
    y = -43;

    testrun(y == OV_MIN(x, y));
    testrun(y == OV_MIN(y, x));

    testrun(-4 == OV_MIN(3, -4));
    testrun(-4 == OV_MIN(-4, 3));

    x = -12;
    y = 43;

    testrun(x == OV_MIN(x, y));
    testrun(x == OV_MIN(y, x));

    size_t x_st = 12;
    size_t y_st = 43;

    testrun(x_st == OV_MIN(x_st, y_st));
    testrun(x_st == OV_MIN(y_st, x_st));

    size_t x_st_saved = x_st;

    /* Result should be x_st incremented ONCE */
    testrun(++x_st_saved == OV_MIN(++x_st, y_st));

    int x_saved = x;

    /* Result should be x_st incremented ONCE */
    testrun(++x_saved == OV_MIN(y, ++x));

    float f1 = -2.25f;
    float f2 = 1.5f;
    testrun(f1 == OV_MIN(f1, f2));
    testrun(f1 == OV_MIN(f2, f1));
    testrun(f2 == OV_MIN(f2, f2));

    double d1 = -4.75;
    double d2 = 3.5;
    testrun(d1 == OV_MIN(d1, d2));
    testrun(d1 == OV_MIN(d2, d1));

    long l1 = LONG_MIN;
    long l2 = LONG_MAX;
    testrun(l1 == OV_MIN(l1, l2));
    testrun(l1 == OV_MIN(l2, l1));

    unsigned u1 = 0u;
    unsigned u2 = UINT_MAX;
    testrun(u1 == OV_MIN(u1, u2));
    testrun(u1 == OV_MIN(u2, u1));

    unsigned long ul1 = 42ul;
    unsigned long ul2 = ULONG_MAX;
    testrun(ul1 == OV_MIN(ul1, ul2));
    testrun(ul1 == OV_MIN(ul2, ul1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_OV_MAX(void) {

    testrun(4 == OV_MAX(3, 4));
    testrun(4 == OV_MAX(4, 3));

    int x = 12;
    int y = 43;

    testrun(y == OV_MAX(x, y));
    testrun(y == OV_MAX(y, x));

    testrun(-3 == OV_MAX(-3, -4));
    testrun(-3 == OV_MAX(-4, -3));

    x = -12;
    y = -43;

    testrun(x == OV_MAX(x, y));
    testrun(x == OV_MAX(y, x));

    testrun(3 == OV_MAX(3, -4));
    testrun(3 == OV_MAX(-4, 3));

    x = -12;
    y = 43;

    testrun(y == OV_MAX(x, y));
    testrun(y == OV_MAX(y, x));

    size_t x_st = 12;
    size_t y_st = 43;

    testrun(y_st == OV_MAX(x_st, y_st));
    testrun(y_st == OV_MAX(y_st, x_st));

    size_t y_st_saved = y_st;

    /* Result should be x_st incremented ONCE */
    testrun(++y_st_saved == OV_MAX(++x_st, ++y_st));

    int y_saved = y;

    /* Result should be x_st incremented ONCE */
    testrun(++y_saved == OV_MAX(++y, ++x));

    // Check with char type
    signed char sc1 = 1;
    signed char sc2 = 2;

    testrun(sc2 == OV_MAX(sc1, sc2));

    float f1 = -2.25f;
    float f2 = 1.5f;
    testrun(f2 == OV_MAX(f1, f2));
    testrun(f2 == OV_MAX(f2, f1));
    testrun(f1 == OV_MAX(f1, f1));

    double d1 = -4.75;
    double d2 = 3.5;
    testrun(d2 == OV_MAX(d1, d2));
    testrun(d2 == OV_MAX(d2, d1));

    long l1 = LONG_MIN;
    long l2 = LONG_MAX;
    testrun(l2 == OV_MAX(l1, l2));
    testrun(l2 == OV_MAX(l2, l1));

    unsigned u1 = 0u;
    unsigned u2 = UINT_MAX;
    testrun(u2 == OV_MAX(u1, u2));
    testrun(u2 == OV_MAX(u2, u1));

    unsigned long ul1 = 42ul;
    unsigned long ul2 = ULONG_MAX;
    testrun(ul2 == OV_MAX(ul1, ul2));
    testrun(ul2 == OV_MAX(ul2, ul1));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_arch_min_max_typed(void) {

    testrun(-4 == ov_arch_min_i(3, -4));
    testrun(3 == ov_arch_max_i(3, -4));
    testrun(0u == ov_arch_min_u(0u, UINT_MAX));
    testrun(UINT_MAX == ov_arch_max_u(0u, UINT_MAX));
    testrun(LONG_MIN == ov_arch_min_l(LONG_MAX, LONG_MIN));
    testrun(LONG_MAX == ov_arch_max_l(LONG_MAX, LONG_MIN));
    testrun(1ul == ov_arch_min_ul(ULONG_MAX, 1ul));
    testrun(ULONG_MAX == ov_arch_max_ul(ULONG_MAX, 1ul));
    testrun(LLONG_MIN == ov_arch_min_ll(LLONG_MIN, 0ll));
    testrun(0ll == ov_arch_max_ll(LLONG_MIN, 0ll));
    testrun(2ull == ov_arch_min_ull(2ull, ULLONG_MAX));
    testrun(ULLONG_MAX == ov_arch_max_ull(2ull, ULLONG_MAX));

    /* deprecated macro aliases still work */
    testrun(1 == __OV_MIN(1, 2));
    testrun(2 == __OV_MAX(1, 2));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_arch_math", test_OV_MIN, test_OV_MAX,
          test_ov_arch_min_max_typed);
