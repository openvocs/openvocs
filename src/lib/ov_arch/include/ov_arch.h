/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @file           ov_arch.h
        @author         Michael J. Beer
        @author         Markus Toepfer

        This header only discovers the architecture we run on
        and sets the OV_ARCH macro accordingly

        ------------------------------------------------------------------------
*/
#ifndef OV_ARCH_H
#define OV_ARCH_H

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Convert an integer expression to its unsigned two's-complement type.
 */
#define OV_TWOS_COMPLEMENT(x)                                                  \
    _Generic((x),                                                              \
        int: (unsigned int)(x),                                                \
        unsigned int: (x),                                                     \
        long int: (unsigned long int)(x),                                      \
        unsigned long int: (x),                                                \
        long long int: (unsigned long long int)(x),                            \
        unsigned long long int: (x),                                           \
        short int: (unsigned short int)(x),                                    \
        unsigned short int: (x),                                               \
        signed char: (unsigned char)(x),                                       \
        char: (unsigned char)(x),                                              \
        unsigned char: (x))

/** Byte-order constant identifying big-endian architectures. */
#define OV_BIG_ENDIAN 128
/** Byte-order constant identifying little-endian architectures. */
#define OV_LITTLE_ENDIAN 1

/**
 * This macro denotes the byte order of the machine.
 * It either resolves to OV_BIG_ENDIAN or OV_LITTLE_ENDIAN
 */
#define OV_BYTE_ORDER __OV_BYTE_ORDER

/*----------------------------------------------------------------------------*/

/** Platform constant identifying generic POSIX systems. */
#define OV_POSIX 1
/** Platform constant identifying Linux systems. */
#define OV_LINUX 2
/** Platform constant identifying macOS (Darwin) systems. */
#define OV_MACOS 3

/* Just in case someone wants to define OV_ARCH via command line of
 * ov_base/constants.h */
#ifndef OV_ARCH

/** Detected target operating system (OV_LINUX or OV_MACOS). */
#define OV_ARCH __OV_ARCH

#endif

/*----------------------------------------------------------------------------*/

/** Compiler constant identifying Clang. */
#define OV_CLANG 1
/** Compiler constant identifying GCC. */
#define OV_GCC 2
/** Compiler constant identifying an unrecognized C compiler. */
#define OV_COMPILER_UNKNOWN 3

/** Detected host C compiler (OV_CLANG, OV_GCC, or OV_COMPILER_UNKNOWN). */
#define OV_COMPILER __OV_COMPILER

/******************************************************************************
 *                                 INTERNALS
 ******************************************************************************/

#if defined(__linux__)

#define __OV_ARCH OV_LINUX

#elif defined(__APPLE__)

#define __OV_ARCH OV_MACOS

#else

#error("Unsupported architecture")

#endif

/******************************************************************************
 *                                 Byte order
 ******************************************************************************/

#if (defined(__BYTE_ORDER) && __BYTE_ORDER == __BIG_ENDIAN) ||                 \
    (defined(BYTE_ORDER) && BYTE_ORDER == BIG_ENDIAN) ||                       \
    (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__) ||     \
    defined(__BIG_ENDIAN__) || defined(__ARMEB__) || defined(__THUMBEB__) ||   \
    defined(__AARCH64EB__) || defined(_MIPSEB) || defined(__MIPSEB) ||         \
    defined(__MIPSEB__)

#define __OV_BYTE_ORDER OV_BIG_ENDIAN

#elif (defined(__BYTE_ORDER) && __BYTE_ORDER == __LITTLE_ENDIAN) ||            \
    (defined(BYTE_ORDER) && BYTE_ORDER == LITTLE_ENDIAN) ||                    \
    (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__) ||  \
    defined(__LITTLE_ENDIAN__) || defined(__ARMEL__) ||                        \
    defined(__THUMBEL__) || defined(__AARCH64EL__) || defined(_MIPSEL) ||      \
    defined(__MIPSEL) || defined(__MIPSEL__)

#define __OV_BYTE_ORDER OV_LITTLE_ENDIAN

#else

#error("Cannot determine byte-order")

#endif /* byte order */

/*****************************************************************************
                                    compiler
 ****************************************************************************/

#if defined(__clang__)

/** Internal detected compiler tag (Clang). */
#define __OV_COMPILER OV_CLANG

#elif defined(__GNUC__)

/** Internal detected compiler tag (GCC). */
#define __OV_COMPILER OV_GCC

#else

/** Internal detected compiler tag (unknown compiler). */
#define __OV_COMPILER OV_COMPILER_UNKNOWN

#endif /* compiler */

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* OV_ARCH_H */
