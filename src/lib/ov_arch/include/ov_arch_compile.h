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

        @file   ov_arch_compile.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_ARCH_COMPILE_H
#define OV_ARCH_COMPILE_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Mark a symbol as part of the exported shared-library ABI (default
 * visibility when compiled with -fvisibility=hidden). */
#if defined(__GNUC__) || defined(__clang__)
/** Symbol visible outside of its library (-fvisibility=hidden) */
#define OV_EXPORT __attribute__((visibility("default")))
/** Symbol only visible inside of its library */
#define OV_HIDDEN __attribute__((visibility("hidden")))
#else
/** Symbol visible outside of its library (no visibility attribute) */
#define OV_EXPORT
/** Symbol only visible inside of its library (no visibility attribute) */
#define OV_HIDDEN
#endif

/*----------------------------------------------------------------------------*/

/**
 * Emit a compile-time warning with message (a string literal) where the
 * macro is expanded: `#pragma GCC warning` of gcc >= 4.8 and clang, nothing
 * elsewhere. Usable at file scope and in a function body.
 *
 * A warning it is: with -Werror the build fails where it is used, which is
 * what it is for (something which must not stay). clang reports it as
 * -W#pragma-messages, gcc as -Wcpp.
 */
#define OV_ARCH_COMPILE_WARNING(message)                                       \
    OV_ARCH_COMPILE_WARNING_INTERNAL(message)

/** @cond INTERNAL */
#define OV_ARCH_COMPILE_PRAGMA_INTERNAL(text) _Pragma(#text)
/** @endcond */

/** Mark a declaration as deprecated with an explanatory message. */
#define OV_ARCH_COMPILE_DEPRECATED(message)                                    \
    OV_ARCH_COMPILE_DEPRECATED_INTERNAL(message)

/**
 * Attach a warning to a function declaration: each call of it is reported
 * with message (gcc: `warning` attribute, calls only; clang: `diagnose_if`,
 * each use, also taking its address). With -Werror such a use breaks the
 * build, the declaration alone does not.
 */
#define OV_ARCH_COMPILE_ATTRIBUTE_WARNING(message)                             \
    OV_ARCH_COMPILE_ATTRIBUTE_WARNING_INTERNAL(message)

/**
 * Returns the backtrace of the current function as a newly allocated string.
 * Not async-signal-safe (uses heap allocation and backtrace_symbols).
 *
 * @param max_frames Maximum number of stack frames to capture (clamped
 *                   internally to a safe upper bound).
 * @return Newly allocated backtrace string (caller must free), or NULL on OOM.
 */
char *ov_arch_compile_backtrace(size_t max_frames);

/*----------------------------------------------------------------------------
                                     CLANG
  ----------------------------------------------------------------------------*/

#if defined(__clang__)

#define OV_ARCH_COMPILE_WARNING_INTERNAL(message)                              \
    OV_ARCH_COMPILE_PRAGMA_INTERNAL(GCC warning message)

#define OV_ARCH_COMPILE_DEPRECATED_INTERNAL(message)                           \
    __attribute__((deprecated(message)))

/* clang has no warning attribute, diagnose_if with a condition which is
 * always true does the same (clang >= 5). */
#if defined(__has_attribute)
#if __has_attribute(diagnose_if)
#define OV_ARCH_COMPILE_ATTRIBUTE_WARNING_INTERNAL(message)                    \
    __attribute__((diagnose_if(1, message, "warning")))
#endif
#endif

#ifndef OV_ARCH_COMPILE_ATTRIBUTE_WARNING_INTERNAL
#define OV_ARCH_COMPILE_ATTRIBUTE_WARNING_INTERNAL(message)
#endif

/*----------------------------------------------------------------------------
                                   Recent GCC
  ----------------------------------------------------------------------------*/

#elif defined(__GNUC__) &&                                                     \
    (((__GNUC__ == 4) && (__GNUC_MINOR__ >= 5)) || (__GNUC__ > 4))

/* #pragma GCC warning: since GCC 4.8 */
#if (__GNUC__ > 4) || (__GNUC_MINOR__ >= 8)
#define OV_ARCH_COMPILE_WARNING_INTERNAL(message)                              \
    OV_ARCH_COMPILE_PRAGMA_INTERNAL(GCC warning message)
#else
#define OV_ARCH_COMPILE_WARNING_INTERNAL(message)
#endif

/* Supported since
 * [GCC 4.5.0](https://gcc.gnu.org/gcc-4.5/changes.html) */

#define OV_ARCH_COMPILE_DEPRECATED_INTERNAL(message)                           \
    __attribute__((deprecated(message)))

/* Earliest GCC version support unknown - 4.5.4 does it ... */
#define OV_ARCH_COMPILE_ATTRIBUTE_WARNING_INTERNAL(message)                    \
    __attribute__((warning(message)))

/*----------------------------------------------------------------------------
                                   Older GCC
  ----------------------------------------------------------------------------*/

#elif defined(__GNUC__)

/* Unfortunately, unknown since when this has been supported... */

#define OV_ARCH_COMPILE_WARNING_INTERNAL(message)

#define OV_ARCH_COMPILE_DEPRECATED_INTERNAL(message) __attribute__((deprecated))

#define OV_ARCH_COMPILE_ATTRIBUTE_WARNING_INTERNAL(message)                    \
    __attribute__((warning(message)))

/*----------------------------------------------------------------------------
                                    GARBAGE
  ----------------------------------------------------------------------------*/

#else

#error("Unsupported compiler")

#endif /* defined(__clang__) */

/** @cond INTERNAL */
static inline const char *ov_arch_strerror_from_int(int rc, int errnum,
                                                    char *buf, size_t size) {
    if (0 != rc)
        snprintf(buf, size, "errno %d", errnum);
    buf[size - 1] = '\0';
    return buf;
}

static inline const char *ov_arch_strerror_from_str(const char *msg, int errnum,
                                                    char *buf, size_t size) {
    (void)errnum;
    (void)buf;
    (void)size;
    return msg ? msg : "unknown error";
}
/** @endcond */

/**
 * Thread-safe, portable wrapper around strerror_r().
 *
 * Formats the error message for @p errnum into @p buf (of size @p size) and
 * returns a NUL-terminated string describing the error (never NULL).
 *
 * @param errnum  POSIX errno value
 * @param buf     caller-owned output buffer
 * @param size    size of @p buf in bytes
 * @return        NUL-terminated error description string
 */
static inline const char *ov_arch_strerror(int errnum, char *buf, size_t size) {

    if (!buf || (0 == size))
        return "unknown error";

    buf[0] = '\0';

    return _Generic(strerror_r(0, buf, size),
        int: ov_arch_strerror_from_int,
        char *: ov_arch_strerror_from_str)(strerror_r(errnum, buf, size),
                                           errnum, buf, size);
}

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
