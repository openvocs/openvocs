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
        @file           ov_worm.c
        @author         Töpfer, Markus

        @date           2026-12-01

        Authenticated, hash-chained Write Once Read Many (WORM) audit log.

        On-disk record format (appended atomically per log entry), version 2,
        the one written:
          - bytes  0..3  : Magic & version {'O', 'V', 'W', 2}
          - bytes  4..7  : Big-endian uint32_t ciphertext length (N)
          - bytes  8..11 : Big-endian uint32_t PBKDF2 iterations
          - bytes 12..27 : PBKDF2 salt (random, one for each process)
          - bytes 28..39 : Random 96-bit AES-256-GCM nonce
          - bytes 40..55 : 128-bit AES-256-GCM authentication tag
          - bytes 56..   : N bytes of ciphertext (AAD = bytes 0..27)
        The AES key is PBKDF2-HMAC-SHA256 of the key, the salt, and the
        iterations of the record.

        Version 1, still read (a file may hold both):
          - bytes  0..3  : Magic & version {'O', 'V', 'W', 1}
          - bytes  4..7  : Big-endian uint32_t ciphertext length (N)
          - bytes  8..19 : Random 96-bit AES-256-GCM nonce
          - bytes 20..35 : 128-bit AES-256-GCM authentication tag
          - bytes 36..   : N bytes of ciphertext (AAD = bytes 0..7)
        The AES key is SHA-256 of OV_WORM_KEY_DOMAIN and the key.

        ------------------------------------------------------------------------
*/
#include "../include/ov_worm.h"

#include <ov_arch/ov_arch.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_convert.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_teardown.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#if OV_ARCH == OV_LINUX
#include <linux/fs.h>
#include <stdatomic.h>
#include <sys/ioctl.h>
#endif

/*----------------------------------------------------------------------------*/

#define OV_WORM_MAGIC_LEN 4
#define OV_WORM_LEN_FIELD_SIZE 4
#define OV_WORM_ITER_FIELD_SIZE 4
#define OV_WORM_SALT_LEN 16
#define OV_WORM_NONCE_LEN 12
#define OV_WORM_TAG_LEN 16

#define OV_WORM_AAD_LEN_V1 (OV_WORM_MAGIC_LEN + OV_WORM_LEN_FIELD_SIZE)
#define OV_WORM_AAD_LEN                                                        \
    (OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE + OV_WORM_SALT_LEN)

#define OV_WORM_HEADER_LEN_V1                                                  \
    (OV_WORM_AAD_LEN_V1 + OV_WORM_NONCE_LEN + OV_WORM_TAG_LEN)
#define OV_WORM_HEADER_LEN                                                     \
    (OV_WORM_AAD_LEN + OV_WORM_NONCE_LEN + OV_WORM_TAG_LEN)

/* The key may be a password: guessing it costs this much per try */
#define OV_WORM_KDF_ITERATIONS 600000
/* Floor to reject weak/crafted iteration counts while staying compatible with
 * fast test configurations */
#define OV_WORM_KDF_ITERATIONS_MIN 1000
/* More is not computed for a record read, whoever wrote it: each version
 * wrote OV_WORM_KDF_ITERATIONS. A file of crafted records costs at most
 * OV_WORM_MAX_SALTS_PER_FILE derivations of this many, some seconds. */
#define OV_WORM_KDF_ITERATIONS_MAX (2 * OV_WORM_KDF_ITERATIONS)
/* Distinct (salt, iterations) of a file, each one is a derivation to read it.
 * A writer continues with the next file instead (salt_fits). */
#define OV_WORM_MAX_SALTS_PER_FILE 64

#define OV_WORM_KEY_LEN 32
#define OV_WORM_SHA256_LEN 32
#define OV_WORM_HEX_HASH_LEN (OV_WORM_SHA256_LEN * 2)

#define OV_WORM_MAX_RECORD_LEN (16U * 1024U * 1024U)
#define OV_WORM_MAX_FILE_LEN (128U * 1024U * 1024U)

#define OV_WORM_GENESIS_HASH                                                   \
    "0000000000000000000000000000000000000000000000000000000000000000"

#define OV_WORM_KEY_DOMAIN "ov_worm_v1_aes256_gcm_key:"

#define OV_WORM_VERSION_1 1
#define OV_WORM_VERSION 2

static const uint8_t OV_WORM_MAGIC[OV_WORM_MAGIC_LEN] = {'O', 'V', 'W',
                                                         OV_WORM_VERSION};


/* POSIX fcntl locks are per-process, not per-thread; serialize in-process
 * writers with a mutex before taking the inter-process file lock. */
static pthread_mutex_t g_worm_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Largest file written, a variable for the tests only */
static uint64_t g_max_file_len = OV_WORM_MAX_FILE_LEN;

/* Iterations of the records written, a variable for the tests only */
static uint32_t g_kdf_iterations = OV_WORM_KDF_ITERATIONS;

/* File whose directory is not synced after its rename, for the tests only */
static const char *g_test_unsynced = NULL;

/* Files of one day: audit_YYYY-MM-DD.log, then audit_YYYY-MM-DD.log.001 ... */
#define OV_WORM_MAX_PARTS 1000

/*----------------------------------------------------------------------------*/

static void write_be32(uint8_t out[4], uint32_t value) {
    out[0] = (uint8_t)((value >> 24) & 0xffU);
    out[1] = (uint8_t)((value >> 16) & 0xffU);
    out[2] = (uint8_t)((value >> 8) & 0xffU);
    out[3] = (uint8_t)(value & 0xffU);
}

/*----------------------------------------------------------------------------*/

static uint32_t read_be32(const uint8_t in[4]) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

/*----------------------------------------------------------------------------*/

