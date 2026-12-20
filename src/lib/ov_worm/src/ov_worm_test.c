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
        @file           ov_worm_test.c
        @author         Töpfer, Markus

        @date           2026-12-01

        Unit tests for ov_worm (authenticated, hash-chained WORM audit log).

        ------------------------------------------------------------------------
*/
#include "ov_worm.c"
#include <ov_test/testrun.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/resource.h>
#include <sys/time.h>

/*----------------------------------------------------------------------------*/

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
        (void)ov_worm_remove_file(path);
        (void)unlink(path);
    }
}

/*----------------------------------------------------------------------------*/

static bool make_temp_dir(char out[PATH_MAX], const char *tag) {

    int n = snprintf(out, PATH_MAX, "/tmp/ov_worm_%s_XXXXXX", tag);
    if (n <= 0 || (size_t)n >= PATH_MAX)
        return false;

    return NULL != mkdtemp(out);
}

/*----------------------------------------------------------------------------*/

static bool read_raw_file(const char *path, uint8_t **out, size_t *len) {

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st;
    if (0 != fstat(fd, &st) || st.st_size < 0) {
        close(fd);
        return false;
    }

    size_t sz = (size_t)st.st_size;
    uint8_t *buf = malloc(sz ? sz : 1);
    if (!buf) {
        close(fd);
        return false;
    }

    bool ok = (sz == 0) || read_all(fd, buf, sz);
    close(fd);

    if (!ok) {
        free(buf);
        return false;
    }

    *out = buf;
    *len = sz;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool write_raw_file(const char *path, const uint8_t *buf, size_t len) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;

    bool ok = (len == 0) || write_all(fd, buf, len);
    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

static size_t count_lines(const uint8_t *buf, size_t len) {

    size_t lines = 0;
    for (size_t i = 0; i < len; i++) {
        if (buf[i] == '\n')
            lines++;
    }
    return lines;
}

/*----------------------------------------------------------------------------*/

static int test_parameter_validation(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "params"));

    ov_value *v = ov_value_string("hello");
    testrun(NULL != v);

    /* ov_worm_log rejects NULL / empty args */
    testrun(!ov_worm_log(NULL, v, "secret"));
    testrun(!ov_worm_log("", v, "secret"));
    testrun(!ov_worm_log(dir, NULL, "secret"));
    testrun(!ov_worm_log(dir, v, NULL));
    testrun(!ov_worm_log(dir, v, ""));

    /* ov_worm_write rejects NULL / empty args */
    testrun(!ov_worm_write(NULL, "msg", "secret"));
    testrun(!ov_worm_write("", "msg", "secret"));
    testrun(!ov_worm_write(dir, NULL, "secret"));
    testrun(!ov_worm_write(dir, "msg", NULL));
    testrun(!ov_worm_write(dir, "msg", ""));

    /* ov_worm_read / ov_worm_read_file reject NULL / empty / bad date */
    uint8_t *buf = NULL;
    size_t bytes = 0;
    ov_time bad_month = {.year = 2026, .month = 13, .day = 1};
    ov_time bad_day = {.year = 2026, .month = 1, .day = 0};

    testrun(!ov_worm_read(NULL, (ov_time){0}, &buf, &bytes, "secret"));
    testrun(!ov_worm_read("", (ov_time){0}, &buf, &bytes, "secret"));
    testrun(!ov_worm_read(dir, (ov_time){0}, NULL, &bytes, "secret"));
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, NULL, "secret"));
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, NULL));
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, ""));
    testrun(!ov_worm_read(dir, bad_month, &buf, &bytes, "secret"));
    testrun(!ov_worm_read(dir, bad_day, &buf, &bytes, "secret"));
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, "secret"));

    testrun(!ov_worm_read_file(NULL, &buf, &bytes, "secret"));
    testrun(!ov_worm_read_file("", &buf, &bytes, "secret"));
    testrun(!ov_worm_read_file("/nonexistent_ov_worm_file", &buf, &bytes,
                               "secret"));
    testrun(!ov_worm_read_file(dir, &buf, &bytes, "secret")); /* directory */

    /* ov_worm_remove_file & ov_worm_purge_old_logs */
    testrun(!ov_worm_remove_file(NULL));
    testrun(!ov_worm_remove_file(""));
    testrun(!ov_worm_remove_file("/nonexistent_ov_worm_file"));

    testrun(!ov_worm_purge_old_logs(NULL, 1));
    testrun(!ov_worm_purge_old_logs("", 1));
    testrun(!ov_worm_purge_old_logs(dir, -1));
    testrun(!ov_worm_purge_old_logs("/nonexistent_ov_worm_dir", 1));

    ov_value_free(v);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_write_and_read_roundtrip(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "rt"));

    /* Short key (1 byte) must work safely with no buffer over-read */
    const char *key = "k";

    testrun(ov_worm_write(dir, "first audit message", key));

    ov_value *obj = ov_value_object();
    testrun(NULL != obj);
    testrun(ov_value_object_set(obj, "user", ov_value_string("alice")));
    testrun(ov_value_object_set(obj, "code", ov_value_number(42)));
    testrun(ov_worm_log(dir, obj, key));
    ov_value_free(obj);

    /* CREATE mode via ov_worm_read with default today's UTC date */
    uint8_t *buf = NULL;
    size_t bytes = 0;
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(NULL != buf);
    testrun(bytes > 0);
    testrun(buf[bytes] == '\0');
    testrun(2 == count_lines(buf, bytes));

    /* Parse both lines and verify fields & genesis hash on first entry */
    char *line1 = (char *)buf;
    char *nl1 = strchr(line1, '\n');
    testrun(NULL != nl1);
    *nl1 = '\0';

    char *line2 = nl1 + 1;
    char *nl2 = strchr(line2, '\n');
    testrun(NULL != nl2);
    *nl2 = '\0';

    ov_value *v1 = ov_value_json_decode(line1);
    ov_value *v2 = ov_value_json_decode(line2);
    testrun(NULL != v1);
    testrun(NULL != v2);

    const char *h1 = ov_value_get_string(ov_value_object_get(v1, "hash"));
    const char *h2 = ov_value_get_string(ov_value_object_get(v2, "hash"));
    testrun(NULL != h1 && 0 == strcmp(h1, OV_WORM_GENESIS_HASH));
    testrun(NULL != h2 && is_valid_hex_hash(h2, strlen(h2)));
    testrun(0 != strcmp(h2, OV_WORM_GENESIS_HASH));

    ov_value *d1 = ov_value_object_get(v1, "data");
    testrun(NULL != d1);
    testrun(0 == strcmp("first audit message",
                        ov_value_get_string(
                            ov_value_object_get(d1, "message"))));

    ov_value *d2 = ov_value_object_get(v2, "data");
    testrun(NULL != d2);
    testrun(0 == strcmp("alice",
                        ov_value_get_string(ov_value_object_get(d2, "user"))));

    ov_value_free(v1);
    ov_value_free(v2);

    /* FILL mode: too-small buffer fails; sufficient buffer succeeds */
    uint8_t small[8] = {0};
    uint8_t *small_ptr = small;
    size_t small_cap = sizeof(small);
    testrun(!ov_worm_read(dir, (ov_time){0}, &small_ptr, &small_cap, key));

    size_t big_cap = bytes + 16;
    uint8_t *big = calloc(1, big_cap);
    testrun(NULL != big);
    uint8_t *big_ptr = big;
    size_t big_len = big_cap;
    ov_time today = ov_timestamp_create();
    testrun(ov_worm_read(dir, today, &big_ptr, &big_len, key));
    testrun(big_ptr == big);
    testrun(big_len == bytes);
    testrun(big[big_len] == '\0');

    free(big);
    free(buf);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_random_nonce_and_wrong_key(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "nonce"));

    const char *key = "very-strong-audit-secret-key-0123456789";

    testrun(ov_worm_write(dir, "identical message", key));
    testrun(ov_worm_write(dir, "identical message", key));

    char log_path[PATH_MAX] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), log_path,
                                sizeof(log_path)));

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    testrun(read_raw_file(log_path, &raw, &raw_len));
    testrun(raw_len > 2 * OV_WORM_HEADER_LEN);

    /* Inspect first two framed records: nonces must differ */
    uint32_t ct1 = read_be32(raw + OV_WORM_MAGIC_LEN);
    size_t f1_len = OV_WORM_HEADER_LEN + (size_t)ct1;
    testrun(f1_len + OV_WORM_HEADER_LEN < raw_len);

    const uint8_t *nonce1 = raw + OV_WORM_AAD_LEN;
    const uint8_t *nonce2 = raw + f1_len + OV_WORM_AAD_LEN;
    testrun(0 != memcmp(nonce1, nonce2, OV_WORM_NONCE_LEN));

    free(raw);

    /* Wrong key must fail closed */
    uint8_t *buf = NULL;
    size_t bytes = 0;
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, "wrong-key"));
    testrun(NULL == buf);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_tampering_and_chain_integrity(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "tamper"));

    const char *key = "chain-secret-key";
    testrun(ov_worm_write(dir, "entry-0", key));
    testrun(ov_worm_write(dir, "entry-1", key));
    testrun(ov_worm_write(dir, "entry-2", key));

    char log_path[PATH_MAX] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), log_path,
                                sizeof(log_path)));

    uint8_t *orig = NULL;
    size_t orig_len = 0;
    testrun(read_raw_file(log_path, &orig, &orig_len));

    /* Locate the 3 frames */
    size_t off0 = 0;
    size_t len0 = OV_WORM_HEADER_LEN + read_be32(orig + off0 + OV_WORM_MAGIC_LEN);
    size_t off1 = off0 + len0;
    size_t len1 = OV_WORM_HEADER_LEN + read_be32(orig + off1 + OV_WORM_MAGIC_LEN);
    size_t off2 = off1 + len1;
    size_t len2 = OV_WORM_HEADER_LEN + read_be32(orig + off2 + OV_WORM_MAGIC_LEN);
    testrun(off2 + len2 == orig_len);

    char tmp_path[PATH_MAX] = {0};
    testrun(snprintf(tmp_path, sizeof(tmp_path), "%s/tampered.log", dir) > 0);

    uint8_t *buf = NULL;
    size_t bytes = 0;

    /* 1. Bit flip in magic, len, nonce, tag, ciphertext */
    size_t flip_offsets[] = {0, 7, OV_WORM_AAD_LEN, OV_WORM_AAD_LEN + OV_WORM_NONCE_LEN,
                             OV_WORM_HEADER_LEN, orig_len - 1};
    uint8_t *mod = malloc(orig_len + 1);
    testrun(NULL != mod);

    for (size_t i = 0; i < sizeof(flip_offsets) / sizeof(flip_offsets[0]); i++) {
        memcpy(mod, orig, orig_len);
        mod[flip_offsets[i]] ^= 0x01U;
        testrun(write_raw_file(tmp_path, mod, orig_len));
        buf = NULL;
        bytes = 0;
        testrun(!ov_worm_read_file(tmp_path, &buf, &bytes, key));
        testrun(NULL == buf);
    }

    /* 2. Truncated file */
    testrun(write_raw_file(tmp_path, orig, orig_len - 1));
    testrun(!ov_worm_read_file(tmp_path, &buf, &bytes, key));
    testrun(NULL == buf);

    /* 3. Trailing garbage */
    memcpy(mod, orig, orig_len);
    mod[orig_len] = 0xAA;
    testrun(write_raw_file(tmp_path, mod, orig_len + 1));
    testrun(!ov_worm_read_file(tmp_path, &buf, &bytes, key));
    testrun(NULL == buf);

    /* 4. Record deletion: [R0, R2] — individual GCM tags valid, chain broken! */
    memcpy(mod, orig + off0, len0);
    memcpy(mod + len0, orig + off2, len2);
    testrun(write_raw_file(tmp_path, mod, len0 + len2));
    testrun(!ov_worm_read_file(tmp_path, &buf, &bytes, key));
    testrun(NULL == buf);

    /* 5. Record reordering: [R1, R0] — individual GCM tags valid, chain broken! */
    memcpy(mod, orig + off1, len1);
    memcpy(mod + len1, orig + off0, len0);
    testrun(write_raw_file(tmp_path, mod, len1 + len0));
    testrun(!ov_worm_read_file(tmp_path, &buf, &bytes, key));
    testrun(NULL == buf);

    /* 6. Record duplication: [R0, R0] — chain broken! */
    memcpy(mod, orig + off0, len0);
    memcpy(mod + len0, orig + off0, len0);
    testrun(write_raw_file(tmp_path, mod, len0 + len0));
    testrun(!ov_worm_read_file(tmp_path, &buf, &bytes, key));
    testrun(NULL == buf);

    /* 7. Corrupted .enc chain file refuses new writes */
    char enc_path[PATH_MAX] = {0};
    testrun(snprintf(enc_path, sizeof(enc_path), "%s/.enc", dir) > 0);
    testrun(write_raw_file(enc_path, (const uint8_t *)"not-a-valid-hash", 16));
    testrun(!ov_worm_write(dir, "must-fail", key));

    free(mod);
    free(orig);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_empty_file_and_symlink_rejection(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "sym"));

    const char *key = "sym-key";
    char empty_path[PATH_MAX] = {0};
    testrun(snprintf(empty_path, sizeof(empty_path), "%s/empty.log", dir) > 0);
    testrun(write_raw_file(empty_path, NULL, 0));

    uint8_t *buf = NULL;
    size_t bytes = 99;
    testrun(ov_worm_read_file(empty_path, &buf, &bytes, key));
    testrun(NULL != buf);
    testrun(0 == bytes);
    testrun('\0' == buf[0]);
    free(buf);

    /* Symlink must be refused by O_NOFOLLOW */
    testrun(ov_worm_write(dir, "real entry", key));
    char log_path[PATH_MAX] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), log_path,
                                sizeof(log_path)));

    char link_path[PATH_MAX] = {0};
    testrun(snprintf(link_path, sizeof(link_path), "%s/link.log", dir) > 0);
    testrun(0 == symlink(log_path, link_path));

    buf = NULL;
    bytes = 0;
    testrun(!ov_worm_read_file(link_path, &buf, &bytes, key));
    testrun(NULL == buf);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_remove_and_purge_old_logs(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "purge"));

    char old_log[PATH_MAX] = {0};
    char new_log[PATH_MAX] = {0};
    char bak_log[PATH_MAX] = {0};
    char other_log[PATH_MAX] = {0};
    char sym_log[PATH_MAX] = {0};

    testrun(snprintf(old_log, sizeof(old_log), "%s/audit_2020-01-01.log", dir) > 0);
    testrun(snprintf(new_log, sizeof(new_log), "%s/audit_2026-12-12.log", dir) > 0);
    testrun(snprintf(bak_log, sizeof(bak_log), "%s/audit_2020-01-01.log.bak", dir) > 0);
    testrun(snprintf(other_log, sizeof(other_log), "%s/other.log", dir) > 0);
    testrun(snprintf(sym_log, sizeof(sym_log), "%s/audit_2020-01-02.log", dir) > 0);

    testrun(write_raw_file(old_log, (const uint8_t *)"old", 3));
    testrun(write_raw_file(new_log, (const uint8_t *)"new", 3));
    testrun(write_raw_file(bak_log, (const uint8_t *)"bak", 3));
    testrun(write_raw_file(other_log, (const uint8_t *)"other", 5));
    testrun(0 == symlink(other_log, sym_log));

    /* Set mtime of old_log, bak_log, other_log to 10 days ago */
    time_t old_time = time(NULL) - (10 * 86400);
    struct timeval tv[2] = {{.tv_sec = old_time, .tv_usec = 0},
                            {.tv_sec = old_time, .tv_usec = 0}};
    testrun(0 == utimes(old_log, tv));
    testrun(0 == utimes(bak_log, tv));
    testrun(0 == utimes(other_log, tv));

    testrun(ov_worm_purge_old_logs(dir, 5));

    /* Only old_log should be removed */
    struct stat st;
    testrun(0 != lstat(old_log, &st));
    testrun(0 == lstat(new_log, &st));
    testrun(0 == lstat(bak_log, &st));
    testrun(0 == lstat(other_log, &st));
    testrun(0 == lstat(sym_log, &st));

    /* Direct ov_worm_remove_file */
    testrun(ov_worm_remove_file(new_log));
    testrun(0 != lstat(new_log, &st));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct thread_writer_arg {
    const char *dir;
    const char *key;
    int id;
    int count;
    bool ok;
};

