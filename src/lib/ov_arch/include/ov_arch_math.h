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

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Return the smaller of x and y, evaluating each operand once.
 *
 * x and y MUST have the same signedness. Mixed, the two implementations
 * differ: the gcc/clang one compares with the usual arithmetic conversions
 * (-1 < 1u is false, -Wsign-compare warns) and returns a value of the type
 * of x or y; the C11 one converts both to the type of x + y first. Neither
 * gives the mathematical minimum of -1 and 1u.
 */
#define OV_MIN(x, y) OV_ARCH_MIN_IMPL(x, y)

/** Return the larger of x and y, evaluating each operand once.
 *  Same restrictions as OV_MIN. */
#define OV_MAX(x, y) OV_ARCH_MAX_IMPL(x, y)

/*----------------------------------------------------------------------------*/

/* Typed minimum / maximum functions, available with every compiler. They
 * back OV_MIN / OV_MAX of compilers without statement expressions. */

/** int minimum of x and y. */
int ov_arch_min_i(int const x, int const y);
/** unsigned int minimum of x and y. */
unsigned ov_arch_min_u(unsigned const x, unsigned const y);
/** long minimum of x and y. */
long ov_arch_min_l(long const x, long const y);
/** unsigned long minimum of x and y. */
unsigned long ov_arch_min_ul(unsigned long const x, unsigned long const y);
/** long long minimum of x and y. */
long long ov_arch_min_ll(long long const x, long long const y);
/** unsigned long long minimum of x and y. */
unsigned long long ov_arch_min_ull(unsigned long long const x,
                                   unsigned long long const y);

/** int maximum of x and y. */
int ov_arch_max_i(int const x, int const y);
/** unsigned int maximum of x and y. */
unsigned ov_arch_max_u(unsigned const x, unsigned const y);
/** long maximum of x and y. */
long ov_arch_max_l(long const x, long const y);
/** unsigned long maximum of x and y. */
unsigned long ov_arch_max_ul(unsigned long const x, unsigned long const y);
/** long long maximum of x and y. */
long long ov_arch_max_ll(long long const x, long long const y);
/** unsigned long long maximum of x and y. */
unsigned long long ov_arch_max_ull(unsigned long long const x,
                                   unsigned long long const y);

/*****************************************************************************
                                   internals
 ****************************************************************************/

#if (OV_COMPILER == OV_GCC) || (OV_COMPILER == OV_CLANG)

/* Fast, because we just use macros, no function calls required,
 * but no standard C11 */

/** Internal GCC/Clang statement-expression implementation of OV_MIN. */
#define OV_ARCH_MIN_IMPL(x, y)                                                 \
    ({                                                                         \
        __typeof__(x) ov_arch_min_x_ = (x);                                    \
        __typeof__(y) ov_arch_min_y_ = (y);                                    \
        ov_arch_min_x_ < ov_arch_min_y_ ? ov_arch_min_x_ : ov_arch_min_y_;     \
    })

/** Internal GCC/Clang statement-expression implementation of OV_MAX. */
#define OV_ARCH_MAX_IMPL(x, y)                                                 \
    ({                                                                         \
        __typeof__(x) ov_arch_max_x_ = (x);                                    \
        __typeof__(y) ov_arch_max_y_ = (y);                                    \
        ov_arch_max_x_ > ov_arch_max_y_ ? ov_arch_max_x_ : ov_arch_max_y_;     \
    })

#else

/* Every other compiler falls back to plain C11 */

/** Internal C11 _Generic dispatch implementation of OV_MIN. */
#define OV_ARCH_MIN_IMPL(X, Y)                                                 \
    (_Generic((X) + (Y),                                                       \
         int: ov_arch_min_i,                                                   \
         unsigned: ov_arch_min_u,                                              \
         long: ov_arch_min_l,                                                  \
         unsigned long: ov_arch_min_ul,                                        \
         long long: ov_arch_min_ll,                                            \
         unsigned long long: ov_arch_min_ull,                                  \
         float: fminf,                                                         \
         double: fmin,                                                         \
         long double: fminl)((X), (Y)))

/** Internal C11 _Generic dispatch implementation of OV_MAX. */
#define OV_ARCH_MAX_IMPL(X, Y)                                                 \
    (_Generic((X) + (Y),                                                       \
         int: ov_arch_max_i,                                                   \
         unsigned: ov_arch_max_u,                                              \
         long: ov_arch_max_l,                                                  \
         unsigned long: ov_arch_max_ul,                                        \
         long long: ov_arch_max_ll,                                            \
         unsigned long long: ov_arch_max_ull,                                  \
         float: fmaxf,                                                         \
         double: fmax,                                                         \
         long double: fmaxl)((X), (Y)))

/* Deprecated names (reserved identifiers, C11 7.1.3), kept for existing
 * users. Use OV_MIN / OV_MAX or ov_arch_min_* / ov_arch_max_*. */

/** Deprecated, use ov_arch_min_i. */
int __ov_min_i(int const x, int const y);
/** Deprecated, use ov_arch_min_u. */
unsigned __ov_min_u(unsigned const x, unsigned const y);
/** Deprecated, use ov_arch_min_l. */
long __ov_min_l(long const x, long const y);
/** Deprecated, use ov_arch_min_ul. */
unsigned long __ov_min_ul(unsigned long const x, unsigned long const y);
/** Deprecated, use ov_arch_min_ll. */
long long __ov_min_ll(long long const x, long long const y);
/** Deprecated, use ov_arch_min_ull. */
unsigned long long __ov_min_ull(unsigned long long const x,
                                unsigned long long const y);
/** Deprecated, use ov_arch_max_i. */
int __ov_max_i(int const x, int const y);
/** Deprecated, use ov_arch_max_u. */
unsigned __ov_max_u(unsigned const x, unsigned const y);
/** Deprecated, use ov_arch_max_l. */
long __ov_max_l(long const x, long const y);
/** Deprecated, use ov_arch_max_ul. */
unsigned long __ov_max_ul(unsigned long const x, unsigned long const y);
/** Deprecated, use ov_arch_max_ll. */
long long __ov_max_ll(long long const x, long long const y);
/** Deprecated, use ov_arch_max_ull. */
unsigned long long __ov_max_ull(unsigned long long const x,
                                unsigned long long const y);

#endif

/** Deprecated alias of OV_ARCH_MIN_IMPL (reserved identifier). */
#define __OV_MIN(x, y) OV_ARCH_MIN_IMPL(x, y)
/** Deprecated alias of OV_ARCH_MAX_IMPL (reserved identifier). */
#define __OV_MAX(x, y) OV_ARCH_MAX_IMPL(x, y)

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
