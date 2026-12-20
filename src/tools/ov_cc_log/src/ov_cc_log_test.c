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
        @file           ov_cc_log_test.c

        Unit tests for ov_cc_log (key reading, WORM audit directory verification
        and record printing, depth limit).

        ------------------------------------------------------------------------
*/

#define main ov_cc_log_main
#include "ov_cc_log.c"
#undef main

#include <ov_base/ov_dir.h>
#include <ov_test/testrun.h>

/*----------------------------------------------------------------------------*/

static bool make_tmp_dir(char out[PATH_MAX], const char *tag) {

    const char *base = getenv("TMPDIR");
    if (!base || !base[0]) base = "/tmp";

    int n = snprintf(out, PATH_MAX, "%s/ov_cc_log_%s_XXXXXX", base, tag);
    if ((0 >= n) || ((size_t)n >= PATH_MAX)) return false;

    return NULL != mkdtemp(out);
}

static bool write_text_file(const char *path, const char *data, size_t len) {

    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    bool ok = (len == fwrite(data, 1, len, fp));
    ok = (0 == fclose(fp)) && ok;
    return ok;
}

/*----------------------------------------------------------------------------*/

static int test_read_key(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, "key"));

    char path[PATH_MAX] = {0};
    char key[KEY_SIZE] = {0};

    testrun(!read_key("/nonexistent/ov_cc_log_key", key));

    // empty file
    snprintf(path, sizeof(path), "%s/empty", dir);
    testrun(write_text_file(path, "", 0));
    testrun(!read_key(path, key));

    // newline-only file
    snprintf(path, sizeof(path), "%s/nl", dir);
    testrun(write_text_file(path, "\r\n", 2));
    testrun(!read_key(path, key));

    // normal key with CRLF
    snprintf(path, sizeof(path), "%s/valid", dir);
    testrun(write_text_file(path, "secret-audit-key\r\n", 18));
    testrun(read_key(path, key));
    testrun(0 == strcmp(key, "secret-audit-key"));

    // exact max length (KEY_SIZE - 1) followed by newline -> accepted
    char exact[KEY_SIZE + 2] = {0};
    memset(exact, 'A', KEY_SIZE - 1);
    exact[KEY_SIZE - 1] = '\n';
    snprintf(path, sizeof(path), "%s/exact", dir);
    testrun(write_text_file(path, exact, KEY_SIZE));
    testrun(read_key(path, key));
    testrun(KEY_SIZE - 1 == strlen(key));

    // oversized key (>= KEY_SIZE bytes) -> refused & buffer wiped
    char oversized[KEY_SIZE + 8] = {0};
    memset(oversized, 'B', KEY_SIZE + 4);
    oversized[KEY_SIZE + 4] = '\n';
    snprintf(path, sizeof(path), "%s/oversized", dir);
    testrun(write_text_file(path, oversized, KEY_SIZE + 5));
    testrun(!read_key(path, key));
    for (size_t i = 0; i < sizeof(key); i++) testrun(0 == key[i]);

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_print_path_worm_store(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, "store"));

    const char *key = "test-worm-key";

    ov_value *pkg = ov_value_json_decode(
        "{\"daemon\":\"ov_cc_vocs\","
        "\"messages\":[{\"level\":\"info\",\"message\":\"hello\"}]}");
    testrun(pkg);
    testrun(ov_worm_log(dir, pkg, key));
    pkg = ov_value_free(pkg);

    // valid store with right key
    testrun(print_path(dir, key));

    // wrong key must fail
    testrun(!print_path(dir, "wrong-key"));

    // nonexistent path must fail
    testrun(!print_path("/nonexistent/ov_cc_log_path", key));

    // depth limit must fail cleanly without stack overflow
    testrun(!print_path_depth(dir, key, MAX_DIR_DEPTH + 1));

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();
    testrun_test(test_read_key);
    testrun_test(test_print_path_worm_store);
    return testrun_counter;
}

testrun_run(all_tests);