static void *thread_writer_fn(void *userdata) {

    struct thread_writer_arg *arg = userdata;
    arg->ok = true;

    for (int i = 0; i < arg->count; i++) {
        char msg[64] = {0};
        snprintf(msg, sizeof(msg), "worker-%d-msg-%d", arg->id, i);
        if (!ov_worm_write(arg->dir, msg, arg->key)) {
            arg->ok = false;
            return NULL;
        }
    }
    return NULL;
}

static int test_concurrent_threads(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "mt"));

    const char *key = "concurrent-secret";
    enum { nthreads = 4, per_thread = 15 };

    pthread_t threads[nthreads];
    struct thread_writer_arg args[nthreads];

    int started = 0;

    for (int i = 0; i < nthreads; i++) {
        args[i] = (struct thread_writer_arg){
            .dir = dir,
            .key = key,
            .id = i,
            .count = per_thread,
            .ok = false,
        };
        if (0 != pthread_create(&threads[i], NULL, thread_writer_fn, &args[i]))
            break;
        started++;
    }

    // all of them, before a check returns: they use the stack of this test
    for (int i = 0; i < started; i++)
        testrun(0 == pthread_join(threads[i], NULL));

    testrun(nthreads == started);
    for (int i = 0; i < nthreads; i++)
        testrun(args[i].ok);

    /* Reading verifies ALL 60 GCM tags AND the complete 60-entry SHA-256 chain */
    uint8_t *buf = NULL;
    size_t bytes = 0;
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(NULL != buf);
    testrun((size_t)(nthreads * per_thread) == count_lines(buf, bytes));

    free(buf);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The process ended between the record and the chain: the next write goes on */
