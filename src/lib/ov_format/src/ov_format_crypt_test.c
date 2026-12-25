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
        @file           ov_format_crypt_test.c
        @author         Markus Töpfer
        @date           2026-12-16

        ------------------------------------------------------------------------
*/
#include <openssl/evp.h>
#include <pthread.h>

/* Counts the derivations run */
static int counted_pbkdf2(const char *pass, int passlen,
                          const unsigned char *salt, int saltlen, int iter,
                          const EVP_MD *digest, int keylen,
                          unsigned char *out);
#define PKCS5_PBKDF2_HMAC counted_pbkdf2

#include "ov_format_crypt.c"

#undef PKCS5_PBKDF2_HMAC

#include <ov_base/ov_dir.h>
#include <ov_test/testrun.h>

#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/wait.h>
#include <time.h>

#define KEY "some key"

/*----------------------------------------------------------------------------*/

static pthread_mutex_t g_count_lock = PTHREAD_MUTEX_INITIALIZER;
static size_t g_count = 0;
// a derivation waits until so many need one, set without threads
static size_t g_wait_for_users = 0;
// ... and as long as this is set
static atomic_bool g_hold = false;

static size_t derivation_users(void) {

    size_t users = 0;
    pthread_mutex_lock(&g_master_lock);
    for (const Derivation *d = g_derivations; d; d = d->next) users += d->users;
    pthread_mutex_unlock(&g_master_lock);
    return users;
}

static int counted_pbkdf2(const char *pass, int passlen,
                          const unsigned char *salt, int saltlen, int iter,
                          const EVP_MD *digest, int keylen,
                          unsigned char *out) {

    pthread_mutex_lock(&g_count_lock);
    ++g_count;
    pthread_mutex_unlock(&g_count_lock);

    for (size_t i = 0; (i < 10000) && (derivation_users() < g_wait_for_users);
         i++)
        usleep(1000);

    const time_t until = time(NULL) + 30;
    while (g_hold && (time(NULL) < until))
        usleep(1000);

    return PKCS5_PBKDF2_HMAC(pass, passlen, salt, saltlen, iter, digest,
                             keylen, out);
}

static size_t derivations_run(void) {

    pthread_mutex_lock(&g_count_lock);
    size_t count = g_count;
    pthread_mutex_unlock(&g_count_lock);
    return count;
}

/*----------------------------------------------------------------------------*/

static bool make_root(char root[PATH_MAX]) {

    snprintf(root, PATH_MAX, "/tmp/ov_format_crypt_test_XXXXXX");
    return NULL != mkdtemp(root);
}

static void fill(uint8_t *data, size_t size) {

    for (size_t i = 0; i < size; i++) data[i] = (uint8_t)(i * 7 + i / 256);
}

/* Write size bytes in pieces */
static bool write_file(const char *path, size_t size, size_t piece) {

    uint8_t *data = calloc(1, size + 1);
    fill(data, size);

    ov_format *file = ov_format_open(path, OV_WRITE);
    ov_format *self = ov_format_crypt_writer(file, KEY);
    bool ok = (NULL != self);

    for (size_t at = 0; ok && (at < size); at += piece) {
        size_t bytes = (piece < size - at) ? piece : size - at;
        ov_buffer chunk = {.start = data + at, .length = bytes};
        ok = (ssize_t)bytes == ov_format_payload_write_chunk(self, &chunk);
    }

    bool closed = false;
    ov_format_close_checked(self, &closed);
    free(data);
    return ok && closed;
}

/* Change or cut a file. @param at  -1: none is changed */
static bool damage(const char *path, long at, off_t size) {

    FILE *file = fopen(path, "r+");
    bool ok = (NULL != file);

    if (ok && (0 <= at)) {
        fseek(file, at, SEEK_SET);
        int old = fgetc(file);
        fseek(file, at, SEEK_SET);
        ok = (EOF != fputc(old ^ 1, file));
    }

    if (file) fclose(file);
    return ok && ((0 > size) || (0 == truncate(path, size)));
}

/*----------------------------------------------------------------------------*/

