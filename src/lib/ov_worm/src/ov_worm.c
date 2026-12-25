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
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // O_PATH, F_OFD_SETLKW
#endif

#include "../include/ov_worm.h"

#include <ov_arch/ov_arch.h>
#include <ov_arch/ov_arch_compile.h>
#include <ov_base/ov_convert.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_random.h>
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
#include <stdatomic.h>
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

#if OV_ARCH == OV_LINUX
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

/* Locks of an open file description: Linux only (macOS has the name, but does
 * not document them), and not with the headers of an old libc */
#if defined(__linux__) && defined(F_OFD_SETLKW) && defined(F_OFD_SETLK)
#define OFD_LOCKS 1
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


/* The locks of the .lock files, see lock_wait: none of them (open file
 * description) or, as a fallback, the POSIX ones exclude the threads of a
 * process reliably. The latter are per process, and any close of the lock file
 * ends the ones of the whole process: who opens the .lock of a store has the
 * mutex of the store before, until it is closed again.
 *
 * One mutex for all stores let each of them wait for the fsyncs and the reads
 * of the others. These are chosen by the identity of the directory (device and
 * inode, see store_mutex), not by its path, of which there may be more: a
 * store has the same one always, two stores may share one, which costs time
 * only. A fixed number of them: none is created or freed.
 *
 * Nobody has two of them. g_lock_files_mutex, g_kdf_mutex and g_trouble_mutex
 * are taken with one held, or without: these are the last ones, nothing else is locked, and
 * nothing is logged, with one of them held. For a fork see FORK. */

#define STORE_MUTEXES 64

#define STORE_MUTEX_4                                                          \
    PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER,                      \
        PTHREAD_MUTEX_INITIALIZER, PTHREAD_MUTEX_INITIALIZER
#define STORE_MUTEX_16                                                         \
    STORE_MUTEX_4, STORE_MUTEX_4, STORE_MUTEX_4, STORE_MUTEX_4

static pthread_mutex_t g_store_mutex[STORE_MUTEXES] = {
    STORE_MUTEX_16, STORE_MUTEX_16, STORE_MUTEX_16, STORE_MUTEX_16};

/* Largest file written, a variable for the tests only */
static uint64_t g_max_file_len = OV_WORM_MAX_FILE_LEN;

/* Iterations of the records written, a variable for the tests only */
static uint32_t g_kdf_iterations = OV_WORM_KDF_ITERATIONS;

/* File whose directory is not synced after its rename, for the tests only */
static const char *g_test_unsynced = NULL;

/* Files of one day: audit_YYYY-MM-DD.log, then audit_YYYY-MM-DD.log.001 ... */
#define OV_WORM_MAX_PARTS 1000

/* From this part on another key is no reason for the next one: two processes
 * which write to one store with a key each in turns would use up the parts of
 * the day, and no record was written any more. A variable for the tests only */
static unsigned g_max_key_parts = 900;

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
            errno = EIO; // the file ends before its size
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

/* A thread cancelled (pthread_cancel) with a store locked left it locked for
 * all others: there are points of it on the way (open, read, fsync, the wait
 * for the lock). The functions which lock a store are not cancelled at all,
 * the thread ends at its next point behind them. */
static int cancel_disable(void) {

    int state = PTHREAD_CANCEL_ENABLE;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &state);
    return state;
}

static void cancel_restore(int state) {

    const int saved = errno;
    pthread_setcancelstate(state, &state);
    errno = saved;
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

    if (offset > (uint64_t)INT64_MAX) return false;

    uint8_t aad[OV_WORM_AAD_LEN] = {0};
    size_t got = 0;
    while (got < OV_WORM_AAD_LEN) {
        ssize_t n = pread(fd, aad + got, OV_WORM_AAD_LEN - got,
                          (off_t)(offset + got));
        if (0 < n) {
            got += (size_t)n;
        } else if ((0 > n) && (EINTR == errno)) {
            continue;
        } else {
            return false;
        }
    }

    return (0 == memcmp(aad, OV_WORM_MAGIC, OV_WORM_MAGIC_LEN)) &&
           (iterations == read_be32(aad + OV_WORM_AAD_LEN_V1)) &&
           (0 == memcmp(aad + OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE,
                        salt, OV_WORM_SALT_LEN));
}

/*----------------------------------------------------------------------------*/

static bool clear_nonblock(int fd) {

    int fd_flags = fcntl(fd, F_GETFL);
    if (fd_flags < 0)
        return false;
    if ((fd_flags & O_NONBLOCK) &&
        (fcntl(fd, F_SETFL, fd_flags & ~O_NONBLOCK) < 0))
        return false;
    return true;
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

    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return true;

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode) || !clear_nonblock(fd) ||
        (st.st_size <= 0) ||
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

        /* Reads up to the header length, a short read at the end of the
         * file ends it. The bound is the constant and not the bytes left
         * before size: GCC's fortified pread can not follow want - got
         * through the loop and refused it as an overflow of aad */
        uint8_t aad[OV_WORM_AAD_LEN] = {0};
        size_t got = 0;
        while (got < OV_WORM_AAD_LEN) {
            ssize_t r = pread(fd, aad + got, OV_WORM_AAD_LEN - got,
                              (off_t)(offset + got));
            if (0 < r) {
                got += (size_t)r;
            } else if ((0 > r) && (EINTR == errno)) {
                continue;
            } else {
                break;
            }
        }
        ssize_t n = (ssize_t)got;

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

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      FORK
 *
 *      The child has the thread which forked only: what another one had locked
 *      stays locked there.
 *
 *      The mutexes of the stores are held during the syncs of the files and
 *      while another process is waited for, and there is logging with them
 *      held. A fork does not wait for them (as the locks of ov_log it would
 *      have to take them in an order with these, which depends on who forked
 *      or logged first): the child gets new ones. What they protect are files,
 *      the thread of the parent goes on with them.
 *
 *      A .lock is locked by its open file description, which the child has as
 *      well: it closes its descriptors, else a parent which ends in the middle
 *      of a write would leave the store locked as long as the child runs. (The
 *      parent unlocks before it closes, a child which has not got as far is no
 *      problem.) So they are noted, each together with its open and its close.
 *
 *      The keys are memory: a fork waits until they are complete.
 *
 *      ------------------------------------------------------------------------
 */

/* The .lock files which are open, + 1 (0: none). Whoever has one has the mutex
 * of a store: there are not more. */
static pthread_mutex_t g_lock_files_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_lock_files[STORE_MUTEXES];

/* The files (hashes of their paths) which could not be read the last time */
#define TROUBLES 64
#define TROUBLE_SEC 3600 // not tried for so long: forgotten if the room is needed

typedef struct {

    uint64_t file; // 0: free
    int64_t seen;  // monotonic clock, seconds

} trouble;

static pthread_mutex_t g_trouble_mutex = PTHREAD_MUTEX_INITIALIZER;
static trouble g_troubles[TROUBLES];
static atomic_size_t g_trouble_count = 0;

static pthread_once_t g_fork_once = PTHREAD_ONCE_INIT;

static void fork_prepare(void) {

    pthread_mutex_lock(&g_kdf_mutex);
    pthread_mutex_lock(&g_lock_files_mutex);
    pthread_mutex_lock(&g_trouble_mutex);
}

static void fork_parent(void) {

    pthread_mutex_unlock(&g_trouble_mutex);
    pthread_mutex_unlock(&g_lock_files_mutex);
    pthread_mutex_unlock(&g_kdf_mutex);
}

static void fork_child(void) {

    for (size_t i = 0; i < STORE_MUTEXES; i++) {

        if (0 < g_lock_files[i])
            close(g_lock_files[i] - 1);
        g_lock_files[i] = 0;

        pthread_mutex_init(&g_store_mutex[i], NULL);
    }

    fork_parent();
}

static void fork_register(void) {

    pthread_atfork(fork_prepare, fork_parent, fork_child);
}

/* Before any of the mutexes is locked */
static void fork_init(void) { pthread_once(&g_fork_once, fork_register); }

/*----------------------------------------------------------------------------*/

/* A file which cannot be read is tried again with each record: this is logged
 * once, until it can be read again.
 *
 * @param file  path
 * @param what  of the file, "" for the file itself */
static uint64_t trouble_hash(const char *file, const char *what) {

    // FNV-1a: a collision keeps one line back
    uint64_t hash = 0xcbf29ce484222325ULL;
    const char *parts[] = {file, "\n", what};

    for (size_t i = 0; i < 3; i++)
        for (const char *c = parts[i]; *c; c++)
            hash = (hash ^ (uint8_t)*c) * 0x100000001b3ULL;

    return (0 == hash) ? 1 : hash;
}

/* @returns true if it is to be logged. Not if there is no room for one more: so
 * many are logged already */
static bool trouble_begins(const char *file, const char *what) {

    const int err = errno;
    const uint64_t hash = trouble_hash(file, what);
    struct timespec now = {0};
    trouble *slot = NULL;
    bool known = false;

    fork_init();
    (void)clock_gettime(CLOCK_MONOTONIC, &now);

    if (0 != pthread_mutex_lock(&g_trouble_mutex)) {
        errno = err;
        return true;
    }

    for (size_t i = 0; !known && (i < TROUBLES); i++) {

        trouble *t = &g_troubles[i];

        if (hash == t->file) {
            slot = t;
            known = true;
        } else if (0 == t->file) {
            if (!slot || (0 != slot->file))
                slot = t;
        } else if (!slot && ((int64_t)now.tv_sec - t->seen > TROUBLE_SEC)) {
            slot = t;
        }
    }

    if (slot) {
        if (0 == slot->file)
            atomic_fetch_add(&g_trouble_count, 1);
        *slot = (trouble){.file = hash, .seen = (int64_t)now.tv_sec};
    }

    pthread_mutex_unlock(&g_trouble_mutex);
    errno = err;
    return slot && !known;
}