static int test_interrupted_write(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "crash"));

    const char *key = "crash-secret";
    char log_path[PATH_MAX] = {0};
    char enc_path[PATH_MAX + 10] = {0};
    char intent_path[PATH_MAX + 10] = {0};
    snprintf(enc_path, sizeof(enc_path), "%s/.enc", dir);
    snprintf(intent_path, sizeof(intent_path), "%s/.intent", dir);
    testrun(format_log_filename(dir, ov_timestamp_create(), log_path,
                                sizeof(log_path)));

    uint8_t *buf = NULL;
    size_t bytes = 0;

    // the very first one: no chain at all, the record complete or cut
    for (size_t cut = 0; cut < 2; cut++) {

        testrun(ov_worm_write(dir, "first", key));
        testrun(0 == unlink(enc_path));

        struct stat st = {0};
        testrun(0 == stat(log_path, &st));
        if (cut) testrun(0 == truncate(log_path, st.st_size - 1));

        testrun(ov_worm_write(dir, "second", key));
        testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
        testrun((cut ? 1 : 2) == count_lines(buf, bytes));
        testrun(strstr((char *)buf, "second"));
        free(buf);
        buf = NULL;

        testrun(0 == unlink(log_path));
        testrun(0 == unlink(enc_path));
        testrun(0 == unlink(intent_path));
    }

    testrun(ov_worm_write(dir, "entry", key));

    uint8_t *enc = NULL;
    size_t enc_len = 0;
    struct stat before = {0};
    struct stat after = {0};
    size_t lines = 1;

    // ends anywhere within the record, at its begin and its end
    for (int i = 0; i < 5; i++) {

        testrun(read_raw_file(enc_path, &enc, &enc_len));
        testrun(0 == stat(log_path, &before));
        testrun(ov_worm_write(dir, "lost", key));
        testrun(0 == stat(log_path, &after));

        off_t length = after.st_size - before.st_size;
        testrun(0 == truncate(log_path, before.st_size + i * length / 4));
        testrun(write_raw_file(enc_path, enc, enc_len));
        free(enc);
        enc = NULL;

        // what was confirmed is read before the next write, too
        testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
        testrun(lines + ((4 == i) ? 1 : 0) == count_lines(buf, bytes));
        free(buf);
        buf = NULL;

        testrun(ov_worm_write(dir, "next", key));
        lines += (4 == i) ? 2 : 1;

        testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
        testrun(lines == count_lines(buf, bytes));
        free(buf);
        buf = NULL;
    }

    // as long as announced, but something else (blocks not on disk yet)
    testrun(read_raw_file(enc_path, &enc, &enc_len));
    testrun(0 == stat(log_path, &before));
    testrun(ov_worm_write(dir, "lost", key));
    testrun(0 == stat(log_path, &after));
    testrun(0 == truncate(log_path, before.st_size));
    testrun(0 == truncate(log_path, after.st_size));
    testrun(write_raw_file(enc_path, enc, enc_len));
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(lines == count_lines(buf, bytes));
    free(buf);
    buf = NULL;
    testrun(ov_worm_write(dir, "next", key));
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(lines + 1 == count_lines(buf, bytes));
    free(buf);
    buf = NULL;

    // written by somebody else in between: nothing is removed
    testrun(write_raw_file(enc_path, enc, enc_len));
    free(enc);
    FILE *file = fopen(log_path, "a");
    testrun(file);
    testrun(0 <= fputs("more", file));
    testrun(0 == fclose(file));
    testrun(0 == stat(log_path, &before));
    testrun(!ov_worm_write(dir, "refused", key));
    testrun(0 == stat(log_path, &after));
    testrun(before.st_size == after.st_size);
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));

    // an intent which cannot be read
    const char *wrong[] = {"", "x", "x audit_2026-12-13.log 0 1",
                           OV_WORM_GENESIS_HASH " ../../some/file 0 1",
                           OV_WORM_GENESIS_HASH " audit_2026-12-13.log 0 0"};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        testrun(write_raw_file(intent_path, (const uint8_t *)wrong[i],
                               strlen(wrong[i])));
        testrun(!ov_worm_write(dir, "refused", key));
    }

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool is_readable(const char *file, const char *key, size_t records) {

    uint8_t *buf = NULL;
    size_t bytes = 0;

    bool ok = ov_worm_read_file(file, &buf, &bytes, key) &&
              (records == count_lines(buf, bytes));
    free(buf);
    return ok;
}