int test_sizes(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    static const size_t sizes[] = {
        0, 1, CHUNK_BYTES - 1, CHUNK_BYTES, CHUNK_BYTES + 1, 3 * CHUNK_BYTES,
        10 * CHUNK_BYTES + 77};
    static uint8_t want[20 * CHUNK_BYTES] = {0};
    static uint8_t got[20 * CHUNK_BYTES] = {0};
    fill(want, sizeof(want));

    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {

        const size_t size = sizes[i];
        testrun(write_file(path, size, 1 + 333 * i));

        ov_format_crypt_reader *self = ov_format_crypt_reader_open(path, KEY);
        testrun(self);
        testrun(ov_format_crypt_reader_is_complete(self));
        testrun(size == ov_format_crypt_reader_size(self));

        memset(got, 0, sizeof(got));
        testrun((ssize_t)size ==
                ov_format_crypt_reader_read(self, 0, got, sizeof(got)));
        testrun(0 == memcmp(want, got, size));

        // any part of it
        for (size_t at = 0; at < size; at += 701) {
            size_t bytes = (1500 < size - at) ? 1500 : size - at;
            testrun((ssize_t)bytes ==
                    ov_format_crypt_reader_read(self, at, got, 1500));
            testrun(0 == memcmp(want + at, got, bytes));
        }

        testrun(0 == ov_format_crypt_reader_read(self, size, got, 10));
        testrun(0 == ov_format_crypt_reader_read(self, UINT64_MAX, got, 10));
        testrun(!ov_format_crypt_reader_free(self));
    }

    // nothing of it is readable
    FILE *file = fopen(path, "r");
    size_t bytes = fread(got, 1, sizeof(got), file);
    fclose(file);
    for (size_t i = 0; i + 16 < bytes; i++)
        testrun(0 != memcmp(want, got + i, 16));

    testrun(!ov_format_crypt_writer(NULL, KEY));
    testrun(!ov_format_crypt_reader_open(NULL, KEY));
    testrun(!ov_format_crypt_reader_open(root, KEY));
    testrun(!ov_format_crypt_reader_open("/nowhere", KEY));
    testrun(!ov_format_crypt_reader_free(NULL));
    testrun(0 == ov_format_crypt_reader_size(NULL));
    testrun(-1 == ov_format_crypt_reader_read(NULL, 0, got, 1));

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t masters_kept(void);
static void forget_writers(void);

static bool read_header(const char *path, uint8_t header[HEADER_BYTES_V3]) {

    FILE *file = fopen(path, "r");
    if (!file) return false;
    bool ok = (HEADER_BYTES_V3 == fread(header, 1, HEADER_BYTES_V3, file));
    fclose(file);
    return ok;
}

/* The key of a file is derived with PBKDF2, of the first ones by HMAC only,
 * which are read still */
int test_versions(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    uint8_t want[3 * CHUNK_BYTES] = {0};
    uint8_t got[3 * CHUNK_BYTES] = {0};
    uint8_t magic[MAGIC_BYTES] = {0};
    fill(want, sizeof(want));

    const uint8_t *versions[] = {MAGIC_V3, MAGIC_PBKDF2, MAGIC};
    const char *names[] = {"OVRECEN3", "OVRECEN2", "OVRECENC"};

    for (size_t v = 0; v < 3; v++) {

        g_write_magic = versions[v];
        testrun(write_file(path, sizeof(want), 1));
        g_write_magic = MAGIC_V3;

        FILE *file = fopen(path, "r");
        testrun(file);
        testrun(MAGIC_BYTES == fread(magic, 1, MAGIC_BYTES, file));
        fclose(file);
        testrun(0 == memcmp(magic, names[v], MAGIC_BYTES));

        struct stat st = {0};
        testrun(0 == stat(path, &st));
        testrun((off_t)(((0 == v) ? HEADER_BYTES_V3 : HEADER_BYTES) +
                        3 * SEALED_BYTES) == st.st_size);

        ov_format_crypt_reader *self =
            ov_format_crypt_reader_open_strict(path, KEY, true, false);
        testrun(self);
        testrun(ov_format_crypt_reader_is_encrypted(self));
        testrun((ssize_t)sizeof(want) ==
                ov_format_crypt_reader_read(self, 0, got, sizeof(got)));
        testrun(0 == memcmp(want, got, sizeof(want)));
        testrun(!ov_format_crypt_reader_free(self));

        testrun(!ov_format_crypt_reader_open(path, "another key"));
    }

    /* Version 3: the salt of PBKDF2 is one of the header, a random one of
     * each process (and secret) which writes: PBKDF2 runs once for all of
     * its files, not for each. Another process has another one. */
    char other[PATH_MAX + 10] = {0};
    snprintf(other, sizeof(other), "%s/other", root);
    uint8_t first[HEADER_BYTES_V3] = {0};
    uint8_t second[HEADER_BYTES_V3] = {0};

    testrun(write_file(path, sizeof(want), 1));
    const size_t kept = masters_kept();
    testrun(write_file(other, sizeof(want), 1));
    testrun(kept == masters_kept());
    testrun(read_header(path, first));
    testrun(read_header(other, second));
    testrun(0 == memcmp(first + MAGIC_BYTES, second + MAGIC_BYTES,
                        KDF_SALT_BYTES));
    testrun(0 != memcmp(first + MAGIC_BYTES + KDF_SALT_BYTES,
                        second + MAGIC_BYTES + KDF_SALT_BYTES, SALT_BYTES));

    // as if of another process
    forget_writers();
    testrun(write_file(other, sizeof(want), 1));
    testrun(read_header(other, second));
    testrun(0 != memcmp(first + MAGIC_BYTES, second + MAGIC_BYTES,
                        KDF_SALT_BYTES));

    const char *both[] = {path, other};
    for (size_t i = 0; i < 2; i++) {
        ov_format_crypt_reader *self =
            ov_format_crypt_reader_open_strict(both[i], KEY, true, false);
        testrun(self);
        testrun((ssize_t)sizeof(want) ==
                ov_format_crypt_reader_read(self, 0, got, sizeof(got)));
        testrun(0 == memcmp(want, got, sizeof(want)));
        testrun(!ov_format_crypt_reader_free(self));
    }

    // the salt of PBKDF2 is authenticated
    testrun(damage(other, MAGIC_BYTES + 3, -1));
    testrun(!ov_format_crypt_reader_open(other, KEY));

    // the version is no choice of who changes the file
    testrun(write_file(path, sizeof(want), 1));
    FILE *file = fopen(path, "r+");
    testrun(file);
    testrun(MAGIC_BYTES == fwrite(MAGIC, 1, MAGIC_BYTES, file));
    fclose(file);
    testrun(!ov_format_crypt_reader_open(path, KEY));

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_damaged(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    uint8_t got[5 * CHUNK_BYTES] = {0};
    const off_t end = HEADER_BYTES_V3 + 3 * SEALED_BYTES;

    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    // another key
    testrun(write_file(path, 3 * CHUNK_BYTES, 100));
    testrun(!ov_format_crypt_reader_open(path, "some kex"));
    testrun(!ov_format_crypt_reader_open(path, ""));
    testrun(!ov_format_crypt_reader_open(path, NULL));

    // the salt, or the end is changed
    testrun(damage(path, MAGIC_BYTES, -1));
    testrun(!ov_format_crypt_reader_open(path, KEY));
    testrun(write_file(path, 3 * CHUNK_BYTES, 100));
    testrun(damage(path, (long)end - 1, -1));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
    ov_format_crypt_reader *self = ov_format_crypt_reader_open(path, KEY);
    testrun(self);
    testrun(!ov_format_crypt_reader_is_complete(self));
    testrun(2 * CHUNK_BYTES == ov_format_crypt_reader_size(self));
    testrun(!ov_format_crypt_reader_free(self));

    // something before: the rest is readable
    testrun(write_file(path, 3 * CHUNK_BYTES, 100));
    testrun(damage(path, HEADER_BYTES_V3 + 5, -1));
    self = ov_format_crypt_reader_open(path, KEY);
    testrun(self);
    testrun(-1 == ov_format_crypt_reader_read(self, 0, got, 10));
    testrun(10 == ov_format_crypt_reader_read(self, CHUNK_BYTES, got, 10));
    testrun(-1 == ov_format_crypt_reader_read(self, 0, got, sizeof(got)));
    ov_format_crypt_reader_free(self);

    // cut after a chunk, or within one: as if the writer crashed
    static const off_t cuts[] = {1, TAG_BYTES, 500, SEALED_BYTES};
    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {
        testrun(write_file(path, 3 * CHUNK_BYTES, 100));
        testrun(damage(path, -1, end - cuts[i]));
        self = ov_format_crypt_reader_open(path, KEY);
        testrun(self);
        testrun(!ov_format_crypt_reader_is_complete(self));
        testrun(2 * CHUNK_BYTES == ov_format_crypt_reader_size(self));
        testrun(2 * CHUNK_BYTES ==
                ov_format_crypt_reader_read(self, 0, got, sizeof(got)));
        ov_format_crypt_reader_free(self);
    }

    // nothing but the header
    testrun(damage(path, -1, HEADER_BYTES_V3));
    self = ov_format_crypt_reader_open(path, KEY);
    testrun(self);
    testrun(!ov_format_crypt_reader_is_complete(self));
    testrun(0 == ov_format_crypt_reader_size(self));
    ov_format_crypt_reader_free(self);

    // truncated header with encrypted magic must fail closed (not plaintext)
    testrun(damage(path, -1, MAGIC_BYTES));
    testrun(!ov_format_crypt_reader_open(path, KEY));
    testrun(!ov_format_crypt_reader_open(path, NULL));

    // not encrypted
    FILE *file = fopen(path, "w");
    fputs("some text, which has more characters than a header", file);
    fclose(file);
    self = ov_format_crypt_reader_open(path, NULL);
    testrun(self);
    testrun(ov_format_crypt_reader_is_complete(self));
    testrun(50 == ov_format_crypt_reader_size(self));
    testrun(4 == ov_format_crypt_reader_read(self, 5, got, 4));
    testrun(0 == memcmp("text", got, 4));
    ov_format_crypt_reader_free(self);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct FailingSink {

    size_t fail_at;
    size_t calls;

} FailingSink;

static ssize_t sink_write(ov_format *lower, const ov_buffer *chunk,
                          void *data) {

    (void)lower;
    FailingSink *sink = data;
    sink->calls++;
    if (sink->calls >= sink->fail_at) return -1;
    return (ssize_t)chunk->length;
}

static bool sink_ready(ov_format *lower, void *data) {

    (void)lower;
    (void)data;
    return true;
}

static void *sink_create(ov_format *lower, void *options) {

    (void)lower;
    return options;
}

static void *sink_free(void *data) {

    (void)data;
    return NULL;
}

/* After a failed lower write, neither subsequent writes nor close/ready may
 * encrypt again (which would reuse the AES-GCM (key, nonce) pair). */
int test_writer_failed(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/sink", root);

    // call 1 = header, call 2 = chunk 0 (succeeds), call 3 = chunk 1 (fails)
    FailingSink sink = {.fail_at = 3, .calls = 0};
    ov_format *file = ov_format_open(path, OV_WRITE);
    testrun(file);

    ov_format_handler handler = {.write_chunk = sink_write,
                                 .ready_format = sink_ready,
                                 .create_data = sink_create,
                                 .free_data = sink_free};
    ov_format *lower = ov_format_wrap(file, "failing_sink", &handler, &sink);
    testrun(lower);

    ov_format *self = ov_format_crypt_writer(lower, KEY);
    testrun(self);

    uint8_t data[3 * CHUNK_BYTES] = {0};
    fill(data, sizeof(data));

    // writes chunk 0 (call 1 header, call 2 chunk 0), buffers chunk 1
    ov_buffer first = {.start = data, .length = 2 * CHUNK_BYTES};
    testrun((ssize_t)first.length ==
            ov_format_payload_write_chunk(self, &first));
    testrun(2 == sink.calls);

    // flushes chunk 1 -> call 3 fails
    ov_buffer second = {.start = data + 2 * CHUNK_BYTES, .length = 10};
    testrun(-1 == ov_format_payload_write_chunk(self, &second));
    testrun(3 == sink.calls);

    // further writes and close must NOT call lower again
    testrun(-1 == ov_format_payload_write_chunk(self, &second));
    testrun(3 == sink.calls);

    bool closed = true;
    ov_format_close_checked(self, &closed);
    testrun(!closed);
    testrun(3 == sink.calls);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_strict_and_hardening(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/strict", root);

    // 1. require_encrypted rejects 0..7 bytes and plaintext files
    for (size_t len = 0; len <= 64; len += (len < 8 ? 1 : 16)) {
        FILE *f = fopen(path, "w");
        testrun(f);
        for (size_t i = 0; i < len; i++) fputc('A', f);
        fclose(f);
        testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
        testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, true));
    }

    // 2. bitflip in magic is rejected when require_encrypted is true
    testrun(write_file(path, 2 * CHUNK_BYTES, 128));
    testrun(damage(path, 0, -1));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, true));

    // 3. short encrypted files (0..CHUNK_BYTES-1 bytes, i.e. 1 partial chunk)
    static const size_t short_sizes[] = {0, 1, 16, 100, CHUNK_BYTES - 1};
    for (size_t i = 0; i < sizeof(short_sizes) / sizeof(short_sizes[0]); i++) {
        testrun(write_file(path, short_sizes[i], 64));

        ov_format_crypt_reader *r =
            ov_format_crypt_reader_open_strict(path, KEY, true, false);
        testrun(r);
        testrun(ov_format_crypt_reader_is_encrypted(r));
        testrun(ov_format_crypt_reader_is_complete(r));
        testrun(short_sizes[i] == ov_format_crypt_reader_size(r));
        ov_format_crypt_reader_free(r);

        testrun(
            !ov_format_crypt_reader_open_strict(path, "wrong key", true, false));
        testrun(!ov_format_crypt_reader_open_strict(path, "wrong key", false,
                                                    false));

        struct stat st = {0};
        testrun(0 == stat(path, &st));
        testrun(damage(path, (long)st.st_size - 1, -1));
        testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
    }

    // 4. header-only or header + < TAG_BYTES rejected when !recovery
    testrun(write_file(path, 100, 100));
    testrun(damage(path, -1, HEADER_BYTES_V3));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, false, false));

    testrun(write_file(path, 100, 100));
    testrun(damage(path, -1, HEADER_BYTES_V3 + TAG_BYTES - 1));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));

    // 4b. strict mode (!recovery) rejects tail-tampered and truncated
    // multi-chunk files even when >= 1 valid full chunk precedes the tail
    testrun(write_file(path, 2 * CHUNK_BYTES + 123, 256));
    {
        struct stat st = {0};
        testrun(0 == stat(path, &st));
        // flip a byte in the trailing partial chunk
        testrun(damage(path, (long)st.st_size - 1, -1));
        testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
        testrun(!ov_format_crypt_reader_open_strict(path, KEY, false, false));

        // recovery mode still salvages the 2 intact preceding chunks
        ov_format_crypt_reader *rec =
            ov_format_crypt_reader_open_strict(path, KEY, true, true);
        testrun(rec);
        testrun(!ov_format_crypt_reader_is_complete(rec));
        testrun(2 * CHUNK_BYTES == ov_format_crypt_reader_size(rec));
        ov_format_crypt_reader_free(rec);

        // truncate multi-chunk file at exact chunk boundary (missing last flag)
        testrun(write_file(path, 3 * CHUNK_BYTES, 256));
        testrun(damage(path, -1, HEADER_BYTES_V3 + 2 * SEALED_BYTES));
        testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
        rec = ov_format_crypt_reader_open_strict(path, KEY, true, true);
        testrun(rec);
        testrun(!ov_format_crypt_reader_is_complete(rec));
        testrun(2 * CHUNK_BYTES == ov_format_crypt_reader_size(rec));
        ov_format_crypt_reader_free(rec);
    }

    // 5. impl_ready re-entry and post-ready writes are blocked
    FailingSink sink = {.fail_at = 100, .calls = 0};
    ov_format *file = ov_format_open(path, OV_WRITE);
    testrun(file);
    ov_format_handler handler = {.write_chunk = sink_write,
                                 .ready_format = sink_ready,
                                 .create_data = sink_create,
                                 .free_data = sink_free};
    ov_format *lower = ov_format_wrap(file, "ok_sink", &handler, &sink);
    testrun(lower);
    ov_format *writer = ov_format_crypt_writer(lower, KEY);
    testrun(writer);

    uint8_t msg[32] = {1, 2, 3, 4};
    ov_buffer chunk = {.start = msg, .length = sizeof(msg)};
    testrun((ssize_t)sizeof(msg) ==
            ov_format_payload_write_chunk(writer, &chunk));
    Writer *wdata = ov_format_get_custom_data(writer);
    testrun(wdata);
    testrun(impl_ready(lower, wdata));
    const size_t calls_after_ready = sink.calls;
    // readied again: it is complete still, nothing is written
    testrun(impl_ready(lower, wdata));
    testrun(!write_chunk(wdata, lower, true));
    testrun(-1 == ov_format_payload_write_chunk(writer, &chunk));
    testrun(calls_after_ready == sink.calls);

    // chunk counter limit guard
    wdata->finished = false;
    wdata->chunk = (uint64_t)UINT32_MAX;
    testrun(!write_chunk(wdata, lower, false));
    testrun(wdata->failed);
    testrun(!impl_ready(lower, wdata));

    bool closed = true;
    ov_format_close_checked(writer, &closed);
    testrun(!closed);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t masters_kept(void) {

    size_t count = 0;
    for (size_t i = 0; i < MASTER_CACHE; i++)
        if (g_master[i].used)
            ++count;
    return count;
}

