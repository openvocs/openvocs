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
        @file           ov_hash_seed.c
        @author         Markus Töpfer

        @date           2026-12-12

        @ingroup        ov_basics

        @brief          Implementation of the seed of the keyed hash functions

        ------------------------------------------------------------------------
*/
#include "ov_hash_seed.h"

#include "../../include/ov_utils.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

/*----------------------------------------------------------------------------*/

static uint64_t splitmix64(uint64_t *state) {

    uint64_t z = (*state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

/*----------------------------------------------------------------------------*/

static void seed_without_random(uint64_t *keys, size_t count) {

    static atomic_uint_fast64_t calls = 0;

    struct timespec realtime = {0};
    struct timespec monotonic = {0};
    clock_gettime(CLOCK_REALTIME, &realtime);
    clock_gettime(CLOCK_MONOTONIC, &monotonic);

    void *heap = calloc(1, 1);

    uint64_t state = (uint64_t)realtime.tv_sec;
    state = splitmix64(&state) ^ (uint64_t)realtime.tv_nsec;
    state = splitmix64(&state) ^ (uint64_t)monotonic.tv_sec;
    state = splitmix64(&state) ^ (uint64_t)monotonic.tv_nsec;
    state = splitmix64(&state) ^ (uint64_t)getpid();
    state = splitmix64(&state) ^ (uint64_t)(uintptr_t)&state;
    state = splitmix64(&state) ^ (uint64_t)(uintptr_t)heap;
    state = splitmix64(&state) ^ (uint64_t)(uintptr_t)&calls;
    state = splitmix64(&state) ^ (uint64_t)(atomic_fetch_add(&calls, 1) + 1);

    free(heap);

    for (size_t i = 0; i < count; i++)
        keys[i] = splitmix64(&state);
}

/*----------------------------------------------------------------------------*/

bool ov_hash_seed(uint64_t *keys, size_t count,
                  bool (*random_bytes)(uint8_t *buffer, size_t size)) {

    if (!keys || (0 == count))
        return false;

    for (int attempt = 0; random_bytes && (attempt < 3); ++attempt) {

        if (random_bytes((uint8_t *)keys, count * sizeof(uint64_t)))
            return true;
    }

    seed_without_random(keys, count);
    return false;
}

/*----------------------------------------------------------------------------*/

static inline uint64_t rotl64(uint64_t x, int b) {
    return (x << b) | (x >> (64 - b));
}

#define SIPROUND                                                               \
    do {                                                                       \
        v0 += v1;                                                              \
        v1 = rotl64(v1, 13);                                                   \
        v1 ^= v0;                                                              \
        v0 = rotl64(v0, 32);                                                   \
        v2 += v3;                                                              \
        v3 = rotl64(v3, 16);                                                   \
        v3 ^= v2;                                                              \
        v0 += v3;                                                              \
        v3 = rotl64(v3, 21);                                                   \
        v3 ^= v0;                                                              \
        v2 += v1;                                                              \
        v1 = rotl64(v1, 17);                                                   \
        v1 ^= v2;                                                              \
        v2 = rotl64(v2, 32);                                                   \
    } while (0)

uint64_t ov_hash_siphash24(const uint8_t *in, size_t inlen, uint64_t k0,
                           uint64_t k1) {

    uint64_t v0 = 0x736f6d6570736575ULL ^ k0;
    uint64_t v1 = 0x646f72616e646f6dULL ^ k1;
    uint64_t v2 = 0x6c7967656e657261ULL ^ k0;
    uint64_t v3 = 0x7465646279746573ULL ^ k1;

    uint64_t b = ((uint64_t)inlen) << 56;
    const uint8_t *end = in + (inlen & ~(size_t)7);

    for (; in != end; in += 8) {
        uint64_t m = ((uint64_t)in[0]) | ((uint64_t)in[1] << 8) |
                     ((uint64_t)in[2] << 16) | ((uint64_t)in[3] << 24) |
                     ((uint64_t)in[4] << 32) | ((uint64_t)in[5] << 40) |
                     ((uint64_t)in[6] << 48) | ((uint64_t)in[7] << 56);
        v3 ^= m;
        SIPROUND;
        SIPROUND;
        v0 ^= m;
    }

    switch (inlen & 7) {
    case 7:
        b |= ((uint64_t)in[6]) << 48;
        OV_FALLTHROUGH;
    case 6:
        b |= ((uint64_t)in[5]) << 40;
        OV_FALLTHROUGH;
    case 5:
        b |= ((uint64_t)in[4]) << 32;
        OV_FALLTHROUGH;
    case 4:
        b |= ((uint64_t)in[3]) << 24;
        OV_FALLTHROUGH;
    case 3:
        b |= ((uint64_t)in[2]) << 16;
        OV_FALLTHROUGH;
    case 2:
        b |= ((uint64_t)in[1]) << 8;
        OV_FALLTHROUGH;
    case 1:
        b |= ((uint64_t)in[0]);
        break;
    case 0:
        break;
    default:
        break;
    }

    v3 ^= b;
    SIPROUND;
    SIPROUND;
    v0 ^= b;

    v2 ^= 0xff;
    SIPROUND;
    SIPROUND;
    SIPROUND;
    SIPROUND;

    return v0 ^ v1 ^ v2 ^ v3;
}

#undef SIPROUND
