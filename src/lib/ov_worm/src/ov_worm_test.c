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
#include <openssl/evp.h>
#include <stdatomic.h>

/* The derivations are counted: each one is some 100 ms */
static atomic_size_t g_derivations = 0;

static int counted_pbkdf2(const char *pass, int passlen,
                          const unsigned char *salt, int saltlen, int iter,
                          const EVP_MD *digest, int keylen,
                          unsigned char *out) {

    atomic_fetch_add(&g_derivations, 1);
    return PKCS5_PBKDF2_HMAC(pass, passlen, salt, saltlen, iter, digest,
                             keylen, out);
}

#define PKCS5_PBKDF2_HMAC counted_pbkdf2
#include "ov_worm.c"
#include <ov_test/testrun.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>

/*----------------------------------------------------------------------------*/

/* As root the files of a store are append-only really (FS_APPEND_FL): what a
 * test does to one of them by its path, as an attacker or a crash would have
 * done it, was refused, and the test failed. */
static void allow_change(const char *path) {

    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (0 > fd)
        return;

    struct stat st = {0};
    if ((0 == fstat(fd, &st)) && S_ISREG(st.st_mode))
        (void)clear_os_append_only(fd, path);
    close(fd);
}

static int unlink_file(const char *path) {

    allow_change(path);
    return unlink(path);
}

static int truncate_file(const char *path, off_t length) {

    allow_change(path);
    return truncate(path, length);
}

static int utimes_file(const char *path, const struct timeval times[2]) {

    allow_change(path);
    return utimes(path, times);
}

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