/*----------------------------------------------------------------------------*/

/* As if this was another process: writers have another salt of PBKDF2 */
static void forget_writers(void) {

    for (size_t i = 0; i < MASTER_CACHE; i++)
        g_master[i].writer = false;
}

static bool opens(const char *path, const char *key) {

    ov_format_crypt_reader *self =
        ov_format_crypt_reader_open_strict(path, key, true, false);
    const bool ok = (NULL != self);
    ov_format_crypt_reader_free(self);
    return ok;
}

/* A file of random octets behind the magic */
static bool make_up(const char *path, const char *magic, size_t size) {

    uint8_t data[2 * SEALED_BYTES] = {0};
    if ((sizeof(data) < size) || (1 != RAND_bytes(data, sizeof(data))))
        return false;
    memcpy(data, magic, MAGIC_BYTES);

    FILE *file = fopen(path, "w");
    if (!file) return false;
    bool ok = (size == fwrite(data, 1, size, file));
    return (0 == fclose(file)) && ok;
}

/* PBKDF2 is run for what could be authenticated only, and a key which
 * authenticated nothing replaces none of the good ones */
static int test_no_key_for_made_up_files(void) {

    char root[PATH_MAX] = {0};
    char good[PATH_MAX + 10] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(good, sizeof(good), "%s/good", root);
    snprintf(path, sizeof(path), "%s/file", root);

    testrun(write_file(good, 100, 100));
    forget_writers();
    testrun(opens(good, KEY));

    size_t kept = masters_kept();
    size_t run = derivations_run();

    // too short for a tag, or of a size no complete file has: no derivation
    static const size_t sizes[] = {0, 1, TAG_BYTES - 1, SEALED_BYTES + 1,
                                   SEALED_BYTES + TAG_BYTES - 1};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        testrun(make_up(path, "OVRECEN3", HEADER_BYTES_V3 + sizes[i]));
        testrun(!opens(path, KEY));
        testrun(make_up(path, "OVRECEN2", HEADER_BYTES + sizes[i]));
        testrun(!opens(path, KEY));
    }
    testrun(run == derivations_run());

    // the recovery of nothing needs no key either, but one is given
    testrun(make_up(path, "OVRECEN3", HEADER_BYTES_V3 + TAG_BYTES - 1));
    testrun(!ov_format_crypt_reader_open(path, NULL));
    ov_format_crypt_reader *self = ov_format_crypt_reader_open(path, KEY);
    testrun(self);
    testrun(ov_format_crypt_reader_is_encrypted(self));
    testrun(!ov_format_crypt_reader_is_complete(self));
    testrun(0 == ov_format_crypt_reader_size(self));
    uint8_t byte = 0;
    testrun(0 == ov_format_crypt_reader_read(self, 0, &byte, 1));
    ov_format_crypt_reader_free(self);
    testrun(run == derivations_run());

    // these cost a derivation each, their keys are not kept
    for (size_t i = 0; i < 10; i++) {
        testrun(make_up(path, "OVRECEN3", HEADER_BYTES_V3 + TAG_BYTES + i));
        testrun(!opens(path, KEY));
        testrun(run + i + 1 == derivations_run());
    }
    testrun(!opens(good, "another key"));

    // the recovery opens it, as an empty one: nothing was authenticated, and
    // it is said not to be complete
    self = ov_format_crypt_reader_open(path, KEY);
    testrun(self);
    testrun(!ov_format_crypt_reader_is_complete(self));
    testrun(0 == ov_format_crypt_reader_size(self));
    ov_format_crypt_reader_free(self);

    testrun(kept == masters_kept());
    testrun(NULL == g_derivations);

    run = derivations_run();
    testrun(opens(good, KEY));
    testrun(run == derivations_run());

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Files of more writers than were kept once (8), read in turns */
static int test_many_writers(void) {

    enum { WRITERS = 20 };

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));

    for (size_t i = 0; i < WRITERS; i++) {
        snprintf(path, sizeof(path), "%s/%zu", root, i);
        forget_writers();
        testrun(write_file(path, 100, 100));
    }

    master_cache_teardown();
    size_t run = derivations_run();

    for (size_t round = 0; round < 3; round++) {
        for (size_t i = 0; i < WRITERS; i++) {
            snprintf(path, sizeof(path), "%s/%zu", root, i);
            testrun(opens(path, KEY));
        }
        testrun(run + WRITERS == derivations_run());
    }

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A full cache: the key used least recently is replaced, the one of a writer
 * is kept */