/* Records cut off are noticed, as whole ones are valid for themselves */
/* A record which cannot be read again is refused, not the file later */
static int check_unreadable_record(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "unreadable"));

    const char *key = "secret";
    testrun(ov_worm_write(dir, "good", key));

    ov_value *nested = ov_value_array();
    for (size_t i = 0; i < 130; i++) {
        ov_value *outer = ov_value_array();
        testrun(ov_value_array_push(outer, nested));
        nested = outer;
    }
    testrun(!ov_worm_log(dir, nested, key));
    nested = ov_value_free(nested);

    ov_value *nul = ov_value_string_len("a\0b", 3);
    testrun(!ov_worm_log(dir, nul, key));
    nul = ov_value_free(nul);

    testrun(ov_worm_write(dir, "next", key));

    uint8_t *buf = NULL;
    size_t bytes = 0;
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(2 == count_lines(buf, bytes));
    free(buf);
    buf = NULL;

    /* An interrupted write, and the file is shorter than it was before: this
     * is no interrupted write alone */

    char log_path[PATH_MAX] = {0};
    char enc_path[PATH_MAX + 10] = {0};
    snprintf(enc_path, sizeof(enc_path), "%s/.enc", dir);
    testrun(format_log_filename(dir, ov_timestamp_create(), log_path,
                                sizeof(log_path)));

    uint8_t *enc = NULL;
    size_t enc_len = 0;
    testrun(read_raw_file(enc_path, &enc, &enc_len));
    testrun(ov_worm_write(dir, "lost", key));
    testrun(write_raw_file(enc_path, enc, enc_len));
    free(enc);

    testrun(0 == truncate(log_path, 0));
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    free(buf);
    errno = 0;
    testrun(!ov_worm_write(dir, "refused", key));
    testrun(EBADMSG == errno);

    char cmd[PATH_MAX + 20] = {0};
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    testrun(0 == system(cmd));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_cut_off(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "cut"));

    const char *key = "cut-secret";
    char file[PATH_MAX] = {0};
    char intent_path[PATH_MAX + 10] = {0};
    off_t size[4] = {0};

    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));
    snprintf(intent_path, sizeof(intent_path), "%s/.intent", dir);

    for (size_t i = 1; i < 4; i++) {
        struct stat st = {0};
        testrun(ov_worm_write(dir, "record", key));
        testrun(0 == stat(file, &st));
        size[i] = st.st_size;
        testrun(is_readable(file, key, i));
    }

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    testrun(read_raw_file(file, &raw, &raw_len));

    for (size_t i = 0; i < 3; i++) {
        testrun(0 == truncate(file, size[i]));
        testrun(!is_readable(file, key, i));
    }

    // as it was, and a copy of it alone
    testrun(write_raw_file(file, raw, raw_len));
    testrun(is_readable(file, key, 3));
    testrun(0 == unlink(intent_path));
    testrun(is_readable(file, key, 3));
    free(raw);

    // nothing is written behind a gap, whatever is missing
    testrun(ov_worm_write(dir, "record", key));
    struct stat whole = {0};
    testrun(0 == stat(file, &whole));
    testrun(read_raw_file(file, &raw, &raw_len));

    const off_t cuts[] = {0, size[1], size[3], whole.st_size - 1};

    for (size_t i = 0; i < 4; i++) {

        struct stat now = {0};
        testrun(0 == truncate(file, cuts[i]));
        errno = 0;
        testrun(!ov_worm_write(dir, "refused", key));
        testrun(EBADMSG == errno);
        testrun(0 == stat(file, &now));
        testrun(cuts[i] == now.st_size);
        testrun(write_raw_file(file, raw, raw_len));
    }

    free(raw);
    testrun(ov_worm_write(dir, "record", key));

    // deleted as a whole, as old files are: the next one is written
    testrun(0 == unlink(file));
    testrun(ov_worm_write(dir, "record", key));

    // damaged for good, or an error which may be gone next time
    testrun(write_raw_file(intent_path, (const uint8_t *)"x", 1));
    errno = 0;
    testrun(!ov_worm_write(dir, "refused", key));
    testrun(EBADMSG == errno);

    testrun(0 == unlink(intent_path));
    testrun(0 == mkdir(intent_path, 0700));
    errno = EBADMSG;
    testrun(!ov_worm_write(file, "no directory", key));
    testrun(EBADMSG != errno);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct reader_arg {

    const char *dir;
    const char *key;
    atomic_bool stop;
    size_t failed;
    size_t count;
};

