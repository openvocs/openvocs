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
*/
#include "fuzz_format.h"
#include "../../../src/lib/ov_format/include/ov_format_crypt.h"

#include <unistd.h>

/* Version 3 files name the salt of PBKDF2 in their header: each input is a key
 * of its own, which no cache spares. The makefile builds ov_format_crypt.c with
 * a single iteration for this fuzzer (the 600000 of a real build are some 70 ms
 * an input). So the seeds seeds/crypt/v3_* are files of this fuzzer, no real
 * build reads them; see README.md. */
#ifndef OV_FORMAT_CRYPT_KDF_ITERATIONS
#error "build it by the makefile: the key derivation has to be a cheap one"
#endif

#define FUZZ_SECRET "openvocs-fuzz-secret-key"
#define FUZZ_WRONG_SECRET "openvocs-fuzz-wrong-key"

static char g_raw_path[64] = {0};
static int g_raw_fd = -1;
static char g_enc_path[64] = {0};
static int g_enc_fd = -1;

static void cleanup_files(void) {
    if (g_raw_fd >= 0) {
        close(g_raw_fd);
        g_raw_fd = -1;
    }
    if (g_raw_path[0]) {
        unlink(g_raw_path);
        g_raw_path[0] = 0;
    }
    if (g_enc_fd >= 0) {
        close(g_enc_fd);
        g_enc_fd = -1;
    }
    if (g_enc_path[0]) {
        unlink(g_enc_path);
        g_enc_path[0] = 0;
    }
}

static void init_env(void) {

    if (g_raw_fd >= 0)
        return;

    fuzz_format_setup();

    strcpy(g_raw_path, "/tmp/ov_fuzz_crypt_raw_XXXXXX");
    g_raw_fd = mkstemp(g_raw_path);
    FUZZ_CHECK(g_raw_fd >= 0);

    strcpy(g_enc_path, "/tmp/ov_fuzz_crypt_enc_XXXXXX");
    g_enc_fd = mkstemp(g_enc_path);
    FUZZ_CHECK(g_enc_fd >= 0);

    atexit(cleanup_files);
}

static bool write_all(int fd, const uint8_t *buf, size_t len) {
    if (0 != ftruncate(fd, 0))
        return false;
    size_t off = 0;
    while (off < len) {
        ssize_t n = pwrite(fd, buf + off, len - off, (off_t)off);
        if (n <= 0)
            return false;
        off += (size_t)n;
    }
    return true;
}