static bool write_all(int fd, const uint8_t *buf, size_t len) {

    size_t written = 0;

    while (written < len) {
        ssize_t n = write(fd, buf + written, len - written);
        if (n > 0) {
            written += (size_t)n;
        } else if (n < 0 && EINTR == errno) {
            continue;
        } else {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool read_all(int fd, uint8_t *buf, size_t len) {

    size_t total = 0;

    while (total < len) {
        ssize_t n = read(fd, buf + total, len - total);
        if (n > 0) {
            total += (size_t)n;
        } else if (0 == n) {
            return false;
        } else if (EINTR == errno) {
            continue;
        } else {
            return false;
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool format_log_filename(const char *path, ov_time t, char *buf,
                                size_t size) {

    if (!path || !path[0] || !buf || size == 0)
        return false;

    if (t.year == 0 || t.month < 1 || t.month > 12 || t.day < 1 || t.day > 31)
        return false;

    int n = snprintf(buf, size, "%s/audit_%04u-%02u-%02u.log", path,
                     (unsigned)t.year, (unsigned)t.month, (unsigned)t.day);

    return (n > 0) && ((size_t)n < size);
}

/*----------------------------------------------------------------------------*/

/* Part 0 is the file of the day itself */
static bool format_part(char *buf, size_t size, size_t base_len,
                        unsigned part) {

    buf[base_len] = 0;

    if (0 == part)
        return true;

    int n = snprintf(buf + base_len, size - base_len, ".%03u", part);
    return (0 < n) && ((size_t)n < size - base_len);
}

/*----------------------------------------------------------------------------*/

/* Whether the record at offset of fd has salt and iterations.
 * @returns false if not, or if this is not known */
static bool record_has_salt(int fd, uint64_t offset,
                            const uint8_t salt[OV_WORM_SALT_LEN],
                            uint32_t iterations) {

    uint8_t aad[OV_WORM_AAD_LEN] = {0};

    return (offset <= (uint64_t)INT64_MAX) &&
           (OV_WORM_AAD_LEN ==
            pread(fd, aad, OV_WORM_AAD_LEN, (off_t)offset)) &&
           (0 == memcmp(aad, OV_WORM_MAGIC, OV_WORM_MAGIC_LEN)) &&
           (iterations == read_be32(aad + OV_WORM_AAD_LEN_V1)) &&
           (0 == memcmp(aad + OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE,
                        salt, OV_WORM_SALT_LEN));
}

/*----------------------------------------------------------------------------*/

/* Whether a record of salt and iterations may be appended to file.
 *
 * A read derives a key for each (salt, iterations) of a file and refuses one
 * with more than OV_WORM_MAX_SALTS_PER_FILE of them (read_file). Each process
 * has a salt of its own: a file written by more processes is continued with
 * the next one.
 *
 * Only the record headers are read. Usually the last record is one of this
 * process, then no more is read at all.
 *
 * @param last_offset   of the last record of the file, UINT64_MAX if not
 * known
 * @returns true if it may be appended, or if the file cannot be read: the
 * append fails then, or the file is refused by a read anyway */
static bool salt_fits(const char *file, const uint8_t salt[OV_WORM_SALT_LEN],
                      uint32_t iterations, uint64_t last_offset) {

    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return true;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || (st.st_size <= 0) ||
        ((UINT64_MAX != last_offset) &&
         record_has_salt(fd, last_offset, salt, iterations))) {
        close(fd);
        return true;
    }

    const uint64_t size = (uint64_t)st.st_size;
    uint8_t seen[OV_WORM_MAX_SALTS_PER_FILE][OV_WORM_SALT_LEN + 4];
    size_t count = 0;
    uint64_t offset = 0;
    bool fits = true;

    while (offset < size) {

        uint8_t aad[OV_WORM_AAD_LEN] = {0};
        ssize_t n = pread(fd, aad, OV_WORM_AAD_LEN, (off_t)offset);

        if ((n < (ssize_t)OV_WORM_AAD_LEN_V1) ||
            (0 != memcmp(aad, OV_WORM_MAGIC, OV_WORM_MAGIC_LEN - 1)))
            break;

        uint64_t length = read_be32(aad + OV_WORM_MAGIC_LEN);

        if (OV_WORM_VERSION_1 == aad[OV_WORM_MAGIC_LEN - 1]) {
            offset += OV_WORM_HEADER_LEN_V1 + length;
            continue;
        }

        if ((OV_WORM_VERSION != aad[OV_WORM_MAGIC_LEN - 1]) ||
            (OV_WORM_AAD_LEN != n))
            break;

        // iterations and salt, as the read compares them
        const uint8_t *id = aad + OV_WORM_AAD_LEN_V1;
        uint8_t own[OV_WORM_SALT_LEN + 4] = {0};
        write_be32(own, iterations);
        memcpy(own + 4, salt, OV_WORM_SALT_LEN);

        if (0 == memcmp(id, own, sizeof(own)))
            break;

        bool known = false;
        for (size_t i = 0; !known && (i < count); i++)
            known = (0 == memcmp(id, seen[i], sizeof(own)));

        if (!known) {

            if (OV_WORM_MAX_SALTS_PER_FILE == count) {
                fits = false;
                break;
            }

            memcpy(seen[count++], id, sizeof(own));
        }

        offset += OV_WORM_HEADER_LEN + length;
    }

    // one more is one too many
    if (fits && (offset >= size))
        fits = (count < OV_WORM_MAX_SALTS_PER_FILE);

    close(fd);
    return fits;
}

/*----------------------------------------------------------------------------*/

/* The file for the next record of length.
 *
 * The records of a file are a chain of their own: nothing is appended to a file
 * once there is a record in another one. A large record which did not fit was
 * written to the next file, and a smaller one behind it to the first file
 * again, which could not be read any more. So it was if the clock was set back
 * to the day before.
 *
 * A file which is larger than OV_WORM_MAX_FILE_LEN cannot be read any more,
 * nor one with too many salts (salt_fits).
 *
 * @param last  name of the file with the last record, empty if not known
 * @param last_offset   of the last record within last
 * @param salt  (optional) salt of the record, with iterations */
static bool select_log_file(const char *path, ov_time t, size_t length,
                            const char *last, uint64_t last_offset,
                            const uint8_t *salt, uint32_t iterations,
                            char *buf, size_t size) {

    if (!format_log_filename(path, t, buf, size))
        return false;

    const size_t len = strlen(buf);
    const char *name = strrchr(buf, '/') + 1;
    const size_t name_len = strlen(name);

    struct stat st = {0};
    unsigned part = 0;
    bool append = true;
    bool is_last = false;

    if (0 == strncmp(last, name, name_len)) {

        is_last = true;

        uint64_t number = 0;

        if (('.' == last[name_len]) &&
            (!ov_convert_string_to_uint64(last + name_len + 1,
                                  strlen(last + name_len + 1), &number) ||
             (OV_WORM_MAX_PARTS <= number)))
            return false;

        part = (unsigned)number;

    } else {

        // the first record of this day, usually: there is no file yet
        append = (0 == last[0]);

        for (unsigned i = 0; i < OV_WORM_MAX_PARTS; i++) {

            if (!format_part(buf, size, len, i))
                return false;

            if (0 == lstat(buf, &st))
                part = i;
        }
    }

    for (; part < OV_WORM_MAX_PARTS; part++) {

        if (!format_part(buf, size, len, part))
            return false;

        if (0 != lstat(buf, &st))
            return ENOENT == errno;

        if (!S_ISREG(st.st_mode) || (0 == st.st_size) ||
            (append && (st.st_size > 0) &&
             ((uint64_t)st.st_size <= g_max_file_len) &&
             (length <= g_max_file_len - (uint64_t)st.st_size) &&
             (!salt || salt_fits(buf, salt, iterations,
                                 is_last ? last_offset : UINT64_MAX))))
            return true;

        append = false;
        is_last = false;
    }

    ov_log_error("No WORM log file with space left at %s", path);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool is_valid_hex_hash(const char *s, size_t len) {

    if (!s || len != OV_WORM_HEX_HASH_LEN)
        return false;

    for (size_t i = 0; i < OV_WORM_HEX_HASH_LEN; i++) {
        char c = s[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok)
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void hash_to_hex(const uint8_t hash[OV_WORM_SHA256_LEN],
                        char out[OV_WORM_HEX_HASH_LEN + 1]) {

    static const char hex[] = "0123456789abcdef";

    for (size_t i = 0; i < OV_WORM_SHA256_LEN; i++) {
        out[i * 2] = hex[(hash[i] >> 4) & 0x0fU];
        out[i * 2 + 1] = hex[hash[i] & 0x0fU];
    }
    out[OV_WORM_HEX_HASH_LEN] = '\0';
}

/*----------------------------------------------------------------------------*/

static bool compute_sha256(const uint8_t *data, size_t data_len,
                           uint8_t out[OV_WORM_SHA256_LEN]) {

    if (!out || (!data && data_len > 0))
        return false;

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx)
        return false;

    unsigned int hash_len = 0;
    bool ok = (1 == EVP_DigestInit_ex(ctx, EVP_sha256(), NULL)) &&
              (data_len == 0 || 1 == EVP_DigestUpdate(ctx, data, data_len)) &&
              (1 == EVP_DigestFinal_ex(ctx, out, &hash_len)) &&
              (hash_len == OV_WORM_SHA256_LEN);

    EVP_MD_CTX_free(ctx);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool derive_key_v1(const char *key, uint8_t out[OV_WORM_KEY_LEN]) {

    if (!key || !key[0] || !out)
        return false;

    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx)
        return false;

    unsigned int hash_len = 0;
    bool ok =
        (1 == EVP_DigestInit_ex(ctx, EVP_sha256(), NULL)) &&
        (1 == EVP_DigestUpdate(ctx, OV_WORM_KEY_DOMAIN,
                               sizeof(OV_WORM_KEY_DOMAIN) - 1)) &&
        (1 == EVP_DigestUpdate(ctx, key, strlen(key))) &&
        (1 == EVP_DigestFinal_ex(ctx, out, &hash_len)) &&
        (hash_len == OV_WORM_KEY_LEN);

    EVP_MD_CTX_free(ctx);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* Identifies a key within the cache of derived keys, without keeping it */
static bool key_fingerprint(const char *key, uint8_t out[OV_WORM_SHA256_LEN]) {

    static const char domain[] = "ov_worm_v2_key_fingerprint:";

    if (!key || !key[0])
        return false;

    size_t key_len = strlen(key);
    size_t len = sizeof(domain) - 1 + key_len;
    /* one more byte: the copy of the strings stays a terminated string */
    uint8_t *buf = calloc(1, len + 1);
    if (!buf)
        return false;

    memcpy(buf, domain, sizeof(domain) - 1);
    memcpy(buf + sizeof(domain) - 1, key, key_len + 1);

    bool ok = compute_sha256(buf, len, out);

    OPENSSL_cleanse(buf, len + 1);
    free(buf);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* PBKDF2 is slow on purpose: each key is derived once per salt and kept. All
 * records a process writes have the same salt, whatever their directory is:
 * with one for each directory a process with many of them, as the control
 * with a store for each client, did little else. A file read has the salts of
 * the processes which wrote it. */

#define KDF_CACHE_SIZE 16

typedef struct {

    bool used;
    uint32_t iterations;
    uint8_t salt[OV_WORM_SALT_LEN];
    uint8_t fingerprint[OV_WORM_SHA256_LEN];
    uint8_t key[OV_WORM_KEY_LEN];

} kdf_entry;

static pthread_mutex_t g_kdf_mutex = PTHREAD_MUTEX_INITIALIZER;
static kdf_entry g_kdf_cache[KDF_CACHE_SIZE];
static size_t g_kdf_next = 0;

static bool g_salt_set = false;
static uint8_t g_salt[OV_WORM_SALT_LEN];

static void kdf_cache_teardown(void) {

    if (0 == pthread_mutex_lock(&g_kdf_mutex)) {
        OPENSSL_cleanse(g_kdf_cache, sizeof(g_kdf_cache));
        OPENSSL_cleanse(g_salt, sizeof(g_salt));
        g_salt_set = false;
        g_kdf_next = 0;
        pthread_mutex_unlock(&g_kdf_mutex);
    }
}

/* With each entry: ov_teardown forgets what it ran, a key derived after it
 * is wiped by the next one. A second register of it is no second entry. */
static void kdf_cache_register_teardown(void) {

    (void)ov_teardown_register(kdf_cache_teardown, "ov_worm_kdf_cache");
}

/* The salt of the records written by this process */
static bool salt_get(uint8_t out[OV_WORM_SALT_LEN]) {

    if (0 != pthread_mutex_lock(&g_kdf_mutex))
        return false;

    if (!g_salt_set) {
        g_salt_set = (1 == RAND_bytes(g_salt, OV_WORM_SALT_LEN));
        kdf_cache_register_teardown();
    }

    bool ok = g_salt_set;
    if (ok)
        memcpy(out, g_salt, OV_WORM_SALT_LEN);

    pthread_mutex_unlock(&g_kdf_mutex);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* With g_kdf_mutex held */
static const kdf_entry *
kdf_find(const uint8_t fingerprint[OV_WORM_SHA256_LEN],
         const uint8_t salt[OV_WORM_SALT_LEN], uint32_t iterations) {

    for (size_t i = 0; i < KDF_CACHE_SIZE; i++) {

        const kdf_entry *e = &g_kdf_cache[i];

        if (e->used && (iterations == e->iterations) &&
            (0 == CRYPTO_memcmp(salt, e->salt, OV_WORM_SALT_LEN)) &&
            (0 ==
             CRYPTO_memcmp(fingerprint, e->fingerprint, OV_WORM_SHA256_LEN)))
            return e;
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool derive_key(const char *key,
                       const uint8_t fingerprint[OV_WORM_SHA256_LEN],
                       const uint8_t salt[OV_WORM_SALT_LEN],
                       uint32_t iterations, uint8_t out[OV_WORM_KEY_LEN]) {

    if (!key || !key[0] || (iterations < OV_WORM_KDF_ITERATIONS_MIN) ||
        (iterations > OV_WORM_KDF_ITERATIONS_MAX))
        return false;

    if (0 != pthread_mutex_lock(&g_kdf_mutex))
        return false;

    const kdf_entry *known = kdf_find(fingerprint, salt, iterations);
    if (known)
        memcpy(out, known->key, OV_WORM_KEY_LEN);

    pthread_mutex_unlock(&g_kdf_mutex);

    if (known)
        return true;

    /* Not locked: the iterations are the ones of a record which is read, a
     * file which was changed stopped each writer for seconds */
    if (1 != PKCS5_PBKDF2_HMAC(key, (int)strlen(key), salt, OV_WORM_SALT_LEN,
                               (int)iterations, EVP_sha256(), OV_WORM_KEY_LEN,
                               out))
        return false;

    if (0 != pthread_mutex_lock(&g_kdf_mutex))
        return true;

    // not by another thread meanwhile
    if (!kdf_find(fingerprint, salt, iterations)) {

        /* Keys of the salt of this process are kept: the keys of a file read
         * would replace them, and the next write took some 100 ms again */
        size_t slot = g_kdf_next;
        for (size_t i = 0; i < KDF_CACHE_SIZE; i++) {

            slot = (g_kdf_next + i) % KDF_CACHE_SIZE;
            const kdf_entry *e = &g_kdf_cache[slot];

            if (!e->used || !g_salt_set ||
                (0 != CRYPTO_memcmp(e->salt, g_salt, OV_WORM_SALT_LEN)))
                break;
        }

        kdf_entry *e = &g_kdf_cache[slot];
        g_kdf_next = (slot + 1) % KDF_CACHE_SIZE;

        OPENSSL_cleanse(e, sizeof(*e));

        e->used = true;
        e->iterations = iterations;
        memcpy(e->salt, salt, OV_WORM_SALT_LEN);
        memcpy(e->fingerprint, fingerprint, OV_WORM_SHA256_LEN);
        memcpy(e->key, out, OV_WORM_KEY_LEN);

        kdf_cache_register_teardown();
    }

    pthread_mutex_unlock(&g_kdf_mutex);
    return true;
}

/*----------------------------------------------------------------------------*/

/* @param salt    salt of key with iterations, NULL for a record of version 1
 * (which is written by the tests only) */
static bool encrypt_record(const uint8_t *plaintext, size_t plaintext_len,
                           const uint8_t key[OV_WORM_KEY_LEN],
                           const uint8_t *salt, uint32_t iterations,
                           uint8_t **out_frame, size_t *out_frame_len) {

    if (!plaintext || plaintext_len == 0 ||
        plaintext_len > OV_WORM_MAX_RECORD_LEN || !key || !out_frame ||
        !out_frame_len)
        return false;

    size_t aad_len = salt ? OV_WORM_AAD_LEN : OV_WORM_AAD_LEN_V1;
    size_t header_len = aad_len + OV_WORM_NONCE_LEN + OV_WORM_TAG_LEN;
    size_t frame_len = header_len + plaintext_len;
    uint8_t *frame = calloc(1, frame_len);
    if (!frame)
        return false;

    memcpy(frame, OV_WORM_MAGIC, OV_WORM_MAGIC_LEN);
    write_be32(frame + OV_WORM_MAGIC_LEN, (uint32_t)plaintext_len);

    if (salt) {
        write_be32(frame + OV_WORM_AAD_LEN_V1, iterations);
        memcpy(frame + OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE, salt,
               OV_WORM_SALT_LEN);
    } else {
        frame[OV_WORM_MAGIC_LEN - 1] = OV_WORM_VERSION_1;
    }

    uint8_t *nonce = frame + aad_len;
    uint8_t *tag = nonce + OV_WORM_NONCE_LEN;
    uint8_t *ciphertext = frame + header_len;

    if (1 != RAND_bytes(nonce, OV_WORM_NONCE_LEN)) {
        free(frame);
        return false;
    }

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        free(frame);
        return false;
    }

    int len = 0;
    int ct_total = 0;
    bool ok =
        (1 == EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL)) &&
        (1 == EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN,
                                  OV_WORM_NONCE_LEN, NULL)) &&
        (1 == EVP_EncryptInit_ex(ctx, NULL, NULL, key, nonce)) &&
        (1 == EVP_EncryptUpdate(ctx, NULL, &len, frame, (int)aad_len)) &&
        (1 == EVP_EncryptUpdate(ctx, ciphertext, &len, plaintext,
                                (int)plaintext_len));

    if (ok) {
        ct_total = len;
        ok = (1 == EVP_EncryptFinal_ex(ctx, ciphertext + ct_total, &len));
        if (ok)
            ct_total += len;
    }

    if (ok) {
        ok = ((size_t)ct_total == plaintext_len) &&
             (1 == EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG,
                                       OV_WORM_TAG_LEN, tag));
    }

    EVP_CIPHER_CTX_free(ctx);

    if (!ok) {
        OPENSSL_cleanse(frame, frame_len);
        free(frame);
        return false;
    }

    *out_frame = frame;
    *out_frame_len = frame_len;
    return true;
}

/*----------------------------------------------------------------------------*/

/* @param aad_len     of the version of the record */
static bool decrypt_record(const uint8_t *frame, size_t aad_len, size_t ct_len,
                           const uint8_t key[OV_WORM_KEY_LEN],
                           uint8_t *plaintext_out) {

    if (!frame || ct_len == 0 || ct_len > OV_WORM_MAX_RECORD_LEN || !key ||
        !plaintext_out)
        return false;

    const uint8_t *nonce = frame + aad_len;
    const uint8_t *tag = nonce + OV_WORM_NONCE_LEN;
    const uint8_t *ciphertext = tag + OV_WORM_TAG_LEN;

    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx)
        return false;

    int len = 0;
    int pt_total = 0;
    uint8_t tag_copy[OV_WORM_TAG_LEN];
    memcpy(tag_copy, tag, OV_WORM_TAG_LEN);

    bool ok =
        (1 == EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL)) &&
        (1 == EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN,
                                  OV_WORM_NONCE_LEN, NULL)) &&
        (1 == EVP_DecryptInit_ex(ctx, NULL, NULL, key, nonce)) &&
        (1 == EVP_DecryptUpdate(ctx, NULL, &len, frame, (int)aad_len)) &&
        (1 ==
         EVP_DecryptUpdate(ctx, plaintext_out, &len, ciphertext, (int)ct_len));

    if (ok) {
        pt_total = len;
        ok = (1 == EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG,
                                       OV_WORM_TAG_LEN, tag_copy)) &&
             (1 == EVP_DecryptFinal_ex(ctx, plaintext_out + pt_total, &len));
        if (ok)
            pt_total += len;
    }

    OPENSSL_cleanse(tag_copy, sizeof(tag_copy));
    EVP_CIPHER_CTX_free(ctx);

    if (!ok || (size_t)pt_total != ct_len) {
        OPENSSL_cleanse(plaintext_out, ct_len);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

#if OV_ARCH == OV_LINUX

/* Warn once per process only: without the capability it fails for every
 * file, a warning per file would flood the log. */
static atomic_flag append_only_warned = ATOMIC_FLAG_INIT;

static void enforce_os_append_only(const char *filename) {

    int fd = open(filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return;

    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0 && !(flags & FS_APPEND_FL)) {
        flags |= FS_APPEND_FL;
        if (ioctl(fd, FS_IOC_SETFLAGS, &flags) < 0) {
            char errbuf[128] = {0};
            const char *reason =
                ov_arch_strerror(errno, errbuf, sizeof(errbuf));
            if (!atomic_flag_test_and_set(&append_only_warned)) {
                ov_log_warning("WORM files are not append-only (%s on %s): "
                               "setting FS_APPEND_FL needs "
                               "CAP_LINUX_IMMUTABLE and file system support",
                               reason, filename);
            } else {
                ov_log_debug("Could not set FS_APPEND_FL on %s: %s", filename,
                             reason);
            }
        }
    }

    close(fd);
}

#endif

/*----------------------------------------------------------------------------*/

static bool acquire_shared_lock_path(const char *lock_path, int *fd) {

    *fd = open(lock_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (*fd < 0)
        return ENOENT == errno;

    struct flock fl = {.l_type = F_RDLCK, .l_whence = SEEK_SET};

    while (-1 == fcntl(*fd, F_SETLKW, &fl)) {
        if (EINTR == errno)
            continue;
        close(*fd);
        *fd = -1;
        return false;
    }

    return true;
}

/* To read: a directory nobody wrote to by now has no lock, *fd is -1 then.
 * g_worm_mutex is held: any close of the file ends the locks of the process */
static bool acquire_shared_lock(const char *file, int *fd) {

    const char *slash = strrchr(file, '/');
    char path[PATH_MAX] = {0};

    int n = slash ? snprintf(path, sizeof(path), "%.*s/.lock",
                             (int)(slash - file), file)
                  : snprintf(path, sizeof(path), ".lock");
    if (n <= 0 || (size_t)n >= sizeof(path))
        return false;

    return acquire_shared_lock_path(path, fd);
}

static bool acquire_shared_dir_lock(const char *dir, int *fd) {

    char lock_path[PATH_MAX] = {0};
    int n = snprintf(lock_path, sizeof(lock_path), "%s/.lock", dir);
    if (n <= 0 || (size_t)n >= sizeof(lock_path))
        return false;

    return acquire_shared_lock_path(lock_path, fd);
}

/*----------------------------------------------------------------------------*/

static int acquire_dir_lock(const char *path) {

    char lock_path[PATH_MAX] = {0};
    int n = snprintf(lock_path, sizeof(lock_path), "%s/.lock", path);
    if (n <= 0 || (size_t)n >= sizeof(lock_path))
        return -1;

    int fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM lock file %s: %s", lock_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return -1;
    }

    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;

    while (-1 == fcntl(fd, F_SETLKW, &fl)) {
        if (EINTR == errno)
            continue;
        char errbuf[128] = {0};
        ov_log_error("Failed to lock WORM lock file %s: %s", lock_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        close(fd);
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static void release_dir_lock(int fd) {

    if (fd < 0)
        return;

    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_type = F_UNLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;

    (void)fcntl(fd, F_SETLK, &fl);
    close(fd);
}

/*----------------------------------------------------------------------------*/

/* @param damaged   (optional) set if the file is there, but not valid */
static bool read_previous_hash(const char *path,
                               char out_hex[OV_WORM_HEX_HASH_LEN + 1],
                               bool *damaged) {

    char enc_path[PATH_MAX] = {0};
    int n = snprintf(enc_path, sizeof(enc_path), "%s/.enc", path);
    if (n <= 0 || (size_t)n >= sizeof(enc_path))
        return false;

    int fd = open(enc_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (ENOENT == errno) {
            memcpy(out_hex, OV_WORM_GENESIS_HASH, OV_WORM_HEX_HASH_LEN + 1);
            return true;
        }
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM chain file %s: %s", enc_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    struct stat st;
    if (0 != fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        st.st_size > 128) {
        close(fd);
        ov_log_error("Invalid WORM chain file %s", enc_path);
        if (damaged)
            *damaged = true;
        return false;
    }

    char buf[129] = {0};
    size_t want = (size_t)st.st_size;
    if (want > 0 && !read_all(fd, (uint8_t *)buf, want)) {
        close(fd);
        return false;
    }
    close(fd);

    while (want > 0 && (buf[want - 1] == '\n' || buf[want - 1] == '\r' ||
                        buf[want - 1] == ' ')) {
        buf[--want] = '\0';
    }

    if (!is_valid_hex_hash(buf, want)) {
        ov_log_error("Corrupted WORM chain hash in %s", enc_path);
        if (damaged)
            *damaged = true;
        return false;
    }

    memcpy(out_hex, buf, OV_WORM_HEX_HASH_LEN + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

/* Replace the file name within path, it is on disk afterwards.
 *
 * @param must_sync     if false, a directory which cannot be synced after the
 * rename is no error: the file is replaced, a retry of the caller would do
 * its work twice. */
static bool persist_atomic(const char *path, const char *name,
                           const char *content, bool must_sync) {

    char enc_path[PATH_MAX] = {0};
    char tmp_path[PATH_MAX] = {0};

    int n1 = snprintf(enc_path, sizeof(enc_path), "%s/%s", path, name);
    if (n1 <= 0 || (size_t)n1 >= sizeof(enc_path))
        return false;

    uint32_t rnd = 0;
    if (1 != RAND_bytes((uint8_t *)&rnd, sizeof(rnd)))
        return false;

    int n2 = snprintf(tmp_path, sizeof(tmp_path), "%s/.enc.tmp.%ld.%08x", path,
                      (long)getpid(), (unsigned)rnd);
    if (n2 <= 0 || (size_t)n2 >= sizeof(tmp_path))
        return false;

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to create temp chain file %s: %s", tmp_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    bool ok = write_all(fd, (const uint8_t *)content, strlen(content)) &&
              (0 == fsync(fd));

    if (0 != close(fd))
        ok = false;

    if (!ok) {
        (void)unlink(tmp_path);
        return false;
    }

    if (0 != rename(tmp_path, enc_path)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to rename %s to %s: %s", tmp_path, enc_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        (void)unlink(tmp_path);
        return false;
    }

    bool synced =
        ((NULL == g_test_unsynced) || (0 != strcmp(g_test_unsynced, name))) &&
        ov_dir_sync(path); // rename is durable with the directory only

    if (!synced && !must_sync) {
        ov_log_warning("WORM directory %s not synced after %s was replaced",
                       path, name);
        return true;
    }

    return synced;
}

/*----------------------------------------------------------------------------*/

static bool is_daily_log_filename(const char *name) {

    /* Exact format: audit_YYYY-MM-DD.log (20 chars), and .NNN */
    size_t len = name ? strlen(name) : 0;

    if (len != 20 && len != 24)
        return false;

    if (len == 24 &&
        (name[20] != '.' || !isdigit((unsigned char)name[21]) ||
         !isdigit((unsigned char)name[22]) ||
         !isdigit((unsigned char)name[23])))
        return false;

    if (0 != memcmp(name, "audit_", 6) || 0 != memcmp(name + 16, ".log", 4))
        return false;

    if (name[10] != '-' || name[13] != '-')
        return false;

    static const size_t digit_pos[] = {6, 7, 8, 9, 11, 12, 14, 15};
    for (size_t i = 0; i < sizeof(digit_pos) / sizeof(digit_pos[0]); i++) {
        if (!isdigit((unsigned char)name[digit_pos[i]]))
            return false;
    }

    return true;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INTENT
 *
 *      A record and the hash of the chain (.enc) are two files. The process
 *      may end, and the disk may be full, after the record or a part of it was
 *      written and before .enc was: the next record was chained to the one
 *      before, and the whole file was refused by each read from then on.
 *
 *      The record to be written is announced in .intent, with its hash, the
 *      file and the position. Whoever writes next completes or removes what
 *      was begun.
 *
 *      ------------------------------------------------------------------------
 */

#define INTENT_FILE ".intent"
#define INTENT_MAX 256

/* Attempts to verify files which are written meanwhile */
#define VERIFY_MAX 10

/* The tests write a record while files are verified */
static void (*g_test_verify)(const char *path, const char *key) = NULL;

typedef struct {

    char hash[OV_WORM_HEX_HASH_LEN + 1];
    char file[32]; // name within the directory
    uint64_t offset;
    uint64_t length;

} intent;

/*----------------------------------------------------------------------------*/

static bool intent_write(const char *path, const intent *self) {

    char buf[INTENT_MAX] = {0};
    int n = snprintf(buf, sizeof(buf), "%s %s %" PRIu64 " %" PRIu64 "\n",
                     self->hash, self->file, self->offset, self->length);

    return (n > 0) && ((size_t)n < sizeof(buf)) &&
           persist_atomic(path, INTENT_FILE, buf, true);
}

/*----------------------------------------------------------------------------*/

/* @param out   its hash is empty if there is no intent
 * @param damaged   (optional) set if there is one which is not valid
 * @returns false if there is one which cannot be read */
static bool intent_read(const char *path, intent *out, bool *damaged) {

    *out = (intent){0};

    char file[PATH_MAX] = {0};
    int n = snprintf(file, sizeof(file), "%s/" INTENT_FILE, path);
    if (n <= 0 || (size_t)n >= sizeof(file))
        return false;

    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return ENOENT == errno;

    char buf[INTENT_MAX] = {0};
    char offset[32] = {0};
    char length[32] = {0};
    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode) &&
              (st.st_size > 0) && ((size_t)st.st_size < sizeof(buf)) &&
              read_all(fd, (uint8_t *)buf, (size_t)st.st_size);
    close(fd);

    ok = ok &&
         (4 == sscanf(buf, "%64s %31s %31s %31s", out->hash, out->file, offset,
                      length)) &&
         ov_convert_string_to_uint64(offset, strlen(offset), &out->offset) &&
         ov_convert_string_to_uint64(length, strlen(length), &out->length) &&
         is_valid_hex_hash(out->hash, strlen(out->hash)) &&
         is_daily_log_filename(out->file) &&
         (out->offset <= OV_WORM_MAX_FILE_LEN) && (out->length > 0) &&
         (out->length <= OV_WORM_HEADER_LEN + OV_WORM_MAX_RECORD_LEN);

    if (!ok) {
        ov_log_error("Invalid WORM intent %s", file);
        *out = (intent){0};
        if (damaged)
            *damaged = true;
    }

    return ok;
}

/*----------------------------------------------------------------------------*/

/* Whether the record announced is in the file, as a whole */
static bool intent_is_written(int fd, const intent *self) {

    uint8_t *frame = malloc((size_t)self->length);
    uint8_t hash[OV_WORM_SHA256_LEN] = {0};
    char hex[OV_WORM_HEX_HASH_LEN + 1] = {0};
    bool ok = false;

    if (frame && (0 <= lseek(fd, (off_t)self->offset, SEEK_SET)) &&
        read_all(fd, frame, (size_t)self->length) &&
        compute_sha256(frame, (size_t)self->length, hash)) {

        hash_to_hex(hash, hex);
        ok = (0 == strcmp(hex, self->hash));
    }

    free(frame);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool clear_os_append_only(int fd, const char *filename) {

#if OV_ARCH == OV_LINUX

    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) < 0) {
        if (ENOTTY != errno && EOPNOTSUPP != errno && EINVAL != errno) {
            char errbuf[128] = {0};
            ov_log_error("Failed to get file flags on %s: %s", filename,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            return false;
        }
    } else if (flags & FS_APPEND_FL) {
        flags &= ~FS_APPEND_FL;
        if (ioctl(fd, FS_IOC_SETFLAGS, &flags) < 0) {
            char errbuf[128] = {0};
            ov_log_error("Failed to clear FS_APPEND_FL on %s: %s", filename,
                         ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            return false;
        }
    }

#else

    UNUSED(fd);
    UNUSED(filename);

#endif

    return true;
}

/*----------------------------------------------------------------------------*/

/* Complete, or remove, the record of a write which was interrupted.
 * @param hash  hash of the last record, updated if this is another one
 * @param damaged   set if this is not possible, now or later */
static bool intent_recover(const char *path,
                           char hash[OV_WORM_HEX_HASH_LEN + 1],
                           bool *damaged) {

    intent last = {0};
    if (!intent_read(path, &last, damaged))
        return false;

    // none, or completed (the file is kept, it is replaced by the next one)
    if (0 == last.hash[0])
        return true;

    char file[PATH_MAX] = {0};
    int n = snprintf(file, sizeof(file), "%s/%s", path, last.file);
    if (n <= 0 || (size_t)n >= sizeof(file))
        return false;

    if (0 == strcmp(last.hash, hash)) {

        /* The last record ends the file. If it does not, records of it are
         * gone: the next ones were written behind a gap, or a part of a
         * record, and none of them was readable. */

        struct stat is = {0};

        if (0 != lstat(file, &is))
            return ENOENT == errno; // deleted as a whole, e.g. as too old

        if (S_ISREG(is.st_mode) && (is.st_size >= 0) &&
            ((uint64_t)is.st_size == last.offset + last.length))
            return true;

        ov_log_error("WORM log file %s has not the size it had", file);
        *damaged = true;
        return false;
    }

    int fd = open(file, O_RDWR | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0 && (EPERM == errno || EACCES == errno)) {
        ov_log_error("WORM log file %s cannot be opened to recover", file);
        return false;
    }

    // not even created
    if (fd < 0)
        return ENOENT == errno;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode) && (st.st_size >= 0);
    uint64_t size = ok ? (uint64_t)st.st_size : 0;

    if (ok && (size < last.offset)) {

        // records which were there before are gone
        ov_log_error("WORM log file %s is shorter than expected", file);
        *damaged = true;
        ok = false;

    } else if (!ok || (size == last.offset)) {

        // nothing of it was written

    } else if ((size == last.offset + last.length) &&
               intent_is_written(fd, &last)) {

        ov_log_warning("WORM record at %" PRIu64 " of %s completed after an "
                       "interrupted write",
                       last.offset, file);

        // (it may not be on disk yet)
        ok = (0 == fsync(fd)) && persist_atomic(path, ".enc", last.hash, false);
        if (ok)
            memcpy(hash, last.hash, OV_WORM_HEX_HASH_LEN + 1);

    } else if (size <= last.offset + last.length) {

        ov_log_warning("WORM record at %" PRIu64 " of %s is incomplete after "
                       "an interrupted write: removed, it was never confirmed",
                       last.offset, file);

        ok = clear_os_append_only(fd, file) &&
             (0 == ftruncate(fd, (off_t)last.offset)) && (0 == fsync(fd));
    } else {

        // whoever wrote behind it did not recover: no write of ours
        ov_log_error("WORM log file %s is longer than expected", file);
        *damaged = true;
        ok = false;
    }

    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_prepare(const char *key) {

    uint8_t derived_key[OV_WORM_KEY_LEN] = {0};
    uint8_t fingerprint[OV_WORM_SHA256_LEN] = {0};
    uint8_t salt[OV_WORM_SALT_LEN] = {0};

    bool ok =
        key_fingerprint(key, fingerprint) && salt_get(salt) &&
        derive_key(key, fingerprint, salt, g_kdf_iterations, derived_key);

    OPENSSL_cleanse(derived_key, sizeof(derived_key));
    OPENSSL_cleanse(fingerprint, sizeof(fingerprint));
    return ok;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_log(const char *path, const ov_value *msg, const char *key) {

    if (!path || !path[0] || !msg || !key || !key[0])
        return false;

    uint8_t derived_key[OV_WORM_KEY_LEN] = {0};
    uint8_t fingerprint[OV_WORM_SHA256_LEN] = {0};
    uint8_t salt[OV_WORM_SALT_LEN] = {0};

    // before the lock: nobody else waits for a key which is derived
    if (!key_fingerprint(key, fingerprint) || !salt_get(salt) ||
        !derive_key(key, fingerprint, salt, g_kdf_iterations, derived_key)) {
        OPENSSL_cleanse(derived_key, sizeof(derived_key));
        OPENSSL_cleanse(fingerprint, sizeof(fingerprint));
        return false;
    }
    OPENSSL_cleanse(fingerprint, sizeof(fingerprint));

    bool result = false;
    bool damaged = false;
    bool mutex_locked = false;
    int lock_fd = -1;
    int log_fd = -1;

    ov_value *entry = NULL;
    ov_value *copy = NULL;
    ov_value *ts_val = NULL;
    ov_value *hash_val = NULL;
    ov_value *parsed = NULL;
    char *timestamp = NULL;
    char *json_str = NULL;
    uint8_t *plaintext = NULL;
    size_t pt_len = 0;
    uint8_t *frame = NULL;
    size_t frame_len = 0;

    if (0 != pthread_mutex_lock(&g_worm_mutex))
        goto cleanup;
    mutex_locked = true;

    if (!ov_dir_tree_create(path)) {
        ov_log_error("Failed to create WORM directory %s", path);
        goto cleanup;
    }

    lock_fd = acquire_dir_lock(path);
    if (lock_fd < 0)
        goto cleanup;

    char prev_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};
    if (!read_previous_hash(path, prev_hash, &damaged) ||
        !intent_recover(path, prev_hash, &damaged))
        goto cleanup;

    ov_time now = ov_timestamp_create();
    char log_path[PATH_MAX] = {0};

    entry = ov_value_object();
    if (!entry)
        goto cleanup;

    timestamp = ov_timestamp(true);
    if (!timestamp)
        goto cleanup;

    ts_val = ov_value_string(timestamp);
    if (!ts_val)
        goto cleanup;
    if (!ov_value_object_set(entry, "time", ts_val))
        goto cleanup;
    ts_val = NULL;

    if (!ov_value_copy((void **)&copy, msg) || !copy)
        goto cleanup;
    if (!ov_value_object_set(entry, "data", copy))
        goto cleanup;
    copy = NULL;

    hash_val = ov_value_string(prev_hash);
    if (!hash_val)
        goto cleanup;
    if (!ov_value_object_set(entry, "hash", hash_val))
        goto cleanup;
    hash_val = NULL;

    json_str = ov_value_json_encode(entry);
    if (!json_str)
        goto cleanup;

    size_t json_len = strlen(json_str);
    if (json_len == 0 || json_len >= OV_WORM_MAX_RECORD_LEN)
        goto cleanup;

    /* Read as ov_worm_read does it: a record it refuses (nested too deep, a
     * NUL) made the whole file unreadable */
    parsed = ov_value_json_parse(json_str, json_len, (ov_value_config){0},
                                 NULL);
    if (!parsed) {
        ov_log_error("WORM record refused: it could not be read again");
        goto cleanup;
    }

    pt_len = json_len + 1; /* JSON + '\n' */
    plaintext = malloc(pt_len);
    if (!plaintext)
        goto cleanup;

    memcpy(plaintext, json_str, json_len);
    plaintext[json_len] = '\n';

    if (!encrypt_record(plaintext, pt_len, derived_key, salt, g_kdf_iterations,
                        &frame, &frame_len))
        goto cleanup;

    uint8_t next_hash_bin[OV_WORM_SHA256_LEN] = {0};
    char next_hash_hex[OV_WORM_HEX_HASH_LEN + 1] = {0};
    if (!compute_sha256(frame, frame_len, next_hash_bin))
        goto cleanup;
    hash_to_hex(next_hash_bin, next_hash_hex);

    intent last = {0};

    if (!intent_read(path, &last, &damaged) ||
        !select_log_file(path, now, frame_len, last.file, last.offset, salt,
                         g_kdf_iterations, log_path, sizeof(log_path)))
        goto cleanup;

    /* A file which is not there yet is created with its intent on disk only:
     * the intent of the last record is the one of a file which was deleted
     * maybe, and an empty one in its place is a damaged one for good
     * (intent_recover). The disk may be full in between. */

    struct stat log_stat = {0};
    intent next = {.length = frame_len};

    if (0 == lstat(log_path, &log_stat)) {

        if (!S_ISREG(log_stat.st_mode) || (log_stat.st_size < 0)) {
            ov_log_error("WORM log file %s is no regular file", log_path);
            goto cleanup;
        }

        next.offset = (uint64_t)log_stat.st_size;

    } else if (ENOENT != errno) {

        goto cleanup;
    }

    memcpy(next.hash, next_hash_hex, sizeof(next.hash));
    snprintf(next.file, sizeof(next.file), "%s",
             log_path + strlen(path) + 1);

    if (!intent_write(path, &next))
        goto cleanup;

    log_fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW,
                  0600);
    if (log_fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM log file %s: %s", log_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto cleanup;
    }

    if (0 != fstat(log_fd, &log_stat) || !S_ISREG(log_stat.st_mode) ||
        (log_stat.st_size < 0) || (next.offset != (uint64_t)log_stat.st_size))
        goto cleanup;

    if (!write_all(log_fd, frame, frame_len) || 0 != fsync(log_fd)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to write WORM log file %s: %s", log_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto cleanup;
    }

    if (0 != close(log_fd)) {
        log_fd = -1;
        goto cleanup;
    }
    log_fd = -1;

    /* The record and its intent are on disk: the next write completes it
     * (intent_recover). An error made the caller log it once more. */
    if (!persist_atomic(path, ".enc", next_hash_hex, false))
        ov_log_warning("WORM record in %s written, its chain file is not: it "
                       "is completed by the next one", log_path);

#if OV_ARCH == OV_LINUX
    enforce_os_append_only(log_path);
#endif

    result = true;

cleanup:
    if (log_fd >= 0)
        close(log_fd);
    if (lock_fd >= 0)
        release_dir_lock(lock_fd);
    if (mutex_locked)
        pthread_mutex_unlock(&g_worm_mutex);

    if (plaintext) {
        OPENSSL_cleanse(plaintext, pt_len);
        free(plaintext);
    }
    free(frame);
    free(json_str);
    free(timestamp);
    ov_value_free(ts_val);
    ov_value_free(copy);
    ov_value_free(hash_val);
    ov_value_free(parsed);
    ov_value_free(entry);
    OPENSSL_cleanse(derived_key, sizeof(derived_key));

    if (!result) {
        if (damaged)
            errno = EBADMSG;
        else if (EBADMSG == errno)
            errno = EIO;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_write(const char *path, const char *message, const char *key) {

    if (!path || !path[0] || !message || !key || !key[0])
        return false;

    ov_value *out = ov_value_object();
    if (!out)
        return false;

    ov_value *val = ov_value_string(message);
    if (!val) {
        ov_value_free(out);
        return false;
    }

    if (!ov_value_object_set(out, "message", val)) {
        ov_value_free(val);
        ov_value_free(out);
        return false;
    }

    bool result = ov_worm_log(path, out, key);
    ov_value_free(out);
    return result;
}

/*----------------------------------------------------------------------------*/

/* What is known of the last record of a file */
typedef struct {

    // empty if this is not the file written last, or not known
    char written[OV_WORM_HEX_HASH_LEN + 1];
    char announced[OV_WORM_HEX_HASH_LEN + 1];

    // of the record announced
    uint64_t offset;
    uint64_t length;

} file_end;

/* With the directory locked: the chain is the one of the file then */
static void file_end_read(const char *file, file_end *out) {

    char path[PATH_MAX] = {0};
    const char *slash = strrchr(file, '/');
    const char *name = slash ? slash + 1 : file;

    *out = (file_end){0};

    int n = slash ? snprintf(path, sizeof(path), "%.*s",
                             (slash == file) ? 1 : (int)(slash - file), file)
                  : snprintf(path, sizeof(path), ".");
    if (n <= 0 || (size_t)n >= sizeof(path))
        return;

    intent last = {0};
    char hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

    if (!intent_read(path, &last, NULL) || (0 == last.hash[0]) ||
        (0 != strcmp(last.file, name)) ||
        !read_previous_hash(path, hash, NULL))
        return;

    memcpy(out->written, hash, sizeof(hash));
    memcpy(out->announced, last.hash, sizeof(last.hash));
    out->offset = last.offset;
    out->length = last.length;
}

/* The part of the file to be read: without a record which was announced and
 * begun, but not written as a whole. It was never confirmed, and the next write
 * removes it. Until then the file was not readable at all, with each record
 * confirmed before. */
static size_t file_end_size(const file_end *self, const uint8_t *raw,
                            size_t size) {

    uint8_t hash[OV_WORM_SHA256_LEN] = {0};
    char hex[OV_WORM_HEX_HASH_LEN + 1] = {0};

    // not known, completed, not begun - or something else was appended
    if ((0 == self->written[0]) ||
        (0 == strcmp(self->written, self->announced)) ||
        (size <= self->offset) || (size - self->offset > self->length))
        return size;

    if (size - self->offset == self->length) {

        if (!compute_sha256(raw + self->offset, (size_t)self->length, hash))
            return size;

        hash_to_hex(hash, hex);
        if (0 == strcmp(hex, self->announced))
            return size;
    }

    ov_log_warning("WORM record at %" PRIu64 " is incomplete after an "
                   "interrupted write, it was never confirmed: not read",
                   self->offset);

    return (size_t)self->offset;
}

/* Whether the last record is the one it has to be. One which was announced may
 * be missing after an interrupted write, as long as .enc is not changed.
 *
 * @param hash  of the last record, empty if there is none */
static bool file_end_is_valid(const file_end *self, const char *hash) {

    if (0 == self->written[0])
        return true;

    const bool completed = (0 == strcmp(self->written, self->announced));

    // the first one of this file, never completed
    if (0 == hash[0])
        return !completed && (0 == self->offset);

    return (0 == strcmp(hash, self->announced)) ||
           (!completed && (0 == strcmp(hash, self->written)));
}

/*----------------------------------------------------------------------------*/

/* How a file is linked to the others, both empty if it has no record */
typedef struct {

    char previous[OV_WORM_HEX_HASH_LEN + 1]; // hash within its first record
    char last[OV_WORM_HEX_HASH_LEN + 1];     // hash of its last record

} file_link;

/* @param link  (optional) set with success */
static bool read_file(const char *path, uint8_t **buffer, size_t *bytes,
                      const char *key, file_link *link) {

    if (!path || !path[0] || !buffer || !bytes || !key || !key[0])
        return false;

    /* The keys of this file: the cache of all of them (derive_key) is
     * smaller, records of more salts in turns derived each key again */
    struct {
        uint8_t salt[OV_WORM_SALT_LEN];
        uint32_t iterations;
        uint8_t key[OV_WORM_KEY_LEN];
    } seen_salts[OV_WORM_MAX_SALTS_PER_FILE];

    uint8_t derived_key_v1[OV_WORM_KEY_LEN] = {0};
    uint8_t fingerprint[OV_WORM_SHA256_LEN] = {0};
    if (!derive_key_v1(key, derived_key_v1) ||
        !key_fingerprint(key, fingerprint)) {
        OPENSSL_cleanse(derived_key_v1, sizeof(derived_key_v1));
        OPENSSL_cleanse(fingerprint, sizeof(fingerprint));
        return false;
    }

    bool result = false;
    bool mutex_locked = false;
    int lock_fd = -1;
    int fd = -1;
    uint8_t *raw = NULL;
    uint8_t *out_buf = NULL;
    size_t out_len = 0;
    size_t out_cap = 0;
    uint8_t *rec_pt = NULL;
    size_t rec_pt_cap = 0;
    file_end end = {0};

    /* Not while a record is appended: half of it is no valid file */
    if (0 != pthread_mutex_lock(&g_worm_mutex))
        goto cleanup;
    mutex_locked = true;

    if (!acquire_shared_lock(path, &lock_fd)) {
        ov_log_error("Failed to lock WORM log file %s", path);
        goto cleanup;
    }

    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        goto cleanup;

    struct stat st;
    if (0 != fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > OV_WORM_MAX_FILE_LEN)
        goto cleanup;

    size_t file_size = (size_t)st.st_size;
    if (file_size > 0) {
        raw = malloc(file_size);
        if (!raw)
            goto cleanup;

        if (!read_all(fd, raw, file_size))
            goto cleanup;
    }

    close(fd);
    fd = -1;

    file_end_read(path, &end);
    file_size = file_end_size(&end, raw, file_size);

    release_dir_lock(lock_fd);
    lock_fd = -1;
    pthread_mutex_unlock(&g_worm_mutex);
    mutex_locked = false;

    size_t offset = 0;
    size_t record_index = 0;
    char first_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};
    char expected_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

    size_t seen_salt_count = 0;

    while (offset < file_size) {

        const uint8_t *frame = raw + offset;
        size_t aad_len = OV_WORM_AAD_LEN;

        if ((file_size - offset < OV_WORM_MAGIC_LEN) ||
            (0 != memcmp(frame, OV_WORM_MAGIC, OV_WORM_MAGIC_LEN - 1))) {
            ov_log_error("Invalid WORM record magic in %s", path);
            goto cleanup;
        }

        uint8_t version = frame[OV_WORM_MAGIC_LEN - 1];

        if (OV_WORM_VERSION_1 == version) {
            aad_len = OV_WORM_AAD_LEN_V1;
        } else if (OV_WORM_VERSION != version) {
            ov_log_error("Invalid WORM record magic in %s", path);
            goto cleanup;
        }

        size_t header_len = aad_len + OV_WORM_NONCE_LEN + OV_WORM_TAG_LEN;

        if (file_size - offset < header_len) {
            ov_log_error("Truncated WORM record header in %s", path);
            goto cleanup;
        }

        uint32_t ct_len = read_be32(frame + OV_WORM_MAGIC_LEN);
        if (ct_len == 0 || ct_len > OV_WORM_MAX_RECORD_LEN ||
            (size_t)ct_len > file_size - offset - header_len) {
            ov_log_error("Invalid WORM record length in %s", path);
            goto cleanup;
        }

        uint8_t *record_key = derived_key_v1;

        if (OV_WORM_VERSION == version) {

            uint32_t iterations = read_be32(frame + OV_WORM_AAD_LEN_V1);
            const uint8_t *salt =
                frame + OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE;

            record_key = NULL;
            for (size_t i = 0; !record_key && (i < seen_salt_count); i++) {
                if ((iterations == seen_salts[i].iterations) &&
                    (0 == memcmp(salt, seen_salts[i].salt, OV_WORM_SALT_LEN)))
                    record_key = seen_salts[i].key;
            }

            if (!record_key) {

                if (seen_salt_count >= OV_WORM_MAX_SALTS_PER_FILE) {
                    ov_log_error("WORM file %s exceeds maximum distinct KDF "
                                 "salts (%u)",
                                 path, (unsigned)OV_WORM_MAX_SALTS_PER_FILE);
                    goto cleanup;
                }

                record_key = seen_salts[seen_salt_count].key;

                if (!derive_key(key, fingerprint, salt, iterations,
                                record_key)) {
                    ov_log_error("WORM key derivation failed in %s", path);
                    goto cleanup;
                }

                memcpy(seen_salts[seen_salt_count].salt, salt,
                       OV_WORM_SALT_LEN);
                seen_salts[seen_salt_count].iterations = iterations;
                seen_salt_count++;
            }
        }

        if ((size_t)ct_len > rec_pt_cap) {
            uint8_t *grown = malloc((size_t)ct_len + 1);
            if (!grown)
                goto cleanup;
            if (rec_pt) {
                OPENSSL_cleanse(rec_pt, rec_pt_cap);
                free(rec_pt);
            }
            rec_pt = grown;
            rec_pt_cap = (size_t)ct_len;
        }

        if (!decrypt_record(frame, aad_len, (size_t)ct_len, record_key,
                            rec_pt)) {
            ov_log_error("WORM authentication/decryption failed in %s", path);
            goto cleanup;
        }
        rec_pt[ct_len] = '\0';

        /* Verify JSON structure and intra-file SHA-256 hash chain */
        size_t json_len = (size_t)ct_len;
        while (json_len > 0 &&
               (rec_pt[json_len - 1] == '\n' || rec_pt[json_len - 1] == '\r')) {
            json_len--;
        }

        ov_value *parsed = ov_value_json_parse((const char *)rec_pt, json_len,
                                               (ov_value_config){0}, NULL);
        if (!parsed) {
            ov_log_error("WORM record JSON parse failed in %s", path);
            goto cleanup;
        }

        const char *rec_hash =
            ov_value_get_string(ov_value_object_get(parsed, "hash"));
        size_t rec_hash_len = rec_hash ? strlen(rec_hash) : 0;

        bool chain_ok = rec_hash && is_valid_hex_hash(rec_hash, rec_hash_len);
        if (chain_ok && record_index > 0) {
            chain_ok = (0 == CRYPTO_memcmp(rec_hash, expected_hash,
                                           OV_WORM_HEX_HASH_LEN));
        }

        if (chain_ok && (0 == record_index))
            memcpy(first_hash, rec_hash, OV_WORM_HEX_HASH_LEN);

        ov_value_free(parsed);

        if (!chain_ok) {
            ov_log_error("WORM hash chain verification failed at record %zu "
                         "in %s",
                         record_index, path);
            goto cleanup;
        }

        size_t frame_len = header_len + (size_t)ct_len;
        uint8_t frame_hash[OV_WORM_SHA256_LEN] = {0};
        if (!compute_sha256(frame, frame_len, frame_hash))
            goto cleanup;
        hash_to_hex(frame_hash, expected_hash);

        /* Append decrypted record to output accumulator */
        if ((size_t)ct_len > SIZE_MAX - out_len - 1)
            goto cleanup;

        size_t needed = out_len + (size_t)ct_len + 1;
        if (needed > out_cap) {
            size_t next_cap = out_cap ? out_cap : 1024;
            while (next_cap < needed) {
                if (next_cap > SIZE_MAX / 2) {
                    next_cap = needed;
                    break;
                }
                next_cap *= 2;
            }
            uint8_t *grown = malloc(next_cap);
            if (!grown)
                goto cleanup;
            if (out_buf) {
                if (out_len > 0)
                    memcpy(grown, out_buf, out_len);
                OPENSSL_cleanse(out_buf, out_len);
                free(out_buf);
            }
            out_buf = grown;
            out_cap = next_cap;
        }

        memcpy(out_buf + out_len, rec_pt, (size_t)ct_len);
        out_len += (size_t)ct_len;
        out_buf[out_len] = '\0';

        offset += frame_len;
        record_index++;
    }

    if (!file_end_is_valid(&end, expected_hash)) {
        ov_log_error("WORM records are missing at the end of %s", path);
        goto cleanup;
    }

    if (*buffer) {
        /* FILL mode: *bytes holds caller buffer capacity on input */
        if (out_len > *bytes)
            goto cleanup;
        if (out_len > 0)
            memcpy(*buffer, out_buf, out_len);
        if (out_len < *bytes)
            (*buffer)[out_len] = '\0';
        *bytes = out_len;
    } else {
        /* CREATE mode: allocate even for 0-byte empty file */
        if (!out_buf) {
            out_buf = calloc(1, 1);
            if (!out_buf)
                goto cleanup;
        }
        *buffer = out_buf;
        out_buf = NULL;
        *bytes = out_len;
    }

    if (link) {
        memcpy(link->previous, first_hash, sizeof(first_hash));
        memcpy(link->last, expected_hash, sizeof(expected_hash));
    }

    result = true;

cleanup:
    if (fd >= 0)
        close(fd);
    release_dir_lock(lock_fd);
    if (mutex_locked)
        pthread_mutex_unlock(&g_worm_mutex);
    if (rec_pt) {
        OPENSSL_cleanse(rec_pt, rec_pt_cap);
        free(rec_pt);
    }
    if (out_buf) {
        OPENSSL_cleanse(out_buf, out_len);
        free(out_buf);
    }
    free(raw);
    OPENSSL_cleanse(derived_key_v1, sizeof(derived_key_v1));
    OPENSSL_cleanse(seen_salts, sizeof(seen_salts));
    OPENSSL_cleanse(fingerprint, sizeof(fingerprint));

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_read_file(const char *path, uint8_t **buffer, size_t *bytes,
                       const char *key) {

    return read_file(path, buffer, bytes, key, NULL);
}

/*----------------------------------------------------------------------------*/

/* Links of all files within path.
 *
 * @param file  name of the one written last
 * @param found set if it is there
 * @returns their number, -1 on error */
static ssize_t read_links(const char *path, const char *key, const char *file,
                          file_link **out, bool *found) {

    DIR *dir = opendir(path);
    if (!dir)
        return -1;

    file_link *links = NULL;
    size_t count = 0;
    bool ok = true;
    struct dirent *entry = NULL;

    while (ok && (NULL != (entry = readdir(dir)))) {

        if (!is_daily_log_filename(entry->d_name))
            continue;

        if (0 == strcmp(entry->d_name, file))
            *found = true;

        char name[PATH_MAX] = {0};
        int n = snprintf(name, sizeof(name), "%s/%s", path, entry->d_name);

        file_link *grown = realloc(links, (count + 1) * sizeof(file_link));
        ok = grown && (0 < n) && ((size_t)n < sizeof(name));
        if (grown)
            links = grown;
        if (!ok)
            break;

        uint8_t *text = NULL;
        size_t bytes = 0;

        if (read_file(name, &text, &bytes, key, links + count)) {

            // without any record: created by a write which was interrupted
            if (links[count].last[0])
                count++;

        } else {

            // removed meanwhile, as too old
            ok = (0 != access(name, F_OK)) && (ENOENT == errno);
        }

        if (text) {
            OPENSSL_cleanse(text, bytes);
            free(text);
        }
    }

    closedir(dir);

    if (!ok) {
        free(links);
        return -1;
    }

    *out = links;
    return (ssize_t)count;
}

/*----------------------------------------------------------------------------*/

/* The last hash of all, and what was written last */
static bool read_head(const char *path, intent *last,
                      char hash[OV_WORM_HEX_HASH_LEN + 1]) {

    if (0 != pthread_mutex_lock(&g_worm_mutex))
        return false;

    int lock_fd = -1;
    bool ok = acquire_shared_dir_lock(path, &lock_fd) &&
              intent_read(path, last, NULL) &&
              read_previous_hash(path, hash, NULL);
    release_dir_lock(lock_fd);
    pthread_mutex_unlock(&g_worm_mutex);
    return ok;
}

/* @param written   set if a record was written meanwhile: the result says
 *                  nothing then */
static bool verify_once(const char *path, const char *key, bool *complete,
                        bool *written) {

    intent last = {0};
    char hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

    if (!read_head(path, &last, hash))
        return false;

    if (g_test_verify)
        g_test_verify(path, key);

    file_link *links = NULL;
    bool found = false;
    ssize_t count = read_links(path, key, last.file, &links, &found);
    if (0 > count)
        return false;

    bool genesis = (0 == count) && (0 == last.hash[0]) &&
                   (0 == strcmp(hash, OV_WORM_GENESIS_HASH));

    if (0 < count) {

        size_t starts = 0;
        size_t ends = 0;
        ssize_t start_idx = -1;
        ssize_t end_idx = -1;
        bool chain_ok = true;

        ssize_t *next_of = calloc((size_t)count, sizeof(ssize_t));
        if (!next_of) {
            free(links);
            return false;
        }

        for (ssize_t i = 0; i < count; i++)
            next_of[i] = -1;

        for (ssize_t i = 0; chain_ok && (i < count); i++) {

            size_t in_deg = 0;
            size_t out_deg = 0;

            for (ssize_t k = 0; k < count; k++) {
                if (i == k)
                    continue;
                if (0 == strcmp(links[i].previous, links[k].last))
                    in_deg++;
                if (0 == strcmp(links[k].previous, links[i].last)) {
                    out_deg++;
                    next_of[i] = k;
                }
            }

            if ((1 < in_deg) || (1 < out_deg)) {
                chain_ok = false;
                break;
            }

            if (0 == in_deg) {
                starts++;
                start_idx = i;
            }
            if (0 == out_deg) {
                ends++;
                end_idx = i;
            }
        }

        if (chain_ok && (1 == starts) && (1 == ends) && (0 <= start_idx) &&
            (0 <= end_idx)) {

            ssize_t visited = 0;
            ssize_t cur = start_idx;
            while ((0 <= cur) && (visited < count)) {
                visited++;
                cur = next_of[cur];
            }
            chain_ok = (visited == count) && (-1 == cur);
        } else {
            chain_ok = false;
        }

        if (chain_ok)
            genesis = (0 == strcmp(links[start_idx].previous,
                                   OV_WORM_GENESIS_HASH));

        /* The oldest are removed after some time, the last one is not removed
         * before the others (unless its first record was never completed), and
         * no rogue file may extend past .enc's head hash. Even when .intent is
         * missing, .enc still records the authentic chain head and MUST match
         * the chain tail. */
        bool tail_ok = true;
        if (chain_ok) {
            if (last.hash[0] && (0 == strcmp(last.hash, hash))) {
                if (!found) {
                    ov_log_error("WORM file %s/%s is missing", path, last.file);
                    tail_ok = false;
                } else if (0 != strcmp(links[end_idx].last, hash)) {

                    intent now = {0};
                    char now_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

                    *written = read_head(path, &now, now_hash) &&
                               (0 != strcmp(now_hash, hash));
                    if (!*written)
                        ov_log_error("WORM chain tail of %s does not match "
                                     "head hash", path);
                    tail_ok = false;
                }
            } else if (last.hash[0]) {
                if ((0 != strcmp(links[end_idx].last, hash)) &&
                    (0 != strcmp(links[end_idx].last, last.hash))) {

                    intent now = {0};
                    char now_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

                    *written = read_head(path, &now, now_hash) &&
                               ((0 != strcmp(now_hash, hash)) ||
                                (0 != strcmp(now.hash, last.hash)));
                    if (!*written)
                        ov_log_error("WORM chain tail of %s does not match "
                                     "head or intent hash", path);
                    tail_ok = false;
                }
            } else if (0 != strcmp(links[end_idx].last, hash)) {

                intent now = {0};
                char now_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

                *written = read_head(path, &now, now_hash) &&
                           ((0 != strcmp(now_hash, hash)) ||
                            (0 != now.hash[0]));
                if (!*written)
                    ov_log_error("WORM chain tail of %s does not match head "
                                 "hash", path);
                tail_ok = false;
            }
        }

        free(next_of);
        free(links);

        if (!chain_ok) {
            ov_log_error("WORM files of %s do not form a single linear chain: "
                         "some are missing, forked, or were cut",
                         path);
            errno = EBADMSG;
            return false;
        }

        if (!tail_ok) {
            if (!*written)
                errno = EBADMSG;
            return false;
        }

    } else {
        free(links);
    }

    if (complete)
        *complete = genesis;

    return true;
}

bool ov_worm_verify(const char *path, const char *key, bool *complete) {

    if (complete)
        *complete = false;

    if (!path || !path[0] || !key || !key[0])
        return false;

    // the files are read one by one, without a lock of all of them
    for (size_t i = 0; i < VERIFY_MAX; i++) {

        bool written = false;
        if (verify_once(path, key, complete, &written))
            return true;
        if (!written)
            return false;
    }

    ov_log_error("WORM files of %s cannot be verified: they are written all "
                 "the time", path);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_read(const char *path, ov_time time, uint8_t **buffer,
                  size_t *bytes, const char *key) {

    if (!path || !path[0] || !buffer || !bytes || !key || !key[0])
        return false;

    if (0 == time.year)
        time = ov_timestamp_create();

    char filename[PATH_MAX] = {0};
    if (!format_log_filename(path, time, filename, sizeof(filename)))
        return false;

    return ov_worm_read_file(filename, buffer, bytes, key);
}

/*----------------------------------------------------------------------------*/

bool ov_worm_remove_file(const char *filename) {

    if (!filename || !filename[0])
        return false;

#if OV_ARCH == OV_LINUX

    int fd = open(filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM file %s for unlocking: %s", filename,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    if (!clear_os_append_only(fd, filename)) {
        close(fd);
        return false;
    }

    close(fd);

#endif

    if (unlink(filename) != 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to delete WORM file %s: %s", filename,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    ov_log_debug("Removed WORM file: %s", filename);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool remove_file_at(int dfd, const char *name, const char *dir_path) {

    if ((0 > dfd) || !name || !name[0])
        return false;

    struct stat st = {0};
    if (0 != fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) ||
        !S_ISREG(st.st_mode)) {
        return false;
    }

#if OV_ARCH == OV_LINUX

    int fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM file %s/%s for unlocking: %s",
                     dir_path, name,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    struct stat fst = {0};
    if (0 != fstat(fd, &fst) || !S_ISREG(fst.st_mode) ||
        !clear_os_append_only(fd, name)) {
        close(fd);
        return false;
    }

    close(fd);

#endif

    if (0 != unlinkat(dfd, name, 0)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to delete WORM file %s/%s: %s", dir_path, name,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    ov_log_debug("Removed WORM file: %s/%s", dir_path, name);
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_purge_old_logs(const char *path, int days) {

    if (!path || !path[0] || days < 0)
        return false;

    int dfd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (0 > dfd) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM log directory %s: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    DIR *dir = fdopendir(dfd);
    if (!dir) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM log directory %s: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        close(dfd);
        return false;
    }

    if (0 != pthread_mutex_lock(&g_worm_mutex)) {
        closedir(dir);
        return false;
    }

    int lock_fd = acquire_dir_lock(path);
    if (lock_fd < 0) {
        pthread_mutex_unlock(&g_worm_mutex);
        closedir(dir);
        return false;
    }

    intent last = {0};
    char protected_name[NAME_MAX + 1] = {0};
    if (intent_read(path, &last, NULL) && last.file[0]) {
        snprintf(protected_name, sizeof(protected_name), "%s", last.file);
    } else {
        /* .intent missing or unreadable: protect the newest daily log file in
         * the directory so days == 0 never deletes the active log. */
        bool found_newest = false;
        time_t newest_mtime = 0;
        struct dirent *scan = NULL;

        while (NULL != (scan = readdir(dir))) {
            if (!is_daily_log_filename(scan->d_name))
                continue;

            struct stat sst = {0};
            if (0 != fstatat(dfd, scan->d_name, &sst, AT_SYMLINK_NOFOLLOW))
                continue;
            if (!S_ISREG(sst.st_mode))
                continue;

            if (!found_newest || (sst.st_mtime > newest_mtime) ||
                ((sst.st_mtime == newest_mtime) &&
                 (0 < strcmp(scan->d_name, protected_name)))) {
                found_newest = true;
                newest_mtime = sst.st_mtime;
                snprintf(protected_name, sizeof(protected_name), "%s",
                         scan->d_name);
            }
        }
        rewinddir(dir);
    }

    time_t now = time(NULL);
    int64_t threshold_seconds = (int64_t)days * 86400LL;
    bool all_ok = true;
    bool other_kept = false;
    bool last_expired = false;

    struct dirent *entry = NULL;
    while (NULL != (entry = readdir(dir))) {

        if (!is_daily_log_filename(entry->d_name))
            continue;

        struct stat st = {0};
        if (0 != fstatat(dfd, entry->d_name, &st, AT_SYMLINK_NOFOLLOW)) {
            all_ok = false;
            continue;
        }

        if (!S_ISREG(st.st_mode))
            continue;

        bool expired = (now >= st.st_mtime) &&
                       ((int64_t)(now - st.st_mtime) > threshold_seconds);

        if (protected_name[0] && (0 == strcmp(entry->d_name, protected_name))) {
            if (expired) {
                last_expired = true;
            }
            continue;
        }

        if (expired) {
            if (!remove_file_at(dfd, entry->d_name, path)) {
                all_ok = false;
                other_kept = true;
            }
        } else {
            other_kept = true;
        }
    }

    /* Never remove the active/latest log file when days == 0 or while older
     * log files remain (e.g. clock skew). */
    if (last_expired && (days > 0) && !other_kept && protected_name[0]) {
        if (!remove_file_at(dfd, protected_name, path))
            all_ok = false;
    }

    release_dir_lock(lock_fd);
    pthread_mutex_unlock(&g_worm_mutex);
    closedir(dir);
    return all_ok;
}
