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
        @file           fuzz_source_file.c
        @brief          ASan+UBSan fuzzer for ov_source_file and ov_copyright
                        (line decoration, license/header formatting, CLI option
                        parsing, and sandboxed source/project generation).

        ------------------------------------------------------------------------
*/

#include "fuzz.h"

#include <ov_source_file/ov_copyright.h>
#include <ov_source_file/ov_source_file.h>

#include <dirent.h>
#include <getopt.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_sandbox_root[128] = {0};

static void rm_rf(const char *path, int depth) {

    if (!path || depth > 8)
        return;

    struct stat st;
    if (0 != lstat(path, &st))
        return;

    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        if (dir) {
            struct dirent *ent = NULL;
            while (NULL != (ent = readdir(dir))) {
                if (0 == strcmp(ent->d_name, ".") ||
                    0 == strcmp(ent->d_name, ".."))
                    continue;
                char child[PATH_MAX];
                int n = snprintf(child, sizeof(child), "%s/%s", path,
                                 ent->d_name);
                if (n > 0 && (size_t)n < sizeof(child))
                    rm_rf(child, depth + 1);
            }
            closedir(dir);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

static void cleanup_sandbox(void) {
    if (g_sandbox_root[0])
        rm_rf(g_sandbox_root, 0);
}

static void fuzz_source_setup(void) {

    static bool done = false;
    if (done)
        return;

    fuzz_setup();
    (void)freopen("/dev/null", "w", stdout);
    opterr = 0;

    snprintf(g_sandbox_root, sizeof(g_sandbox_root),
             "/tmp/ov_fuzz_source_file_%ld", (long)getpid());
    mkdir(g_sandbox_root, 0700);
    atexit(cleanup_sandbox);
    done = true;
}

static char *take_cstr(const uint8_t **cur, size_t *rem, size_t max_len,
                       bool allow_null) {

    if (*rem == 0)
        return NULL;

    uint8_t tag = **cur;
    (*cur)++;
    (*rem)--;

    if (allow_null && (tag == 0xff))
        return NULL;

    size_t want = (size_t)tag;
    if (want > max_len)
        want = max_len;
    if (want > *rem)
        want = *rem;

    char *out = malloc(want + 1);
    if (!out)
        return NULL;

    for (size_t i = 0; i < want; i++) {
        uint8_t b = (*cur)[i];
        out[i] = (b == 0) ? 'a' : (char)b;
    }
    out[want] = '\0';

    *cur += want;
    *rem -= want;
    return out;
}

static bool has_comment_marker(const char *s) {
    return s && (NULL != strstr(s, "/*") || NULL != strstr(s, "*/"));
}

static void fuzz_insert_lines(const uint8_t *data, size_t size) {

    const uint8_t *cur = data;
    size_t rem = size;

    char *intro = take_cstr(&cur, &rem, 32, true);
    char *outro = take_cstr(&cur, &rem, 32, true);
    char *text = take_cstr(&cur, &rem, 512, true);

    char *res = ov_source_file_insert_at_each_line(text, intro, outro);
    if (!text) {
        FUZZ_CHECK(NULL == res);
    } else if (text[0] == '\0') {
        FUZZ_CHECK(NULL != res);
        FUZZ_CHECK(0 == strcmp(res, ""));
    }
    free(res);

    free(text);
    free(outro);
    free(intro);
}

static void fuzz_copyright(const uint8_t *data, size_t size) {

    if (size < 3)
        return;

    uint8_t selector = data[0];
    uint16_t indent = (uint16_t)(data[1] % 32);
    bool spaces = (0 != (data[2] & 1));

    const uint8_t *cur = data + 3;
    size_t rem = size - 3;

    char *prefix = take_cstr(&cur, &rem, 48, true);
    char *intro = take_cstr(&cur, &rem, 48, true);
    char *year = take_cstr(&cur, &rem, 32, true);
    char *owner = take_cstr(&cur, &rem, 64, true);
    char *text = take_cstr(&cur, &rem, 256, true);
    char *endnote = take_cstr(&cur, &rem, 64, true);
    char *suffix = take_cstr(&cur, &rem, 48, true);
    char *prog = take_cstr(&cur, &rem, 48, true);

    char *hdr = ov_copyright_generate_header_string(
        prefix, intro, year, owner, text, endnote, suffix, indent, spaces);
    free(hdr);

    ov_copyright_gpl_v3_parameter gpl_param = {
        .type = (ov_source_file_gpl_v3_types)(selector % 3),
        .program_name = prog,
    };

    ov_copyright cp = {0};
    void *custom = NULL;
    switch (selector % 6) {
    case 0:
        cp = ov_copyright_reserved();
        break;
    case 1:
        cp = ov_copyright_apache_version_2();
        break;
    case 2:
        cp = ov_copyright_bsd_3clause();
        break;
    case 3:
        cp = ov_copyright_bsd_2clause();
        break;
    case 4:
        cp = ov_copyright_mit();
        break;
    default:
        cp = ov_copyright_gpl_version_3();
        custom = (selector & 0x80) ? &gpl_param : NULL;
        break;
    }

    if (cp.generate_header_string) {
        char *out = cp.generate_header_string(
            prefix, intro, year, owner, endnote, suffix, indent, spaces,
            custom);
        free(out);
    }

    if (cp.generate_full_text_licence) {
        char *full = cp.generate_full_text_licence(custom);
        if ((selector % 6) != 5 || (custom && prog)) {
            FUZZ_CHECK(NULL != full);
            FUZZ_CHECK(full[0] != '\0');
        }
        free(full);
    }

    free(prog);
    free(suffix);
    free(endnote);
    free(text);
    free(owner);
    free(year);
    free(intro);
    free(prefix);
}

static void fuzz_cli_parser(const uint8_t *data, size_t size) {

    enum { max_args = 16 };
    char *buf = malloc(size + 1);
    if (!buf)
        return;

    memcpy(buf, data, size);
    buf[size] = '\0';

    char prog_name[] = "fuzz_ov_source";
    char *argv[max_args + 1];
    int argc = 0;
    argv[argc++] = prog_name;

    size_t pos = 0;
    while (pos < size && argc < max_args) {
        if (buf[pos] == '\0') {
            pos++;
            continue;
        }
        argv[argc++] = buf + pos;
        while (pos < size && buf[pos] != '\0')
            pos++;
    }
    argv[argc] = NULL;

    ov_source_file_config cfg = {0};
    opterr = 0;
    (void)ov_source_file_read_user_input(argc, argv, &cfg, "fuzz_ov_source");
    /* Call a second time before clear to verify clean reset / no leak */
    opterr = 0;
    (void)ov_source_file_read_user_input(argc, argv, &cfg, NULL);
    ov_source_file_config_clear(&cfg);

    free(buf);
}

static void fuzz_generate_files(const uint8_t *data, size_t size) {

    if (size < 2)
        return;

    uint8_t flags = data[0];
    uint8_t lic = data[1];

    const uint8_t *cur = data + 2;
    size_t rem = size - 2;

    char *name = take_cstr(&cur, &rem, 64, true);
    char *url = take_cstr(&cur, &rem, 96, true);
    char *author = take_cstr(&cur, &rem, 64, true);
    char *owner = take_cstr(&cur, &rem, 64, true);
    char *note = take_cstr(&cur, &rem, 96, true);
    char *prog = take_cstr(&cur, &rem, 48, true);

    char workdir[256];
    snprintf(workdir, sizeof(workdir), "%s/work", g_sandbox_root);
    rm_rf(workdir, 0);
    if (0 != mkdir(workdir, 0700))
        goto cleanup;

    ov_copyright_gpl_v3_parameter gpl_param = {
        .type = (ov_source_file_gpl_v3_types)(lic % 3),
        .program_name = prog ? prog : "ov_fuzz",
    };

    ov_source_file_config cfg = {
        .project =
            {
                .name = name,
                .path = workdir,
                .url = url,
                .create = (0 != (flags & 1)),
            },
        .copyright =
            {
                .author = author,
                .owner = owner,
                .note = note,
            },
    };

    switch (lic % 6) {
    case 0:
        cfg.copyright.copyright = ov_copyright_reserved();
        break;
    case 1:
        cfg.copyright.copyright = ov_copyright_apache_version_2();
        break;
    case 2:
        cfg.copyright.copyright = ov_copyright_bsd_3clause();
        break;
    case 3:
        cfg.copyright.copyright = ov_copyright_bsd_2clause();
        break;
    case 4:
        cfg.copyright.copyright = ov_copyright_mit();
        break;
    default:
        cfg.copyright.copyright = ov_copyright_gpl_version_3();
        cfg.copyright.gpl_parameter = &gpl_param;
        break;
    }

    bool breaks_comment = has_comment_marker(author) ||
                          has_comment_marker(owner) || has_comment_marker(note);

    bool ok = false;
    if (flags & 1) {
        ok = ov_source_file_create_project(&cfg);
    } else {
        char inc_dir[300];
        char src_dir[300];
        snprintf(inc_dir, sizeof(inc_dir), "%s/include", workdir);
        snprintf(src_dir, sizeof(src_dir), "%s/src", workdir);
        if (flags & 2) {
            (void)mkdir(inc_dir, 0700);
            (void)mkdir(src_dir, 0700);
        }
        ok = ov_source_file_create_source_files(&cfg);
    }

    if (breaks_comment)
        FUZZ_CHECK(!ok);

    rm_rf(workdir, 0);

cleanup:
    free(prog);
    free(note);
    free(owner);
    free(author);
    free(url);
    free(name);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_source_setup();

    if (size < 1)
        return 0;

    switch (data[0] % 4) {
    case 0:
        fuzz_insert_lines(data + 1, size - 1);
        break;
    case 1:
        fuzz_copyright(data + 1, size - 1);
        break;
    case 2:
        fuzz_cli_parser(data + 1, size - 1);
        break;
    default:
        fuzz_generate_files(data + 1, size - 1);
        break;
    }

    return 0;
}