static void exercise_reader(const char *path, const char *key,
                            bool require_encrypted, bool recovery,
                            const uint8_t *ctrl, size_t ctrl_len) {

    ov_format_crypt_reader *r = ov_format_crypt_reader_open_strict(
        path, key, require_encrypted, recovery);
    if (!r)
        return;

    uint64_t total = ov_format_crypt_reader_size(r);
    bool enc = ov_format_crypt_reader_is_encrypted(r);
    bool comp = ov_format_crypt_reader_is_complete(r);

    if (require_encrypted) {
        FUZZ_CHECK(enc);
    }
    /* Whatever begins as an encrypted file is never read as plaintext */
    if ((path == g_raw_path) && (ctrl_len >= 8) &&
        (0 == memcmp(ctrl, "OVRECEN", 7))) {
        FUZZ_CHECK(enc);
        FUZZ_CHECK(('C' == ctrl[7]) || (('2' <= ctrl[7]) && ('4' >= ctrl[7])));
    }
    if (!enc) {
        FUZZ_CHECK(comp);
    }

    uint8_t out[2048];
    /* Read from start, middle, near EOF, and past EOF */
    (void)ov_format_crypt_reader_read(r, 0, out, sizeof(out));
    if (total > 0) {
        uint64_t off =
            (ctrl_len > 0) ? ((uint64_t)ctrl[0] * 17u) % (total + 1) : 0;
        size_t req = (ctrl_len > 1) ? (size_t)(ctrl[1] * 8u) : 64;
        if (req > sizeof(out))
            req = sizeof(out);
        (void)ov_format_crypt_reader_read(r, off, out, req);
    }
    FUZZ_CHECK(0 == ov_format_crypt_reader_read(r, total + 16, out, 64));

    r = ov_format_crypt_reader_free(r);
    FUZZ_CHECK(0 == r);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    init_env();

    if (size > 4096)
        return 0;

    /* 1. Raw arbitrary bytes (including crafted OVRECENC / OVRECEN2 to
     *    OVRECEN4 headers, truncated headers, short chunks, bad GCM tags, and plaintext) */
    FUZZ_CHECK(write_all(g_raw_fd, data, size));

    ov_format_crypt_reader *r =
        ov_format_crypt_reader_open(g_raw_path, FUZZ_SECRET);
    if (r) {
        uint8_t buf[1024];
        (void)ov_format_crypt_reader_size(r);
        (void)ov_format_crypt_reader_is_complete(r);
        (void)ov_format_crypt_reader_is_encrypted(r);
        (void)ov_format_crypt_reader_read(r, 0, buf, sizeof(buf));
        r = ov_format_crypt_reader_free(r);
        FUZZ_CHECK(0 == r);
    }

    exercise_reader(g_raw_path, FUZZ_SECRET, true, false, data, size);
    exercise_reader(g_raw_path, FUZZ_SECRET, true, true, data, size);
    exercise_reader(g_raw_path, NULL, false, true, data, size);

    /* 2. Encrypt -> exact roundtrip -> tamper & truncation invariant checks */
    if (size >= 2) {

        const size_t plain_len = size - 1;
        const uint8_t *plain = data + 1;

        ov_format *lower = ov_format_open(g_enc_path, OV_WRITE);
        FUZZ_CHECK(0 != lower);
        ov_format *crypt = ov_format_crypt_writer(lower, FUZZ_SECRET);
        FUZZ_CHECK(0 != crypt);

        /* Write in 1 or 2 pieces to exercise chunk boundary buffering */
        size_t split = (plain_len > 1) ? ((size_t)data[0] % plain_len) : 0;
        if (split > 0) {
            ov_buffer c1 = {.start = (uint8_t *)plain, .length = split};
            FUZZ_CHECK((ssize_t)split ==
                       ov_format_payload_write_chunk(crypt, &c1));
        }
        if (plain_len > split) {
            ov_buffer c2 = {.start = (uint8_t *)(plain + split),
                            .length = plain_len - split};
            FUZZ_CHECK((ssize_t)(plain_len - split) ==
                       ov_format_payload_write_chunk(crypt, &c2));
        }

        bool closed_ok = false;
        crypt = ov_format_close_checked(crypt, &closed_ok);
        FUZZ_CHECK((0 == crypt) && closed_ok);

        /* Strict encrypted roundtrip must succeed and match plaintext exactly */
        ov_format_crypt_reader *ok_r = ov_format_crypt_reader_open_strict(
            g_enc_path, FUZZ_SECRET, true, false);
        FUZZ_CHECK(0 != ok_r);
        FUZZ_CHECK(ov_format_crypt_reader_is_encrypted(ok_r));
        FUZZ_CHECK(ov_format_crypt_reader_is_complete(ok_r));
        FUZZ_CHECK(plain_len == ov_format_crypt_reader_size(ok_r));

        uint8_t decoded[4096] = {0};
        ssize_t got =
            ov_format_crypt_reader_read(ok_r, 0, decoded, plain_len);
        FUZZ_CHECK((ssize_t)plain_len == got);
        FUZZ_CHECK(0 == memcmp(decoded, plain, plain_len));
        ok_r = ov_format_crypt_reader_free(ok_r);

        /* Wrong key must fail authentication (open_strict or read returns -1) */
        ov_format_crypt_reader *wrong_r = ov_format_crypt_reader_open_strict(
            g_enc_path, FUZZ_WRONG_SECRET, true, false);
        if (wrong_r) {
            FUZZ_CHECK(-1 == ov_format_crypt_reader_read(wrong_r, 0, decoded,
                                                         plain_len));
            wrong_r = ov_format_crypt_reader_free(wrong_r);
        }

        /* Tamper 1 byte of ciphertext/salts/tag: authentication MUST fail */
        int tfd = open(g_enc_path, O_RDWR);
        if (tfd >= 0) {
            /* This fuzzer knows the version written: magic, salt of PBKDF2,
             * salt of the file */
            char magic[8] = {0};
            FUZZ_CHECK(8 == pread(tfd, magic, 8, 0));
            FUZZ_CHECK(0 == memcmp(magic, "OVRECEN3", 8));
            off_t file_len = lseek(tfd, 0, SEEK_END);
            if (file_len > 48) {
                off_t flip_pos = 8 + ((off_t)data[0] % (file_len - 8));
                uint8_t b = 0;
                if (1 == pread(tfd, &b, 1, flip_pos)) {
                    b ^= 0x01;
                    FUZZ_CHECK(1 == pwrite(tfd, &b, 1, flip_pos));

                    ov_format_crypt_reader *tampered =
                        ov_format_crypt_reader_open_strict(
                            g_enc_path, FUZZ_SECRET, true, false);
                    if (tampered) {
                        /* Read every byte — at least one chunk MUST fail GCM */
                        ssize_t tr = ov_format_crypt_reader_read(
                            tampered, 0, decoded,
                            (size_t)ov_format_crypt_reader_size(tampered));
                        FUZZ_CHECK(-1 == tr);
                        tampered = ov_format_crypt_reader_free(tampered);
                    }
                }

                /* Truncate mid-file and exercise both strict & recovery modes */
                off_t trunc_len = (off_t)data[0] % file_len;
                if (0 == ftruncate(tfd, trunc_len)) {
                    exercise_reader(g_enc_path, FUZZ_SECRET, true, false, data,
                                    size);
                    exercise_reader(g_enc_path, FUZZ_SECRET, true, true, data,
                                    size);
                }
            }
            close(tfd);
        }
    }

    return 0;
}
