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
        @file           ov_hash_seed.h
        @author         Markus Töpfer

        @date           2026-12-12

        @ingroup        ov_basics

        @brief          Seed of the keyed hash functions (internal)

        ------------------------------------------------------------------------
*/
#ifndef ov_hash_seed_h
#define ov_hash_seed_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
        Fill keys with a seed, which differs between processes.

        Asks the random source some times. If it fails, the seed is made up
        from the clocks, the process and addresses: easier to guess than a
        random one, but not a constant.

        @param keys             filled in each case
        @param count            number of keys
        @param random_bytes     random source (a parameter for tests)

        @return false if the seed was made up without the random source
*/
bool ov_hash_seed(uint64_t *keys, size_t count,
                  bool (*random_bytes)(uint8_t *buffer, size_t size));

/**
        SipHash-2-4 of in with the 128 bit key k0, k1. Keyed with a random
        key, nobody who does not know it can choose colliding inputs.
*/
uint64_t ov_hash_siphash24(const uint8_t *in, size_t inlen, uint64_t k0,
                           uint64_t k1);

#endif /* ov_hash_seed_h */
