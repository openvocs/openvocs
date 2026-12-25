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

#include <ftw.h>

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

/* As root the files of ov_worm are append-only on Linux (FS_APPEND_FL): they
 * are removed by ov_worm_remove_file only, a tree with them was not removed */
static int remove_tree_entry(const char *path, const struct stat *st, int type,
                             struct FTW *ftw) {

    (void)type;
    (void)ftw;
    if (S_ISREG(st->st_mode))
        return ov_worm_remove_file(path) ? 0 : -1;
    return remove(path);
}

static bool remove_tree(const char *path) {

    return 0 == nftw(path, remove_tree_entry, 16, FTW_DEPTH | FTW_PHYS);
}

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
    testrun(RESULT_OK == print_path(dir, key));

    // wrong key must fail
    testrun(RESULT_OTHER_KEY == print_path(dir, "wrong-key"));

    // nonexistent path must fail
    testrun(RESULT_FAILED == print_path("/nonexistent/ov_cc_log_path", key));

    // depth limit must fail cleanly without stack overflow
    testrun(RESULT_FAILED == print_path_depth(dir, key, MAX_DIR_DEPTH + 1));

    testrun(remove_tree(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The exit code of the tool */
static int run_tool(const char *key_file, const char *path) {

    char *argv[] = {"ov_cc_log", "-k", (char *)(intptr_t)key_file,
                    (char *)(intptr_t)path, NULL};
    optind = 1;
    return ov_cc_log_main(4, argv);
}

static bool log_one(const char *dir, const char *key) {

    ov_value *pkg = ov_value_json_decode(
        "{\"daemon\":\"ov_cc_vocs\","
        "\"messages\":[{\"level\":\"info\",\"message\":\"hello\"}]}");
    const bool ok = ov_worm_log(dir, pkg, key);
    ov_value_free(pkg);
    return ok;
}

/* The key was changed: not the same as files which were */
static int test_exit_code(void) {

    char dir[PATH_MAX] = {0};
    char store[PATH_MAX + 20] = {0};
    char one[PATH_MAX + 20] = {0};
    char two[PATH_MAX + 20] = {0};
    char three[PATH_MAX + 20] = {0};
    testrun(make_tmp_dir(dir, "exit"));
    snprintf(store, sizeof(store), "%s/store", dir);
    snprintf(one, sizeof(one), "%s/one", dir);
    snprintf(two, sizeof(two), "%s/two", dir);
    snprintf(three, sizeof(three), "%s/three", dir);
    testrun(write_text_file(one, "key-one\n", 8));
    testrun(write_text_file(two, "key-two\n", 8));
    testrun(write_text_file(three, "key-three\n", 10));
    testrun(0 == mkdir(store, 0700));

    testrun(log_one(store, "key-one"));
    testrun(0 == run_tool(one, store));
    testrun(2 == run_tool(two, store));

    // changed: with each of them, never with the third one
    testrun(log_one(store, "key-two"));
    testrun(2 == run_tool(one, store));
    testrun(2 == run_tool(two, store));
    testrun(2 == run_tool(three, store));
    testrun(1 == run_tool("/nonexistent/key", store));
    testrun(1 == run_tool(one, "/nonexistent/store"));

    // a file which was changed as well: the worst one counts
    char other[PATH_MAX + 20] = {0};
    char file[2 * PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%s/other", dir);
    testrun(0 == mkdir(other, 0700));
    testrun(log_one(other, "key-one"));
    testrun(log_one(other, "key-one"));
    testrun(log_one(other, "key-one"));

    struct dirent **list = NULL;
    int count = scandir(other, &list, visible, alphasort);
    testrun(0 < count);
    snprintf(file, sizeof(file), "%s/%s", other, list[0]->d_name);
    for (int i = 0; i < count; i++) free(list[i]);
    free(list);

    // (append-only as root on Linux: written anew)
    FILE *in = fopen(file, "rb");
    testrun(in);
    char text[4096] = {0};
    const size_t size = fread(text, 1, sizeof(text), in);
    testrun(0 == fclose(in));
    testrun((100 < size) && (sizeof(text) > size));
    text[size / 2] ^= 1;
    testrun(ov_worm_remove_file(file));
    testrun(write_text_file(file, text, size));

    testrun(1 == run_tool(one, other));
    testrun(1 == run_tool(one, dir));

    testrun(remove_tree(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int all_tests(void) {

    testrun_init();
    testrun_test(test_read_key);
    testrun_test(test_print_path_worm_store);
    testrun_test(test_exit_code);
    return testrun_counter;
}

testrun_run(all_tests);