static void *thread_reader_fn(void *userdata) {

    struct reader_arg *arg = userdata;

    while (!arg->stop) {

        uint8_t *buf = NULL;
        size_t bytes = 0;
        if (!ov_worm_read(arg->dir, (ov_time){0}, &buf, &bytes, arg->key))
            arg->failed++;
        arg->count++;
        free(buf);
    }

    return NULL;
}

/* A record which is appended right now is not read in part */
/* A file never gets larger than what can be read */
static int test_next_file(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "parts"));

    const char *key = "parts-secret";
    char first[PATH_MAX] = {0};
    char file[PATH_MAX + 10] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), first,
                                sizeof(first)));

    // two records for each file
    testrun(ov_worm_write(dir, "0", key));
    struct stat st = {0};
    testrun(0 == stat(first, &st));
    g_max_file_len = 2 * (uint64_t)st.st_size;

    for (size_t i = 1; i < 5; i++) {
        char text[10] = {0};
        snprintf(text, sizeof(text), "%zu", i);
        testrun(ov_worm_write(dir, text, key));
    }

    const struct {
        const char *end;
        size_t records;
    } files[] = {{"", 2}, {".001", 2}, {".002", 1}};

    for (size_t i = 0; i < 3; i++) {

        uint8_t *buf = NULL;
        size_t bytes = 0;

        snprintf(file, sizeof(file), "%s%s", first, files[i].end);
        testrun(ov_worm_read_file(file, &buf, &bytes, key));
        testrun(files[i].records == count_lines(buf, bytes));
        free(buf);
    }

    snprintf(file, sizeof(file), "%s.003", first);
    testrun(0 != access(file, F_OK));

    // larger than a file may be: one of its own
    g_max_file_len = 1;
    testrun(ov_worm_write(dir, "5", key));
    testrun(0 == access(file, F_OK));
    g_max_file_len = OV_WORM_MAX_FILE_LEN;

    testrun(is_daily_log_filename("audit_2026-12-13.log.001"));
    testrun(!is_daily_log_filename("audit_2026-12-13.log.00x"));
    testrun(!is_daily_log_filename("audit_2026-12-13.log_001"));
    testrun(!is_daily_log_filename("audit_2026-12-13.log.01"));

    // all of them are removed
    for (size_t i = 0; i < 4; i++) {
        if (i)
            snprintf(file, sizeof(file), "%s.%03zu", first, i);
        else
            snprintf(file, sizeof(file), "%s", first);
        struct timeval times[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
        testrun(0 == utimes(file, times));
    }

    testrun(ov_worm_purge_old_logs(dir, 1));
    testrun(0 != access(first, F_OK));
    testrun(0 != access(file, F_OK));

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The file of today was deleted, and the next write fails before its intent is
 * stored (the disk is full): it left an empty file, which was "damaged" with
 * the intent of the former record, and refused from then on */
static int test_failed_first_write(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "first"));

    const char *key = "first-secret";
    char file[PATH_MAX] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));

    testrun(ov_worm_write(dir, "0", key));
    testrun(0 == unlink(file));

    struct rlimit old = {0};
    testrun(0 == getrlimit(RLIMIT_FSIZE, &old));
    struct rlimit full = {.rlim_cur = 0, .rlim_max = old.rlim_max};
    void (*handler)(int) = signal(SIGXFSZ, SIG_IGN);
    testrun(0 == setrlimit(RLIMIT_FSIZE, &full));
    bool written = ov_worm_write(dir, "1", key);
    testrun(0 == setrlimit(RLIMIT_FSIZE, &old));
    signal(SIGXFSZ, handler);

    testrun(!written);
    testrun(0 != access(file, F_OK));

    // space again
    testrun(ov_worm_write(dir, "2", key));

    uint8_t *buf = NULL;
    size_t bytes = 0;
    testrun(ov_worm_read_file(file, &buf, &bytes, key));
    testrun(1 == count_lines(buf, bytes));
    free(buf);

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Each file is a chain of its own: nothing is appended to a former one */
static int test_next_file_is_not_left(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "chain"));

    const char *key = "chain-secret";
    char first[PATH_MAX] = {0};
    char file[PATH_MAX + 10] = {0};
    char large[600] = {0};
    memset(large, 'x', sizeof(large) - 1);

    testrun(format_log_filename(dir, ov_timestamp_create(), first,
                                sizeof(first)));

    testrun(ov_worm_write(dir, "0", key));
    struct stat st = {0};
    testrun(0 == stat(first, &st));

    // a large one does not fit, but a small one still would
    g_max_file_len = 3 * (uint64_t)st.st_size;
    testrun(ov_worm_write(dir, "1", key));
    testrun(ov_worm_write(dir, large, key));
    testrun(ov_worm_write(dir, "2", key));
    g_max_file_len = OV_WORM_MAX_FILE_LEN;
    testrun(ov_worm_write(dir, "3", key));

    testrun(is_readable(first, key, 2));
    snprintf(file, sizeof(file), "%s.001", first);
    testrun(is_readable(file, key, 1));
    snprintf(file, sizeof(file), "%s.002", first);
    testrun(is_readable(file, key, 2));

    /* The first files may be removed (ov_worm_purge_old_logs, or the limit of
     * their size): the last one is continued */
    testrun(ov_worm_remove_file(first));
    testrun(ov_worm_write(dir, "4", key));
    testrun(0 != access(first, F_OK));
    testrun(is_readable(file, key, 3));

    /* The clock: to another day, and back */

    char path[PATH_MAX] = {0};
    const char *name = strrchr(file, '/') + 1;
    ov_time day = {.year = 2020, .month = 1, .day = 2};

    testrun(select_log_file(dir, day, 10, name, 0, NULL, 0, path,
                            sizeof(path)));
    testrun(0 == strcmp("audit_2020-01-02.log", strrchr(path, '/') + 1));

    testrun(select_log_file(dir, ov_timestamp_create(), 10,
                            "audit_2020-01-02.log", 0, NULL, 0, path,
                            sizeof(path)));
    testrun(0 == strcmp(".003", path + strlen(first)));

    // not known, a store of a former version: the last one
    testrun(select_log_file(dir, ov_timestamp_create(), 10, "", 0, NULL, 0,
                            path, sizeof(path)));
    testrun(0 == strcmp(file, path));

    testrun(ov_dir_tree_remove(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_read_while_writing(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "rw"));

    struct reader_arg arg = {.dir = dir, .key = "some-key"};
    testrun(ov_worm_write(dir, "begin", arg.key));

    pthread_t thread;
    testrun(0 == pthread_create(&thread, NULL, thread_reader_fn, &arg));

    // (checked once the thread ended: it uses the stack of this test)
    bool written = true;
    for (int i = 0; written && (i < 30); i++)
        written = ov_worm_write(dir, "some entry", arg.key);

    arg.stop = true;
    testrun(0 == pthread_join(thread, NULL));
    testrun(written);
    testrun(0 < arg.count);
    testrun(0 == arg.failed);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A log written before the key was derived with PBKDF2: still read, and
 * continued with records of the version written now */
static int test_key_derivation_versions(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "kdf"));

    const char *key = "password";

    char file[PATH_MAX] = {0};
    testrun(
        format_log_filename(dir, ov_timestamp_create(), file, sizeof(file)));

    const char *old =
        "{\"data\":{\"message\":\"old\"},\"hash\":\"" OV_WORM_GENESIS_HASH
        "\"}\n";

    uint8_t key_v1[OV_WORM_KEY_LEN] = {0};
    testrun(derive_key_v1(key, key_v1));

    uint8_t *frame = NULL;
    size_t frame_len = 0;
    testrun(encrypt_record((const uint8_t *)old, strlen(old), key_v1, NULL, 0,
                           &frame, &frame_len));
    testrun(OV_WORM_HEADER_LEN_V1 + strlen(old) == frame_len);
    testrun(OV_WORM_VERSION_1 == frame[OV_WORM_MAGIC_LEN - 1]);
    testrun(write_raw_file(file, frame, frame_len));

    uint8_t hash[OV_WORM_SHA256_LEN] = {0};
    char hex[OV_WORM_HEX_HASH_LEN + 1] = {0};
    testrun(compute_sha256(frame, frame_len, hash));
    hash_to_hex(hash, hex);
    testrun(persist_atomic(dir, ".enc", hex, true));
    free(frame);

    testrun(is_readable(file, key, 1));

    // continued: the old record and the new one, in one chain

    testrun(ov_worm_write(dir, "new", key));
    testrun(ov_worm_write(dir, "newer", key));
    testrun(is_readable(file, key, 3));
    testrun(!is_readable(file, "Password", 3));

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    testrun(read_raw_file(file, &raw, &raw_len));

    const uint8_t *second = raw + OV_WORM_HEADER_LEN_V1 + strlen(old);
    const uint8_t *third =
        second + OV_WORM_HEADER_LEN + read_be32(second + OV_WORM_MAGIC_LEN);

    testrun(OV_WORM_VERSION == second[OV_WORM_MAGIC_LEN - 1]);
    testrun(OV_WORM_KDF_ITERATIONS == read_be32(second + OV_WORM_AAD_LEN_V1));

    // the salt of the process, the same for each record

    uint8_t salt[OV_WORM_SALT_LEN] = {0};
    testrun(salt_get(salt));

    size_t salt_at = OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE;
    testrun(0 == memcmp(salt, second + salt_at, OV_WORM_SALT_LEN));
    testrun(0 == memcmp(salt, third + salt_at, OV_WORM_SALT_LEN));

    // the key is no plain hash of the key any more

    size_t ct_len = read_be32(second + OV_WORM_MAGIC_LEN);
    uint8_t *plain = calloc(1, ct_len + 1);
    testrun(plain);
    testrun(!decrypt_record(second, OV_WORM_AAD_LEN, ct_len, key_v1, plain));

    uint8_t key_v2[OV_WORM_KEY_LEN] = {0};
    testrun(1 == PKCS5_PBKDF2_HMAC(key, (int)strlen(key), salt,
                                   OV_WORM_SALT_LEN, OV_WORM_KDF_ITERATIONS,
                                   EVP_sha256(), OV_WORM_KEY_LEN, key_v2));
    testrun(decrypt_record(second, OV_WORM_AAD_LEN, ct_len, key_v2, plain));
    testrun(NULL != strstr((char *)plain, "\"new\""));
    free(plain);
    free(raw);

    // another process has another salt, the records before stay readable

    g_salt_set = false;
    testrun(ov_worm_write(dir, "after", key));
    uint8_t other[OV_WORM_SALT_LEN] = {0};
    testrun(salt_get(other));
    testrun(0 != memcmp(salt, other, OV_WORM_SALT_LEN));
    testrun(is_readable(file, key, 4));

    // fewer iterations, as a record may name

    g_kdf_iterations = 1000;
    testrun(ov_worm_write(dir, "fast", key));
    g_kdf_iterations = OV_WORM_KDF_ITERATIONS;
    testrun(is_readable(file, key, 5));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Keys derived and kept */