/* @returns true if there was one */
static bool trouble_ends(const char *file, const char *what) {

    // (each read of each store gets here)
    if (0 == atomic_load(&g_trouble_count))
        return false;

    const int err = errno;
    const uint64_t hash = trouble_hash(file, what);
    bool known = false;

    fork_init();

    if (0 != pthread_mutex_lock(&g_trouble_mutex)) {
        errno = err;
        return false;
    }

    for (size_t i = 0; !known && (i < TROUBLES); i++) {
        if (hash == g_troubles[i].file) {
            g_troubles[i] = (trouble){0};
            atomic_fetch_sub(&g_trouble_count, 1);
            known = true;
        }
    }

    pthread_mutex_unlock(&g_trouble_mutex);
    errno = err;
    return known;
}

/* @param err   errno of the open or read which failed, 0 if it did not. It is
 *              the errno afterwards */
static void note_read(const char *file, int err) {

    char errbuf[128] = {0};

    if (0 == err) {
        if (trouble_ends(file, ""))
            ov_log_info("WORM file %s: no error any more", file);
    } else if (trouble_begins(file, "")) {
        ov_log_error("Failed to read WORM file %s: %s (logged once, until it "
                     "can be read)",
                     file, ov_arch_strerror(err, errbuf, sizeof(errbuf)));
    }

    if (0 != err)
        errno = err;
}

/*----------------------------------------------------------------------------*/

/* Opens the .lock of the store whose directory is dfd, the mutex of the store
 * is held. To be closed with lock_file_close. */
static int lock_file_open(int dfd, int flags) {

    if (0 != pthread_mutex_lock(&g_lock_files_mutex))
        return -1;

    int fd = openat(dfd, ".lock", flags, 0600);
    int err = errno;

    for (size_t i = 0; (0 <= fd) && (i < STORE_MUTEXES); i++) {
        if (0 == g_lock_files[i]) {
            g_lock_files[i] = fd + 1;
            break;
        }
    }

    pthread_mutex_unlock(&g_lock_files_mutex);
    errno = err;
    return fd;
}

static void lock_file_close(int fd) {

    int err = errno;
    bool locked = (0 == pthread_mutex_lock(&g_lock_files_mutex));

    for (size_t i = 0; locked && (i < STORE_MUTEXES); i++) {
        if (fd + 1 == g_lock_files[i])
            g_lock_files[i] = 0;
    }

    close(fd);
    if (locked)
        pthread_mutex_unlock(&g_lock_files_mutex);
    errno = err;
}

/*----------------------------------------------------------------------------*/

static void checked_files_clear(void);

static void kdf_cache_teardown(void) {

    if (0 == pthread_mutex_lock(&g_kdf_mutex)) {
        checked_files_clear();
        OPENSSL_cleanse(g_kdf_cache, sizeof(g_kdf_cache));
        OPENSSL_cleanse(g_salt, sizeof(g_salt));
        g_salt_set = false;
        g_kdf_next = 0;
        pthread_mutex_unlock(&g_kdf_mutex);
    }
}

/* After each entry: ov_teardown forgets what it ran, a key derived after it
 * is wiped by the next one. A second register of it is no second entry. */
static void kdf_cache_register_teardown(void) {

    (void)ov_teardown_register(kdf_cache_teardown, "ov_worm_kdf_cache");
}

