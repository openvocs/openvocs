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
#include "ov_format_crypt.c"

#include <ov_base/ov_dir.h>
#include <ov_test/testrun.h>

#include <stdio.h>

#define KEY "some key"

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

    for (size_t v = 0; v < 2; v++) {

        g_write_magic = (0 == v) ? MAGIC_PBKDF2 : MAGIC;
        testrun(write_file(path, sizeof(want), 1));
        g_write_magic = MAGIC_PBKDF2;

        FILE *file = fopen(path, "r");
        testrun(file);
        testrun(MAGIC_BYTES == fread(magic, 1, MAGIC_BYTES, file));
        fclose(file);
        testrun(0 == memcmp(magic, (0 == v) ? "OVRECEN2" : "OVRECENC",
                            MAGIC_BYTES));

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
    const off_t end = HEADER_BYTES + 3 * SEALED_BYTES;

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
    testrun(!ov_format_crypt_reader_open(path, KEY));

    // something before: the rest is readable
    testrun(write_file(path, 3 * CHUNK_BYTES, 100));
    testrun(damage(path, HEADER_BYTES + 5, -1));
    ov_format_crypt_reader *self = ov_format_crypt_reader_open(path, KEY);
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
    testrun(damage(path, -1, HEADER_BYTES));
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
    testrun(damage(path, -1, HEADER_BYTES));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, true, false));
    testrun(!ov_format_crypt_reader_open_strict(path, KEY, false, false));

    testrun(write_file(path, 100, 100));
    testrun(damage(path, -1, HEADER_BYTES + TAG_BYTES - 1));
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
        testrun(damage(path, -1, HEADER_BYTES + 2 * SEALED_BYTES));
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
    testrun(!impl_ready(lower, wdata));
    testrun(-1 == ov_format_payload_write_chunk(writer, &chunk));
    testrun(calls_after_ready == sink.calls);

    // chunk counter limit guard
    wdata->failed = false;
    wdata->chunk = (uint64_t)UINT32_MAX;
    testrun(!write_chunk(wdata, lower, false));
    testrun(wdata->failed);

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

/* A key derived after a teardown is wiped by the next one */
static int test_teardown_again(void) {

    uint8_t key[KEY_BYTES] = {0};

    testrun(master_key("first", key));
    testrun(0 < masters_kept());
    testrun(ov_teardown());
    testrun(0 == masters_kept());

    testrun(master_key("second", key));
    testrun(0 < masters_kept());
    testrun(ov_teardown());
    testrun(0 == masters_kept());

    ov_arch_explicit_bzero(key, sizeof(key));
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
    testrun_test(test_teardown_again); // the last one: tears all down

    return testrun_counter;
}

testrun_run(all_tests);
