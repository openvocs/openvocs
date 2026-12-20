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

        @file   ov_arch_math.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_MATH_H
#define OV_MATH_H
/*----------------------------------------------------------------------------*/

#include "ov_arch.h"
#include <math.h>

/*----------------------------------------------------------------------------*/

/**
 * Return the smaller of x and y, evaluating each operand once.
 *
 * x and y MUST have the same signedness. Mixed, the two implementations
 * differ: the gcc/clang one compares with the usual arithmetic conversions
 * (-1 < 1u is false, -Wsign-compare warns) and returns a value of the type
 * of x or y; the C11 one converts both to the type of x + y first. Neither
 * gives the mathematical minimum of -1 and 1u.
 *
 * The names __OV_MIN, __OV_MAX and __ov_* are reserved identifiers
 * (C11 7.1.3); they are kept as they are part of the API, do not add more.
 */
#define OV_MIN(x, y) __OV_MIN(x, y)

/** Return the larger of x and y, evaluating each operand once.
 *  Same restrictions as OV_MIN. */
#define OV_MAX(x, y) __OV_MAX(x, y)

/*****************************************************************************
                                   internals
 ****************************************************************************/

/*----------------------------------------------------------------------------*/
//                                    MIN

#if (OV_COMPILER == OV_GCC) || (OV_COMPILER == OV_CLANG)

/* Fast, because we just use macros, no function calls required,
 * but no standard C11 */

/** Internal GCC/Clang statement-expression implementation of OV_MIN. */
#define __OV_MIN(x, y)                                                         \
    ({                                                                         \
        __typeof__(x) __ov_min_x_ = (x);                                       \
        __typeof__(y) __ov_min_y_ = (y);                                       \
        __ov_min_x_ < __ov_min_y_ ? __ov_min_x_ : __ov_min_y_;                 \
    })

#else

/* Every other compiler falls back to plain C11 */

/** Internal int specialization of OV_MIN. */
int __ov_min_i(int const x, int const y);
/** Internal unsigned int specialization of OV_MIN. */
unsigned __ov_min_u(unsigned const x, unsigned const y);
/** Internal long specialization of OV_MIN. */
long __ov_min_l(long const x, long const y);
/** Internal unsigned long specialization of OV_MIN. */
unsigned long __ov_min_ul(unsigned long const x, unsigned long const y);
/** Internal long long specialization of OV_MIN. */
long long __ov_min_ll(long long const x, long long const y);
/** Internal unsigned long long specialization of OV_MIN. */
unsigned long long __ov_min_ull(unsigned long long const x,
                                unsigned long long const y);

/** Internal C11 _Generic dispatch implementation of OV_MIN. */
#define __OV_MIN(X, Y)                                                         \
    (_Generic((X) + (Y),                                                       \
        int: __ov_min_i,                                                       \
        unsigned: __ov_min_u,                                                  \
        long: __ov_min_l,                                                      \
        unsigned long: __ov_min_ul,                                            \
        long long: __ov_min_ll,                                                \
        unsigned long long: __ov_min_ull,                                      \
        float: fminf,                                                          \
        double: fmin,                                                          \
        long double: fminl)((X), (Y)))

#endif

/*----------------------------------------------------------------------------*/
//                                    MAX

#if (OV_COMPILER == OV_GCC) || (OV_COMPILER == OV_CLANG)

/* Fast, because we just use macros, no function calls required,
 * but no standard C11 */

/** Internal GCC/Clang statement-expression implementation of OV_MAX. */
#define __OV_MAX(x, y)                                                         \
    ({                                                                         \
        __typeof__(x) __ov_max_x_ = (x);                                       \
        __typeof__(y) __ov_max_y_ = (y);                                       \
        __ov_max_x_ > __ov_max_y_ ? __ov_max_x_ : __ov_max_y_;                 \
    })

#else

/* Every other compiler falls back to plain C11 */

/** Internal int specialization of OV_MAX. */
int __ov_max_i(int const x, int const y);
/** Internal unsigned int specialization of OV_MAX. */
unsigned __ov_max_u(unsigned const x, unsigned const y);
/** Internal long specialization of OV_MAX. */
long __ov_max_l(long const x, long const y);
/** Internal unsigned long specialization of OV_MAX. */
unsigned long __ov_max_ul(unsigned long const x, unsigned long const y);
/** Internal long long specialization of OV_MAX. */
long long __ov_max_ll(long long const x, long long const y);
/** Internal unsigned long long specialization of OV_MAX. */
unsigned long long __ov_max_ull(unsigned long long const x,
                                unsigned long long const y);

/** Internal C11 _Generic dispatch implementation of OV_MAX. */
#define __OV_MAX(X, Y)                                                         \
    (_Generic((X) + (Y),                                                       \
        int: __ov_max_i,                                                       \
        unsigned: __ov_max_u,                                                  \
        long: __ov_max_l,                                                      \
        unsigned long: __ov_max_ul,                                            \
        long long: __ov_max_ll,                                                \
        unsigned long long: __ov_max_ull,                                      \
        float: fmaxf,                                                          \
        double: fmax,                                                          \
        long double: fmaxl)((X), (Y)))

#endif

/*----------------------------------------------------------------------------*/
#endif
