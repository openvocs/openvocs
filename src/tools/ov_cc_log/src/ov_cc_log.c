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
        @file           ov_cc_log.c
        @author         Markus Töpfer

        @date           2026-12-13

        Show the log messages stored by ov_cc (see ov_core_log.h).

        ------------------------------------------------------------------------
*/
#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value.h>
#include <ov_worm/ov_worm.h>

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define KEY_SIZE 1024
#define MAX_DIR_DEPTH 32

/* What was found. The worst one counts, in this order. */
typedef enum {

    RESULT_OK = 0,
    RESULT_OTHER_KEY, // nothing wrong, but files of another key
    RESULT_FAILED

} Result;

/* Exit code for RESULT_OTHER_KEY, the others are EXIT_SUCCESS and _FAILURE */
#define EXIT_OTHER_KEY 2

static Result worst(Result a, Result b) { return (a > b) ? a : b; }

/*----------------------------------------------------------------------------*/

static void usage(FILE *out, const char *name) {

    fprintf(out,
            "Usage: %s -k KEYFILE PATH...\n\n"
            "Checks the log messages stored by ov_cc, and prints each one as\n"
            "JSON in a line of its own.\n\n"
            "  -k  file with the key (control/messages/key of ov_cc)\n"
            "  PATH  a file, or a directory: of a process (<host>/<pid>),\n"
            "        of a host, or of all of them\n\n"
            "Exit code: 0 all of it is valid, 2 nothing is wrong but there are\n"
            "files of another key (run it with that key as well), 1 else.\n",
            name);
}

/*----------------------------------------------------------------------------*/

static bool read_key(const char *path, char key[KEY_SIZE]) {

    memset(key, 0, KEY_SIZE);

    FILE *in = fopen(path, "r");
    if (!in) return false;

    bool ok = (NULL != fgets(key, KEY_SIZE, in));

    if (ok && (NULL == strchr(key, '\n'))) {
        int extra = fgetc(in);
        if ((EOF != extra) && ('\n' != extra) && ('\r' != extra)) {
            ok = false;
        }
    }

    fclose(in);

    if (ok) {
        key[strcspn(key, "\r\n")] = 0;
        ok = (0 != key[0]);
    }

    if (!ok) ov_arch_explicit_bzero(key, KEY_SIZE);

    return ok;
}

/*----------------------------------------------------------------------------*/

/* A record has the messages of one package, and the daemon they are of */
static bool print_record(const char *line) {

    bool ok = false;

    ov_value *record = ov_value_json_decode(line);
    const ov_value *daemon = ov_value_pointer_get(record, "/data/daemon");
    ov_value *messages = ov_value_pointer_get(record, "/data/messages");

    for (size_t i = 0; i < ov_value_array_count(messages); i++) {

        ov_value *message = ov_value_array_get(messages, i);
        ov_value *copy = daemon ? ov_value_clone(daemon) : NULL;

        if (copy && !ov_value_object_set(message, "daemon", copy))
            ov_value_free(copy);

        char *text = ov_value_json_encode(message);
        if (!text) goto done;
        ok = (0 <= printf("%s\n", text));
        free(text);
        if (!ok) goto done;
    }

    ok = ov_value_is_array(messages);

done:
    ov_value_free(record);
    return ok;
}

/*----------------------------------------------------------------------------*/

static Result print_file(const char *path, const char *key) {

    uint8_t *text = NULL;
    size_t size = 0;

    if (!ov_worm_read_file(path, &text, &size, key)) {

        const int error = errno;

        if (OV_WORM_ERRNO_KEY == error) {
            fprintf(stderr, "%s: of another key, or first and last record changed\n", path);
            return RESULT_OTHER_KEY;
        }

        if (EBADMSG == error)
            fprintf(stderr, "%s: changed, damaged, or with records of several keys\n", path);
        else if (ENOTSUP == error)
            fprintf(stderr, "%s: records of a later version of openvocs, or changed: read it with that version\n", path);
        else
            fprintf(stderr, "%s: not readable: %s\n", path,
                    ov_arch_strerror(error, (char[128]){0}, 128));

        return RESULT_FAILED;
    }

    bool ok = true;
    char *save = NULL;

    for (char *line = strtok_r((char *)text, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save))
        ok = print_record(line) && ok;

    if (!ok) fprintf(stderr, "%s: not a log of ov_cc\n", path);

    ov_arch_explicit_bzero(text, size);
    free(text);
    return ok ? RESULT_OK : RESULT_FAILED;
}

