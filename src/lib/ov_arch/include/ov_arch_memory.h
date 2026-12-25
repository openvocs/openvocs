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
        @file           ov_arch_memory.h

        @brief          Erase secrets from memory

        ------------------------------------------------------------------------
*/
#ifndef OV_ARCH_MEMORY_H
#define OV_ARCH_MEMORY_H

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#if defined(__APPLE__) && !defined(__STDC_WANT_LIB_EXT1__)
#define __STDC_WANT_LIB_EXT1__ 1
#endif

#include <stddef.h>
#include <string.h>

/*----------------------------------------------------------------------------*/

/**
 * explicit_bzero(3), which macOS does not have: sets memory to 0, and is not
 * removed by the compiler if the memory is not read afterwards.
 */
static inline void ov_arch_explicit_bzero(void *memory, size_t size) {

    if (!memory || 0 == size)
        return;

#if defined(__GLIBC__) &&                                                      \
    ((__GLIBC__ > 2) || ((__GLIBC__ == 2) && (__GLIBC_MINOR__ >= 25))) &&      \
    (defined(_DEFAULT_SOURCE) || defined(_BSD_SOURCE) || defined(_GNU_SOURCE))

    explicit_bzero(memory, size);

#elif defined(__APPLE__) && defined(RSIZE_MAX)

    (void)memset_s(memory, size, 0, size);

#else

    volatile unsigned char *ptr = (volatile unsigned char *)memory;

    while (0 < size--)
        *ptr++ = 0;

#if defined(__GNUC__) || defined(__clang__)
    __asm__ __volatile__("" : : "r"(memory) : "memory");
#endif

#endif
}


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* OV_ARCH_MEMORY_H */