/* The salt of the records written by this process */
static bool salt_get(uint8_t out[OV_WORM_SALT_LEN]) {

    fork_init();

    if (0 != pthread_mutex_lock(&g_kdf_mutex))
        return false;

    bool ok = g_salt_set;
    if (ok)
        memcpy(out, g_salt, OV_WORM_SALT_LEN);

    pthread_mutex_unlock(&g_kdf_mutex);

    if (ok)
        return true;

    // (g_kdf_mutex is a last one: no lock of OpenSSL or ov_teardown with it)
    uint8_t salt[OV_WORM_SALT_LEN] = {0};
    if (!ov_random_bytes_with_zeros(salt, OV_WORM_SALT_LEN) ||
        (0 != pthread_mutex_lock(&g_kdf_mutex)))
        return false;

    // not by another thread meanwhile
    if (!g_salt_set) {
        memcpy(g_salt, salt, OV_WORM_SALT_LEN);
        g_salt_set = true;
    }
    memcpy(out, g_salt, OV_WORM_SALT_LEN);

    pthread_mutex_unlock(&g_kdf_mutex);

    kdf_cache_register_teardown();
    return true;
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

    fork_init();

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
    }

    pthread_mutex_unlock(&g_kdf_mutex);

    kdf_cache_register_teardown();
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

    /* Of the kernel, not RAND_bytes: a child forked while another thread of
     * the parent used the generator of OpenSSL waited there for a lock no
     * thread of it holds, with the lock of the store: all writers waited. */
    if (!ov_random_bytes_with_zeros(nonce, OV_WORM_NONCE_LEN)) {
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

/*
 *      ------------------------------------------------------------------------
 *
 *      KEY OF A FILE
 *
 *      A key may be changed. The hash of the chain is the one of the record as
 *      written, no key is needed for it: a record of the new key was appended
 *      to the file of the old one, which could not be read any more with
 *      either of them. So who writes to a file with records looks at the last
 *      one first, and goes on with the next file if it is of another key.
 *
 *      ------------------------------------------------------------------------
 */

typedef enum {

    KEY_OWN,
    KEY_OTHER,  // or the record was changed: this is not to be told
    KEY_UNKNOWN // it could not be checked, errno is set

} record_key;

/* What the header of a record says */
typedef struct {

    uint8_t version;
    size_t aad_len;
    size_t header_len;
    uint32_t length;      // of the ciphertext
    uint32_t iterations;  // of version 2
    const uint8_t *salt;  // of version 2, within the header
    bool later;           // (with false) of a version not known here

} record_header;

/* @param frame     size bytes from the start of the record on, the end of the
 *                  file is behind them if there are less than the header
 * @param rest      bytes of the file from the start of the record on
 * @param reason    set with false: what is wrong */
static bool record_header_parse(const uint8_t *frame, size_t size,
                                uint64_t rest, record_header *out,
                                const char **reason) {

    *out = (record_header){0};

    if ((size < OV_WORM_MAGIC_LEN) ||
        (0 != memcmp(frame, OV_WORM_MAGIC, OV_WORM_MAGIC_LEN - 1))) {
        *reason = "Invalid WORM record magic";
        return false;
    }

    out->version = frame[OV_WORM_MAGIC_LEN - 1];

    if (OV_WORM_VERSION_1 == out->version) {
        out->aad_len = OV_WORM_AAD_LEN_V1;
    } else if (OV_WORM_VERSION == out->version) {
        out->aad_len = OV_WORM_AAD_LEN;
    } else if (OV_WORM_VERSION < out->version) {
        out->later = true;
        *reason = "WORM record of a later version of openvocs (or changed), "
                  "which this one cannot read,";
        return false;
    } else {
        *reason = "Invalid WORM record magic";
        return false;
    }

    out->header_len = out->aad_len + OV_WORM_NONCE_LEN + OV_WORM_TAG_LEN;

    if ((size < out->header_len) || (rest < out->header_len)) {
        *reason = "Truncated WORM record header";
        return false;
    }

    out->length = read_be32(frame + OV_WORM_MAGIC_LEN);

    if ((0 == out->length) || (out->length > OV_WORM_MAX_RECORD_LEN) ||
        (out->length > rest - out->header_len)) {
        *reason = "Invalid WORM record length";
        return false;
    }

    if (OV_WORM_VERSION == out->version) {
        out->iterations = read_be32(frame + OV_WORM_AAD_LEN_V1);
        out->salt = frame + OV_WORM_AAD_LEN_V1 + OV_WORM_ITER_FIELD_SIZE;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Whether the record frame (as a whole) is of key */
static record_key record_key_of(const uint8_t *frame, const record_header *h,
                                const char *key, const uint8_t *fingerprint) {

    uint8_t derived[OV_WORM_KEY_LEN] = {0};
    bool ok = false;

    if (h->salt) {

        // (never written, no key is derived with them)
        if ((h->iterations < OV_WORM_KDF_ITERATIONS_MIN) ||
            (h->iterations > OV_WORM_KDF_ITERATIONS_MAX))
            return KEY_OTHER;

        ok = derive_key(key, fingerprint, h->salt, h->iterations, derived);

    } else {
        ok = derive_key_v1(key, derived);
    }

    uint8_t *plaintext = ok ? malloc(h->length) : NULL;
    record_key result = KEY_UNKNOWN;

    if (!plaintext) {
        errno = ENOMEM;
    } else {
        result = decrypt_record(frame, h->aad_len, h->length, derived,
                                plaintext)
                     ? KEY_OWN
                     : KEY_OTHER;
        OPENSSL_cleanse(plaintext, h->length);
        free(plaintext);
    }

    OPENSSL_cleanse(derived, sizeof(derived));
    return result;
}

/*----------------------------------------------------------------------------*/

/* @returns the bytes read, less than size at the end of the file, -1 on
 * error */
static ssize_t read_at(int fd, uint64_t offset, uint8_t *out, size_t size) {

    size_t got = 0;

    while (got < size) {
        ssize_t n = pread(fd, out + got, size - got, (off_t)(offset + got));
        if (0 < n) {
            got += (size_t)n;
        } else if (0 == n) {
            break;
        } else if (EINTR != errno) {
            return -1;
        }
    }

    return (ssize_t)got;
}

/*----------------------------------------------------------------------------*/

/* The files whose last record was found to be of a key. Whoever appends to one
 * of them checked it as well, so this is done once per process and file: the
 * key of a record of another process (of its salt) takes some 100 ms. With
 * g_kdf_mutex held; an entry which is replaced costs the check again. */
#define CHECKED_FILES 256

typedef struct {

    bool used;
    dev_t dev;
    ino_t ino;
    char name[32];
    uint8_t fingerprint[OV_WORM_SHA256_LEN];

} checked_file;

static checked_file g_checked[CHECKED_FILES];
static size_t g_checked_next = 0;

static void checked_files_clear(void) {

    OPENSSL_cleanse(g_checked, sizeof(g_checked));
    g_checked_next = 0;
}

static bool checked_file_known(const checked_file *file, bool add) {

    fork_init();

    if (0 != pthread_mutex_lock(&g_kdf_mutex))
        return false;

    bool known = false;

    for (size_t i = 0; !known && (i < CHECKED_FILES); i++) {

        const checked_file *c = &g_checked[i];

        known = c->used && (c->dev == file->dev) && (c->ino == file->ino) &&
                (0 == strcmp(c->name, file->name)) &&
                (0 == CRYPTO_memcmp(c->fingerprint, file->fingerprint,
                                    OV_WORM_SHA256_LEN));
    }

    if (!known && add) {
        g_checked[g_checked_next] = *file;
        g_checked_next = (g_checked_next + 1) % CHECKED_FILES;
    }

    pthread_mutex_unlock(&g_kdf_mutex);
    return known;
}

/*----------------------------------------------------------------------------*/

/* Whether the last record of file (which has some) is of key.
 *
 * @param last_offset   of the last record, UINT64_MAX if not known */
static record_key last_record_key(const char *file, uint64_t last_offset,
                                  const char *key,
                                  const uint8_t *fingerprint) {

    uint8_t *frame = NULL;
    record_key result = KEY_UNKNOWN;
    record_header h = {0};
    const char *reason = NULL;

    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return KEY_UNKNOWN;

    struct stat st = {0};
    if (0 != fstat(fd, &st))
        goto done;

    if (!S_ISREG(st.st_mode) || (0 >= st.st_size) || !clear_nonblock(fd)) {
        errno = EPERM;
        goto done;
    }

    const char *slash = strrchr(file, '/');
    checked_file self = {.used = true, .dev = st.st_dev, .ino = st.st_ino};
    snprintf(self.name, sizeof(self.name), "%.31s", slash ? slash + 1 : file);
    memcpy(self.fingerprint, fingerprint, OV_WORM_SHA256_LEN);

    if (checked_file_known(&self, false)) {
        result = KEY_OWN;
        goto done;
    }

    const uint64_t size = (uint64_t)st.st_size;

    // (a record which was removed as incomplete began at the end of the file)
    uint64_t offset = (last_offset < size) ? last_offset : 0;
    uint8_t head[OV_WORM_HEADER_LEN] = {0};

    while (true) {

        ssize_t got = read_at(fd, offset, head, sizeof(head));
        if (0 > got)
            goto done;

        // no file of ours: nothing is appended to it
        if (!record_header_parse(head, (size_t)got, size - offset, &h,
                                 &reason)) {
            ov_log_error("%s in %s", reason, file);
            result = KEY_OTHER;
            goto done;
        }

        const uint64_t end = offset + h.header_len + h.length;
        if (end >= size)
            break;
        offset = end;
    }

    const size_t frame_len = h.header_len + h.length;
    frame = malloc(frame_len);
    if (!frame)
        goto done;

    ssize_t got = read_at(fd, offset, frame, frame_len);
    if ((ssize_t)frame_len != got) {
        if (0 <= got)
            errno = EIO;
        goto done;
    }

    // (h.salt is the one of head, which is the same)
    result = record_key_of(frame, &h, key, fingerprint);
    if (KEY_OWN == result)
        (void)checked_file_known(&self, true);

done:;
    const int err = errno;
    free(frame);
    close(fd);
    errno = err;
    return result;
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
 * nor one with too many salts (salt_fits), nor one with records of several
 * keys (last_record_key).
 *
 * @param last  name of the file with the last record, empty if not known
 * @param last_offset   of the last record within last
 * @param salt  (optional) salt of the record, with iterations
 * @param key   (optional) of the record, with its fingerprint */
static bool select_log_file(const char *path, ov_time t, size_t length,
                            const char *last, uint64_t last_offset,
                            const uint8_t *salt, uint32_t iterations,
                            const char *key, const uint8_t *fingerprint,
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

        /* No regular file under the name of this part (a directory, a link,
         * a FIFO of somebody who may write to path): nothing can be written
         * there, the record goes to the part after it */
        if (!S_ISREG(st.st_mode)) {
            ov_log_error("WORM log part %s is no regular file, skipped", buf);
            append = false;
            is_last = false;
            continue;
        }

        if (0 == st.st_size)
            return true;

        const uint64_t offset = is_last ? last_offset : UINT64_MAX;

        if (append && (st.st_size > 0) &&
            ((uint64_t)st.st_size <= g_max_file_len) &&
            (length <= g_max_file_len - (uint64_t)st.st_size) &&
            (!salt || salt_fits(buf, salt, iterations, offset))) {

            const record_key of =
                key ? last_record_key(buf, offset, key, fingerprint) : KEY_OWN;

            if (KEY_UNKNOWN == of)
                return false;

            if (KEY_OWN == of)
                return true;

            if (part >= g_max_key_parts) {
                ov_log_error("WORM log file %s is of another key, there are "
                             "too many files of this day for the next one: "
                             "the record is appended, the file cannot be read "
                             "with one key",
                             buf);
                return true;
            }

            ov_log_warning("The last record of WORM log file %s is not of "
                           "this key (another one, or it was changed): the "
                           "records of this key go to the next file",
                           buf);
        }

        append = false;
        is_last = false;
    }

    ov_log_error("No WORM log file with space left at %s", path);
    return false;
}

/*----------------------------------------------------------------------------*/

#if OV_ARCH == OV_LINUX

/* Warn once per process only: without the capability it fails for every
 * file, a warning per file would flood the log. */
static atomic_flag append_only_warned = ATOMIC_FLAG_INIT;

static void enforce_os_append_only_fd(int fd, const char *filename) {

    struct stat st = {0};
    if ((0 != fstat(fd, &st)) || !S_ISREG(st.st_mode))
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
}

static void enforce_os_append_only(const char *filename) {

    int fd = open(filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return;

    enforce_os_append_only_fd(fd, filename);
    close(fd);
}

#endif

/*----------------------------------------------------------------------------*/

/* The mutex of the store whose directory is open as dfd, NULL on error */
static pthread_mutex_t *store_mutex(int dfd) {

    fork_init();

    struct stat st = {0};
    if (0 != fstat(dfd, &st))
        return NULL;

    /* Inodes of one file system often follow each other: multiplied by the
     * golden ratio these are far from each other in the upper bits */
    uint64_t id = (uint64_t)st.st_ino ^ ((uint64_t)st.st_dev << 32) ^
                  ((uint64_t)st.st_dev >> 32);
    id *= UINT64_C(0x9e3779b97f4a7c15);

    return &g_store_mutex[(id >> 32) % STORE_MUTEXES];
}

/*----------------------------------------------------------------------------*/

/* Whether the locks are the ones of an open file description: fcntl refused
 * them with EINVAL if not (a kernel before Linux 3.15) */
#if defined(OFD_LOCKS)
static atomic_bool g_no_ofd_locks = false;

static bool use_ofd_locks(void) { return !atomic_load(&g_no_ofd_locks); }
#endif

/* The most a write or read waits in all, while the kernel says EDEADLK */
#define DEADLOCK_WAIT_MAX_USEC (10 * 1000 * 1000)

/* Waits until the .lock fd is locked, type is F_RDLCK or F_WRLCK.
 *
 * A POSIX lock is the one of the process: two of them, each with a thread which
 * has the lock of a store and a thread which waits for the one of the other
 * process, are a deadlock for the kernel. It is none, each thread has one store
 * only and goes on, but the lock was refused with EDEADLK. On Linux the lock is
 * the one of the open file description, for which there is no such guess.
 * It conflicts with the POSIX lock of a process with a former version of this
 * library, in both directions. Without it EDEADLK is tried again. */
static bool lock_wait(int fd, short type) {

    struct flock fl = {.l_type = type, .l_whence = SEEK_SET};

#if defined(OFD_LOCKS)
    if (use_ofd_locks()) {

        int r = -1;
        do {
            r = fcntl(fd, F_OFD_SETLKW, &fl);
        } while ((-1 == r) && (EINTR == errno));

        if (-1 != r)
            return true;
        if (EINVAL != errno)
            return false;
        atomic_store(&g_no_ofd_locks, true);
    }
#endif

    useconds_t pause = 500;
    useconds_t slept = 0;

    while (-1 == fcntl(fd, F_SETLKW, &fl)) {

        if (EINTR == errno)
            continue;
        if ((EDEADLK != errno) || (DEADLOCK_WAIT_MAX_USEC <= slept))
            return false;

        // not in step with the other process
        uint8_t random = 0;
        (void)ov_random_bytes_with_zeros(&random, sizeof(random));
        useconds_t usec = pause + pause * random / 256;
        usleep(usec);
        slept += usec;
        if (pause < 16000)
            pause *= 2;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Opens a directory to open files within: it need not be readable */
#if defined(O_PATH)
#define OPEN_DIR_FLAGS (O_PATH | O_DIRECTORY | O_CLOEXEC)
#elif defined(O_SEARCH)
#define OPEN_DIR_FLAGS (O_SEARCH | O_DIRECTORY | O_CLOEXEC)
#else
#define OPEN_DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_CLOEXEC)
#endif

/* A store locked to read: by its mutex, and by its .lock */
typedef struct {

    int dfd;
    int lock_fd; // -1: nobody wrote to it by now
    pthread_mutex_t *mutex;

} store_reader;

#define STORE_READER_INIT {.dfd = -1, .lock_fd = -1, .mutex = NULL}

static void release_dir_lock(int fd);

static void store_reader_unlock(store_reader *self) {

    int err = errno;

    release_dir_lock(self->lock_fd);
    if (self->mutex)
        pthread_mutex_unlock(self->mutex);
    if (0 <= self->dfd)
        close(self->dfd);

    *self = (store_reader)STORE_READER_INIT;
    errno = err;
}

/* To read: a directory nobody wrote to by now has no lock, *fd is -1 then.
 * The mutex of the store is held: any close of the file ends the POSIX locks
 * of the process */
static bool acquire_shared_lock(int dfd, int *fd) {

    *fd = lock_file_open(dfd, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (*fd < 0)
        return ENOENT == errno;

    /* errno: of fstat, EPERM for a lock which is no regular file (it was
     * left as by the open, 0 mostly) */
    struct stat st = {0};
    bool ok = (0 == fstat(*fd, &st));
    if (ok && !S_ISREG(st.st_mode)) {
        errno = EPERM;
        ok = false;
    }

    if (!ok || !clear_nonblock(*fd) || !lock_wait(*fd, F_RDLCK)) {
        lock_file_close(*fd);
        *fd = -1;
        return false;
    }

    return true;
}

/* @param dir  of the store, a link is followed
 * @returns false on error, nothing is locked then */
static bool store_reader_lock(store_reader *self, const char *dir) {

    *self = (store_reader)STORE_READER_INIT;

    self->dfd = open(dir, OPEN_DIR_FLAGS);
    if (0 > self->dfd)
        return false;

    pthread_mutex_t *mutex = store_mutex(self->dfd);

    if (mutex && (0 == pthread_mutex_lock(mutex))) {

        self->mutex = mutex;
        if (acquire_shared_lock(self->dfd, &self->lock_fd))
            return true;
    }

    store_reader_unlock(self);
    return false;
}

/* The directory of file, and the name of it there */
static const char *split_path(const char *file, char dir[PATH_MAX]) {

    const char *slash = strrchr(file, '/');

    int n = slash ? snprintf(dir, PATH_MAX, "%.*s",
                             (slash == file) ? 1 : (int)(slash - file), file)
                  : snprintf(dir, PATH_MAX, ".");

    if ((0 >= n) || (PATH_MAX <= n)) {
        errno = ENAMETOOLONG;
        return NULL;
    }

    return slash ? slash + 1 : file;
}

/*----------------------------------------------------------------------------*/

/* The root as it is opened and checked: without trailing slashes ("/" stays).
 * "link/" resolved a symbolic link "link" which O_NOFOLLOW and lstat refuse
 * as "link". */
static bool root_path(const char *path, char out[PATH_MAX]) {

    size_t len = path ? strnlen(path, PATH_MAX) : 0;

    if (0 == len) {
        errno = EINVAL;
        return false;
    }

    if (PATH_MAX <= len) {
        errno = ENAMETOOLONG;
        return false;
    }

    while ((len > 1) && ('/' == path[len - 1]))
        len--;

    memcpy(out, path, len);
    out[len] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

/* The root of the files MUST be the writer's own (ov_worm.h): who may create
 * entries in it can block or remove the files of a day. One of another user,
 * one which group or others may write to, and a symbolic link are refused.
 *
 * @returns the descriptor of the directory checked, -1 on error */
static int open_private_root(const char *path) {

    struct stat st = {0};
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);

    if ((fd < 0) || (0 != fstat(fd, &st))) {
        int err = errno;
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM directory %s: %s", path,
                     ov_arch_strerror(err, errbuf, sizeof(errbuf)));
        if (fd >= 0)
            close(fd);
        /* O_NOFOLLOW: a symbolic link fails with ELOOP (Linux) or with
         * ENOTDIR (macOS, with O_DIRECTORY) */
        struct stat link = {0};
        if ((ELOOP == err) ||
            ((0 == lstat(path, &link)) && S_ISLNK(link.st_mode)))
            err = EPERM;
        errno = err;
        return -1;
    }

    if (!S_ISDIR(st.st_mode)) {
        ov_log_error("WORM directory %s is no directory", path);
        close(fd);
        errno = ENOTDIR;
        return -1;
    }

    if (st.st_uid != geteuid()) {
        ov_log_error("WORM directory %s belongs to user %lu, not to the "
                     "writing user %lu: refused",
                     path, (unsigned long)st.st_uid,
                     (unsigned long)geteuid());
        close(fd);
        errno = EPERM;
        return -1;
    }

    if (0 != (st.st_mode & (S_IWGRP | S_IWOTH))) {
        ov_log_error("WORM directory %s is writable by group or others "
                     "(mode %04o): refused, it MUST be 0700",
                     path, (unsigned)(st.st_mode & 07777));
        close(fd);
        errno = EPERM;
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

/* Called after the root was opened and checked, before it is locked
 * (tests: the root is replaced meanwhile) */
static void (*g_test_root_opened)(const char *path) = NULL;

/* With the lock of the directory held: path still names the directory
 * which was checked by open_private_root(), it was not replaced (renamed)
 * in between. The files are opened by path from here on. */
static bool root_is_unchanged(const char *path, int dfd) {

    struct stat by_path = {0};
    struct stat by_fd = {0};

    if ((0 == lstat(path, &by_path)) && (0 == fstat(dfd, &by_fd)) &&
        S_ISDIR(by_path.st_mode) && (by_path.st_dev == by_fd.st_dev) &&
        (by_path.st_ino == by_fd.st_ino))
        return true;

    ov_log_error("WORM directory %s was replaced while it was opened", path);
    errno = EPERM;
    return false;
}

/*----------------------------------------------------------------------------*/

/* @param dfd    the directory path, opened
 * @param path   (logs only) */
static int acquire_dir_lock(int dfd, const char *path) {

    int fd = lock_file_open(dfd, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW |
                                     O_NONBLOCK);

#if OV_ARCH == OV_MACOS
    /* Two processes which create the same file at the same time: one of them
     * may get ENOENT there, though the directory is open and O_CREAT is set.
     * (Also of a directory which was removed, thus not for ever.) */
    for (int i = 0; (fd < 0) && (ENOENT == errno) && (i < 100); i++) {
        usleep(100);
        fd = lock_file_open(dfd, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW |
                                     O_NONBLOCK);
    }
#endif

    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM lock file %s/.lock: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return -1;
    }

    // errno EPERM for a lock which is no regular file (it was left unset)
    struct stat lock_st = {0};
    bool ok = (0 == fstat(fd, &lock_st));
    if (ok && !S_ISREG(lock_st.st_mode)) {
        errno = EPERM;
        ok = false;
    }

    if (!ok || !clear_nonblock(fd)) {
        int err = errno;
        ov_log_error("WORM lock file %s/.lock is not a regular file", path);
        lock_file_close(fd);
        errno = err;
        return -1;
    }

    if (!lock_wait(fd, F_WRLCK)) {
        int err = errno;
        char errbuf[128] = {0};
        ov_log_error("Failed to lock WORM lock file %s/.lock: %s", path,
                     ov_arch_strerror(err, errbuf, sizeof(errbuf)));
        lock_file_close(fd);
        errno = err;
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static void release_dir_lock(int fd) {

    if (fd < 0)
        return;

    struct flock fl = {.l_type = F_UNLCK, .l_whence = SEEK_SET};

    /* (the close alone does not unlock a file description which a child, that
     * is forked right now, has as well) */
#if defined(OFD_LOCKS)
    (void)fcntl(fd, use_ofd_locks() ? F_OFD_SETLK : F_SETLK, &fl);
#else
    (void)fcntl(fd, F_SETLK, &fl);
#endif
    lock_file_close(fd);
}

/*----------------------------------------------------------------------------*/

/* What cannot be read: .enc, .intent, or "record", the one an interrupted write
 * left (tests) */
static const char *g_test_unreadable = NULL;

/* Reads .enc or .intent, which is opened, and closes it.
 *
 * @param file      path of it
 * @param name      .enc or .intent
 * @param buf       zeroed, size octets
 * @param octets    read, less than size
 * @param damaged   set if this is no regular file, or a too large one. Not if
 *                  it could not be read (EIO, ESTALE): the next attempt may,
 *                  and a store which is damaged is set aside by its writer */
static bool read_state_file(int fd, const char *file, const char *name,
                            char *buf, size_t size, size_t *octets,
                            bool *damaged) {

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st));

    if (ok && (!S_ISREG(st.st_mode) || (st.st_size < 0) ||
               ((uint64_t)st.st_size >= size))) {
        *damaged = true;
        ok = false;
    }

    ok = ok && clear_nonblock(fd);

    if (ok && g_test_unreadable && (0 == strcmp(name, g_test_unreadable))) {
        errno = EIO;
        ok = false;
    }

    ok = ok && read_all(fd, (uint8_t *)buf, (size_t)st.st_size);
    if (ok)
        *octets = (size_t)st.st_size;

    const int err = errno;
    close(fd);

    note_read(file, (ok || *damaged) ? 0 : err);
    errno = err;
    return ok;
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

    int fd = open(enc_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        const bool absent = (ENOENT == errno);
        note_read(enc_path, absent ? 0 : errno);
        if (absent)
            memcpy(out_hex, OV_WORM_GENESIS_HASH, OV_WORM_HEX_HASH_LEN + 1);
        return absent;
    }

    char buf[129] = {0};
    size_t want = 0;
    bool invalid = false;
    if (!read_state_file(fd, enc_path, ".enc", buf, sizeof(buf), &want,
                         &invalid)) {
        if (invalid) {
            ov_log_error("Invalid WORM chain file %s", enc_path);
            if (damaged)
                *damaged = true;
        }
        return false;
    }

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

/* The names of the files written next to .enc and .intent begin so */
#define TEMP_FILE ".enc.tmp."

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
    if (!ov_random_bytes_with_zeros((uint8_t *)&rnd, sizeof(rnd)))
        return false;

    int n2 = snprintf(tmp_path, sizeof(tmp_path), "%s/" TEMP_FILE "%ld.%08x", path,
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

/* Called before each of the files is read which are verified
 * (tests: files are removed, or added, in between) */
static void (*g_test_verify_file)(const char *path, const char *name) = NULL;

/* Called after the lstat() of the file a record goes to, before its open()
 * (tests: the file is replaced meanwhile) */
static void (*g_test_before_open)(const char *log_path) = NULL;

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

    int fd = open(file, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        const bool absent = (ENOENT == errno);
        note_read(file, absent ? 0 : errno);
        return absent;
    }

    char buf[INTENT_MAX] = {0};
    char offset[32] = {0};
    char length[32] = {0};
    size_t octets = 0;
    bool invalid = false;
    if (!read_state_file(fd, file, INTENT_FILE, buf, sizeof(buf), &octets,
                         &invalid) &&
        !invalid)
        return false;

    bool ok = !invalid && (0 < octets) &&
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

/* Whether the record announced is in the file, as a whole
 *
 * @returns false if this cannot be told: a record is not removed then */
static bool intent_is_written(int fd, const intent *self, bool *written) {

    uint8_t *frame = malloc((size_t)self->length);
    uint8_t hash[OV_WORM_SHA256_LEN] = {0};
    char hex[OV_WORM_HEX_HASH_LEN + 1] = {0};
    bool ok = frame && (0 <= lseek(fd, (off_t)self->offset, SEEK_SET)) &&
              read_all(fd, frame, (size_t)self->length) &&
              compute_sha256(frame, (size_t)self->length, hash);

    if (g_test_unreadable && (0 == strcmp("record", g_test_unreadable))) {
        errno = EIO;
        ok = false;
    }

    if (ok) {
        hash_to_hex(hash, hex);
        *written = (0 == strcmp(hex, self->hash));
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

    int fd =
        open(file, O_RDWR | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        const bool absent = (ENOENT == errno); // not even created
        note_read(file, absent ? 0 : errno);
        return absent;
    }

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode) &&
              clear_nonblock(fd) && (st.st_size >= 0);
    uint64_t size = ok ? (uint64_t)st.st_size : 0;
    bool written = false;

    if (ok && (size == last.offset + last.length)) {
        errno = 0;
        ok = intent_is_written(fd, &last, &written);
        note_read(file, ok ? 0 : ((0 != errno) ? errno : EIO));
    }

    if (ok && (size < last.offset)) {

        // records which were there before are gone
        ov_log_error("WORM log file %s is shorter than expected", file);
        *damaged = true;
        ok = false;

    } else if (!ok || (size == last.offset)) {

        // nothing of it was written

    } else if (written) {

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
#if OV_ARCH == OV_LINUX
        if (ok)
            enforce_os_append_only(file);
#endif
    } else {

        // whoever wrote behind it did not recover: no write of ours
        ov_log_error("WORM log file %s is longer than expected", file);
        *damaged = true;
        ok = false;
    }

    const int err = errno;
    close(fd);
    errno = err;
    return ok;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      PLAINTEXT
 *
 *      The strings of a record are wiped before they are freed, as the
 *      buffers of its JSON are. Keys of objects are not (they are the names
 *      of the fields).
 *
 *      ------------------------------------------------------------------------
 */

#define CLEANSE_MAX_DEPTH (OV_VALUE_MAX_DEPTH_LIMIT + 1)

static void cleanse_value_strings(ov_value *value, size_t depth);

static bool cleanse_object_item(const char *key, ov_value *val, void *data) {

    UNUSED(key);
    cleanse_value_strings(val, *(size_t *)data + 1);
    return true;
}

static bool cleanse_array_item(size_t index, ov_value *val, void *data) {

    UNUSED(index);
    cleanse_value_strings(val, *(size_t *)data + 1);
    return true;
}

static void cleanse_value_strings(ov_value *value, size_t depth) {

    if (!value || (depth > CLEANSE_MAX_DEPTH))
        return;

    const char *str = ov_value_get_string(value);
    if (str) {
        size_t len = ov_value_get_string_len(value);
        if (len > 0)
            OPENSSL_cleanse((void *)str, len);
        return;
    }

    size_t bytes_len = 0;
    const uint8_t *bytes = ov_value_get_bytes(value, &bytes_len);
    if (bytes) {
        if (bytes_len > 0)
            OPENSSL_cleanse((void *)bytes, bytes_len);
        return;
    }

    if (ov_value_is_object(value)) {
        ov_value_object_for_each(value, &depth, cleanse_object_item);
    } else if (ov_value_is_array(value)) {
        ov_value_array_for_each(value, &depth, cleanse_array_item);
    }
}

/*----------------------------------------------------------------------------*/

static bool worm_prepare(const char *key) {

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

bool ov_worm_prepare(const char *key) {

    const int cancel = cancel_disable();
    bool result = worm_prepare(key);
    cancel_restore(cancel);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool worm_log(const char *root, const ov_value *msg, const char *key) {

    if (!root || !root[0] || !msg || !key || !key[0])
        return false;

    char path[PATH_MAX] = {0};
    if (!root_path(root, path))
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

    bool result = false;
    bool damaged = false;
    pthread_mutex_t *mutex = NULL; // locked
    int root_fd = -1;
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

    if (!ov_dir_tree_create(path)) {
        /* (a path which is there, but no directory, was reported with
         * errno 0) */
        struct stat st = {0};
        if ((0 == errno) && (0 == stat(path, &st)) && !S_ISDIR(st.st_mode))
            errno = ENOTDIR;
        ov_log_error("Failed to create WORM directory %s", path);
        goto cleanup;
    }

    root_fd = open_private_root(path);
    if (root_fd < 0)
        goto cleanup;

    /* Of the directory which was opened: its .lock is opened by the same
     * descriptor, whatever path names by now */
    mutex = store_mutex(root_fd);
    if (!mutex || (0 != pthread_mutex_lock(mutex))) {
        mutex = NULL;
        goto cleanup;
    }

    if (g_test_root_opened)
        g_test_root_opened(path);

    lock_fd = acquire_dir_lock(root_fd, path);
    if ((lock_fd < 0) || !root_is_unchanged(path, root_fd))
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
                         g_kdf_iterations, key, fingerprint, log_path,
                         sizeof(log_path)))
        goto cleanup;

    /* A file which is not there yet is created with its intent on disk only:
     * the intent of the last record is the one of a file which was deleted
     * maybe, and an empty one in its place is a damaged one for good
     * (intent_recover). The disk may be full in between. */

    struct stat log_stat = {0};
    intent next = {.length = frame_len};
    const char *log_name = log_path + strlen(path) + 1;
    bool created = false;

    if (0 == fstatat(root_fd, log_name, &log_stat, AT_SYMLINK_NOFOLLOW)) {

        if (!S_ISREG(log_stat.st_mode) || (log_stat.st_size < 0)) {
            ov_log_error("WORM log file %s is no regular file", log_path);
            goto cleanup;
        }

        next.offset = (uint64_t)log_stat.st_size;

    } else if (ENOENT != errno) {

        goto cleanup;

    } else {

        created = true;
    }

    memcpy(next.hash, next_hash_hex, sizeof(next.hash));
    snprintf(next.file, sizeof(next.file), "%s", log_name);

    if (!intent_write(path, &next))
        goto cleanup;

    if (g_test_before_open)
        g_test_before_open(log_path);

    /* O_NONBLOCK: a FIFO put in place of the file after lstat() would block
     * the open forever. Cleared once it is known to be a regular file. */
    log_fd = openat(root_fd, log_name,
                    O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW |
                        O_NONBLOCK,
                    0600);
    if (log_fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM log file %s: %s", log_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto cleanup;
    }

    if (0 != fstat(log_fd, &log_stat) || !S_ISREG(log_stat.st_mode)) {
        ov_log_error("WORM log file %s is no regular file", log_path);
        goto cleanup;
    }

    int fd_flags = fcntl(log_fd, F_GETFL);
    if ((fd_flags < 0) ||
        (0 != fcntl(log_fd, F_SETFL, fd_flags & ~O_NONBLOCK)))
        goto cleanup;

    if ((log_stat.st_size < 0) || (next.offset != (uint64_t)log_stat.st_size))
        goto cleanup;

    if (!write_all(log_fd, frame, frame_len) || 0 != fsync(log_fd)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to write WORM log file %s: %s", log_path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        goto cleanup;
    }

    /* The name of a new file is durable with its directory only. (The record is
     * written: an error made the caller log it once more) */
    if (created && !ov_dir_sync(path))
        ov_log_warning("WORM log file %s is new, its directory could not be "
                       "synced", log_path);

#if OV_ARCH == OV_LINUX
    enforce_os_append_only_fd(log_fd, log_path);
#endif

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

    result = true;

cleanup:;
    // of what failed: the caller decides by it what to do with the store
    const int err = errno;
    if (log_fd >= 0)
        close(log_fd);
    if (lock_fd >= 0)
        release_dir_lock(lock_fd);
    if (mutex)
        pthread_mutex_unlock(mutex);
    if (root_fd >= 0)
        close(root_fd);

    if (plaintext) {
        OPENSSL_cleanse(plaintext, pt_len);
        free(plaintext);
    }
    free(frame);
    if (json_str) {
        OPENSSL_cleanse(json_str, strlen(json_str));
        free(json_str);
    }
    free(timestamp);
    ov_value_free(ts_val);
    // the plaintext of the record, as copy and as parsed again
    cleanse_value_strings(copy, 0);
    ov_value_free(copy);
    ov_value_free(hash_val);
    cleanse_value_strings(parsed, 0);
    ov_value_free(parsed);
    cleanse_value_strings(entry, 0);
    ov_value_free(entry);
    OPENSSL_cleanse(derived_key, sizeof(derived_key));
    OPENSSL_cleanse(fingerprint, sizeof(fingerprint));

    errno = err;
    if (!result) {
        if (damaged)
            errno = EBADMSG;
        else if (EBADMSG == err)
            errno = EIO;
    }

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_log(const char *path, const ov_value *msg, const char *key) {

    const int cancel = cancel_disable();
    bool result = worm_log(path, msg, key);
    cancel_restore(cancel);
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

    // a copy of the message: wiped as the ones of ov_worm_log
    if (!ov_value_object_set(out, "message", val)) {
        cleanse_value_strings(val, 0);
        ov_value_free(val);
        ov_value_free(out);
        return false;
    }

    bool result = ov_worm_log(path, out, key);
    int err = errno;
    cleanse_value_strings(out, 0);
    ov_value_free(out);
    errno = err;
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

/* With the directory locked: the chain is the one of the file then
 *
 * @returns false with errno set if the end is not known due to an error: the
 * records of the file can be read nevertheless */
static bool file_end_read(const char *file, file_end *out) {

    char path[PATH_MAX] = {0};
    const char *slash = strrchr(file, '/');
    const char *name = slash ? slash + 1 : file;

    *out = (file_end){0};

    int n = slash ? snprintf(path, sizeof(path), "%.*s",
                             (slash == file) ? 1 : (int)(slash - file), file)
                  : snprintf(path, sizeof(path), ".");
    if (n <= 0 || (size_t)n >= sizeof(path))
        return true;

    intent last = {0};
    char hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

    bool damaged = false;

    if (!intent_read(path, &last, &damaged))
        return damaged;

    if ((0 == last.hash[0]) || (0 != strcmp(last.file, name)))
        return true;

    if (!read_previous_hash(path, hash, &damaged))
        return damaged;

    memcpy(out->written, hash, sizeof(hash));
    memcpy(out->announced, last.hash, sizeof(last.hash));
    out->offset = last.offset;
    out->length = last.length;
    return true;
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

/* audit_YYYY-MM-DD.log.NNN */
typedef char log_name[32];

/* How a file is linked to the others, both empty if it has no record */
typedef struct {

    char previous[OV_WORM_HEX_HASH_LEN + 1]; // hash within its first record
    char last[OV_WORM_HEX_HASH_LEN + 1];     // hash of its last record

    // of another key: previous is within its first record, thus not known
    bool foreign;

    // not the file it was (see last_file)
    bool replaced;

    log_name name;

} file_link;

/* The file written last, as it was at one time. What is appended since is not
 * read: a file which is written to all the time could never be verified */
typedef struct {

    bool known;
    dev_t dev;
    ino_t ino;
    uint64_t size;
    file_end end;

} last_file;

/* A file whose first record is not of key: whether it is one of another key as
 * a whole. The structure of the records and the hash of the last one can be
 * told without the key, and are.
 *
 * A file whose last record is of key is none: its first one was changed, or it
 * has records of several keys (former versions appended them). A changed first
 * and last record is not to be told from another key, which is why a file of
 * another key is never taken for a good one.
 *
 * @param last  set to the hash of the last record
 * @returns 0 if so, an errno if not (EBADMSG: changed, ENOTSUP: a record of
 *          a later version) */
static int check_foreign(const char *path, const uint8_t *raw, size_t size,
                         const char *key, const uint8_t *fingerprint,
                         char last[OV_WORM_HEX_HASH_LEN + 1]) {

    size_t offset = 0;
    record_header h = {0};

    while (true) {

        const char *reason = NULL;

        if (!record_header_parse(raw + offset, size - offset, size - offset,
                                 &h, &reason)) {
            ov_log_error("%s in %s", reason, path);
            return h.later ? ENOTSUP : EBADMSG;
        }

        const size_t length = h.header_len + h.length;
        if (length == size - offset)
            break;
        offset += length;
    }

    if (0 < offset) {

        const record_key of =
            record_key_of(raw + offset, &h, key, fingerprint);
        if (KEY_UNKNOWN == of)
            return errno;
        if (KEY_OWN == of) {
            ov_log_error("WORM authentication/decryption failed at record 0 "
                         "in %s, its last record is of this key",
                         path);
            return EBADMSG;
        }
    }

    uint8_t hash[OV_WORM_SHA256_LEN] = {0};
    if (!compute_sha256(raw + offset, size - offset, hash))
        return EIO;

    hash_to_hex(hash, last);
    return 0;
}

/* Whether dir is the store locked still: it may be renamed, by whoever sets it
 * aside, and another one be there */
static bool store_is_at(const store_reader *self, const char *dir) {

    struct stat by_path = {0};
    struct stat by_fd = {0};

    return (0 == stat(dir, &by_path)) && (0 == fstat(self->dfd, &by_fd)) &&
           (by_path.st_dev == by_fd.st_dev) && (by_path.st_ino == by_fd.st_ino);
}

/* @param link  (optional) set with success, and with OV_WORM_ERRNO_KEY
 * @param part  (optional) what to read of it, needs link
 * @returns false with errno set, see ov_worm_read_file */
static bool read_file(const char *path, uint8_t **buffer, size_t *bytes,
                      const char *key, file_link *link,
                      const last_file *part) {

    if (!path || !path[0] || !buffer || !bytes || !key || !key[0]) {
        errno = EINVAL;
        return false;
    }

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
        errno = ENOMEM;
        return false;
    }

    bool result = false;
    const int errno_before = errno;
    int reason = 0; // errno of a failure, 0: the one of the system call
    errno = 0;
    store_reader store = STORE_READER_INIT;
    int fd = -1;
    uint8_t *raw = NULL;
    uint8_t *out_buf = NULL;
    size_t out_len = 0;
    size_t out_cap = 0;
    uint8_t *rec_pt = NULL;
    size_t rec_pt_cap = 0;
    file_end end = {0};
    int end_error = 0; // the end is not known due to this error

    /* Not while a record is appended: half of it is no valid file */
    char dir[PATH_MAX] = {0};
    const char *name = split_path(path, dir);

    if (!name || !store_reader_lock(&store, dir)) {
        // (without the directory there is no file either)
        if (ENOENT != errno)
            ov_log_error("Failed to lock WORM log file %s", path);
        goto cleanup;
    }

    fd = openat(store.dfd, name,
                O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        goto cleanup;

    struct stat st;
    if (0 != fstat(fd, &st))
        goto cleanup;

    if (!S_ISREG(st.st_mode)) {
        reason = EPERM;
        goto cleanup;
    }

    if ((st.st_size < 0) || ((uint64_t)st.st_size > OV_WORM_MAX_FILE_LEN)) {
        reason = EFBIG;
        goto cleanup;
    }

    if (part && ((st.st_dev != part->dev) || (st.st_ino != part->ino))) {
        link->replaced = true;
        reason = ESTALE;
        goto cleanup;
    }

    if (!clear_nonblock(fd))
        goto cleanup;

    size_t file_size = (size_t)st.st_size;
    if (part && (file_size > part->size))
        file_size = (size_t)part->size;
    if (file_size > 0) {
        raw = malloc(file_size);
        if (!raw)
            goto cleanup;

        if (!read_all(fd, raw, file_size))
            goto cleanup;
    }

    close(fd);
    fd = -1;

    if (part) {

        end = part->end;

    } else if (!file_end_read(path, &end)) {

        end_error = (0 != errno) ? errno : EIO;
        if (trouble_begins(path, "end"))
            ov_log_warning("WORM log file %s is read without a check of its "
                           "end: records cut off there are not noticed",
                           path);

    } else {

        (void)trouble_ends(path, "end");
        if (!store_is_at(&store, dir))
            end = (file_end){0}; // the one of another store
    }

    file_size = file_end_size(&end, raw, file_size);

    store_reader_unlock(&store);

    // (what .intent and .enc left there is no reason)
    errno = 0;

    size_t offset = 0;
    size_t record_index = 0;
    char first_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};
    char expected_hash[OV_WORM_HEX_HASH_LEN + 1] = {0};

    size_t seen_salt_count = 0;

    while (offset < file_size) {

        const uint8_t *frame = raw + offset;
        record_header h = {0};
        const char *wrong = NULL;

        if (!record_header_parse(frame, file_size - offset, file_size - offset,
                                 &h, &wrong)) {
            ov_log_error("%s in %s", wrong, path);

            if (h.later) {
                reason = ENOTSUP;
                goto cleanup;
            }

            /* Half a record at the end may be one which was interrupted: it
             * cannot be told whether something is wrong */
            const size_t rest = file_size - offset;
            const bool half = (rest < OV_WORM_MAGIC_LEN) ||
                              (0 == memcmp(frame, OV_WORM_MAGIC,
                                           OV_WORM_MAGIC_LEN - 1));
            reason = (half && end_error) ? end_error : EBADMSG;
            goto cleanup;
        }

        const size_t aad_len = h.aad_len;
        const size_t header_len = h.header_len;
        const uint32_t ct_len = h.length;

        uint8_t *used_key = derived_key_v1;

        if (OV_WORM_VERSION == h.version) {

            const uint32_t iterations = h.iterations;
            const uint8_t *salt = h.salt;

            used_key = NULL;
            for (size_t i = 0; !used_key && (i < seen_salt_count); i++) {
                if ((iterations == seen_salts[i].iterations) &&
                    (0 == memcmp(salt, seen_salts[i].salt, OV_WORM_SALT_LEN)))
                    used_key = seen_salts[i].key;
            }

            if (!used_key) {

                if (seen_salt_count >= OV_WORM_MAX_SALTS_PER_FILE) {
                    ov_log_error("WORM file %s exceeds maximum distinct KDF "
                                 "salts (%u)",
                                 path, (unsigned)OV_WORM_MAX_SALTS_PER_FILE);
                    reason = EBADMSG;
                    goto cleanup;
                }

                used_key = seen_salts[seen_salt_count].key;

                if (!derive_key(key, fingerprint, salt, iterations,
                                used_key)) {
                    ov_log_error("WORM key derivation failed in %s", path);
                    reason = ((iterations < OV_WORM_KDF_ITERATIONS_MIN) ||
                              (iterations > OV_WORM_KDF_ITERATIONS_MAX))
                                 ? EBADMSG
                                 : ENOMEM;
                    goto cleanup;
                }

                memcpy(seen_salts[seen_salt_count].salt, salt,
                       OV_WORM_SALT_LEN);
                seen_salts[seen_salt_count].iterations = iterations;
                seen_salt_count++;
            }
        }

        if (!rec_pt || ((size_t)ct_len > rec_pt_cap)) {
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

        if (!decrypt_record(frame, aad_len, (size_t)ct_len, used_key,
                            rec_pt)) {

            char last[OV_WORM_HEX_HASH_LEN + 1] = {0};

            reason = (0 == record_index)
                         ? check_foreign(path, raw, file_size, key, fingerprint,
                                         last)
                         : EBADMSG;

            if (0 != reason) {
                ov_log_error("WORM authentication/decryption failed at record "
                             "%zu in %s",
                             record_index, path);
                goto cleanup;
            }

            // cut at its end: this is told without the key
            if (!file_end_is_valid(&end, last)) {
                ov_log_error("WORM records are missing at the end of %s",
                             path);
                reason = EBADMSG;
                goto cleanup;
            }

            ov_log_error("WORM file %s is not of this key: it was written "
                         "with another one, or changed",
                         path);
            reason = OV_WORM_ERRNO_KEY;

            if (link) {
                link->foreign = true;
                memcpy(link->last, last, sizeof(last));
            }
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
            reason = EBADMSG;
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

        cleanse_value_strings(parsed, 0);
        ov_value_free(parsed);

        if (!chain_ok) {
            ov_log_error("WORM hash chain verification failed at record %zu "
                         "in %s",
                         record_index, path);
            reason = EBADMSG;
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
        reason = EBADMSG;
        goto cleanup;
    }

    if (*buffer) {
        /* FILL mode: *bytes holds caller buffer capacity on input */
        if (out_len > *bytes) {
            reason = ENOBUFS;
            goto cleanup;
        }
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
    if (0 == reason)
        reason = (0 != errno) ? errno : EIO;
    if (fd >= 0)
        close(fd);
    store_reader_unlock(&store);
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

    errno = result ? errno_before : reason;

    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_read_file(const char *path, uint8_t **buffer, size_t *bytes,
                       const char *key) {

    const int cancel = cancel_disable();
    bool result = read_file(path, buffer, bytes, key, NULL, NULL);
    cancel_restore(cancel);
    return result;
}

/*----------------------------------------------------------------------------*/

/* The store as it is at one time */
typedef struct {

    intent last;                         // what was written last
    char hash[OV_WORM_HEX_HASH_LEN + 1]; // the last hash of all

    log_name *names; // of all files
    size_t count;

    // the directory
    dev_t dev;
    ino_t ino;

    // not known if a write was interrupted, or without .intent
    last_file end;

} snapshot;

/* (errno is the one of whatever failed before) */
static void snapshot_free_names(snapshot *self) {

    const int err = errno;
    free(self->names);
    self->names = NULL;
    self->count = 0;
    errno = err;
}

/* The names of the files within path */
static bool snapshot_names(snapshot *self, const char *path) {

    DIR *dir = opendir(path);
    if (!dir)
        return false;

    int err = 0;
    size_t capacity = 0;

    while (0 == err) {

        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            err = errno; // a file not listed is one missing
            break;
        }

        if (!is_daily_log_filename(entry->d_name))
            continue;

        if (self->count == capacity) {

            capacity = (0 == capacity) ? 64 : 2 * capacity;
            log_name *grown = realloc(self->names, capacity * sizeof(log_name));
            if (!grown) {
                err = ENOMEM;
                break;
            }
            self->names = grown;
        }

        // (its length is checked above: 24 at most)
        memcpy(self->names[self->count++], entry->d_name,
               strlen(entry->d_name) + 1);
    }

    closedir(dir);
    errno = err;
    return 0 == err;
}

/* With the store locked once: the files and the head belong together. A file
 * is not changed any more once there is another one behind it.
 *
 * @param names     with the names of the files
 * @returns false with errno set, there is nothing to clear then */
static bool snapshot_take_once(snapshot *self, const char *path, bool names,
                               bool *moved) {

    store_reader store = STORE_READER_INIT;
    bool damaged = false;

    *self = (snapshot){0};

    if (!store_reader_lock(&store, path))
        return false;

    bool ok = intent_read(path, &self->last, &damaged) &&
              read_previous_hash(path, self->hash, &damaged);

    if (!ok && damaged)
        errno = EBADMSG;
    else if (!ok && (EBADMSG == errno))
        errno = EIO;

    ok = ok && (!names || snapshot_names(self, path));

    struct stat st = {0};
    if (ok) {
        ok = (0 == fstat(store.dfd, &st));
        self->dev = st.st_dev;
        self->ino = st.st_ino;
    }

    /* Its last record is the one of the head: with the size it has now it is
     * the same whatever is appended */
    if (ok && names && self->last.hash[0] &&
        (0 == strcmp(self->last.hash, self->hash)) &&
        (0 == fstatat(store.dfd, self->last.file, &st, AT_SYMLINK_NOFOLLOW)) &&
        S_ISREG(st.st_mode) && (0 <= st.st_size)) {

        self->end = (last_file){.known = true,
                                .dev = st.st_dev,
                                .ino = st.st_ino,
                                .size = (uint64_t)st.st_size,
                                .end = {.offset = self->last.offset,
                                        .length = self->last.length}};
        memcpy(self->end.end.written, self->hash, sizeof(self->hash));
        memcpy(self->end.end.announced, self->last.hash,
               sizeof(self->last.hash));
    }

    // (all of it was read by the path)
    *moved = ok && !store_is_at(&store, path);

    store_reader_unlock(&store);

    if (!ok)
        snapshot_free_names(self);

    return ok;
}

static bool snapshot_take(snapshot *self, const char *path, bool names) {

    for (size_t i = 0; i < VERIFY_MAX; i++) {

        bool moved = false;
        if (!snapshot_take_once(self, path, names, &moved))
            return false;
        if (!moved)
            return true;

        // the store was renamed meanwhile
        snapshot_free_names(self);
    }

    errno = EAGAIN;
    return false;
}

static bool snapshot_has(const snapshot *self, const char *name) {

    for (size_t i = 0; i < self->count; i++) {
        if (0 == strcmp(self->names[i], name))
            return true;
    }

    return false;
}

/* Whether a record was written since
 *
 * @returns false with errno set if this cannot be told */
static bool snapshot_is_outdated(const snapshot *self, const char *path,
                                 bool *outdated) {

    snapshot now = {0};

    if (!snapshot_take(&now, path, false))
        return false;

    *outdated = (0 != strcmp(now.hash, self->hash)) ||
                (0 != strcmp(now.last.hash, self->last.hash));
    return true;
}

/*----------------------------------------------------------------------------*/

/* Without the files which are gone by now. The oldest ones are removed all at
 * once, with the store locked: read before, the first of them was no
 * predecessor of the ones left.
 *
 * @param removed   set if there is such a one
 * @returns false with errno set */
static bool links_drop_removed(const char *path, const snapshot *files,
                               file_link *links, size_t *count,
                               bool *removed) {

    store_reader store = STORE_READER_INIT;

    if (!store_reader_lock(&store, path))
        return false;

    size_t kept = 0;
    struct stat st = {0};

    // the store as a whole, and another one is there
    if ((0 == fstat(store.dfd, &st)) &&
        ((st.st_dev != files->dev) || (st.st_ino != files->ino))) {
        *removed = true;
        *count = 0;
    }

    for (size_t i = 0; i < *count; i++) {

        if ((0 != fstatat(store.dfd, links[i].name, &st,
                          AT_SYMLINK_NOFOLLOW)) &&
            (ENOENT == errno)) {
            *removed = true;
            continue;
        }

        if (kept != i)
            links[kept] = links[i];
        kept++;
    }

    *count = kept;
    store_reader_unlock(&store);
    return true;
}

/* Links of all files of the snapshot. The ones added since are not of it.
 *
 * @param removed   set if one of them was removed meanwhile
 * @returns their number, the ones of another key included, -1 on error (errno
 * is the one of the read of the file) */
static ssize_t read_links(const char *path, const char *key,
                          const snapshot *files, file_link **out,
                          bool *removed) {

    size_t count = 0;
    bool ok = true;
    int err = ENOMEM;

    file_link *links = calloc(files->count + 1, sizeof(file_link));
    if (!links) {
        errno = ENOMEM;
        return -1;
    }

    for (size_t i = 0; ok && (i < files->count); i++) {

        const char *file = files->names[i];

        char name[PATH_MAX] = {0};
        int n = snprintf(name, sizeof(name), "%s/%s", path, file);
        if ((0 >= n) || ((size_t)n >= sizeof(name))) {
            err = ENAMETOOLONG;
            ok = false;
            break;
        }

        if (g_test_verify_file)
            g_test_verify_file(path, file);

        uint8_t *text = NULL;
        size_t bytes = 0;
        links[count] = (file_link){0};
        memcpy(links[count].name, file, sizeof(log_name));

        const bool is_last =
            files->end.known && (0 == strcmp(file, files->last.file));

        if (read_file(name, &text, &bytes, key, links + count,
                      is_last ? &files->end : NULL) ||
            links[count].foreign) {

            // without any record: created by a write which was interrupted
            if (links[count].last[0])
                count++;

        } else {

            err = errno;

            // removed meanwhile, as too old (and written anew)
            ok = links[count].replaced ||
                 ((0 != access(name, F_OK)) && (ENOENT == errno));
            if (ok)
                *removed = true;
        }

        if (text) {
            OPENSSL_cleanse(text, bytes);
            free(text);
        }
    }

    if (ok && !links_drop_removed(path, files, links, &count, removed)) {
        err = errno;
        ok = false;
    }

    if (!ok) {
        free(links);
        errno = err;
        return -1;
    }

    *out = links;
    return (ssize_t)count;
}

/*----------------------------------------------------------------------------*/

/* @param again     set if a record was written, or a file removed, meanwhile
 *                  and this may be why it is not valid: the result says
 *                  nothing then
 * @param last_try  a chain which is broken is an error in any case: it is one
 *                  of the files of one time, whatever is written since */
static bool verify_once(const char *path, const char *key, bool *complete,
                        bool *again, bool last_try) {

    snapshot head = {0};

    if (!snapshot_take(&head, path, true))
        return false;

    if (g_test_verify)
        g_test_verify(path, key);

    file_link *links = NULL;
    bool removed = false;
    ssize_t count = read_links(path, key, &head, &links, &removed);

    const intent last = head.last;
    const char *hash = head.hash;
    const bool found = snapshot_has(&head, last.file);
    snapshot_free_names(&head);

    if (0 > count)
        return false;

    // all of them were removed: there may be others by now
    if ((0 == count) && removed && !last_try) {
        free(links);
        *again = true;
        return false;
    }

    bool genesis = (0 == count) && (0 == last.hash[0]) &&
                   (0 == strcmp(hash, OV_WORM_GENESIS_HASH));

    if (0 < count) {

        size_t starts = 0;
        size_t ends = 0;
        size_t foreign = 0;
        ssize_t start_idx = -1;
        ssize_t end_idx = -1;
        bool chain_ok = true;

        ssize_t *next_of = calloc((size_t)count, sizeof(ssize_t));
        if (!next_of) {
            free(links);
            errno = ENOMEM;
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

            if (links[i].foreign) {
                foreign++;
            } else if (0 == in_deg) {
                starts++;
                start_idx = i;
            }
            if (0 == out_deg) {
                ends++;
                // the one written last, if there are more (of other keys)
                if ((0 > end_idx) || (0 == strcmp(links[i].last, hash)) ||
                    ((0 != strcmp(links[end_idx].last, hash)) &&
                     (0 == strcmp(links[i].last, last.hash))))
                    end_idx = i;
            }
        }

        if (chain_ok && (0 < foreign)) {

            /* Which file is before one of another key is within its first
             * record, all else is known. Each file but the last one has one
             * behind it: the ends which seem to be more are the ones before a
             * file of another key, which are as many as there are of them,
             * without the oldest file of all. */
            chain_ok = (1 >= starts) && (0 <= end_idx) &&
                       (ends + ((0 == starts) ? 1 : 0) == foreign + 1);

        } else if (chain_ok && (1 == starts) && (1 == ends) && (0 <= start_idx) &&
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

        if (chain_ok && (0 <= start_idx))
            genesis = (0 == strcmp(links[start_idx].previous,
                                   OV_WORM_GENESIS_HASH));

        /* The oldest are removed after some time, the last one is not removed
         * before the others (unless its first record was never completed), and
         * no rogue file may extend past .enc's head hash. Even when .intent is
         * missing, .enc still records the authentic chain head and MUST match
         * the chain tail. */
        const char *wrong = NULL;
        const char *tail = chain_ok ? links[end_idx].last : NULL;

        if (!chain_ok) {
            wrong = "the files do not form a single linear chain: some are "
                    "missing, forked, or were cut";
        } else if (last.hash[0] && (0 == strcmp(last.hash, hash)) && !found) {
            wrong = "the file written last is missing";
        } else if ((0 != strcmp(tail, hash)) &&
                   (!last.hash[0] || (0 != strcmp(tail, last.hash)))) {
            wrong = "the last record is not the one written last";
        }

        free(next_of);
        free(links);

        if (wrong) {

            /* The files which follow each other are the ones of one time: that
             * they do not is no matter of what is written since, and must not
             * be hidden by it. The last one may have got another record, if
             * it was not read as it was then. */
            bool outdated = false;
            if (chain_ok && !head.end.known &&
                !snapshot_is_outdated(&head, path, &outdated))
                return false;

            *again = outdated || (removed && !last_try);
            if (*again)
                return false;

            ov_log_error("WORM files of %s are damaged: %s", path, wrong);
            errno = EBADMSG;
            return false;
        }

        if (0 < foreign) {
            ov_log_error("%zu of %zd WORM files of %s are not of this key: "
                         "nothing is wrong with the other ones, these cannot "
                         "be verified with it",
                         foreign, count, path);
            errno = OV_WORM_ERRNO_KEY;
            return false;
        }

    } else {
        free(links);
    }

    if (complete)
        *complete = genesis;

    return true;
}

static bool worm_verify(const char *path, const char *key, bool *complete) {

    if (complete)
        *complete = false;

    if (!path || !path[0] || !key || !key[0]) {
        errno = EINVAL;
        return false;
    }

    // the files are read one by one, without a lock of all of them
    for (size_t i = 0; i < VERIFY_MAX; i++) {

        bool again = false;
        if (verify_once(path, key, complete, &again, VERIFY_MAX == i + 1))
            return true;
        if (!again)
            return false;
    }

    ov_log_error("WORM files of %s cannot be verified: they are written all "
                 "the time", path);
    errno = EAGAIN;
    return false;
}

bool ov_worm_verify(const char *path, const char *key, bool *complete) {

    const int cancel = cancel_disable();
    bool result = worm_verify(path, key, complete);
    cancel_restore(cancel);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_worm_read(const char *path, ov_time time, uint8_t **buffer,
                  size_t *bytes, const char *key) {

    if (!path || !path[0] || !buffer || !bytes || !key || !key[0]) {
        errno = EINVAL;
        return false;
    }

    if (0 == time.year)
        time = ov_timestamp_create();

    char filename[PATH_MAX] = {0};
    if (!format_log_filename(path, time, filename, sizeof(filename))) {
        errno = EINVAL;
        return false;
    }

    return ov_worm_read_file(filename, buffer, bytes, key);
}

/*----------------------------------------------------------------------------*/

bool ov_worm_remove_file(const char *filename) {

    if (!filename || !filename[0])
        return false;

#if OV_ARCH == OV_LINUX

    // (O_NONBLOCK: a FIFO in its place blocks no open)
    int fd = open(filename, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM file %s for unlocking: %s", filename,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    /* The flags of a regular file only: FS_IOC_GETFLAGS/SETFLAGS of a
     * device in its place is another ioctl of the driver. Anything else
     * is unlinked (its name only) without. */
    struct stat st = {0};
    if (0 != fstat(fd, &st)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to stat WORM file %s for unlocking: %s", filename,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        close(fd);
        return false;
    }

    if (S_ISREG(st.st_mode) && !clear_os_append_only(fd, filename)) {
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

/* The checks of the root of a write (root_is_private) at the descriptor of
 * the directory purged: who may create entries in it, or another user's
 * directory, or a link, made the purge remove what it named. */
static bool purge_root_is_private(int dfd, const char *path) {

    struct stat st = {0};
    if (0 != fstat(dfd, &st)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to stat WORM log directory %s: %s", path,
                     ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    if (!S_ISDIR(st.st_mode)) {
        ov_log_error("WORM directory %s is no directory", path);
        errno = ENOTDIR;
        return false;
    }

    if (st.st_uid != geteuid()) {
        ov_log_error("WORM directory %s belongs to user %lu, not to the "
                     "purging user %lu: refused",
                     path, (unsigned long)st.st_uid, (unsigned long)geteuid());
        errno = EPERM;
        return false;
    }

    if (0 != (st.st_mode & (S_IWGRP | S_IWOTH))) {
        ov_log_error("WORM directory %s is writable by group or others "
                     "(mode %04o): refused, it MUST be 0700",
                     path, (unsigned)(st.st_mode & 07777));
        errno = EPERM;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* A process which ended in the middle of persist_atomic left one. All of them
 * are written with the store locked, which it is here: nobody needs them */
static bool is_temp_filename(const char *name) {

    return 0 == strncmp(name, TEMP_FILE, sizeof(TEMP_FILE) - 1);
}

static bool remove_temp_at(int dfd, const char *name, const char *dir_path) {

    struct stat st = {0};
    if (0 != fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW))
        return ENOENT == errno;

    if (!S_ISREG(st.st_mode))
        return true;

    if (0 != unlinkat(dfd, name, 0)) {
        char errbuf[128] = {0};
        ov_log_error("Failed to delete temp chain file %s/%s: %s", dir_path,
                     name, ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
        return false;
    }

    ov_log_info("Removed temp chain file %s/%s of an interrupted write",
                dir_path, name);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool worm_purge(const char *root, int days) {

    if (!root || !root[0] || days < 0)
        return false;

    char path[PATH_MAX] = {0};
    if (!root_path(root, path))
        return false;

    // O_NOFOLLOW: a symbolic link as root is refused
    int dfd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (0 > dfd) {
        int err = errno;
        char errbuf[128] = {0};
        ov_log_error("Failed to open WORM log directory %s: %s", path,
                     ov_arch_strerror(err, errbuf, sizeof(errbuf)));
        // ELOOP (Linux), ENOTDIR with O_DIRECTORY (macOS)
        struct stat link = {0};
        if ((ELOOP == err) ||
            ((0 == lstat(path, &link)) && S_ISLNK(link.st_mode)))
            err = EPERM;
        errno = err;
        return false;
    }

    if (!purge_root_is_private(dfd, path)) {
        close(dfd);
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

    pthread_mutex_t *mutex = store_mutex(dfd);
    if (!mutex || (0 != pthread_mutex_lock(mutex))) {
        closedir(dir);
        return false;
    }

    if (g_test_root_opened)
        g_test_root_opened(path);

    int lock_fd = acquire_dir_lock(dfd, path);

    /* .intent, which tells the file to be kept, is read by path: it has to be
     * the one of the directory whose files are removed */
    if ((lock_fd < 0) || !root_is_unchanged(path, dfd)) {
        const int err = errno;
        if (0 <= lock_fd)
            release_dir_lock(lock_fd);
        pthread_mutex_unlock(mutex);
        closedir(dir);
        errno = err;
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

        if (is_temp_filename(entry->d_name) &&
            !remove_temp_at(dfd, entry->d_name, path))
            all_ok = false;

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
    pthread_mutex_unlock(mutex);
    closedir(dir);
    return all_ok;
}

bool ov_worm_purge_old_logs(const char *path, int days) {

    const int cancel = cancel_disable();
    bool result = worm_purge(path, days);
    cancel_restore(cancel);
    return result;
}
