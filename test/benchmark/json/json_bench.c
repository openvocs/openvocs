/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           json_bench.c

        @brief          Times the JSON parser and encoder of ov_value and of
                        other libraries with the same file, see README.md

        json_bench time FILE    nanoseconds (median of the passes)
                                file,library,bytes,parse,encode,free
        json_bench mem FILE     heap in use for the parsed tree
                                file,library,bytes,heap

        ------------------------------------------------------------------------
*/
#include <ov_value/ov_value.h>

#include "cJSON.h"
#include "jansson.h"
#include "yyjson.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#include <pthread/qos.h>
#elif defined(__GLIBC__)
#include <malloc.h>
#endif

/* parson.c: its names are the ones of jansson, see run.sh */
void *bench_parson_parse(const char *text);
void bench_parson_free(void *value);
char *bench_parson_encode(void *value);

/*----------------------------------------------------------------------------*/

static void *ov_parse_with(const char *text, size_t size, bool unique) {

    ov_value_config config = ov_value_config_default();
    config.limits.max_nodes = 100000000; // canada.json is above the default
    config.options.reject_duplicate_keys = unique;

    return ov_value_json_parse(text, size, config, NULL);
}

static void *ov_parse(const char *text, size_t size) {
    return ov_parse_with(text, size, true);
}

static void *ov_parse_dup(const char *text, size_t size) {
    return ov_parse_with(text, size, false);
}

static char *ov_encode(void *value) { return ov_value_json_encode(value); }
static void ov_free(void *value) { ov_value_free(value); }

static void *cjson_parse(const char *text, size_t size) {
    return cJSON_ParseWithLength(text, size);
}

static char *cjson_encode(void *value) { return cJSON_PrintUnformatted(value); }
static void cjson_free(void *value) { cJSON_Delete(value); }

static void *jansson_parse(const char *text, size_t size) {
    return json_loadb(text, size, 0, NULL);
}

static char *jansson_encode(void *value) {
    return json_dumps(value, JSON_COMPACT);
}

static void jansson_free(void *value) { json_decref(value); }

static void *parson_parse(const char *text, size_t size) {
    (void)size;
    return bench_parson_parse(text);
}

static void *yy_parse(const char *text, size_t size) {
    return yyjson_read(text, size, 0);
}

static char *yy_encode(void *value) { return yyjson_write(value, 0, NULL); }
static void yy_free(void *value) { yyjson_doc_free(value); }

/*----------------------------------------------------------------------------*/

typedef struct Library {

    const char *name;
    void *(*parse)(const char *text, size_t size);
    char *(*encode)(void *value);
    void (*free)(void *value);

} Library;

static const Library libraries[] = {
    {"ov_value", ov_parse, ov_encode, ov_free},
    {"ov_value (duplicates allowed)", ov_parse_dup, ov_encode, ov_free},
    {"cJSON", cjson_parse, cjson_encode, cjson_free},
    {"Parson", parson_parse, bench_parson_encode, bench_parson_free},
    {"Jansson", jansson_parse, jansson_encode, jansson_free},
    {"yyjson", yy_parse, yy_encode, yy_free},
};

#define LIBRARIES (sizeof(libraries) / sizeof(libraries[0]))
#define PASSES 60
#define WARMUP 5
#define MAX_BATCH 2000

/*----------------------------------------------------------------------------*/