static int test_cache_is_lru(void) {

    master_cache_teardown();

    uint8_t id[KEY_BYTES] = {1};
    uint8_t salt[KDF_SALT_BYTES] = {0};

    pthread_mutex_lock(&g_master_lock);

    for (size_t i = 0; i < MASTER_CACHE; i++) {
        Master m = {.used = true, .salted = true, .writer = (0 == i)};
        memcpy(m.secret, id, sizeof(id));
        m.salt[0] = (uint8_t)i;
        master_put(&m);
    }

    // all are there, 1 is the one used last then
    size_t missing = 0;
    for (size_t i = 0; i < MASTER_CACHE; i++) {
        salt[0] = (uint8_t)i;
        if (!master_find(id, 0, salt, false)) ++missing;
    }
    salt[0] = 1;
    if (!master_find(id, 0, salt, false)) ++missing;

    Master next = {.used = true, .salted = true, .salt = {0, 1}};
    memcpy(next.secret, id, sizeof(id));
    master_put(&next);

    // 0 is of the writer, 1 was used: 2 is replaced
    salt[0] = 0;
    const bool writer = master_find(id, 0, salt, false);
    salt[0] = 1;
    const bool used = master_find(id, 0, salt, false);
    salt[0] = 2;
    const bool replaced = !master_find(id, 0, salt, false);
    const bool added = master_find(id, 0, next.salt, false);

    pthread_mutex_unlock(&g_master_lock);
    master_cache_teardown();

    testrun(0 == missing);
    testrun(writer);
    testrun(used);
    testrun(replaced);
    testrun(added);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct Opener {

    const char *path;
    const char *key;
    bool ok;

} Opener;

static void *open_in_thread(void *arg) {

    Opener *self = arg;
    self->ok = opens(self->path, self->key);
    return NULL;
}

static void *write_in_thread(void *arg) {

    Opener *self = arg;
    self->ok = write_file(self->path, 100, 100);
    return NULL;
}

/* Who needs the same key at the same time waits for the first one */
static int test_concurrent_derivations(void) {

    enum { THREADS = 6 };

    char root[PATH_MAX] = {0};
    char paths[THREADS][PATH_MAX + 10];
    pthread_t threads[THREADS];
    Opener args[THREADS];
    testrun(make_root(root));

    // writers: all of them have the same salt
    master_cache_teardown();
    size_t run = derivations_run();
    g_wait_for_users = THREADS;

    for (size_t i = 0; i < THREADS; i++) {
        snprintf(paths[i], sizeof(paths[i]), "%s/%zu", root, i);
        args[i] = (Opener){.path = paths[i], .key = KEY};
        testrun(0 ==
                pthread_create(&threads[i], NULL, write_in_thread, &args[i]));
    }
    for (size_t i = 0; i < THREADS; i++)
        testrun(0 == pthread_join(threads[i], NULL));

    uint8_t first[HEADER_BYTES_V3] = {0};
    uint8_t header[HEADER_BYTES_V3] = {0};
    testrun(read_header(paths[0], first));
    for (size_t i = 0; i < THREADS; i++) {
        testrun(args[i].ok);
        testrun(read_header(paths[i], header));
        testrun(0 == memcmp(first, header, MAGIC_BYTES + KDF_SALT_BYTES));
    }
    testrun(run + 1 == derivations_run());
    testrun(1 == masters_kept());

    // readers, of a good key and of a wrong one
    master_cache_teardown();
    run = derivations_run();

    for (size_t i = 0; i < THREADS; i++) {
        args[i] = (Opener){.path = paths[i], .key = (i % 2) ? "wrong" : KEY};
        testrun(0 ==
                pthread_create(&threads[i], NULL, open_in_thread, &args[i]));
    }
    for (size_t i = 0; i < THREADS; i++) {
        testrun(0 == pthread_join(threads[i], NULL));
    }
    g_wait_for_users = 0;

    for (size_t i = 0; i < THREADS; i++) testrun((0 == i % 2) == args[i].ok);

    testrun(run + 2 == derivations_run());
    testrun(1 == masters_kept());
    testrun(NULL == g_derivations);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct CancelledOpener {

    const char *path;
    ov_format_crypt_reader *reader;

} CancelledOpener;

static void *open_and_cancel(void *arg) {

    CancelledOpener *self = arg;
    self->reader = ov_format_crypt_reader_open_strict(self->path, KEY, true,
                                                      false);
    pthread_testcancel();
    return NULL;
}

static bool wait_for_users(size_t users) {

    const time_t until = time(NULL) + 10;
    while (derivation_users() < users) {
        if (time(NULL) > until) return false;
        usleep(1000);
    }
    return true;
}

/* A thread which was cancelled while it waited for the key of another one left
 * with g_master_lock locked, the one which derived it let the others wait for
 * ever. Both open the file, and are cancelled behind it. */
static int test_cancelled(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);
    testrun(write_file(path, 100, 100));
    master_cache_teardown();

    // (a hang ends the test)
    signal(SIGALRM, SIG_DFL);
    alarm(120);

    enum { THREADS = 3 };
    CancelledOpener args[THREADS] = {0};
    pthread_t threads[THREADS];

    const size_t run = derivations_run();
    g_hold = true;
    bool ok = true;

    // the first one derives, the others wait. The last one is not cancelled.
    for (size_t i = 0; i < THREADS; i++) {
        args[i].path = path;
        testrun(0 == pthread_create(&threads[i], NULL, open_and_cancel,
                                    &args[i]));
        ok = wait_for_users(i + 1) && ok;
    }

    ok = (0 == pthread_cancel(threads[1])) && ok;
    ok = (0 == pthread_cancel(threads[0])) && ok;
    g_hold = false;

    for (size_t i = 0; i < THREADS; i++) {
        void *result = NULL;
        ok = (0 == pthread_join(threads[i], &result)) && ok;
        ok = ((2 != i) == (PTHREAD_CANCELED == result)) && ok;
        ok = (NULL != args[i].reader) && ok;
        ov_format_crypt_reader_free(args[i].reader);
    }

    testrun(ok);
    testrun(run + 1 == derivations_run());
    testrun(NULL == g_derivations);
    testrun(opens(path, KEY));
    alarm(0);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Locks for a while. The thread is detached: the fork waits for the lock, and
 * tsan took a thread which had ended by then as one the child did not join. */
static atomic_bool g_held = false;
static atomic_bool g_released = false;

static void *hold_lock(void *arg) {

    master_lock();
    g_held = true;
    usleep(200 * 1000);
    pthread_mutex_unlock(&g_master_lock);
    g_released = true;
    (void)arg;
    return NULL;
}

/* A fork while another thread has the lock: it stayed locked in the child */
static int test_fork(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);
    testrun(write_file(path, 100, 100));

    pthread_t thread;
    fflush(NULL);
    testrun(0 == pthread_create(&thread, NULL, hold_lock, NULL));
    testrun(0 == pthread_detach(thread));
    while (!g_held)
        usleep(100);

    pid_t pid = fork();
    if (0 == pid) {
        signal(SIGALRM, SIG_DFL);
        alarm(20); // (it hung)
        _exit(opens(path, KEY) ? 0 : 1);
    }

    int status = 0;
    const bool waited = (0 < pid) && (pid == waitpid(pid, &status, 0));
    while (!g_released)
        usleep(100);
    testrun(waited);
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Files of the versions 1 to 3, written by the code of 2026-12 which wrote
 * these (ddc1ab45, 4.6.1 and 4.6.11): not by this one with another magic. The
 * secret is "key", octet i is i * 31 + i / 256. */
static int test_files_of_former_versions(void) {

    static const size_t sizes[] = {15, 1025};
    uint8_t want[1025] = {0};
    uint8_t got[1026] = {0};
    for (size_t i = 0; i < sizeof(want); i++)
        want[i] = (uint8_t)(i * 31 + i / 256);

    for (int version = 1; version < 4; version++) {
        for (size_t i = 0; i < 2; i++) {

            char path[PATH_MAX] = {0};
            snprintf(path, sizeof(path), "%s/crypt/version_%i_%zu.enc",
                     OV_TEST_RESOURCE_DIR, version, sizes[i]);

            FILE *file = fopen(path, "r");
            testrun(file);
            uint8_t magic[MAGIC_BYTES] = {0};
            testrun(MAGIC_BYTES == fread(magic, 1, MAGIC_BYTES, file));
            fclose(file);
            static const char *magics[] = {"OVRECENC", "OVRECEN2", "OVRECEN3"};
            testrun(0 == memcmp(magic, magics[version - 1], MAGIC_BYTES));

            ov_format_crypt_reader *self =
                ov_format_crypt_reader_open_strict(path, "key", true, false);
            testrun(self);
            testrun(ov_format_crypt_reader_is_complete(self));
            testrun(sizes[i] == ov_format_crypt_reader_size(self));
            testrun((ssize_t)sizes[i] ==
                    ov_format_crypt_reader_read(self, 0, got, sizeof(got)));
            testrun(0 == memcmp(want, got, sizes[i]));
            ov_format_crypt_reader_free(self);

            testrun(!opens(path, "another key"));
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The memory may be asked for more than once: the file is complete, it was
 * lost with the second time, and its close failed */
static int test_memory_twice(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    ov_format *memory = ov_format_from_memory(NULL, 64, OV_WRITE);
    ov_format *self = ov_format_crypt_writer(memory, KEY);
    testrun(self);

    uint8_t text[] = "hello";
    ov_buffer chunk = {.start = text, .length = 5};
    testrun(5 == ov_format_payload_write_chunk(self, &chunk));

    const size_t want = HEADER_BYTES_V3 + 5 + TAG_BYTES;
    for (size_t i = 0; i < 3; i++) {
        ov_buffer got = ov_format_get_memory(self);
        testrun(want == got.length);
        testrun(got.start);
        FILE *file = fopen(path, "w");
        testrun(file);
        testrun(want == fwrite(got.start, 1, got.length, file));
        testrun(0 == fclose(file));
        testrun(opens(path, KEY));
        testrun(-1 == ov_format_payload_write_chunk(self, &chunk));
    }

    bool closed = false;
    ov_format_close_checked(self, &closed);
    testrun(closed);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool derive_and_keep(const char *secret, uint8_t key[KEY_BYTES]) {

    Derivation *pending = NULL;
    bool ok = master_acquire(secret, OV_FORMAT_CRYPT_KDF_ITERATIONS, NULL,
                             false, key, &pending);
    master_release(pending, true);
    return ok;
}

/* A key derived after a teardown is wiped by the next one */
static int test_teardown_again(void) {

    uint8_t key[KEY_BYTES] = {0};

    testrun(derive_and_keep("first", key));
    testrun(0 < masters_kept());
    testrun(ov_teardown());
    testrun(0 == masters_kept());

    testrun(derive_and_keep("second", key));
    testrun(0 < masters_kept());
    testrun(ov_teardown());
    testrun(0 == masters_kept());

    ov_arch_explicit_bzero(key, sizeof(key));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The size of the file, and what the recovery reads of it */
static bool zero_end(const char *path, off_t from, off_t size) {

    static const uint8_t zero[4096] = {0};
    int fd = open(path, O_RDWR | O_CLOEXEC);
    bool ok = (0 <= fd) && (0 == ftruncate(fd, size));

    while (ok && (from < size)) {
        size_t bytes = sizeof(zero);
        if ((off_t)bytes > size - from) bytes = (size_t)(size - from);
        ok = (ssize_t)bytes == pwrite(fd, zero, bytes, from);
        from += (off_t)bytes;
    }

    if (0 <= fd) close(fd);
    return ok;
}

static ssize_t recovered(const char *path, const char *key, const uint8_t *want,
                         size_t size) {

    ov_format_crypt_reader *self =
        ov_format_crypt_reader_open_strict(path, key, true, true);
    if (!self) return -1;

    uint8_t *got = calloc(1, size + 1);
    ssize_t bytes = ov_format_crypt_reader_read(self, 0, got, size + 1);
    if ((0 > bytes) || ov_format_crypt_reader_is_complete(self) ||
        (ov_format_crypt_reader_size(self) != (uint64_t)bytes) ||
        (0 != memcmp(want, got, (size_t)bytes)))
        bytes = -2;

    free(got);
    ov_format_crypt_reader_free(self);
    return bytes;
}

/* More than the last chunk damaged, e.g. a page which was not written before
 * the host crashed: the whole recording was not readable any more */
static int test_damaged_end(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    const size_t size = 20 * CHUNK_BYTES;
    const off_t head = HEADER_BYTES_V3;
    const off_t full = head + 20 * SEALED_BYTES;
    uint8_t *want = calloc(1, size);
    testrun(want);
    fill(want, size);

    // the last n chunks, the file as long as it was, and one which was cut
    for (off_t n = 1; n < 20; n++) {
        for (off_t cut = 0; cut < 200; cut += 100) {

            testrun(write_file(path, size, 1000));
            testrun(zero_end(path, full - n * SEALED_BYTES + 1, full - cut));
            testrun((ssize_t)((20 - n) * CHUNK_BYTES) ==
                    recovered(path, KEY, want, size));
            testrun(!opens(path, KEY));
            testrun(-1 == recovered(path, "another key", want, size));
        }
    }

    // nothing of it is left
    testrun(write_file(path, size, 1000));
    testrun(zero_end(path, head + 1, full));
    testrun(-1 == recovered(path, KEY, want, size));

    // more than is searched chunk by chunk, in a file with holes there
    testrun(write_file(path, size, 1000));
    testrun(zero_end(path, full, full));
    const off_t large =
        head + (off_t)(SEARCH_BYTES / CHUNK_BYTES + 5000) * SEALED_BYTES;
    testrun(0 == truncate(path, large));
    // (the last chunk is marked as such, and read as the last one only)
    testrun((ssize_t)(19 * CHUNK_BYTES) == recovered(path, KEY, want, size));

    free(want);
    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool patch(const char *path, off_t at, const void *data, size_t size) {

    int fd = open(path, O_WRONLY | O_CLOEXEC);
    bool ok = (0 <= fd) && ((ssize_t)size == pwrite(fd, data, size, at));
    if (0 <= fd) close(fd);
    return ok;
}

/* A file which is not opened in any mode, errno is ENOTSUP and no key is
 * derived for it */
static bool is_not_supported(const char *path) {

    const size_t run = derivations_run();

    for (int mode = 0; mode < 4; mode++) {

        errno = 0;
        ov_format_crypt_reader *self = ov_format_crypt_reader_open_strict(
            path, KEY, 0 != (mode & 1), 0 != (mode & 2));
        const int err = errno;
        if (self || (ENOTSUP != err)) {
            ov_format_crypt_reader_free(self);
            return false;
        }
    }

    return run == derivations_run();
}

/* A file of a later version was read as plaintext, as audio */
static int test_unknown_version(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 10] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    static const uint8_t others[] = {'5', '9', 'A', 'c', '1', 0, 0xff};

    for (size_t i = 0; i < sizeof(others); i++) {
        testrun(write_file(path, 100, 100));
        testrun(patch(path, MAGIC_PREFIX_BYTES, others + i, 1));
        testrun(is_not_supported(path));
        testrun(!ov_format_crypt_reader_open(path, NULL));
    }

    testrun(0 == truncate(path, MAGIC_BYTES)); // nothing but the magic
    testrun(is_not_supported(path));

    // no version of ours
    testrun(patch(path, 0, "OVRECORD", 8));
    ov_format_crypt_reader *self = ov_format_crypt_reader_open(path, KEY);
    testrun(self);
    testrun(!ov_format_crypt_reader_is_encrypted(self));
    ov_format_crypt_reader_free(self);

    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void write_version_3(void) {

    g_write_magic = MAGIC_V3;
    g_write_iterations = OV_FORMAT_CRYPT_KDF_ITERATIONS;
    g_write_chunk_bytes = CHUNK_BYTES;
}

/* Version 4: the header names what the ones before have as constants */
static int test_version_4(void) {

    char root[PATH_MAX] = {0};
    char path[PATH_MAX + 50] = {0};
    testrun(make_root(root));
    snprintf(path, sizeof(path), "%s/file", root);

    static const uint32_t chunks[] = {1024, 1500, 65536};
    static const size_t sizes[] = {0, 1, 1500, 3000, 200000};
    uint8_t *want = calloc(1, 200001);
    uint8_t *got = calloc(1, 200001);
    testrun(want && got);
    fill(want, 200000);

    g_write_iterations = KDF_ITERATIONS_MIN;

    for (size_t c = 0; c < 3; c++) {
        for (size_t i = 0; i < 5; i++) {

            g_write_magic = MAGIC_V4;
            g_write_chunk_bytes = chunks[c];
            testrun(write_file(path, sizes[i], 777));

            uint8_t magic[MAGIC_BYTES] = {0};
            FILE *file = fopen(path, "r");
            testrun(file);
            testrun(MAGIC_BYTES == fread(magic, 1, MAGIC_BYTES, file));
            fclose(file);
            testrun(0 == memcmp(magic, "OVRECEN4", MAGIC_BYTES));

            ov_format_crypt_reader *self =
                ov_format_crypt_reader_open_strict(path, KEY, true, false);
            testrun(self);
            testrun(ov_format_crypt_reader_is_complete(self));
            testrun(sizes[i] == ov_format_crypt_reader_size(self));
            testrun((ssize_t)sizes[i] ==
                    ov_format_crypt_reader_read(self, 0, got, 200001));
            testrun(0 == memcmp(want, got, sizes[i]));
            ov_format_crypt_reader_free(self);

            testrun(!opens(path, "another key"));
        }
    }

    // each octet of the header is authenticated, or refused

    g_write_chunk_bytes = 1024;
    testrun(write_file(path, 3000, 3000));
    write_version_3();

    const size_t kept = masters_kept();
    for (long at = 0; at < (long)HEADER_BYTES_V4; at++) {
        testrun(damage(path, at, -1));
        testrun(!opens(path, KEY));
        testrun(damage(path, at, -1));
    }
    testrun(kept == masters_kept());
    testrun(opens(path, KEY));

    // values out of bounds: no key is derived for them

    static const struct {
        off_t at;
        uint8_t value[4];
        size_t size;
    } bad[] = {
        {V4_KDF_AT, {0}, 1},
        {V4_KDF_AT, {2}, 1},
        {V4_ZERO_AT + 2, {1}, 1},
        {V4_ITERATIONS_AT, {0, 0, 0, 0}, 4},
        {V4_ITERATIONS_AT, {0, 1, 0x86, 0x9f}, 4},    // 99999
        {V4_ITERATIONS_AT, {0, 0x4c, 0x4b, 0x41}, 4}, // 5000001
        {V4_ITERATIONS_AT, {0xff, 0xff, 0xff, 0xff}, 4},
        {V4_CHUNK_AT, {0, 0, 0, 0}, 4},
        {V4_CHUNK_AT, {0, 0, 3, 0xff}, 4},
        {V4_CHUNK_AT, {0, 1, 0, 1}, 4},
        {V4_CHUNK_AT, {0xff, 0xff, 0xff, 0xff}, 4},
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        g_write_magic = MAGIC_V4;
        testrun(write_file(path, 3000, 3000));
        write_version_3();
        testrun(patch(path, bad[i].at, bad[i].value, bad[i].size));
        testrun(is_not_supported(path));
    }

    // cut, and its header

    g_write_magic = MAGIC_V4;
    testrun(write_file(path, 3000, 3000));
    write_version_3();
    testrun(0 == truncate(path, HEADER_BYTES_V4 + 2 * SEALED_BYTES + 5));
    testrun(!opens(path, KEY));
    testrun(2 * CHUNK_BYTES == recovered(path, KEY, want, 3000));
    testrun(0 == truncate(path, HEADER_BYTES_V4 - 1));
    testrun(!ov_format_crypt_reader_open(path, KEY));

    // written by another program, from the description in ov_format_crypt.h

    for (size_t i = 0; i < 5000; i++) want[i] = (uint8_t)(i * 31 + i / 256);
    snprintf(path, sizeof(path), "%s/crypt/version_4_5000.enc",
             OV_TEST_RESOURCE_DIR);
    ov_format_crypt_reader *self =
        ov_format_crypt_reader_open_strict(path, "key", true, false);
    testrun(self);
    testrun(5000 == ov_format_crypt_reader_read(self, 0, got, 200001));
    testrun(0 == memcmp(want, got, 5000));
    testrun(100 == ov_format_crypt_reader_read(self, 2000, got, 100));
    testrun(0 == memcmp(want + 2000, got, 100));
    ov_format_crypt_reader_free(self);
    testrun(!opens(path, "another key"));

    // the default is version 3
    snprintf(path, sizeof(path), "%s/file", root);
    testrun(write_file(path, 10, 10));
    uint8_t header[HEADER_BYTES_V3] = {0};
    testrun(read_header(path, header));
    testrun(0 == memcmp(header, "OVRECEN3", MAGIC_BYTES));

    free(want);
    free(got);
    ov_dir_tree_remove(root);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_sizes);
    testrun_test(test_versions);
    testrun_test(test_damaged);
    testrun_test(test_writer_failed);
    testrun_test(test_strict_and_hardening);
    testrun_test(test_no_key_for_made_up_files);
    testrun_test(test_many_writers);
    testrun_test(test_cache_is_lru);
    testrun_test(test_concurrent_derivations);
    testrun_test(test_cancelled);
    testrun_test(test_fork);
    testrun_test(test_files_of_former_versions);
    testrun_test(test_memory_twice);
    testrun_test(test_damaged_end);
    testrun_test(test_unknown_version);
    testrun_test(test_version_4);
    testrun_test(test_teardown_again); // the last one: tears all down

    return testrun_counter;
}

testrun_run(all_tests);
