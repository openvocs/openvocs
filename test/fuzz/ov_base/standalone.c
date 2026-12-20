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
        @file           standalone.c

        Runs a fuzz target without a fuzzer, for compilers without libFuzzer:
        each file named on the command line is one input.

        Used to run the corpus, and inputs a fuzzer found, as a regression
        test. When FUZZ_MUTATE=<N> is set in the environment, additionally
        runs N deterministic PRNG-mutated variants of the loaded seeds.

        ------------------------------------------------------------------------
*/
#include "fuzz.h"

struct seed_entry {
    uint8_t *data;
    size_t size;
};

static uint64_t rng_next(uint64_t *state) {

    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * UINT64_C(2685821657736338717);
}

static size_t mutate_buffer(uint8_t *buf, size_t len, size_t max_len,
                            const struct seed_entry *seeds, size_t nseeds,
                            uint64_t *rng) {

    unsigned ops = 1 + (unsigned)(rng_next(rng) % 4);
    for (unsigned op = 0; op < ops; op++) {
        unsigned kind = (unsigned)(rng_next(rng) % 7);
        switch (kind) {
        case 0: /* flip a bit */
            if (len > 0) {
                size_t idx = (size_t)(rng_next(rng) % len);
                buf[idx] ^= (uint8_t)(1u << (rng_next(rng) & 7u));
            }
            break;
        case 1: /* overwrite a byte */
            if (len > 0) {
                size_t idx = (size_t)(rng_next(rng) % len);
                buf[idx] = (uint8_t)rng_next(rng);
            }
            break;
        case 2: /* insert a byte */
            if (len < max_len) {
                size_t idx = (size_t)(rng_next(rng) % (len + 1));
                memmove(buf + idx + 1, buf + idx, len - idx);
                buf[idx] = (uint8_t)rng_next(rng);
                len++;
            }
            break;
        case 3: /* delete a slice */
            if (len > 0) {
                size_t idx = (size_t)(rng_next(rng) % len);
                size_t del = 1 + (size_t)(rng_next(rng) % (len - idx));
                if (del > 16)
                    del = 1 + (del % 16);
                memmove(buf + idx, buf + idx + del, len - idx - del);
                len -= del;
            }
            break;
        case 4: /* truncate */
            if (len > 0)
                len = (size_t)(rng_next(rng) % len);
            break;
        case 5: /* interesting boundary byte */
            if (len > 0) {
                static const uint8_t interesting[] = {
                    0x00, 0x01, 0x0A, 0x0D, 0x20, 0x22, 0x2F, 0x3A,
                    0x5C, 0x7E, 0x7F, 0x80, 0xC0, 0xE0, 0xF8, 0xFF};
                size_t idx = (size_t)(rng_next(rng) % len);
                buf[idx] =
                    interesting[rng_next(rng) % sizeof(interesting)];
            }
            break;
        case 6: /* splice with another seed */
            if (nseeds > 0) {
                const struct seed_entry *other =
                    &seeds[rng_next(rng) % nseeds];
                if (other->size > 0) {
                    size_t cut = len ? (size_t)(rng_next(rng) % len) : 0;
                    size_t take = other->size;
                    if (cut + take > max_len)
                        take = max_len - cut;
                    memcpy(buf + cut, other->data, take);
                    len = cut + take;
                }
            }
            break;
        }
    }
    return len;
}

int main(int argc, char **argv) {

    size_t inputs = 0;
    size_t mutate_iters = 0;
    const char *mutate_env = getenv("FUZZ_MUTATE");
    if (mutate_env && mutate_env[0]) {
        unsigned long long v = strtoull(mutate_env, 0, 10);
        mutate_iters = (size_t)v;
    }

    struct seed_entry *seeds = 0;
    size_t nseeds = 0;
    if (mutate_iters > 0 && argc > 1) {
        seeds = calloc((size_t)(argc - 1), sizeof(struct seed_entry));
        if (!seeds)
            return 1;
    }

    for (int i = 1; i < argc; i++) {

        FILE *file = fopen(argv[i], "rb");

        if (0 == file) {
            fprintf(stderr, "Cannot open %s\n", argv[i]);
            return 1;
        }

        size_t size = 0;
        size_t capacity = 4096;
        uint8_t *data = malloc(capacity);

        if (0 == data) {
            fclose(file);
            return 1;
        }

        size_t bytes = 0;

        while (0 < (bytes = fread(data + size, 1, capacity - size, file))) {

            size += bytes;

            if (size == capacity) {

                capacity *= 2;
                uint8_t *bigger = realloc(data, capacity);

                if (0 == bigger) {
                    free(data);
                    fclose(file);
                    return 1;
                }

                data = bigger;
            }
        }

        fclose(file);

        LLVMFuzzerTestOneInput(data, size);

        if (seeds) {
            seeds[nseeds].data = data;
            seeds[nseeds].size = size;
            nseeds++;
        } else {
            free(data);
        }

        ++inputs;
    }

    if (mutate_iters > 0 && nseeds > 0) {

        const size_t max_len = 4096;
        uint8_t *work = malloc(max_len);
        if (!work)
            return 1;

        uint64_t rng = UINT64_C(0x9e3779b97f4a7c15);
        const char *seed_env = getenv("FUZZ_SEED");
        if (seed_env && seed_env[0]) {
            uint64_t s = strtoull(seed_env, 0, 10);
            if (s)
                rng = s;
        }

        for (size_t iter = 0; iter < mutate_iters; iter++) {
            const struct seed_entry *src = &seeds[rng_next(&rng) % nseeds];
            size_t len = src->size > max_len ? max_len : src->size;
            if (len > 0)
                memcpy(work, src->data, len);
            len = mutate_buffer(work, len, max_len, seeds, nseeds, &rng);
            LLVMFuzzerTestOneInput(work, len);
        }

        free(work);
        for (size_t i = 0; i < nseeds; i++)
            free(seeds[i].data);
        free(seeds);

        fprintf(stderr, "%s: %zu inputs + %zu mutations run\n", argv[0], inputs,
                mutate_iters);
        return 0;
    }

    free(seeds);
    fprintf(stderr, "%s: %zu inputs run\n", argv[0], inputs);
    return 0;
}