static uint64_t now_nsec(void) {

    struct timespec t = {0};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static int compare(const void *a, const void *b) {

    const double x = *(const double *)a;
    const double y = *(const double *)b;
    return (x > y) - (x < y);
}

static double median(double *values) {

    qsort(values, PASSES, sizeof(double), compare);
    return values[PASSES / 2];
}

/*----------------------------------------------------------------------------*/

static int run_time(const char *name, const char *text, size_t size) {

    static double parse[LIBRARIES][PASSES];
    static double encode[LIBRARIES][PASSES];
    static double release[LIBRARIES][PASSES];
    static void *values[MAX_BATCH];
    static char *texts[MAX_BATCH];

    /* a short text is over before the clock ticks: many at once */
    const size_t batch = (size < 5000) ? MAX_BATCH : (size < 200000) ? 50 : 1;

    /* The libraries take turns, and another one begins with each pass:
     * whatever else the machine does hits all of them */
    for (size_t pass = 0; pass < WARMUP + PASSES; pass++) {

        for (size_t turn = 0; turn < LIBRARIES; turn++) {

            const size_t l = (turn + pass) % LIBRARIES;
            const Library *lib = &libraries[l];

            uint64_t start = now_nsec();
            for (size_t i = 0; i < batch; i++)
                values[i] = lib->parse(text, size);
            const uint64_t parsed = now_nsec() - start;

            start = now_nsec();
            for (size_t i = 0; i < batch; i++)
                texts[i] = values[i] ? lib->encode(values[i]) : NULL;
            const uint64_t encoded = now_nsec() - start;

            for (size_t i = 0; i < batch; i++) {
                if (!texts[i]) {
                    fprintf(stderr, "%s fails with %s\n", lib->name, name);
                    return EXIT_FAILURE;
                }
                free(texts[i]);
            }

            start = now_nsec();
            for (size_t i = 0; i < batch; i++)
                lib->free(values[i]);
            const uint64_t released = now_nsec() - start;

            if (pass < WARMUP)
                continue;

            parse[l][pass - WARMUP] = (double)parsed / (double)batch;
            encode[l][pass - WARMUP] = (double)encoded / (double)batch;
            release[l][pass - WARMUP] = (double)released / (double)batch;
        }
    }

    for (size_t l = 0; l < LIBRARIES; l++)
        printf("%s,%s,%zu,%.1f,%.1f,%.1f\n", name, libraries[l].name, size,
               median(parse[l]), median(encode[l]), median(release[l]));

    return EXIT_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static bool heap_in_use(size_t *bytes) {

#if defined(__APPLE__)
    malloc_statistics_t stats = {0};
    malloc_zone_statistics(NULL, &stats);
    *bytes = stats.size_in_use;
    return true;
#elif defined(__GLIBC__) && __GLIBC_PREREQ(2, 33)
    struct mallinfo2 info = mallinfo2();
    *bytes = info.uordblks + info.hblkhd;
    return true;
#else
    *bytes = 0;
    return false;
#endif
}

static int run_mem(const char *name, const char *text, size_t size) {

    for (size_t l = 0; l < LIBRARIES; l++) {

        const Library *lib = &libraries[l];

        /* what is allocated once, e.g. the key of a hash */
        void *value = lib->parse(text, size);
        if (!value)
            return EXIT_FAILURE;
        lib->free(value);

        size_t before = 0;
        size_t after = 0;

        if (!heap_in_use(&before))
            return EXIT_SUCCESS; // not known here

        value = lib->parse(text, size);
        heap_in_use(&after);
        lib->free(value);

        printf("%s,%s,%zu,%zu\n", name, lib->name, size,
               (after > before) ? after - before : 0);
    }

    return EXIT_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static char *read_text(const char *path, size_t *size) {

    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;

    char *text = NULL;
    long length = -1;

    if (0 == fseek(file, 0, SEEK_END))
        length = ftell(file);
    rewind(file);

    if (0 < length)
        text = calloc(1, (size_t)length + 1);

    if (text && ((size_t)length != fread(text, 1, (size_t)length, file))) {
        free(text);
        text = NULL;
    }

    fclose(file);
    *size = text ? (size_t)length : 0;
    return text;
}

int main(int argc, char **argv) {

    if ((3 != argc) ||
        ((0 != strcmp("time", argv[1])) && (0 != strcmp("mem", argv[1])))) {
        fprintf(stderr, "usage: %s time|mem FILE\n", argv[0]);
        return EXIT_FAILURE;
    }

#if defined(__APPLE__)
    /* or it may run on an efficiency core */
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif

    size_t size = 0;
    char *text = read_text(argv[2], &size);
    if (!text) {
        fprintf(stderr, "could not read %s\n", argv[2]);
        return EXIT_FAILURE;
    }

    const char *slash = strrchr(argv[2], '/');
    const char *name = slash ? slash + 1 : argv[2];

    const int result = (0 == strcmp("time", argv[1]))
                           ? run_time(name, text, size)
                           : run_mem(name, text, size);
    free(text);
    return result;
}
