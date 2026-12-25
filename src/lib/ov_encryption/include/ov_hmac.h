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
        @file           ov_hmac.h
        @author         Markus Toepfer

        @date           2019-03-08

        @ingroup        ov_hmac

        @brief          Definition of hmac interfaces


        ------------------------------------------------------------------------
*/
#ifndef ov_hmac_h
#define ov_hmac_h

#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>

#include "ov_hash.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
        HMAC of a buffer.

        @param type         hash function to use
        @param buffer       data to authenticate
        @param size         size of buffer
        @param key          key (any bytes)
        @param key_len      length of key
        @param result       buffer for the HMAC
        @param result_len   IN: size of result, OUT: length of the HMAC

        @returns false if the HMAC does not fit in result (nothing is
        written then), or on any other error.
*/
bool ov_hmac(ov_hash_function type, const uint8_t *buffer, size_t size,
             const void *key, size_t key_len, uint8_t *result,
             size_t *result_len);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_hmac_h */