static size_t keys_derived(void) {

    size_t count = 0;
    for (size_t i = 0; i < KDF_CACHE_SIZE; i++)
        if (g_kdf_cache[i].used)
            ++count;
    return count;
}

/* One key for all directories: as the control, with a store for each client */
static int test_key_is_derived_once(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "once"));

    const char *key = "once";

    testrun(!ov_worm_prepare(NULL));
    testrun(!ov_worm_prepare(""));

    memset(g_kdf_cache, 0, sizeof(g_kdf_cache));
    testrun(ov_worm_prepare(key));
    testrun(1 == keys_derived());

    for (size_t round = 0; round < 2; round++) {
        for (size_t i = 0; i < 2 * KDF_CACHE_SIZE; i++) {

            char store[PATH_MAX] = {0};
            snprintf(store, sizeof(store), "%.200s/%zu", dir, i);
            testrun(ov_worm_write(store, "entry", key));
        }
    }

    testrun(1 == keys_derived());

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* .enc is replaced, but the directory is not synced: the record is written
 * and chained. A failure made the caller write it once more. */
static int test_enc_written_but_not_synced(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "unsynced"));

    const char *key = "k";

    g_test_unsynced = ".enc";
    bool logged = ov_worm_write(dir, "first", key);
    g_test_unsynced = NULL;
    testrun(logged);

    testrun(ov_worm_write(dir, "second", key));

    uint8_t *buf = NULL;
    size_t bytes = 0;
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(2 == count_lines(buf, bytes));
    free(buf);

    // the intent is not written unless it is on disk

    g_test_unsynced = INTENT_FILE;
    logged = ov_worm_write(dir, "third", key);
    g_test_unsynced = NULL;
    testrun(!logged);

    buf = NULL;
    testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    testrun(2 == count_lines(buf, bytes));
    free(buf);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The chain goes on from file to file */