static bool remove_tree(const char *path) {

    rm_rf(path, 0);
    return (0 != access(path, F_OK)) && (ENOENT == errno);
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

    allow_change(path);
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
    testrun(0 == utimes_file(old_log, tv));
    testrun(0 == utimes_file(bak_log, tv));
    testrun(0 == utimes_file(other_log, tv));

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

    // a store has one lock, whatever path it is written by
    char other_path[2 * PATH_MAX] = {0};
    snprintf(other_path, sizeof(other_path), "%s/../%s", dir,
             strrchr(dir, '/') + 1);

    pthread_t threads[nthreads];
    struct thread_writer_arg args[nthreads];

    int started = 0;

    for (int i = 0; i < nthreads; i++) {
        args[i] = (struct thread_writer_arg){
            .dir = (i % 2) ? other_path : dir,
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

/* A store which is written to, and does not get on */
static struct {

    const char *dir;
    pthread_mutex_t lock;
    pthread_cond_t changed;
    bool entered;
    bool released;
    bool timed_out;

} slow = {.lock = PTHREAD_MUTEX_INITIALIZER,
          .changed = PTHREAD_COND_INITIALIZER};

static void slow_before_open(const char *log_path) {

    if (0 != strncmp(log_path, slow.dir, strlen(slow.dir)))
        return;

    struct timespec until = {0};
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 20;

    pthread_mutex_lock(&slow.lock);
    slow.entered = true;
    pthread_cond_broadcast(&slow.changed);
    while (!slow.released && !slow.timed_out)
        slow.timed_out = (ETIMEDOUT == pthread_cond_timedwait(
                                           &slow.changed, &slow.lock, &until));
    pthread_mutex_unlock(&slow.lock);
}

static pthread_mutex_t *mutex_of(const char *dir) {

    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    pthread_mutex_t *mutex = (0 <= fd) ? store_mutex(fd) : NULL;
    if (0 <= fd)
        close(fd);
    return mutex;
}

/* All stores of a process waited for the one which is written to */
static int test_stores_do_not_wait(void) {

    const char *key = "stores-secret";
    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "slow"));

    // another store, which does not share the mutex by chance
    char others[20][PATH_MAX] = {{0}};
    size_t used = 0;
    do {
        testrun(used < 20);
        testrun(make_temp_dir(others[used], "other"));
    } while (mutex_of(dir) == mutex_of(others[used++]));
    const char *other = others[used - 1];

    // by another path it is the same store
    char path[2 * PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/../%s", dir, strrchr(dir, '/') + 1);
    testrun(mutex_of(dir));
    testrun(mutex_of(dir) == mutex_of(path));

    testrun(ov_worm_prepare(key));

    slow.dir = dir;
    g_test_before_open = slow_before_open;

    pthread_t thread;
    struct thread_writer_arg arg = {.dir = dir, .key = key, .count = 1};
    testrun(0 == pthread_create(&thread, NULL, thread_writer_fn, &arg));

    /* (a write which fails before does not get there) */
    struct timespec until = {0};
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += 10;

    pthread_mutex_lock(&slow.lock);
    int err = 0;
    while (!slow.entered && (0 == err))
        err = pthread_cond_timedwait(&slow.changed, &slow.lock, &until);
    bool entered = slow.entered;
    pthread_mutex_unlock(&slow.lock);

    // written, read, verified and purged while the first one is held up
    uint8_t *buf = NULL;
    size_t bytes = 0;
    bool written = ov_worm_write(other, "other", key);
    bool read = ov_worm_read(other, (ov_time){0}, &buf, &bytes, key);
    bool verified = ov_worm_verify(other, key, NULL);
    bool purged = ov_worm_purge_old_logs(other, 1);

    pthread_mutex_lock(&slow.lock);
    bool waited = slow.timed_out;
    slow.released = true;
    pthread_cond_broadcast(&slow.changed);
    pthread_mutex_unlock(&slow.lock);

    int joined = pthread_join(thread, NULL);
    g_test_before_open = NULL;
    free(buf);

    testrun(0 == joined);
    testrun(entered);
    testrun(written);
    testrun(read);
    testrun(verified);
    testrun(purged);
    testrun(arg.ok);
    testrun(!waited);
    testrun(ov_worm_verify(dir, key, NULL));

    rm_rf(dir, 0);
    for (size_t i = 0; i < used; i++)
        rm_rf(others[i], 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define HEAP_IS_REPLACED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define HEAP_IS_REPLACED 1
#endif
#endif

#if defined(__linux__) && !defined(HEAP_IS_REPLACED)

/* The marker is kept masked: no copy of it is the one of this test */
#define MARKER_LENGTH 16
static const char MASKED[MARKER_LENGTH + 1] = "r2BSDU~hqscdxxxx";

static void marker_copy(char *out) {

    for (size_t i = 0; i < MARKER_LENGTH; i++)
        out[i] = (char)(MASKED[i] ^ 1);
}

/* How often the marker is within the heap, freed memory included. -1 if there
 * is no heap to be looked at. */
static int markers_in_heap(void) {

    static char line[512]; // (not on the heap, neither the one of stdio)
    static char buffer[4096];

    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps)
        return -1;
    setvbuf(maps, buffer, _IOFBF, sizeof(buffer));

    int count = -1;

    while (fgets(line, sizeof(line), maps)) {

        unsigned long from = 0;
        unsigned long to = 0;
        if (!strstr(line, "[heap]") ||
            (2 != sscanf(line, "%lx-%lx", &from, &to)))
            continue;

        if (0 > count)
            count = 0;

        const char *end = (const char *)to - MARKER_LENGTH;
        for (const char *p = (const char *)from; p <= end; p++) {
            size_t i = 0;
            while ((i < MARKER_LENGTH) && (p[i] == (char)(MASKED[i] ^ 1)))
                i++;
            if (MARKER_LENGTH == i)
                ++count;
        }
    }

    fclose(maps);
    return count;
}

#endif

/* The message was left in memory which was freed: by ov_worm_write, and by the
 * buffer its JSON grew in */
static int test_no_plaintext_is_left(void) {

#if defined(__linux__) && !defined(HEAP_IS_REPLACED)

    const char *key = "wiped-secret";
    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "wiped"));

    static char message[20000]; // not on the heap
    /* Holes of the size JSON starts with, each with a block behind it: the
     * buffer cannot grow where it is, it moves */
    void *holes[32] = {0};
    void *pins[32] = {0};
    const size_t holes_max = sizeof(holes) / sizeof(holes[0]);
    for (size_t i = 0; i < holes_max; i++) {
        holes[i] = malloc(257);
        pins[i] = malloc(257);
        testrun(holes[i] && pins[i]);
    }
    for (size_t i = 0; i < holes_max; i++)
        free(holes[i]);

    static const size_t lengths[] = {40, 300, 3000, sizeof(message) - 1};

    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {

        // with and without something which is escaped in JSON
        for (size_t escaped = 0; escaped < 2; escaped++) {

            memset(message, 'a', lengths[i]);
            message[lengths[i]] = 0;
            /* escaped: JSON is written in pieces, its buffer grows with the
             * marker already in it */
            marker_copy(message + (escaped ? 2 : lengths[i] / 2));
            for (size_t p = 2 + MARKER_LENGTH; escaped && (p < lengths[i]);
                 p += 50)
                message[p] = '"';

            const int before = markers_in_heap();
            if (0 > before)
                return testrun_log_skipped("no heap to be looked at");
            testrun(0 == before);

            testrun(ov_worm_write(dir, message, key));
            const int after = markers_in_heap();
            testrun(0 == after, "%zu octets: %i copies", lengths[i], after);
        }
    }

    // a write which fails as well
    testrun(!ov_worm_write("/proc/none", message, key));
    testrun(0 == markers_in_heap());

    for (size_t i = 0; i < holes_max; i++)
        free(pins[i]);

    memset(message, 0, sizeof(message));
    rm_rf(dir, 0);
    return testrun_log_success();

#else

    return testrun_log_skipped("the heap of the libc of Linux is needed");

#endif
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
        testrun(0 == unlink_file(enc_path));

        struct stat st = {0};
        testrun(0 == stat(log_path, &st));
        if (cut) testrun(0 == truncate_file(log_path, st.st_size - 1));

        testrun(ov_worm_write(dir, "second", key));
        testrun(ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
        testrun((cut ? 1 : 2) == count_lines(buf, bytes));
        testrun(strstr((char *)buf, "second"));
        free(buf);
        buf = NULL;

        testrun(0 == unlink_file(log_path));
        testrun(0 == unlink_file(enc_path));
        testrun(0 == unlink_file(intent_path));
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
        testrun(0 == truncate_file(log_path, before.st_size + i * length / 4));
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
    testrun(0 == truncate_file(log_path, before.st_size));
    testrun(0 == truncate_file(log_path, after.st_size));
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

    testrun(0 == truncate_file(log_path, 0));
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, key));
    free(buf);
    errno = 0;
    testrun(!ov_worm_write(dir, "refused", key));
    testrun(EBADMSG == errno);

    testrun(remove_tree(dir));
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
        testrun(0 == truncate_file(file, size[i]));
        testrun(!is_readable(file, key, i));
    }

    // as it was, and a copy of it alone
    testrun(write_raw_file(file, raw, raw_len));
    testrun(is_readable(file, key, 3));
    testrun(0 == unlink_file(intent_path));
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
        testrun(0 == truncate_file(file, cuts[i]));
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
    testrun(0 == unlink_file(file));
    testrun(ov_worm_write(dir, "record", key));

    // damaged for good, or an error which may be gone next time
    testrun(write_raw_file(intent_path, (const uint8_t *)"x", 1));
    errno = 0;
    testrun(!ov_worm_write(dir, "refused", key));
    testrun(EBADMSG == errno);

    testrun(0 == unlink_file(intent_path));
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
    atomic_size_t count;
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
        testrun(0 == utimes_file(file, times));
    }

    testrun(ov_worm_purge_old_logs(dir, 1));
    testrun(0 != access(first, F_OK));
    testrun(0 != access(file, F_OK));

    testrun(remove_tree(dir));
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
    testrun(0 == unlink_file(file));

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

    testrun(remove_tree(dir));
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

    testrun(select_log_file(dir, day, 10, name, 0, NULL, 0, NULL, NULL, path,
                            sizeof(path)));
    testrun(0 == strcmp("audit_2020-01-02.log", strrchr(path, '/') + 1));

    testrun(select_log_file(dir, ov_timestamp_create(), 10,
                            "audit_2020-01-02.log", 0, NULL, 0, NULL, NULL,
                            path, sizeof(path)));
    testrun(0 == strcmp(".003", path + strlen(first)));

    // not known, a store of a former version: the last one
    testrun(select_log_file(dir, ov_timestamp_create(), 10, "", 0, NULL, 0,
                            NULL, NULL, path, sizeof(path)));
    testrun(0 == strcmp(file, path));

    testrun(remove_tree(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An entry which is no regular file under the name of a part blocked each
 * write of the day: it is skipped */
static int check_part_no_regular_file(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "noreg"));

    const char *key = "noreg-secret";
    char first[PATH_MAX] = {0};
    char file[PATH_MAX + 10] = {0};

    testrun(format_log_filename(dir, ov_timestamp_create(), first,
                                sizeof(first)));

    testrun(0 == mkdir(first, 0700));

    testrun(ov_worm_write(dir, "0", key));
    testrun(ov_worm_write(dir, "1", key));

    snprintf(file, sizeof(file), "%s.001", first);
    testrun(is_readable(file, key, 2));

    // a FIFO as the next part, once the file is full
    snprintf(file, sizeof(file), "%s.002", first);
    testrun(0 == mkfifo(file, 0600));

    struct stat st = {0};
    snprintf(file, sizeof(file), "%s.001", first);
    testrun(0 == stat(file, &st));
    g_max_file_len = (uint64_t)st.st_size;
    testrun(ov_worm_write(dir, "2", key));
    g_max_file_len = OV_WORM_MAX_FILE_LEN;

    testrun(is_readable(file, key, 2));
    snprintf(file, sizeof(file), "%s.003", first);
    testrun(is_readable(file, key, 1));

    testrun(remove_tree(dir));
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

    /* (checked once the thread ended: it uses the stack of this test)
     * 30 of them, and until something was read: on a fast file system all were
     * written before the thread got its turn */
    bool written = true;
    const time_t until = time(NULL) + 20;
    for (int i = 0; written && ((i < 30) ||
                                ((0 == arg.count) && (time(NULL) < until)));
         i++) {
        written = ov_worm_write(dir, "some entry", arg.key);
        if (30 <= i)
            usleep(1000);
    }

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

    testrun(0 == unlink_file(intent_path));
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
    // the others are not old, however long this test takes
    struct timeval new_tv[2] = {{.tv_sec = time(NULL) + 3600},
                                {.tv_sec = time(NULL) + 3600}};
    for (size_t i = 0; i < 3; i++)
        testrun(0 == utimes_file(file[i], new_tv));
    testrun(0 == utimes_file(file[3], old_tv));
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

static void write_without_intent(const char *path, const char *key) {

    char file[PATH_MAX + 16] = {0};
    write_meanwhile(path, key);
    snprintf(file, sizeof(file), "%s/.intent", path);
    unlink(file);
}

static size_t verify_file_calls = 0;
static size_t verify_file_at = 0; // the call which changes the store
static void (*verify_file_change)(const char *path) = NULL;

static void change_meanwhile(const char *path, const char *name) {

    UNUSED(name);
    if (++verify_file_calls == verify_file_at) verify_file_change(path);
}

static char verify_first[PATH_MAX] = {0}; // of the files, without .NNN

static void purge_meanwhile(const char *path) {

    ov_worm_purge_old_logs(path, 1);
}

static void remove_one_meanwhile(const char *path) {

    UNUSED(path);
    char file[PATH_MAX + 10] = {0};
    snprintf(file, sizeof(file), "%s.003", verify_first);
    ov_worm_remove_file(file);
}

static void write_files_meanwhile(const char *path) {

    for (size_t i = 0; i < 3; i++)
        ov_worm_write(path, "meanwhile", "k");
}

/* A store of 6 files with one record each, the 3 oldest ones are old */
static bool make_files(char dir[PATH_MAX], const char *name) {

    bool ok = make_temp_dir(dir, name);

    g_max_file_len = 1;
    for (size_t i = 0; ok && (i < 6); i++) {

        ok = ov_worm_write(dir, "record", "k");
        if (ok && (0 == i))
            ok = format_log_filename(dir, ov_timestamp_create(), verify_first,
                                     sizeof(verify_first));
    }

    struct timeval old[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    for (size_t i = 0; ok && (i < 3); i++) {

        char file[PATH_MAX + 10] = {0};
        snprintf(file, sizeof(file), i ? "%s.%03zu" : "%s", verify_first, i);
        ok = (0 == utimes_file(file, old));
    }

    return ok;
}

/* Files which are removed as too old, or added, between the reads of the others
 * are no tampering; one which is missing is, whatever happens meanwhile. The
 * order of the reads is the one of the directory: changed before each of them */
static int test_verify_while_files_change(void) {

    const char *key = "k";

    for (size_t at = 1; at <= 6; at++) {

        char dir[PATH_MAX] = {0};
        bool complete = true;

        testrun(make_files(dir, "verify_purge"));
        testrun(ov_worm_verify(dir, key, &complete) && complete);

        g_test_verify_file = change_meanwhile;
        verify_file_calls = 0;
        verify_file_at = at;
        verify_file_change = purge_meanwhile;

        testrun(ov_worm_verify(dir, key, &complete));
        testrun(!complete);
        testrun(at <= verify_file_calls);
        testrun(0 != access(verify_first, F_OK));

        verify_file_calls = 0;
        verify_file_change = write_files_meanwhile;
        verify_file_at = (3 < at) ? 3 : at;
        testrun(ov_worm_verify(dir, key, &complete) && !complete);

        // the files at the start were enough
        testrun(3 == verify_file_calls);

        g_test_verify_file = NULL;
        testrun(ov_worm_verify(dir, key, &complete) && !complete);
        rm_rf(dir, 0);

        // not one of the oldest
        testrun(make_files(dir, "verify_remove"));
        g_test_verify_file = change_meanwhile;
        verify_file_calls = 0;
        verify_file_at = at;
        verify_file_change = remove_one_meanwhile;

        errno = 0;
        testrun(!ov_worm_verify(dir, key, &complete) && !complete);
        testrun(EBADMSG == errno);

        // it is not hidden by whoever writes all the time
        g_test_verify_file = NULL;
        g_test_verify = write_meanwhile;
        verify_writes = 1000;
        errno = 0;
        testrun(!ov_worm_verify(dir, key, &complete) && !complete);
        testrun(EBADMSG == errno);
        testrun(999 == verify_writes);

        g_test_verify = NULL;
        rm_rf(dir, 0);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* .enc, .intent, or a record which cannot be read (EIO) are not damaged: whoever
 * writes sets a damaged store aside */
static int test_read_error_is_no_damage(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "read_error"));

    const char *key = "k";
    bool complete = false;
    char log_file[PATH_MAX] = {0};
    char enc[PATH_MAX + 8] = {0};
    uint8_t *text = NULL;
    size_t bytes = 0;

    testrun(ov_worm_write(dir, "0", key));
    testrun(format_log_filename(dir, ov_timestamp_create(), log_file,
                                sizeof(log_file)));
    snprintf(enc, sizeof(enc), "%s/.enc", dir);

    const char *unreadable[] = {".enc", ".intent"};

    for (size_t i = 0; i < 2; i++) {

        g_test_unreadable = unreadable[i];

        errno = 0;
        testrun(!ov_worm_write(dir, "not written", key));
        testrun(EIO == errno);

        errno = 0;
        testrun(!ov_worm_verify(dir, key, &complete));
        testrun(EIO == errno);

        // the records are there, whatever is known of the end
        testrun(ov_worm_read_file(log_file, &text, &bytes, key));
        testrun(NULL != text);
        free(text);
        text = NULL;

        // half a record at the end: an interrupted write, or not
        uint8_t *whole = NULL;
        size_t size = 0;
        testrun(read_raw_file(log_file, &whole, &size));
        uint8_t *longer = calloc(1, size + 40);
        testrun(NULL != longer);
        memcpy(longer, whole, size);
        memcpy(longer + size, whole, 40);
        testrun(write_raw_file(log_file, longer, size + 40));
        errno = 0;
        testrun(!ov_worm_read_file(log_file, &text, &bytes, key));
        testrun(EIO == errno);

        // something else is none
        longer[size] = 'x';
        testrun(write_raw_file(log_file, longer, size + 40));
        errno = 0;
        testrun(!ov_worm_read_file(log_file, &text, &bytes, key));
        testrun(EBADMSG == errno);
        testrun(write_raw_file(log_file, whole, size));
        free(whole);
        free(longer);

        g_test_unreadable = NULL;
        testrun(ov_worm_verify(dir, key, &complete) && complete);
    }

    testrun(is_readable(log_file, key, 1));

    /* A record which was written, but for .enc: it is not removed because it
     * cannot be read right now */
    uint8_t *former = NULL;
    size_t former_len = 0;
    struct stat before = {0};
    struct stat after = {0};

    testrun(read_raw_file(enc, &former, &former_len));
    testrun(ov_worm_write(dir, "1", key));
    testrun(write_raw_file(enc, former, former_len));
    free(former);
    testrun(0 == stat(log_file, &before));

    g_test_unreadable = "record";
    errno = 0;
    testrun(!ov_worm_write(dir, "not written", key));
    testrun(EIO == errno);
    testrun(0 == stat(log_file, &after));
    testrun(before.st_size == after.st_size);

    g_test_unreadable = NULL;
    testrun(ov_worm_write(dir, "2", key));
    testrun(is_readable(log_file, key, 3));
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Lines of file which have text */
static size_t lines_with(const char *file, const char *text) {

    char line[2 * PATH_MAX] = {0};
    size_t count = 0;
    FILE *fp = fopen(file, "r");

    while (fp && fgets(line, sizeof(line), fp))
        if (strstr(line, text)) count++;

    if (fp) fclose(fp);
    return count;
}

/* Each write tries again: logged once for each store, with its path, until it
 * can be read again. The state is bounded. */
static int test_read_error_is_logged_once(void) {

    const char *key = "k";
    char dir[2][PATH_MAX] = {{0}};
    char log_file[PATH_MAX + 8] = {0};
    char text[PATH_MAX + 64] = {0};

    testrun(make_temp_dir(dir[0], "logged_a"));
    testrun(make_temp_dir(dir[1], "logged_b"));
    snprintf(log_file, sizeof(log_file), "%s/log", dir[0]);

    for (size_t i = 0; i < 2; i++)
        testrun(ov_worm_write(dir[i], "0", key));

    int fd = open(log_file, O_CREAT | O_WRONLY | O_APPEND | O_CLOEXEC, 0600);
    testrun(0 <= fd);
    ov_log_set_output(0, 0, OV_LOG_INFO, (ov_log_output){.filehandle = fd});

    bool ok = true;

    for (size_t round = 0; round < 2; round++) {

        g_test_unreadable = ".enc";
        for (size_t i = 0; i < 20; i++)
            ok = ok && !ov_worm_write(dir[i % 2], "not written", key);

        // a child does not log it again
        pid_t pid = fork();
        if (0 == pid)
            _exit(ov_worm_write(dir[0], "not written", key) ? 1 : 0);
        int status = 1;
        ok = ok && (pid == waitpid(pid, &status, 0)) && (0 == status);

        g_test_unreadable = NULL;
        for (size_t i = 0; i < 4; i++)
            ok = ok && ov_worm_write(dir[i % 2], "written", key);
    }

    ov_log_set_output(0, 0, OV_LOG_DEBUG,
                      (ov_log_output){.filehandle = STDOUT_FILENO});
    close(fd);
    testrun(ok);

    for (size_t i = 0; i < 2; i++) {
        snprintf(text, sizeof(text), "Failed to read WORM file %s/.enc", dir[i]);
        testrun(2 == lines_with(log_file, text));
        snprintf(text, sizeof(text), "%s/.enc: no error any more", dir[i]);
        testrun(2 == lines_with(log_file, text));
    }
    testrun(0 == atomic_load(&g_trouble_count));

    // more of them than there is room for: no more is logged, none is lost
    char name[32] = {0};
    for (size_t i = 0; i < TROUBLES + 10; i++) {
        snprintf(name, sizeof(name), "/file%zu", i);
        testrun((i < TROUBLES) == trouble_begins(name, ""));
        testrun(!trouble_begins(name, ""));
    }
    testrun(TROUBLES == atomic_load(&g_trouble_count));

    // one which is not tried any more makes room
    g_troubles[3].seen -= TROUBLE_SEC + 1;
    testrun(trouble_begins("/other", ""));
    testrun(TROUBLES == atomic_load(&g_trouble_count));
    testrun(!trouble_ends("/file3", ""));
    testrun(trouble_ends("/other", ""));
    for (size_t i = 0; i < TROUBLES; i++) {
        snprintf(name, sizeof(name), "/file%zu", i);
        testrun((3 != i) == trouble_ends(name, ""));
    }
    testrun(0 == atomic_load(&g_trouble_count));

    rm_rf(dir[0], 0);
    rm_rf(dir[1], 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char renamed[PATH_MAX + 8] = {0};
static size_t renames = 0;

/* As ov_core sets a store aside: another one is there afterwards */
static void set_aside_meanwhile(const char *path, const char *key) {

    if (0 < renames++) return;
    rename(path, renamed);
    ov_worm_write(path, "new", key);
}

/* The file written last, by one which is another file of the same name */
static void replace_last_meanwhile(const char *path, const char *key) {

    UNUSED(key);
    if (0 < renames++) return;

    uint8_t *raw = NULL;
    size_t size = 0;
    char other[PATH_MAX + 8] = {0};
    snprintf(other, sizeof(other), "%s/other", path);
    if (read_raw_file(verify_first, &raw, &size) &&
        write_raw_file(other, raw, size)) {
        allow_change(verify_first);
        rename(other, verify_first);
    }
    free(raw);
}

static int test_verify_store_replaced(void) {

    const char *key = "k";
    char dir[PATH_MAX] = {0};
    bool complete = false;

    testrun(make_temp_dir(dir, "replaced"));
    testrun(ov_worm_write(dir, "0", key) && ov_worm_write(dir, "1", key));
    testrun(format_log_filename(dir, ov_timestamp_create(), verify_first,
                                sizeof(verify_first)));
    snprintf(renamed, sizeof(renamed), "%s.aside", dir);

    renames = 0;
    g_test_verify = replace_last_meanwhile;
    testrun(ov_worm_verify(dir, key, &complete) && complete);
    testrun(2 == renames);

    renames = 0;
    g_test_verify = set_aside_meanwhile;
    testrun(ov_worm_verify(dir, key, &complete) && complete);
    testrun(2 == renames);
    g_test_verify = NULL;
    testrun(ov_worm_verify(renamed, key, &complete) && complete);

    /* The last file cut, and whoever changes the head all the time: told at
     * once */
    uint8_t *raw = NULL;
    size_t size = 0;
    char cut[PATH_MAX] = {0};
    testrun(format_log_filename(renamed, ov_timestamp_create(), cut,
                                sizeof(cut)));
    testrun(read_raw_file(cut, &raw, &size));
    testrun(write_raw_file(cut, raw, size / 2));
    free(raw);
    g_test_verify = write_meanwhile;
    verify_writes = 1000;
    errno = 0;
    testrun(!ov_worm_verify(renamed, key, &complete) && !complete);
    testrun(EBADMSG == errno);
    testrun(999 == verify_writes);
    g_test_verify = NULL;

    rm_rf(dir, 0);
    rm_rf(renamed, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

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
    testrun(2 == verify_writes);

    // also if it is written all the time: it is read as it was
    verify_writes = 1000;
    testrun(ov_worm_verify(dir, key, &complete) && complete);
    testrun(999 == verify_writes);

    // there is an end, if it is not known where the last record is
    char intent_path[PATH_MAX + 16] = {0};
    snprintf(intent_path, sizeof(intent_path), "%s/.intent", dir);
    g_test_verify = write_without_intent;
    testrun(0 == unlink_file(intent_path));
    verify_writes = 1000;
    errno = 0;
    testrun(!ov_worm_verify(dir, key, &complete));
    testrun(EAGAIN == errno);
    testrun(!complete);
    testrun(1000 - VERIFY_MAX == verify_writes);

    g_test_verify = NULL;
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int fifo_reader = -1;

static void swap_in_fifo(const char *log_path) {

    unlink_file(log_path);
    if (0 != mkfifo(log_path, 0600))
        return;
    if (fifo_reader == -2)
        fifo_reader = open(log_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

/* A FIFO put in place of the file between lstat() and open() blocks no
 * write: it fails (no reader: ENXIO, with one: no regular file) */
static int test_fifo_swapped_in(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "fifo"));

    const char *key = "fifo-secret";
    testrun(ov_worm_write(dir, "0", key));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));
    testrun(is_readable(file, key, 1));

    g_test_before_open = swap_in_fifo;

    fifo_reader = -1;
    testrun(!ov_worm_write(dir, "1", key));

    struct stat st = {0};
    testrun(0 == lstat(file, &st) && S_ISFIFO(st.st_mode));
    testrun(0 == unlink_file(file));

    fifo_reader = -2;
    testrun(!ov_worm_write(dir, "2", key));
    testrun(fifo_reader >= 0);
    close(fifo_reader);
    fifo_reader = -1;

    g_test_before_open = NULL;

    // a FIFO blocks no removal either
    testrun(0 == lstat(file, &st) && S_ISFIFO(st.st_mode));
    testrun(ov_worm_remove_file(file));
    testrun(0 != access(file, F_OK));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What a FIFO in place of a file of the root does to an operation, run in a
 * child (a hang is killed by the alarm): 0/1 its result, -1 if it hung or
 * crashed */
static int fifo_op(const char *dir, const char *log_file, const char *key,
                   int op) {

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();
    if (pid < 0)
        return -1;

    if (0 == pid) {

        alarm(20);
        bool r = false;

        if (0 == op) {
            r = ov_worm_write(dir, "second", key);
        } else if (1 == op) {
            uint8_t *buffer = NULL;
            size_t bytes = 0;
            r = ov_worm_read_file(log_file, &buffer, &bytes, key);
            free(buffer);
        } else if (2 == op) {
            bool complete = false;
            r = ov_worm_verify(dir, key, &complete);
        } else {
            r = ov_worm_purge_old_logs(dir, 0);
        }

        _exit(r ? 1 : 0);
    }

    int status = 0;
    if (pid != waitpid(pid, &status, 0))
        return -1;

    if (!WIFEXITED(status))
        return -1;

    return WEXITSTATUS(status);
}

/* A FIFO as .lock, .enc, .intent or as the log file itself blocks neither a
 * write nor a read, verify or purge (O_NONBLOCK, S_ISREG): each one returns.
 * A write or read whose lock or log is a FIFO fails. */
static int test_fifo_files_of_root(void) {

    const char *key = "fifo-root";
    const char *victims[] = {".lock", ".enc", ".intent", NULL};

    for (size_t v = 0; v < 4; v++) {

        for (int op = 0; op < 4; op++) {

            char dir[PATH_MAX] = {0};
            char file[PATH_MAX] = {0};
            char victim[PATH_MAX + 16] = {0};

            testrun(make_temp_dir(dir, "fiforoot"));
            testrun(ov_worm_write(dir, "first", key));
            testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                        sizeof(file)));

            if (victims[v]) {
                snprintf(victim, sizeof(victim), "%s/%s", dir, victims[v]);
            } else {
                snprintf(victim, sizeof(victim), "%s", file);
            }

            unlink_file(victim);
            testrun(0 == mkfifo(victim, 0600));

            int result = fifo_op(dir, file, key, op);
            testrun(-1 != result);

            // the lock or the log a FIFO: no write, no read
            bool lock_or_log =
                !victims[v] || (0 == strcmp(".lock", victims[v]));
            if (lock_or_log && (op < 2))
                testrun(0 == result);

            struct stat st = {0};
            testrun(0 == lstat(victim, &st));
            testrun(S_ISFIFO(st.st_mode) || S_ISREG(st.st_mode));

            unlink_file(victim);
            rm_rf(dir, 0);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A .lock which is no regular file (a directory, a FIFO): the write and the
 * read fail with errno EPERM (was left unset) */
static int test_lock_not_regular_errno(void) {

    const char *key = "lock-errno";

    for (int kind = 0; kind < 2; kind++) {

        char dir[PATH_MAX] = {0};
        char file[PATH_MAX] = {0};
        char lock[PATH_MAX + 16] = {0};

        testrun(make_temp_dir(dir, "lockerrno"));
        testrun(ov_worm_write(dir, "first", key));
        testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                    sizeof(file)));

        snprintf(lock, sizeof(lock), "%s/.lock", dir);
        testrun(0 == unlink_file(lock));

        if (0 == kind) {
            testrun(0 == mkdir(lock, 0700));
        } else {
            testrun(0 == mkfifo(lock, 0600));
        }

        // (a directory cannot be opened to write: EISDIR of the open)
        errno = 0;
        testrun(!ov_worm_write(dir, "second", key));
        testrun((EPERM == errno) || ((0 == kind) && (EISDIR == errno)));

        uint8_t *buffer = NULL;
        size_t bytes = 0;
        errno = 0;
        testrun(!ov_worm_read_file(file, &buffer, &bytes, key));
        testrun(EPERM == errno);
        testrun(NULL == buffer);

        if (0 == kind) {
            testrun(0 == rmdir(lock));
        } else {
            testrun(0 == unlink_file(lock));
        }

        rm_rf(dir, 0);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* "link/" names what the link "link" names: the root is taken without the
 * trailing slash, checked as "link" is */
static int test_root_trailing_slash(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "slash"));

    const char *key = "slash-secret";

    char real[PATH_MAX + 16] = {0};
    char link[PATH_MAX + 16] = {0};
    char link_slash[PATH_MAX + 32] = {0};
    char real_slash[PATH_MAX + 32] = {0};
    snprintf(real, sizeof(real), "%s/real", dir);
    snprintf(link, sizeof(link), "%s/link", dir);
    snprintf(link_slash, sizeof(link_slash), "%s/link//", dir);
    snprintf(real_slash, sizeof(real_slash), "%s/real///", dir);

    testrun(0 == mkdir(real, 0700));
    testrun(0 == symlink(real, link));

    char out[PATH_MAX] = {0};
    testrun(root_path(link_slash, out));
    testrun(0 == strcmp(link, out));
    testrun(root_path("/", out));
    testrun(0 == strcmp("/", out));
    testrun(root_path("///", out));
    testrun(0 == strcmp("/", out));
    testrun(root_path("a/", out));
    testrun(0 == strcmp("a", out));
    testrun(!root_path("", out));
    testrun(!root_path(NULL, out));

    // a link as root is treated the same, with and without the slash
    bool plain = ov_worm_write(link, "0", key);
    bool slashed = ov_worm_write(link_slash, "0", key);
    testrun(plain == slashed);

    // the directory itself with slashes is the same root
    char file[PATH_MAX] = {0};
    testrun(ov_worm_write(real_slash, "1", key));
    testrun(
        format_log_filename(real, ov_timestamp_create(), file, sizeof(file)));
    testrun(0 == access(file, F_OK));

    bool complete = false;
    testrun(ov_worm_verify(real, key, &complete) && complete);

    // a purge of a link is refused, with and without the slash
    testrun(!ov_worm_purge_old_logs(link, 0));
    testrun(!ov_worm_purge_old_logs(link_slash, 0));
    testrun(ov_worm_purge_old_logs(real_slash, 0));
    testrun(0 == access(file, F_OK));

    rm_rf(link, 0);
    unlink_file(link);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A root which is there but no directory: ENOTDIR */
static int test_root_not_a_directory(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX + 16] = {0};
    testrun(make_temp_dir(dir, "notdir"));
    snprintf(file, sizeof(file), "%s/file", dir);
    testrun(write_raw_file(file, (const uint8_t *)"x", 1));

    errno = 0;
    testrun(!ov_worm_write(file, "0", "notdir"));
    testrun(ENOTDIR == errno);

    errno = 0;
    testrun(!ov_worm_purge_old_logs(file, 0));
    testrun(ENOTDIR == errno);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The purge takes the root checks of a write: no group or others writing,
 * no link */
static int test_purge_root_not_private(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "purgeroot"));

    const char *key = "purge-root";
    testrun(ov_worm_write(dir, "0", key));

    char old_log[PATH_MAX + 32] = {0};
    snprintf(old_log, sizeof(old_log), "%s/audit_2020-01-01.log", dir);
    testrun(write_raw_file(old_log, (const uint8_t *)"old", 3));
    struct timeval tv[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    testrun(0 == utimes_file(old_log, tv));

    testrun(0 == chmod(dir, 0770));
    errno = 0;
    testrun(!ov_worm_purge_old_logs(dir, 5));
    testrun(EPERM == errno);
    testrun(0 == access(old_log, F_OK));

    testrun(0 == chmod(dir, 0702));
    testrun(!ov_worm_purge_old_logs(dir, 5));
    testrun(0 == access(old_log, F_OK));

    char link[PATH_MAX + 16] = {0};
    char other[PATH_MAX] = {0};
    testrun(make_temp_dir(other, "purgelink"));
    snprintf(link, sizeof(link), "%s/link", other);
    testrun(0 == chmod(dir, 0700));
    testrun(0 == symlink(dir, link));
    errno = 0;
    testrun(!ov_worm_purge_old_logs(link, 5));
    testrun(EPERM == errno);
    testrun(0 == access(old_log, F_OK));

    testrun(ov_worm_purge_old_logs(dir, 5));
    testrun(0 != access(old_log, F_OK));

    unlink_file(link);
    rm_rf(other, 0);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The root MUST be the writer's own: group or others may not write to it */
static int test_root_not_private(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "root"));

    const char *key = "root-secret";

    testrun(0 == chmod(dir, 0770));
    testrun(!ov_worm_write(dir, "0", key));
    testrun(EPERM == errno);

    testrun(0 == chmod(dir, 0703));
    testrun(!ov_worm_write(dir, "0", key));

    // group may read
    testrun(0 == chmod(dir, 0750));
    testrun(ov_worm_write(dir, "0", key));

    testrun(0 == chmod(dir, 0700));
    testrun(ov_worm_write(dir, "1", key));

    bool complete = false;
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool has_audit_file(const char *dir) {

    DIR *d = opendir(dir);
    if (!d)
        return false;

    bool found = false;
    struct dirent *e = NULL;
    while (!found && (NULL != (e = readdir(d))))
        found = (0 == strncmp(e->d_name, "audit_", 6));

    closedir(d);
    return found;
}

/* The root MUST be of the writing user, no symbolic link */
static int test_root_not_own(void) {

    char dir[PATH_MAX] = {0};
    char link[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "own"));
    testrun(0 == chmod(dir, 0700));

    const char *key = "own-secret";

    // a link to the own directory
    testrun(0 < snprintf(link, sizeof(link), "%s.link", dir));
    testrun(0 == symlink(dir, link));
    errno = 0;
    testrun(!ov_worm_write(link, "0", key));
    testrun(EPERM == errno);
    testrun(!has_audit_file(dir));
    testrun(0 == unlink_file(link));

    // a directory of another user, nobody else may write to it
    if (0 == geteuid()) {

        testrun(0 == chown(dir, 65534, (gid_t)-1));
        errno = 0;
        testrun(!ov_worm_write(dir, "0", key));
        testrun(EPERM == errno);
        testrun(!has_audit_file(dir));
        testrun(0 == chown(dir, 0, (gid_t)-1));

    } else {

        struct stat st = {0};
        testrun(0 == stat("/", &st));
        if (st.st_uid != geteuid()) {
            errno = 0;
            testrun(!ov_worm_write("/", "0", key));
            testrun(EPERM == errno);
            testrun(!has_audit_file("/"));
        }
    }

    // its own: 0700 and 0750
    testrun(ov_worm_write(dir, "0", key));
    testrun(0 == chmod(dir, 0750));
    testrun(ov_worm_write(dir, "1", key));

    bool complete = false;
    testrun(ov_worm_verify(dir, key, &complete) && complete);

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static char replaced_root[PATH_MAX] = {0};

static void replace_root(const char *path) {

    if (0 > snprintf(replaced_root, sizeof(replaced_root), "%s.old", path))
        return;
    if (0 == rename(path, replaced_root))
        (void)mkdir(path, 0700);
}

/* The root which is replaced after its check is not written to */
static int test_root_replaced(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "replaced"));
    testrun(0 == chmod(dir, 0700));

    const char *key = "replaced-secret";

    g_test_root_opened = replace_root;
    errno = 0;
    testrun(!ov_worm_write(dir, "0", key));
    testrun(EPERM == errno);
    g_test_root_opened = NULL;

    testrun(!has_audit_file(dir));
    testrun(!has_audit_file(replaced_root));

    testrun(ov_worm_write(dir, "1", key));
    testrun(has_audit_file(dir));

    // nor are files removed from the one which was opened
    rm_rf(replaced_root, 0);
    g_test_root_opened = replace_root;
    errno = 0;
    testrun(!ov_worm_purge_old_logs(dir, 0));
    testrun(EPERM == errno);
    g_test_root_opened = NULL;
    testrun(has_audit_file(replaced_root));
    testrun(ov_worm_purge_old_logs(dir, 0));

    rm_rf(replaced_root, 0);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The strings of a value are wiped */
static int test_cleanse_value_strings(void) {

    ov_value *v = ov_value_object();
    ov_value *arr = ov_value_array();
    ov_value *s1 = ov_value_string("secret one");
    ov_value *s2 = ov_value_string("secret two");
    testrun(v && arr && s1 && s2);

    testrun(ov_value_array_push(arr, s2));
    testrun(ov_value_object_set(v, "a", s1));
    testrun(ov_value_object_set(v, "b", arr));

    cleanse_value_strings(v, 0);

    const char *a = ov_value_get_string(ov_value_object_get(v, "a"));
    const char *b = ov_value_get_string(ov_value_array_get(arr, 0));
    testrun(a && b);
    for (size_t i = 0; i < strlen("secret one"); i++)
        testrun(0 == a[i]);
    for (size_t i = 0; i < strlen("secret two"); i++)
        testrun(0 == b[i]);

    cleanse_value_strings(NULL, 0);
    ov_value_free(v);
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
    testrun(0 == unlink_file(intent_path));

    struct timeval old_tv[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    testrun(0 == utimes_file(active_file, old_tv));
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

/* Writes to more stores by more threads, in a child: each of them counts */

enum { DEADLOCK_STORES = 2, DEADLOCK_PROCESSES = 2, DEADLOCK_WRITES = 100 };

static int write_to_stores(char dirs[DEADLOCK_STORES][PATH_MAX],
                           const char *key) {

    pthread_t threads[DEADLOCK_STORES];
    struct thread_writer_arg args[DEADLOCK_STORES];
    int ok = 1;

    for (int i = 0; i < DEADLOCK_STORES; i++) {
        args[i] = (struct thread_writer_arg){
            .dir = dirs[i], .key = key, .id = i, .count = DEADLOCK_WRITES};
        if (0 != pthread_create(&threads[i], NULL, thread_writer_fn, &args[i]))
            return 0;
    }

    for (int i = 0; i < DEADLOCK_STORES; i++)
        ok = (0 == pthread_join(threads[i], NULL)) && args[i].ok && ok;

    return ok;
}

/* Two processes, each with a thread for each of two stores: for the kernel
 * the POSIX locks of these were a deadlock (EDEADLK), the writes failed */
static int check_processes_and_stores(void) {

    const char *key = "deadlock-secret";
    char dirs[DEADLOCK_STORES][PATH_MAX] = {{0}};

    /* The mutexes of the stores have to differ, else there is only one lock
     * at a time */
    for (int tries = 0; tries < 20; tries++) {

        for (int i = 0; i < DEADLOCK_STORES; i++)
            testrun(make_temp_dir(dirs[i], "deadlock"));

        if (mutex_of(dirs[0]) != mutex_of(dirs[1]))
            break;

        for (int i = 0; i < DEADLOCK_STORES; i++)
            rm_rf(dirs[i], 0);
    }

    testrun(ov_worm_prepare(key));
    fflush(NULL);

    pid_t pids[DEADLOCK_PROCESSES] = {0};
    for (int i = 0; i < DEADLOCK_PROCESSES; i++) {
        pids[i] = fork();
        if (0 == pids[i]) {
            alarm(200);
            _exit(write_to_stores(dirs, key) ? 0 : 1);
        }
    }

    bool ok = true;
    for (int i = 0; i < DEADLOCK_PROCESSES; i++) {
        int status = 0;
        ok = (0 < pids[i]) && (pids[i] == waitpid(pids[i], &status, 0)) &&
             WIFEXITED(status) && (0 == WEXITSTATUS(status)) && ok;
    }
    testrun(ok);

    for (int i = 0; i < DEADLOCK_STORES; i++) {

        uint8_t *buf = NULL;
        size_t bytes = 0;
        testrun(ov_worm_verify(dirs[i], key, NULL));
        testrun(ov_worm_read(dirs[i], (ov_time){0}, &buf, &bytes, key));
        testrun((size_t)(DEADLOCK_PROCESSES * DEADLOCK_WRITES) ==
                count_lines(buf, bytes));
        free(buf);
        rm_rf(dirs[i], 0);
    }

    return 1;
}

static int test_processes_and_stores(void) {

    testrun(0 < check_processes_and_stores());

#if defined(OFD_LOCKS)
    // and with the POSIX locks, as with an old kernel (reset by test_reset)
    testrun(!atomic_load(&g_no_ofd_locks));
    atomic_store(&g_no_ofd_locks, true);
    testrun(0 < check_processes_and_stores());
#endif

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The lock is the one a former version takes: a POSIX one */

static int posix_lock(const char *dir, short type) {

    char file[PATH_MAX + 16] = {0};
    snprintf(file, sizeof(file), "%s/.lock", dir);

    int fd = open(file, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    struct flock fl = {.l_type = type, .l_whence = SEEK_SET};

    if ((0 <= fd) && (0 != fcntl(fd, F_SETLK, &fl))) {
        int err = errno;
        close(fd);
        errno = err;
        fd = -1;
    }
    return fd;
}

static int former_version = -1; // exit code of it
static char former_dir[PATH_MAX];

/* During a write: is the store locked for another process? */
static void former_version_tries(const char *log_path) {

    UNUSED(log_path);

    pid_t pid = fork();
    if (0 == pid) {
        int fd = posix_lock(former_dir, F_RDLCK);
        _exit(((0 > fd) && ((EAGAIN == errno) || (EACCES == errno))) ? 0 : 1);
    }

    int status = 0;
    if ((0 < pid) && (pid == waitpid(pid, &status, 0)) && WIFEXITED(status))
        former_version = WEXITSTATUS(status);
}

static int test_lock_of_former_version(void) {

    const char *key = "former-secret";
    testrun(make_temp_dir(former_dir, "former"));

    g_test_before_open = former_version_tries;
    testrun(ov_worm_write(former_dir, "0", key));
    g_test_before_open = NULL;
    testrun(0 == former_version);

    // the other way round: a write waits for the lock of the other process

    atomic_int *unlocked = mmap(NULL, sizeof(*unlocked), PROT_READ | PROT_WRITE,
                                MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    testrun(MAP_FAILED != (void *)unlocked);
    int ready[2] = {-1, -1};
    testrun(0 == pipe(ready));

    pid_t pid = fork();
    if (0 == pid) {
        int fd = posix_lock(former_dir, F_WRLCK);
        if ((0 > fd) || (1 != write(ready[1], "x", 1)))
            _exit(1);
        usleep(300 * 1000);
        atomic_store(unlocked, 1);
        _exit(0); // (which unlocks)
    }

    close(ready[1]);
    char x = 0;
    bool locked = (0 < pid) && (1 == read(ready[0], &x, 1));
    close(ready[0]);

    bool written = ov_worm_write(former_dir, "1", key);
    bool waited = (1 == atomic_load(unlocked));

    int status = 0;
    testrun(pid == waitpid(pid, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));
    testrun(0 == munmap(unlocked, sizeof(*unlocked)));

    testrun(locked);
    testrun(written);
    testrun(waited);

    rm_rf(former_dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int forked_result = -1; // exit code of the child

static size_t lock_files_open(void) {

    size_t count = 0;
    for (size_t i = 0; i < STORE_MUTEXES; i++)
        count += (0 != g_lock_files[i]);
    return count;
}

/* During a write: the child does not keep the .lock, which it would have
 * locked as well */
static void fork_during_write(const char *log_path) {

    UNUSED(log_path);

    int fd = -1;
    for (size_t i = 0; i < STORE_MUTEXES; i++) {
        if (0 != g_lock_files[i])
            fd = g_lock_files[i] - 1;
    }

    pid_t pid = fork();
    if (0 == pid)
        _exit(((0 <= fd) && (0 == lock_files_open()) &&
               (-1 == fcntl(fd, F_GETFD)) && (EBADF == errno))
                  ? 0
                  : 1);

    int status = 0;
    if ((0 < pid) && (pid == waitpid(pid, &status, 0)) && WIFEXITED(status))
        forked_result = WEXITSTATUS(status);
}

struct fork_writer_arg {

    const char *dir;
    const char *key;
    atomic_bool stop;
    bool ok;
};

static void *fork_writer_fn(void *userdata) {

    struct fork_writer_arg *arg = userdata;
    arg->ok = true;
    while (!arg->stop && arg->ok)
        arg->ok = ov_worm_write(arg->dir, "parent", arg->key);
    return NULL;
}

/* A child which was forked while another thread writes had the mutex of the
 * store locked for good: its own write never ended */
static int test_fork_while_writing(void) {

#if defined(__APPLE__) && defined(__has_feature)
#if __has_feature(thread_sanitizer)
    // its own locks, not ours, are the ones a child waits for without end
    testrun_log("skipped: ThreadSanitizer of macOS and fork with threads");
    return testrun_log_success();
#endif
#endif

    enum { children = 20 };
    const char *key = "fork-secret";
    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "fork"));

    g_test_before_open = fork_during_write;
    testrun(ov_worm_write(dir, "0", key));
    g_test_before_open = NULL;
    testrun(0 == forked_result);
    testrun(0 == lock_files_open());

    struct fork_writer_arg arg = {.dir = dir, .key = key};
    pthread_t thread;
    fflush(NULL);
    testrun(0 == pthread_create(&thread, NULL, fork_writer_fn, &arg));

    int ok = 0;

    for (int i = 0; i < children; i++) {

        usleep(1000 * (useconds_t)i);

        pid_t pid = fork();
        if (0 == pid) {
            // (hangs: ended by it)
            signal(SIGALRM, SIG_DFL);
            alarm(30);
            _exit(ov_worm_write(dir, "child", key) ? 0 : 1);
        }

        int status = 0;
        if ((0 < pid) && (pid == waitpid(pid, &status, 0)) &&
            WIFEXITED(status) && (0 == WEXITSTATUS(status)))
            ok++;
        else
            break;
    }

    arg.stop = true;
    testrun(0 == pthread_join(thread, NULL));
    testrun(arg.ok);
    testrun(children == ok);
    testrun(ov_worm_verify(dir, key, NULL));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* As root on Linux: the files are append-only, for root as well, and what has
 * to change or remove them still does */
static int test_append_only_of_root(void) {

#if OV_ARCH == OV_LINUX

    if (0 != geteuid())
        return testrun_log_skipped("needs root");

    const char *key = "root-append";
    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "append"));
    testrun(ov_worm_write(dir, "0", key));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));

    /* Whether it can be set here at all: by the capability and the file
     * system, tried with a file of its own */
    char other[PATH_MAX + 16] = {0};
    snprintf(other, sizeof(other), "%s/other", dir);
    testrun(write_raw_file(other, (const uint8_t *)"x", 1));
    int fd = open(other, O_RDONLY | O_CLOEXEC);
    testrun(0 <= fd);
    int flags = 0;
    bool possible = (0 == ioctl(fd, FS_IOC_GETFLAGS, &flags));
    flags |= FS_APPEND_FL;
    possible = possible && (0 == ioctl(fd, FS_IOC_SETFLAGS, &flags));
    close(fd);

    if (!possible) {
        rm_rf(dir, 0);
        return testrun_log_skipped("FS_APPEND_FL cannot be set in /tmp");
    }

    fd = open(file, O_RDONLY | O_CLOEXEC);
    testrun(0 <= fd);
    flags = 0;
    testrun(0 == ioctl(fd, FS_IOC_GETFLAGS, &flags));
    close(fd);
    testrun(0 != (flags & FS_APPEND_FL));

    testrun(0 != truncate(file, 0));
    testrun(EPERM == errno);
    testrun(0 != unlink(file));
    testrun(EPERM == errno);
    testrun(0 > open(file, O_WRONLY | O_CLOEXEC));
    testrun(EPERM == errno);

    testrun(ov_worm_write(dir, "1", key));
    testrun(is_readable(file, key, 2));

    // cut by a crash: the next write removes the rest, and sets it again
    char enc_path[PATH_MAX + 16] = {0};
    snprintf(enc_path, sizeof(enc_path), "%s/.enc", dir);
    uint8_t *enc = NULL;
    size_t enc_len = 0;
    struct stat st = {0};
    testrun(read_raw_file(enc_path, &enc, &enc_len));
    testrun(ov_worm_write(dir, "lost", key));
    testrun(write_raw_file(enc_path, enc, enc_len));
    free(enc);
    testrun(0 == stat(file, &st));
    testrun(0 == truncate_file(file, st.st_size - 1));
    testrun(ov_worm_write(dir, "2", key));
    testrun(is_readable(file, key, 3));
    testrun(0 != unlink(file));

    testrun(ov_worm_remove_file(file));
    testrun(0 != access(file, F_OK));

    // removed as too old: its times are set before it is append-only
    testrun(ov_worm_write(dir, "3", key));
    char old_log[PATH_MAX + 32] = {0};
    snprintf(old_log, sizeof(old_log), "%s/audit_2020-01-01.log", dir);
    testrun(write_raw_file(old_log, (const uint8_t *)"old", 3));
    struct timeval tv[2] = {{.tv_sec = 1000}, {.tv_sec = 1000}};
    testrun(0 == utimes_file(old_log, tv));
    enforce_os_append_only(old_log);
    testrun(0 != unlink(old_log));
    testrun(ov_worm_purge_old_logs(dir, 5));
    testrun(0 != access(old_log, F_OK));
    testrun(0 == access(file, F_OK));

    testrun(remove_tree(dir));
    return testrun_log_success();

#else

    return testrun_log_skipped("Linux only");

#endif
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

/* As a new process: another salt, no key and no file known */
static void as_new_process(void) {

    pthread_mutex_lock(&g_kdf_mutex);
    checked_files_clear();
    memset(g_kdf_cache, 0, sizeof(g_kdf_cache));
    g_salt_set = false;
    pthread_mutex_unlock(&g_kdf_mutex);
}

/* The records read of file, -1 with errno if it cannot be read */
static ssize_t records_of(const char *file, const char *key) {

    uint8_t *text = NULL;
    size_t bytes = 0;

    if (!ov_worm_read_file(file, &text, &bytes, key))
        return -1;

    ssize_t count = (ssize_t)count_lines(text, bytes);
    free(text);
    return count;
}

static bool is_not_of(const char *file, const char *key) {

    errno = 0;
    return (-1 == records_of(file, key)) && (OV_WORM_ERRNO_KEY == errno);
}

static bool is_damaged(const char *file, const char *key) {

    errno = 0;
    return (-1 == records_of(file, key)) && (EBADMSG == errno);
}

static bool flip_octet(const char *file, off_t at) {

    allow_change(file);
    int fd = open(file, O_RDWR | O_CLOEXEC);
    uint8_t octet = 0;
    bool ok = (0 <= fd) && (1 == pread(fd, &octet, 1, at));
    octet ^= 1;
    ok = ok && (1 == pwrite(fd, &octet, 1, at));
    if (0 <= fd)
        close(fd);
    return ok;
}

static int verify_errno(const char *dir, const char *key) {

    errno = 0;
    return ov_worm_verify(dir, key, NULL) ? 0 : errno;
}

/* A record of another key was appended to the file of the day: the write
 * succeeded, and no key read the file any more */
static int test_changed_key(void) {

    char dir[PATH_MAX] = {0};
    char file[4][PATH_MAX] = {{0}};
    testrun(make_temp_dir(dir, "newkey"));
    testrun(format_log_filename(dir, ov_timestamp_create(), file[0],
                                sizeof(file[0])));
    for (int i = 1; i < 4; i++)
        snprintf(file[i], sizeof(file[i]), "%.200s.%03d", file[0], i);

    g_kdf_iterations = 1000;

    testrun(ov_worm_write(dir, "one", "A"));
    testrun(ov_worm_write(dir, "two", "A"));
    testrun(0 == verify_errno(dir, "A"));

    // the key was changed, and the process started again

    as_new_process();
    testrun(ov_worm_write(dir, "three", "B"));
    testrun(ov_worm_write(dir, "four", "B"));
    testrun(ov_worm_write(dir, "five", "B"));

    testrun(2 == records_of(file[0], "A"));
    testrun(3 == records_of(file[1], "B"));
    testrun(is_not_of(file[0], "B"));
    testrun(is_not_of(file[1], "A"));
    testrun(0 != access(file[2], F_OK));

    // never fine as a whole, but nothing was changed

    bool complete = true;
    errno = 0;
    testrun(!ov_worm_verify(dir, "A", &complete));
    testrun(OV_WORM_ERRNO_KEY == errno);
    testrun(!complete);
    testrun(OV_WORM_ERRNO_KEY == verify_errno(dir, "B"));
    testrun(OV_WORM_ERRNO_KEY == verify_errno(dir, "C"));

    // two keys of one process, which have one salt

    testrun(ov_worm_write(dir, "six", "A"));
    testrun(ov_worm_write(dir, "seven", "A"));
    testrun(2 == records_of(file[2], "A"));
    testrun(OV_WORM_ERRNO_KEY == verify_errno(dir, "A"));
    testrun(OV_WORM_ERRNO_KEY == verify_errno(dir, "B"));

    // a change is told by the key of the file, or by any if it is cut

    testrun(flip_octet(file[1], OV_WORM_HEADER_LEN + 5));
    testrun(is_damaged(file[1], "B"));
    testrun(EBADMSG == verify_errno(dir, "B"));
    testrun(flip_octet(file[1], OV_WORM_HEADER_LEN + 5));
    testrun(3 == records_of(file[1], "B"));

    // the last record of a former file: the one behind it does not follow

    struct stat st = {0};
    testrun(0 == stat(file[1], &st));
    testrun(flip_octet(file[1], st.st_size - 1));
    testrun(is_damaged(file[1], "B"));
    testrun(is_not_of(file[1], "A"));
    testrun(EBADMSG == verify_errno(dir, "A"));
    testrun(EBADMSG == verify_errno(dir, "B"));
    testrun(flip_octet(file[1], st.st_size - 1));

    // the one written last, also with a key which does not read it

    testrun(0 == stat(file[2], &st));
    testrun(0 == truncate_file(file[2], st.st_size / 2));
    testrun(is_damaged(file[2], "A"));
    testrun(is_damaged(file[2], "B"));
    testrun(EBADMSG == verify_errno(dir, "A"));
    testrun(EBADMSG == verify_errno(dir, "B"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A file of another key which is missing is noticed where a file of the key
 * follows it */
static int test_changed_key_file_missing(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    char part[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "newkey_gone"));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));
    snprintf(part, sizeof(part), "%.200s.001", file);

    g_kdf_iterations = 1000;

    testrun(ov_worm_write(dir, "one", "A"));
    testrun(ov_worm_write(dir, "two", "B"));
    testrun(ov_worm_write(dir, "three", "A"));
    testrun(OV_WORM_ERRNO_KEY == verify_errno(dir, "A"));
    testrun(0 == unlink_file(part));
    testrun(EBADMSG == verify_errno(dir, "A"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The key of the last record is checked once per process and file */
static int test_changed_key_cost(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "newkey_cost"));

    g_kdf_iterations = 1000;

    testrun(ov_worm_write(dir, "one", "A"));

    as_new_process();
    atomic_store(&g_derivations, 0);

    // its own one, and the one of the record of the other process
    testrun(ov_worm_write(dir, "two", "A"));
    testrun(2 == atomic_load(&g_derivations));

    for (int i = 0; i < 5; i++)
        testrun(ov_worm_write(dir, "more", "A"));
    testrun(2 == atomic_load(&g_derivations));

    char file[PATH_MAX] = {0};
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));
    testrun(7 == records_of(file, "A"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Two processes with a key each in turns: there are not files without end, no
 * record is refused */
static int test_changed_key_all_the_time(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    char part[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "newkey_turns"));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));

    g_kdf_iterations = 1000;
    g_max_key_parts = 2;

    for (int i = 0; i < 4; i++) {
        testrun(ov_worm_write(dir, "a", "A"));
        testrun(ov_worm_write(dir, "b", "B"));
    }

    snprintf(part, sizeof(part), "%.200s.001", file);
    testrun(1 == records_of(file, "A"));
    testrun(1 == records_of(part, "B"));
    snprintf(part, sizeof(part), "%.200s.002", file);
    testrun(0 == access(part, F_OK));
    testrun(is_damaged(part, "A")); // records of both of them
    testrun(is_damaged(part, "B"));
    snprintf(part, sizeof(part), "%.200s.003", file);
    testrun(0 != access(part, F_OK));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A file without .intent whose last record is not known, and one which is none
 * of ours: nothing is appended to it */
static int test_changed_key_no_intent(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    char part[PATH_MAX] = {0};
    char intent_file[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "newkey_intent"));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));
    snprintf(part, sizeof(part), "%.200s.001", file);
    snprintf(intent_file, sizeof(intent_file), "%.200s/.intent", dir);

    g_kdf_iterations = 1000;

    testrun(ov_worm_write(dir, "one", "A"));
    testrun(ov_worm_write(dir, "two", "A"));
    testrun(0 == unlink(intent_file));
    as_new_process();
    testrun(ov_worm_write(dir, "three", "A"));
    testrun(3 == records_of(file, "A"));

    testrun(0 == unlink(intent_file));
    as_new_process();
    testrun(ov_worm_write(dir, "four", "B"));
    testrun(3 == records_of(file, "A"));
    testrun(1 == records_of(part, "B"));

    rm_rf(dir, 0);

    testrun(0 == mkdir(dir, 0700));
    testrun(write_raw_file(file, (const uint8_t *)"no record", 9));
    testrun(ov_worm_write(dir, "one", "A"));
    testrun(1 == records_of(part, "A"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Why a read failed */
static int test_errno(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    char small[4] = {0};
    uint8_t *buf = (uint8_t *)small;
    size_t bytes = sizeof(small);
    testrun(make_temp_dir(dir, "errno"));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));

    g_kdf_iterations = 1000;

    errno = 0;
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, "A"));
    testrun(ENOENT == errno);

    testrun(ov_worm_write(dir, "one", "A"));

    errno = 0;
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, "A"));
    testrun(ENOBUFS == errno);
    testrun(sizeof(small) == bytes);

    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, "B"));
    testrun(OV_WORM_ERRNO_KEY == errno);
    testrun(!ov_worm_read(dir, (ov_time){0}, &buf, &bytes, ""));
    testrun(EINVAL == errno);
    testrun(!ov_worm_read(dir, (ov_time){.year = 2026, .month = 13, .day = 1},
                          &buf, &bytes, "A"));
    testrun(EINVAL == errno);
    testrun(!ov_worm_read_file(dir, &buf, &bytes, "A"));
    testrun(EPERM == errno);
    testrun(EINVAL == verify_errno(dir, ""));
    testrun(ENOENT == verify_errno("/nonexistent_ov_worm_dir", "A"));

    // a success leaves it as it is
    errno = ERANGE;
    testrun(1 == records_of(file, "A"));
    testrun(ERANGE == errno);

    testrun(ov_worm_write(dir, "two", "A"));
    testrun(flip_octet(file, OV_WORM_HEADER_LEN + 5));
    testrun(is_damaged(file, "A"));
    testrun(is_not_of(file, "B"));
    testrun(EBADMSG == verify_errno(dir, "A"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Files a write which was interrupted has left */
static int test_purge_temp_files(void) {

    char dir[PATH_MAX] = {0};
    char temp[PATH_MAX] = {0};
    char other[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "temp"));
    snprintf(temp, sizeof(temp), "%.200s/.enc.tmp.4711.0815abcd", dir);
    snprintf(other, sizeof(other), "%.200s/.enc.tmp", dir);

    testrun(ov_worm_write(dir, "one", "A"));
    testrun(write_raw_file(temp, (const uint8_t *)"x", 1));
    testrun(write_raw_file(other, (const uint8_t *)"x", 1));

    testrun(ov_worm_purge_old_logs(dir, 10));
    testrun(0 != access(temp, F_OK));
    testrun(0 == access(other, F_OK));
    testrun(0 == verify_errno(dir, "A"));
    testrun(ov_worm_write(dir, "two", "A"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static pthread_t cancelled_writer;

static void cancel_writer(const char *log_path) {

    UNUSED(log_path);
    pthread_cancel(cancelled_writer);
    pthread_testcancel();
}

static atomic_bool cancel_go = false;

static void *write_until_cancelled(void *dir) {

    while (!atomic_load(&cancel_go))
        usleep(100);

    (void)ov_worm_write(dir, "cancelled", "A");
    pthread_testcancel();
    return NULL;
}

/* A thread which was cancelled left the store locked */
static int test_cancelled(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    void *result = NULL;
    testrun(make_temp_dir(dir, "cancel"));
    testrun(format_log_filename(dir, ov_timestamp_create(), file,
                                sizeof(file)));

    atomic_store(&cancel_go, false);
    g_test_before_open = cancel_writer;
    testrun(0 == pthread_create(&cancelled_writer, NULL, write_until_cancelled,
                                dir));
    atomic_store(&cancel_go, true);
    testrun(0 == pthread_join(cancelled_writer, &result));
    g_test_before_open = NULL;
    testrun(PTHREAD_CANCELED == result);

    struct stat st = {0};
    testrun(0 == stat(dir, &st));
    int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    testrun(0 <= dfd);
    pthread_mutex_t *mutex = store_mutex(dfd);
    close(dfd);
    testrun(0 == pthread_mutex_trylock(mutex));
    pthread_mutex_unlock(mutex);

    testrun(ov_worm_write(dir, "next", "A"));
    testrun(2 == records_of(file, "A"));

    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A record of a later version was told as one which was changed: after an
 * update and back again the log of the audit looked forged */
static int test_record_of_later_version(void) {

    /* A key of this test only: the process knows the files it checked by inode,
     * name and key, and the inode of a file of a former test is used again */
    static const char *key = "key of the later version";

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    testrun(make_temp_dir(dir, "later"));
    testrun(
        format_log_filename(dir, ov_timestamp_create(), file, sizeof(file)));

    testrun(ov_worm_write(dir, "one", key));
    testrun(ov_worm_write(dir, "two", key));

    uint8_t *raw = NULL;
    size_t length = 0;
    testrun(read_raw_file(file, &raw, &length));

    // the second record, and the first one
    const size_t second = OV_WORM_HEADER_LEN + read_be32(raw + OV_WORM_MAGIC_LEN);
    const size_t at[] = {second, 0};

    for (size_t i = 0; i < 2; i++) {

        uint8_t *version = raw + at[i] + OV_WORM_MAGIC_LEN - 1;
        uint8_t *text = NULL;
        size_t bytes = 0;

        *version = OV_WORM_VERSION + 1;
        testrun(write_raw_file(file, raw, length));
        testrun(!ov_worm_read_file(file, &text, &bytes, key));
        testrun(ENOTSUP == errno);
        testrun(!text);
        testrun(ENOTSUP == verify_errno(dir, key));

        // no version at all
        *version = 0;
        testrun(write_raw_file(file, raw, length));
        testrun(EBADMSG == verify_errno(dir, key));

        *version = OV_WORM_VERSION;
    }

    /* The next record goes to a file of its own, nothing is lost. (A new file:
     * the process knows the one it checked by its inode, and it is a new
     * process which finds records of a later version. Written while the former
     * one is there: the inode of a file removed may be used again at once.) */
    char other[PATH_MAX] = {0};
    snprintf(other, sizeof(other), "%.4000s/other", dir);
    raw[second + OV_WORM_MAGIC_LEN - 1] = OV_WORM_VERSION + 1;
    testrun(write_raw_file(other, raw, length));
    testrun(0 == rename(other, file));
    testrun(ov_worm_write(dir, "three", key));
    snprintf(file + strlen(file), sizeof(file) - strlen(file), ".001");
    testrun(0 == access(file, F_OK));

    free(raw);
    rm_rf(dir, 0);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Stores written by ov_worm of e55d7489^ (4.0.0, records of version 1) and of
 * 4.6.11 (version 2), three records each, the key is "key" */
static int test_stores_of_former_versions(void) {

    static const char *names[] = {"audit_2026-12-22.log", ".enc", ".intent",
                                  ".lock"};

    for (int version = 1; version < 3; version++) {

        char store[PATH_MAX] = {0};
        char file[PATH_MAX] = {0};
        char dir[PATH_MAX] = {0};
        bool complete = false;

        snprintf(store, sizeof(store), "%.200s/store_v%d",
                 OV_TEST_RESOURCE_DIR, version);
        snprintf(file, sizeof(file), "%.250s/%s", store, names[0]);

        uint8_t *text = NULL;
        size_t bytes = 0;
        testrun(ov_worm_read(store,
                             (ov_time){.year = 2026, .month = 12, .day = 22},
                             &text, &bytes, "key"));
        testrun(3 == count_lines(text, bytes));
        testrun(strstr((char *)text, "record 1"));
        testrun(strstr((char *)text, "record 3"));
        free(text);

        testrun(ov_worm_verify(store, "key", &complete));
        testrun(complete);
        testrun(is_not_of(file, "another key"));
        testrun(OV_WORM_ERRNO_KEY == verify_errno(store, "another key"));

        // a copy of it is continued

        testrun(make_temp_dir(dir, "former"));
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {

            uint8_t *raw = NULL;
            size_t length = 0;
            char from[PATH_MAX] = {0};
            char to[PATH_MAX] = {0};
            snprintf(from, sizeof(from), "%.250s/%s", store, names[i]);
            snprintf(to, sizeof(to), "%.200s/%s", dir, names[i]);
            testrun(read_raw_file(from, &raw, &length));
            testrun(write_raw_file(to, raw, length));
            free(raw);
        }

        testrun(ov_worm_write(dir, "record 4", "key"));
        testrun(ov_worm_verify(dir, "key", &complete));
        testrun(complete);

        // of the same day: with the key of the file, and with another one

        char path[PATH_MAX] = {0};
        uint8_t fingerprint[OV_WORM_SHA256_LEN] = {0};
        ov_time day = {.year = 2026, .month = 12, .day = 22};
        snprintf(file, sizeof(file), "%.200s/%s", dir, names[0]);

        testrun(key_fingerprint("key", fingerprint));
        testrun(select_log_file(dir, day, 10, "", 0, NULL, 0, "key",
                                fingerprint, path, sizeof(path)));
        testrun(0 == strcmp(path, file));
        testrun(key_fingerprint("new key", fingerprint));
        testrun(select_log_file(dir, day, 10, "", 0, NULL, 0, "new key",
                                fingerprint, path, sizeof(path)));
        testrun(0 == strcmp(path + strlen(file), ".001"));

        rm_rf(dir, 0);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static struct rlimit limit_file_size;

/* What a test which failed has left spoiled the ones after it */
static void test_reset(void) {

    g_test_before_open = NULL;
    g_test_root_opened = NULL;
    g_test_verify = NULL;
    g_test_verify_file = NULL;
    g_test_unreadable = NULL;
    g_test_unsynced = NULL;
    g_max_file_len = OV_WORM_MAX_FILE_LEN;
    g_kdf_iterations = OV_WORM_KDF_ITERATIONS;
    g_max_key_parts = 900;
#if defined(OFD_LOCKS)
    atomic_store(&g_no_ofd_locks, false);
#endif
    setrlimit(RLIMIT_FSIZE, &limit_file_size);
    signal(SIGXFSZ, SIG_DFL);
}

#define worm_test(test)                                                        \
    do {                                                                       \
        test_reset();                                                          \
        testrun_test(test);                                                    \
    } while (0)

int all_tests(void) {

    getrlimit(RLIMIT_FSIZE, &limit_file_size);

    testrun_init();
    worm_test(test_parameter_validation);
    worm_test(test_write_and_read_roundtrip);
    worm_test(test_random_nonce_and_wrong_key);
    worm_test(test_tampering_and_chain_integrity);
    worm_test(test_empty_file_and_symlink_rejection);
    worm_test(test_remove_and_purge_old_logs);
    worm_test(test_concurrent_threads);
    worm_test(test_stores_do_not_wait);
    worm_test(test_processes_and_stores);
    worm_test(test_lock_of_former_version);
    worm_test(test_no_plaintext_is_left);
    worm_test(test_interrupted_write);
    worm_test(test_next_file);
    worm_test(test_failed_first_write);
    worm_test(test_next_file_is_not_left);
    worm_test(check_part_no_regular_file);
    worm_test(test_cut_off);
    worm_test(check_unreadable_record);
    worm_test(test_read_while_writing);
    worm_test(test_key_derivation_versions);
    worm_test(test_key_is_derived_once);
    worm_test(test_enc_written_but_not_synced);
    worm_test(test_verify);
    worm_test(test_verify_while_writing);
    worm_test(test_verify_while_files_change);
    worm_test(test_read_error_is_no_damage);
    worm_test(test_read_error_is_logged_once);
    worm_test(test_verify_store_replaced);
    worm_test(test_fifo_swapped_in);
    worm_test(test_root_not_private);
    worm_test(test_root_not_own);
    worm_test(test_root_replaced);
    worm_test(test_cleanse_value_strings);
    worm_test(test_fifo_files_of_root);
    worm_test(test_lock_not_regular_errno);
    worm_test(test_root_trailing_slash);
    worm_test(test_root_not_a_directory);
    worm_test(test_purge_root_not_private);
    worm_test(test_second_pass_hardening);
    worm_test(test_many_processes);
    worm_test(test_fork_while_writing);
    worm_test(test_append_only_of_root);
    worm_test(test_changed_key);
    worm_test(test_changed_key_file_missing);
    worm_test(test_changed_key_cost);
    worm_test(test_changed_key_all_the_time);
    worm_test(test_changed_key_no_intent);
    worm_test(test_errno);
    worm_test(test_purge_temp_files);
    worm_test(test_cancelled);
    worm_test(test_stores_of_former_versions);
    worm_test(test_record_of_later_version);
    worm_test(test_teardown_again); // the last one: tears all down

    return testrun_counter;
}

testrun_run(all_tests);