/*----------------------------------------------------------------------------*/

static int visible(const struct dirent *entry) {

    return '.' != entry->d_name[0];
}

/*----------------------------------------------------------------------------*/

/* The names of the files are in the order of their time */
static Result print_path_depth(const char *path, const char *key,
                               size_t depth) {

    if (depth > MAX_DIR_DEPTH) {
        fprintf(stderr, "%s: directory nesting too deep\n", path);
        return RESULT_FAILED;
    }

    struct stat st = {0};
    struct dirent **list = NULL;

    // (links within are not followed)
    if (0 != lstat(path, &st)) {
        fprintf(stderr, "%s: not found\n", path);
        return RESULT_FAILED;
    }

    if (!S_ISDIR(st.st_mode)) return print_file(path, key);

    int count = scandir(path, &list, visible, alphasort);
    Result result = (0 <= count) ? RESULT_OK : RESULT_FAILED;
    bool store = false;

    if (0 > count) fprintf(stderr, "%s: not readable\n", path);

    for (int i = 0; i < count; i++) {

        size_t need = strlen(path) + 1 + strlen(list[i]->d_name) + 1;
        if (need > PATH_MAX) {
            fprintf(stderr, "%s/%s: path too long\n", path, list[i]->d_name);
            result = RESULT_FAILED;
            free(list[i]);
            continue;
        }

        char *sub = malloc(need);
        if (!sub) {
            result = RESULT_FAILED;
            free(list[i]);
            continue;
        }

        int size = snprintf(sub, need, "%s/%s", path, list[i]->d_name);
        if ((0 < size) && ((size_t)size < need)) {
            result = worst(result, print_path_depth(sub, key, depth + 1));
        } else {
            result = RESULT_FAILED;
        }
        free(sub);

        if (0 == strncmp(list[i]->d_name, "audit_", 6)) store = true;

        free(list[i]);
    }

    // each file may be fine, and one of them missing
    if (store && !ov_worm_verify(path, key, NULL)) {

        const int error = errno;

        if (OV_WORM_ERRNO_KEY == error) {
            fprintf(stderr, "%s: has files of another key\n", path);
            result = worst(result, RESULT_OTHER_KEY);
        } else if (EBADMSG == error) {
            fprintf(stderr, "%s: files are missing or changed\n", path);
            result = RESULT_FAILED;
        } else if (ENOTSUP == error) {
            fprintf(stderr, "%s: has files of a later version of openvocs, or changed: verify it with that version\n", path);
            result = RESULT_FAILED;
        } else {
            fprintf(stderr, "%s: not verified: %s\n", path,
                    ov_arch_strerror(error, (char[128]){0}, 128));
            result = RESULT_FAILED;
        }
    }

    free(list);
    return result;
}

static Result print_path(const char *path, const char *key) {

    return print_path_depth(path, key, 0);
}

/*----------------------------------------------------------------------------*/

int main(int argc, char **argv) {

    char key[KEY_SIZE] = {0};
    const char *file = NULL;
    int c = 0;

    while (-1 != (c = getopt(argc, argv, "k:h"))) {

        switch (c) {
        case 'k':
            file = optarg;
            break;
        case 'h':
            usage(stdout, argv[0]);
            return EXIT_SUCCESS;
        default:
            usage(stderr, argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (!file || (optind >= argc)) {
        usage(stderr, argv[0]);
        return EXIT_FAILURE;
    }

    // stdout is for the messages only
    ov_log_set_output(NULL, NULL, OV_LOG_ERR,
                      (ov_log_output){.filehandle = STDERR_FILENO});

    if (!read_key(file, key)) {
        fprintf(stderr, "%s: no key\n", file);
        ov_arch_explicit_bzero(key, sizeof(key));
        return EXIT_FAILURE;
    }

    Result result = RESULT_OK;
    for (int i = optind; i < argc; i++)
        result = worst(result, print_path(argv[i], key));

    ov_arch_explicit_bzero(key, sizeof(key));
    if (RESULT_OTHER_KEY == result) return EXIT_OTHER_KEY;
    return (RESULT_OK == result) ? EXIT_SUCCESS : EXIT_FAILURE;
}