static int test_verify(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "verify"));

    const char *key = "k";
    bool complete = false;

    testrun(!ov_worm_verify(NULL, key, &complete));
    testrun(!ov_worm_verify(dir, NULL, &complete));
    testrun(!ov_worm_verify(dir, "", &complete));
    testrun(!ov_worm_verify("/does/not/exist", key, &complete));
    testrun(ov_worm_verify(dir, key, &complete));
    testrun(complete);

    char first[PATH_MAX] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), first,
                                sizeof(first)));

    // two records for each of 4 files
    testrun(ov_worm_write(dir, "0", key));
    struct stat st = {0};
    testrun(0 == stat(first, &st));
    const size_t record = (size_t)st.st_size;
    g_max_file_len = 2 * (uint64_t)record;

    for (size_t i = 1; i < 8; i++) {
        testrun(ov_worm_write(dir, "0", key));
        testrun(ov_worm_verify(dir, key, &complete) && complete);
    }

    g_max_file_len = OV_WORM_MAX_FILE_LEN;
    testrun(!ov_worm_verify(dir, "other", &complete));
    testrun(!complete);

    char file[4][PATH_MAX + 10] = {0};
    uint8_t *raw[4] = {0};
    size_t size[4] = {0};

    for (size_t i = 0; i < 4; i++) {
        snprintf(file[i], sizeof(file[i]), i ? "%s.%03zu" : "%s", first, i);
        testrun(read_raw_file(file[i], &raw[i], &size[i]));
        testrun(2 * record == size[i]);
    }

    for (size_t i = 0; i < 4; i++) {

        // gone: the oldest one may be
        testrun(ov_worm_remove_file(file[i]));
        testrun((0 == i) == ov_worm_verify(dir, key, &complete));
        testrun(!complete);

        // cut: each file can be read, but for the last one
        testrun(write_raw_file(file[i], raw[i], record));
        testrun(is_readable(file[i], key, 1) == (3 != i));
        testrun(!ov_worm_verify(dir, key, &complete));

        testrun(write_raw_file(file[i], raw[i], size[i]));
        testrun(ov_worm_verify(dir, key, &complete) && complete);
    }

    // forked chain: two files sharing the same predecessor hash must fail
    char fork_file[PATH_MAX + 16] = {0};
    snprintf(fork_file, sizeof(fork_file), "%s.099", first);
    testrun(write_raw_file(fork_file, raw[1], size[1]));
    testrun(!ov_worm_verify(dir, key, &complete));
    testrun(!complete);
    testrun(ov_worm_remove_file(fork_file));
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    // deleting .intent + newest log file must fail verify (tail bypass fix)
    char intent_path[PATH_MAX + 16] = {0};
    snprintf(intent_path, sizeof(intent_path), "%s/.intent", dir);
    uint8_t *intent_raw = NULL;
    size_t intent_len = 0;
    testrun(read_raw_file(intent_path, &intent_raw, &intent_len));

    testrun(0 == unlink(intent_path));
    // intact chain with .enc still matching tail verifies
    testrun(ov_worm_verify(dir, key, &complete) && complete);
    // deleting the newest log file while .intent is gone MUST fail
    testrun(ov_worm_remove_file(file[3]));
    errno = 0;
    testrun(!ov_worm_verify(dir, key, &complete));
    testrun(!complete);
    testrun(EBADMSG == errno);

    // restore newest file and .intent
    testrun(write_raw_file(file[3], raw[3], size[3]));
    testrun(write_raw_file(intent_path, intent_raw, intent_len));
    free(intent_raw);
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    // ov_worm_purge_old_logs(dir, 0) must never delete the active/latest file
    struct timeval old_tv[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    testrun(0 == utimes(file[3], old_tv));
    testrun(ov_worm_purge_old_logs(dir, 0));
    testrun(0 == access(file[3], F_OK));
    // clock skew: last.file has old mtime while older files remain -> kept
    testrun(ov_worm_purge_old_logs(dir, 1));
    testrun(0 == access(file[3], F_OK));
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    // all of them too old
    for (size_t i = 0; i < 4; i++) {
        free(raw[i]);
        testrun(ov_worm_remove_file(file[i]));
        testrun(ov_worm_verify(dir, key, &complete) && !complete);
    }

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int verify_writes = 0;

static void write_meanwhile(const char *path, const char *key) {

    if (0 < verify_writes--) ov_worm_write(path, "meanwhile", key);
}

/* A record which is written meanwhile is no tampering */
static int test_verify_while_writing(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "verify_write"));

    const char *key = "k";
    bool complete = false;
    testrun(ov_worm_write(dir, "0", key));

    g_test_verify = write_meanwhile;
    verify_writes = 3;
    testrun(ov_worm_verify(dir, key, &complete) && complete);
    testrun(0 > verify_writes);

    // there is an end, if it is written all the time
    verify_writes = 1000;
    testrun(!ov_worm_verify(dir, key, &complete));
    testrun(!complete);
    testrun(1000 - VERIFY_MAX == verify_writes);

    g_test_verify = NULL;
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_second_pass_hardening(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "harden2"));

    const char *key = "harden2-key";

    /* 1. PBKDF2 iteration floor enforced */
    uint8_t fp[OV_WORM_SHA256_LEN] = {0};
    uint8_t salt[OV_WORM_SALT_LEN] = {1};
    uint8_t out_key[OV_WORM_KEY_LEN] = {0};
    testrun(key_fingerprint(key, fp));
    testrun(!derive_key(key, fp, salt, 0, out_key));
    testrun(!derive_key(key, fp, salt, OV_WORM_KDF_ITERATIONS_MIN - 1, out_key));
    testrun(derive_key(key, fp, salt, OV_WORM_KDF_ITERATIONS_MIN, out_key));

    /* 2. iterations above the ceiling are not computed, whoever asks */
    testrun(derive_key(key, fp, salt, OV_WORM_KDF_ITERATIONS_MAX, out_key));
    testrun(
        !derive_key(key, fp, salt, OV_WORM_KDF_ITERATIONS_MAX + 1, out_key));
    testrun(!derive_key(key, fp, salt, 10000000, out_key));

    /* 3. ov_worm_purge_old_logs(dir, 0) protects newest file even when
     *    .intent is missing */
    char dir2[PATH_MAX] = {0};
    testrun(make_temp_dir(dir2, "purge_nointent"));
    testrun(ov_worm_write(dir2, "active", key));

    char active_file[PATH_MAX] = {0};
    char intent_path[PATH_MAX + 16] = {0};
    testrun(format_log_filename(dir2, ov_timestamp_create(), active_file,
                                sizeof(active_file)));
    snprintf(intent_path, sizeof(intent_path), "%s/.intent", dir2);
    testrun(0 == unlink(intent_path));

    struct timeval old_tv[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    testrun(0 == utimes(active_file, old_tv));
    testrun(ov_worm_purge_old_logs(dir2, 0));
    testrun(0 == access(active_file, F_OK));

    /* 4. Teardown callback cleanses g_kdf_cache */
    testrun(ov_worm_prepare(key));
    testrun(0 < keys_derived());
    kdf_cache_teardown();
    testrun(0 == keys_derived());

    rm_rf(dir2, 0);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* More processes than salts a read accepts write to a directory a day: the
 * writer continues with the next file, each one stays readable */
static int test_many_processes(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "salts"));

    const char *key = "salts";
    const size_t processes = OV_WORM_MAX_SALTS_PER_FILE + 2;

    char file[PATH_MAX] = {0};
    char next[PATH_MAX + 8] = {0};
    testrun(
        format_log_filename(dir, ov_timestamp_create(), file, sizeof(file)));
    snprintf(next, sizeof(next), "%s.001", file);

    g_kdf_iterations = OV_WORM_KDF_ITERATIONS_MIN;

    for (size_t i = 0; i < processes; i++) {
        g_salt_set = false;
        testrun(ov_worm_write(dir, "started", key));
        testrun(ov_worm_write(dir, "running", key));
    }

    // the last process goes on in its file
    testrun(ov_worm_write(dir, "still running", key));

    testrun(is_readable(file, key, 2 * OV_WORM_MAX_SALTS_PER_FILE));
    testrun(is_readable(next, key, 2 * (processes -
                                        OV_WORM_MAX_SALTS_PER_FILE) + 1));

    bool complete = false;
    testrun(ov_worm_verify(dir, key, &complete));
    testrun(complete);

    // the key of this process outlasts the reads of other ones
    uint8_t fp[OV_WORM_SHA256_LEN] = {0};
    testrun(key_fingerprint(key, fp));
    testrun(0 == pthread_mutex_lock(&g_kdf_mutex));
    testrun(NULL != kdf_find(fp, g_salt, g_kdf_iterations));
    pthread_mutex_unlock(&g_kdf_mutex);

    g_kdf_iterations = OV_WORM_KDF_ITERATIONS;

    /* A file of one more salt, as one written otherwise: the chain of both
     * files is valid, the file is refused for its salts */
    uint8_t *first = NULL;
    uint8_t *second = NULL;
    size_t first_len = 0;
    size_t second_len = 0;
    testrun(read_raw_file(file, &first, &first_len));
    testrun(read_raw_file(next, &second, &second_len));

    uint8_t *both = malloc(first_len + second_len);
    testrun(both);
    memcpy(both, first, first_len);
    memcpy(both + first_len, second, second_len);

    char other[PATH_MAX] = {0};
    char crafted[PATH_MAX + 32] = {0};
    testrun(make_temp_dir(other, "crafted"));
    snprintf(crafted, sizeof(crafted), "%s/audit_2020-01-01.log", other);
    testrun(write_raw_file(crafted, both, first_len + second_len));

    testrun(!is_readable(crafted, key, 2 * processes + 1));

    // the first file alone is
    testrun(write_raw_file(crafted, both, first_len));
    testrun(is_readable(crafted, key, 2 * OV_WORM_MAX_SALTS_PER_FILE));

    free(both);
    free(first);
    free(second);
    rm_rf(other, 0);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A key derived after a teardown is wiped by the next one */
static int test_teardown_again(void) {

    testrun(ov_worm_prepare("teardown"));
    testrun(0 < keys_derived());
    testrun(ov_teardown());
    testrun(0 == keys_derived());
    testrun(!g_salt_set);

    testrun(ov_worm_prepare("teardown"));
    testrun(0 < keys_derived());
    testrun(ov_teardown());
    testrun(0 == keys_derived());
    testrun(!g_salt_set);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_parameter_validation);
    testrun_test(test_write_and_read_roundtrip);
    testrun_test(test_random_nonce_and_wrong_key);
    testrun_test(test_tampering_and_chain_integrity);
    testrun_test(test_empty_file_and_symlink_rejection);
    testrun_test(test_remove_and_purge_old_logs);
    testrun_test(test_concurrent_threads);
    testrun_test(test_interrupted_write);
    testrun_test(test_next_file);
    testrun_test(test_failed_first_write);
    testrun_test(test_next_file_is_not_left);
    testrun_test(test_cut_off);
    testrun_test(check_unreadable_record);
    testrun_test(test_read_while_writing);
    testrun_test(test_key_derivation_versions);
    testrun_test(test_key_is_derived_once);
    testrun_test(test_enc_written_but_not_synced);
    testrun_test(test_verify);
    testrun_test(test_verify_while_writing);
    testrun_test(test_second_pass_hardening);
    testrun_test(test_many_processes);
    testrun_test(test_teardown_again); // the last one: tears all down

    return testrun_counter;
}

testrun_run(all_tests);
