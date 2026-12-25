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
        @file           ov_format_crypt.c
        @author         Markus Töpfer
        @date           2026-12-16

        @ingroup        ov_format

        Implementation of ov_format_crypt.h

        ------------------------------------------------------------------------
*/
#include "../include/ov_format_crypt.h"

#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_teardown.h>
#include <ov_log/ov_log.h>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <pthread.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC_BYTES 8
#define SALT_BYTES 24
#define KDF_SALT_BYTES 16

/* "OVRECENC" and "OVRECEN2": magic, salt of the file */
#define HEADER_BYTES (MAGIC_BYTES + SALT_BYTES)
/* "OVRECEN3": magic, salt of PBKDF2, salt of the file */
#define HEADER_BYTES_V3 (MAGIC_BYTES + KDF_SALT_BYTES + SALT_BYTES)
/* "OVRECEN4": magic, parameters, salt of PBKDF2, salt of the file */
#define V4_KDF_AT MAGIC_BYTES
#define V4_ZERO_AT (V4_KDF_AT + 1)
#define V4_ITERATIONS_AT (V4_ZERO_AT + 3)
#define V4_CHUNK_AT (V4_ITERATIONS_AT + 4)
#define V4_KEY_ID_AT (V4_CHUNK_AT + 4)
#define KEY_ID_BYTES 8
#define V4_KDF_SALT_AT (V4_KEY_ID_AT + KEY_ID_BYTES)
#define HEADER_BYTES_V4 (V4_KDF_SALT_AT + KDF_SALT_BYTES + SALT_BYTES)
#define HEADER_MAX HEADER_BYTES_V4

/* Of the versions 1 to 3, the header of version 4 tells its own */
#define CHUNK_BYTES 1024
#define CHUNK_BYTES_MIN 1024
#define CHUNK_BYTES_MAX 65536
#define TAG_BYTES 16
#define SEALED_BYTES (CHUNK_BYTES + TAG_BYTES)

#define KEY_BYTES 32
#define NONCE_BYTES 12

/* Separate domain from ov_worm, which may share the same secret */
#define KEY_DOMAIN "openvocs recording"

/* Bytes, no string: there is no closing 0 within the file */
static const uint8_t MAGIC[MAGIC_BYTES] = {'O', 'V', 'R', 'E',
                                           'C', 'E', 'N', 'C'};

/* The key is derived from the secret with PBKDF2, as the secret may be a
 * password. Of the first ones by HMAC only, which makes guessing it cheap.
 * Those are read still. */
static const uint8_t MAGIC_PBKDF2[MAGIC_BYTES] = {'O', 'V', 'R', 'E',
                                                  'C', 'E', 'N', '2'};

/* Files written since: the salt of PBKDF2 is a random one of the header, not
 * the constant KEY_DOMAIN of version 2 (the same for each installation: a
 * table of the keys of common passwords served all of them). It is one of
 * the writing process for each secret, so PBKDF2 runs once per process and
 * secret, not once per file, as before (see master_acquire). Read: once per
 * salt of PBKDF2 found, the ones of the cache are kept. */
static const uint8_t MAGIC_V3[MAGIC_BYTES] = {'O', 'V', 'R', 'E',
                                              'C', 'E', 'N', '3'};

/* Read only (written by the tests): what the versions before have as constants
 * is told by the header, see ov_format_crypt.h. The release which will write
 * it does not have to wait for the ones which read it. */
static const uint8_t MAGIC_V4[MAGIC_BYTES] = {'O', 'V', 'R', 'E',
                                              'C', 'E', 'N', '4'};

/* What all versions begin with: a file with another octet behind it is one of a
 * version not known here, never a plaintext */
#define MAGIC_PREFIX_BYTES (MAGIC_BYTES - 1)

#define KDF_PBKDF2_SHA256 1

/* The iterations are part of the format: with another number no file of
 * another build is read, and with a small one the secret is guessed cheaply.
 * Only the fuzzers have their own (each input is another salt), and that
 * number is refused by any build which is not marked as one of them. */
#ifndef OV_FORMAT_CRYPT_KDF_ITERATIONS
#define OV_FORMAT_CRYPT_KDF_ITERATIONS 600000
/* What a header of version 4 may name: nothing of it is authenticated before
 * the key is derived, whoever wrote it makes a reader work this long */
#define KDF_ITERATIONS_MIN 100000
#define KDF_ITERATIONS_MAX 5000000
#elif !defined(FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION)
#error "OV_FORMAT_CRYPT_KDF_ITERATIONS is for fuzzers only"
#else
#define KDF_ITERATIONS_MIN 1
#define KDF_ITERATIONS_MAX 100
#endif

/* Who wrote it, for tests of files of the earlier versions */
static const uint8_t *g_write_magic = MAGIC_V3;

/* ... and of version 4 */
static uint32_t g_write_iterations = OV_FORMAT_CRYPT_KDF_ITERATIONS;
static uint32_t g_write_chunk_bytes = CHUNK_BYTES;
static uint8_t g_write_key_id[KEY_ID_BYTES] = {0};

/*----------------------------------------------------------------------------*/

/* PBKDF2 is slow on purpose: it is run once for each secret and salt of
 * PBKDF2, not for each file. A file has its own key by its salt (see
 * cipher_init).
 *
 * The salt of a file read is whatever the file says, nothing of it is
 * authenticated when its key is derived. So the key is kept only once a chunk
 * was authenticated with it (master_release): files made up cost their own
 * derivation, but never replace the key of a good one. */

/* Each start of a writer is a salt of its own: a reader of the files of many
 * of them derived each key again with a cache of a few (some 25 kB) */
#define MASTER_CACHE 256

typedef struct Master {

    bool used;
    uint8_t secret[KEY_BYTES]; // SHA-256 of it, not the secret itself
    uint32_t iterations;
    bool salted; // of version 3 and 4, else KEY_DOMAIN only
    uint8_t salt[KDF_SALT_BYTES];
    bool writer; // the salt of the files this process writes
    uint8_t key[KEY_BYTES];
    uint64_t last_use; // g_master_clock then

} Master;

/* A key which is derived, or was and is not yet kept nor given up. Who needs
 * the same one meanwhile waits for it instead of deriving it as well. */
typedef struct Derivation {

    struct Derivation *next;
    Master master; // used: the key is there
    bool done;     // without used: failed
    size_t users;  // wiped and freed by the last one
    pid_t pid;     // after a fork nobody completes the ones of the parent

} Derivation;

/* All of these with g_master_lock held */
static pthread_mutex_t g_master_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_master_done = PTHREAD_COND_INITIALIZER;
static Master g_master[MASTER_CACHE];
static uint64_t g_master_clock = 0;
static Derivation *g_derivations = NULL;

/*----------------------------------------------------------------------------*/

/* Fork: the lock is held for moments only and nothing else is locked, nor
 * logged, with it held, so a fork waits for it. Derivations of the parent are
 * not completed in the child, which leaves them (Derivation.pid), as it does
 * with the threads which wait for them. */

static pthread_once_t g_master_once = PTHREAD_ONCE_INIT;

static void master_fork_prepare(void) { pthread_mutex_lock(&g_master_lock); }

static void master_fork_parent(void) { pthread_mutex_unlock(&g_master_lock); }

static void master_fork_child(void) {

    pthread_cond_init(&g_master_done, NULL);
    pthread_mutex_unlock(&g_master_lock);
}

static void master_init(void) {

    pthread_atfork(master_fork_prepare, master_fork_parent, master_fork_child);
}

static void master_lock(void) {

    pthread_once(&g_master_once, master_init);
    pthread_mutex_lock(&g_master_lock);
}

/*----------------------------------------------------------------------------*/

/* Cancel: a thread which was cancelled while it waited for a key left with
 * g_master_lock locked, one which derived it left all who wait for it waiting.
 * There are more points of it on the way (reads, whatever OpenSSL opens): the
 * open of a reader and of a writer is not cancelled at all, the thread ends at
 * the next point behind it, and the caller has what was opened to clean up. */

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

static void master_cache_teardown(void) {

    master_lock();
    ov_arch_explicit_bzero(g_master, sizeof(g_master));
    pthread_mutex_unlock(&g_master_lock);
}

/* With each entry: ov_teardown forgets what it ran, a key derived after it
 * is wiped by the next one. A second register of it is no second entry. */
static void master_cache_register_teardown(void) {

    ov_teardown_register(master_cache_teardown, "ov_format_crypt_master_cache");
}

static bool master_matches(const Master *m, const uint8_t id[KEY_BYTES],
                           uint32_t iterations, const uint8_t *salt,
                           bool writer) {

    if ((iterations != m->iterations) ||
        (0 != CRYPTO_memcmp(m->secret, id, KEY_BYTES)))
        return false;

    if (writer)
        return m->writer;

    if (!salt)
        return !m->salted;

    return m->salted && (0 == CRYPTO_memcmp(m->salt, salt, KDF_SALT_BYTES));
}

/* With g_master_lock held */
static Master *master_find(const uint8_t id[KEY_BYTES], uint32_t iterations,
                           const uint8_t *salt, bool writer) {

    for (size_t i = 0; i < MASTER_CACHE; i++) {

        Master *m = &g_master[i];

        if (m->used && master_matches(m, id, iterations, salt, writer)) {
            m->last_use = ++g_master_clock;
            return m;
        }
    }

    return NULL;
}

/* With g_master_lock held. Replaces the one which was not used for the
 * longest time, and one of a writer only if there is no other: replaced, its
 * files of this process had a salt of PBKDF2 of their own each. */
static void master_put(const Master *master) {

    Master *at = &g_master[0];

    for (size_t i = 0; i < MASTER_CACHE; i++) {

        Master *m = &g_master[i];

        if (!m->used) {
            at = m;
            break;
        }

        if ((at->writer != m->writer) ? at->writer
                                      : (m->last_use < at->last_use))
            at = m;
    }

    ov_arch_explicit_bzero(at, sizeof(*at));
    *at = *master;
    at->last_use = ++g_master_clock;
}

/* With g_master_lock held */
static Derivation *derivation_find(const uint8_t id[KEY_BYTES],
                                   uint32_t iterations, const uint8_t *salt,
                                   bool writer) {

    const pid_t pid = getpid();

    for (Derivation *d = g_derivations; d; d = d->next) {
        if ((pid == d->pid) && (!d->done || d->master.used) &&
            master_matches(&d->master, id, iterations, salt, writer))
            return d;
    }

    return NULL;
}

/* With g_master_lock held */
static void derivation_leave(Derivation *self) {

    if (0 < --self->users) return;

    for (Derivation **d = &g_derivations; *d; d = &(*d)->next) {
        if (*d == self) {
            *d = self->next;
            break;
        }
    }

    ov_arch_explicit_bzero(self, sizeof(*self));
    free(self);
}

/* The key PBKDF2 derives from secret
 *
 * @param salt      of PBKDF2 (KDF_SALT_BYTES), with KEY_DOMAIN; NULL: of
 *                  KEY_DOMAIN only (version 2)
 * @param writer    the one of the files this process writes: salt is set to
 *                  its salt (a new random one with the first)
 * @param pending   NULL if the key is one of the cache. Else the caller hands
 *                  it to master_release, once it knows whether the key is
 *                  good. */
static bool master_acquire(const char *secret, uint32_t iterations,
                           uint8_t *salt, bool writer, uint8_t key[KEY_BYTES],
                           Derivation **pending) {

    uint8_t id[KEY_BYTES] = {0};
    uint8_t derived[KEY_BYTES] = {0};
    uint8_t text[sizeof(KEY_DOMAIN) + KDF_SALT_BYTES] = {0};
    size_t text_length = sizeof(KEY_DOMAIN);
    unsigned int length = 0;
    Derivation *self = NULL;
    const Master *found = NULL;
    bool ok = false;

    *pending = NULL;

    if (writer && !salt)
        return false;

    if (1 != EVP_Digest(secret, strlen(secret), id, &length, EVP_sha256(),
                        NULL))
        return false;

    master_lock();

    found = master_find(id, iterations, salt, writer);
    if (found) goto done;

    self = derivation_find(id, iterations, salt, writer);

    if (self) {

        // of another thread: its key, once it is there
        self->users++;
        while (!self->done) pthread_cond_wait(&g_master_done, &g_master_lock);

        if (self->master.used) found = &self->master;
        goto done;
    }

    self = calloc(1, sizeof(Derivation));
    if (!self) goto done;

    if (writer && (1 != RAND_bytes(salt, KDF_SALT_BYTES))) {
        free(self);
        self = NULL;
        goto done;
    }

    self->pid = getpid();
    self->users = 1;
    self->master.iterations = iterations;
    self->master.salted = (NULL != salt);
    self->master.writer = writer;
    memcpy(self->master.secret, id, KEY_BYTES);
    if (salt) memcpy(self->master.salt, salt, KDF_SALT_BYTES);

    self->next = g_derivations;
    g_derivations = self;

    pthread_mutex_unlock(&g_master_lock);

    memcpy(text, KEY_DOMAIN, sizeof(KEY_DOMAIN));

    if (salt) {
        memcpy(text + sizeof(KEY_DOMAIN), salt, KDF_SALT_BYTES);
        text_length += KDF_SALT_BYTES;
    }

    // not locked: who needs another key does not wait for this one
    ok = (1 == PKCS5_PBKDF2_HMAC(secret, (int)strlen(secret), text,
                                 (int)text_length, (int)iterations,
                                 EVP_sha256(), KEY_BYTES, derived));

    master_lock();

    if (ok) {
        memcpy(self->master.key, derived, KEY_BYTES);
        self->master.used = true;
        found = &self->master;
    }

    self->done = true;
    pthread_cond_broadcast(&g_master_done);

done:

    ok = (NULL != found);

    if (ok) {
        memcpy(key, found->key, KEY_BYTES);
        if (writer) memcpy(salt, found->salt, KDF_SALT_BYTES);
        *pending = self;
    } else if (self) {
        derivation_leave(self);
    }

    pthread_mutex_unlock(&g_master_lock);

    ov_arch_explicit_bzero(derived, sizeof(derived));
    ov_arch_explicit_bzero(id, sizeof(id));
    return ok;
}

/* @param keep  the key is good: something was authenticated with it, or it is
 *              the one of a writer */
static void master_release(Derivation *self, bool keep) {

    if (!self) return;

    master_lock();

    const Master *m = &self->master;
    keep = keep && !master_find(m->secret, m->iterations,
                                m->salted ? m->salt : NULL, m->writer);

    if (keep) master_put(m);
    derivation_leave(self);

    pthread_mutex_unlock(&g_master_lock);

    if (keep) master_cache_register_teardown();
}

/*----------------------------------------------------------------------------*/

/* The size of the header of the version of magic, 0 for none */
static size_t header_bytes_of(const uint8_t *magic) {

    if (0 == memcmp(magic, MAGIC_V4, MAGIC_BYTES)) return HEADER_BYTES_V4;

    if (0 == memcmp(magic, MAGIC_V3, MAGIC_BYTES)) return HEADER_BYTES_V3;

    if ((0 == memcmp(magic, MAGIC, MAGIC_BYTES)) ||
        (0 == memcmp(magic, MAGIC_PBKDF2, MAGIC_BYTES)))
        return HEADER_BYTES;

    return 0;
}

/*----------------------------------------------------------------------------*/

typedef struct Cipher {

    EVP_CIPHER_CTX *ctx;
    uint8_t key[KEY_BYTES];
    uint8_t header[HEADER_MAX];
    size_t header_bytes; // of its version
    Derivation *pending; // of its key, unless that is kept: cipher_settle

    // as the header tells, or the constants of its version
    uint32_t iterations; // 0: the secret is the HMAC key (version 1)
    uint8_t *kdf_salt;   // within the header, NULL: none
    size_t chunk_bytes;

} Cipher;

/*----------------------------------------------------------------------------*/

static uint32_t read_be32(const uint8_t *in) {

    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

static void write_be32(uint8_t *out, uint32_t value) {

    for (size_t i = 0; i < 4; i++) out[i] = (uint8_t)(value >> (24 - 8 * i));
}

/*----------------------------------------------------------------------------*/

/* What the header (complete) tells. Nothing of it is authenticated by now: it
 * is as soon as a chunk is, whose AAD it is.
 * @returns false if it names something this version does not have */
static bool cipher_header(Cipher *self) {

    self->header_bytes = header_bytes_of(self->header);
    self->iterations = OV_FORMAT_CRYPT_KDF_ITERATIONS;
    self->kdf_salt = NULL;
    self->chunk_bytes = CHUNK_BYTES;

    if (0 == self->header_bytes) return false;

    if (0 == memcmp(self->header, MAGIC, MAGIC_BYTES)) {
        self->iterations = 0;
        return true;
    }

    if (0 == memcmp(self->header, MAGIC_V3, MAGIC_BYTES)) {
        self->kdf_salt = self->header + MAGIC_BYTES;
        return true;
    }

    if (0 != memcmp(self->header, MAGIC_V4, MAGIC_BYTES)) return true;

    static const uint8_t zero[V4_ITERATIONS_AT - V4_ZERO_AT] = {0};

    self->iterations = read_be32(self->header + V4_ITERATIONS_AT);
    self->kdf_salt = self->header + V4_KDF_SALT_AT;
    self->chunk_bytes = read_be32(self->header + V4_CHUNK_AT);

    return (KDF_PBKDF2_SHA256 == self->header[V4_KDF_AT]) &&
           (0 == memcmp(self->header + V4_ZERO_AT, zero, sizeof(zero))) &&
           (KDF_ITERATIONS_MIN <= self->iterations) &&
           (KDF_ITERATIONS_MAX >= self->iterations) &&
           (CHUNK_BYTES_MIN <= self->chunk_bytes) &&
           (CHUNK_BYTES_MAX >= self->chunk_bytes);
}

/*----------------------------------------------------------------------------*/

typedef struct Writer {

    Cipher cipher;

    uint64_t chunk;  // number of the next one
    uint8_t *buffer; // of a chunk
    uint8_t *sealed; // the same encrypted, with its tag
    size_t used;
    bool started;  // the header is written
    bool failed;   // a write failed: never encrypt again with the same nonce
    bool finished; // the last chunk is written, nothing can follow it

} Writer;

/*----------------------------------------------------------------------------*/

struct ov_format_crypt_reader {

    int fd;
    bool encrypted;
    uint64_t size; // content
    bool complete;

    Cipher cipher;
    uint64_t chunks;

    uint64_t chunk; // within the buffer
    bool cached;
    uint8_t *buffer; // of a chunk
    uint8_t *sealed; // the same encrypted, with its tag
    size_t used;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      CIPHER
 *
 *      ------------------------------------------------------------------------
 */

static bool secret_is_valid(const char *secret) {

    return secret && secret[0] && (INT_MAX > strlen(secret));
}

/*----------------------------------------------------------------------------*/

/* Whether the key is a good one is known now, see master_release */
static void cipher_settle(Cipher *self, bool authenticated) {

    master_release(self->pending, authenticated);
    self->pending = NULL;
}

/*----------------------------------------------------------------------------*/

/* The header is set and known to cipher_header (of a writer: all but the salt
 * of PBKDF2, which is set here) */
static bool cipher_init(Cipher *self, const char *secret, bool writer) {

    uint8_t text[sizeof(KEY_DOMAIN) + SALT_BYTES] = {0};
    unsigned int length = 0;

    if (!secret_is_valid(secret)) {
        errno = 0;
        return false;
    }

    // the salt of the file is the last one of the header
    memcpy(text, KEY_DOMAIN, sizeof(KEY_DOMAIN));
    memcpy(text + sizeof(KEY_DOMAIN),
           self->header + self->header_bytes - SALT_BYTES, SALT_BYTES);

    self->ctx = EVP_CIPHER_CTX_new();
    if (!self->ctx) {
        errno = ENOMEM;
        return false;
    }

    // the first version: HMAC of the secret itself
    const void *hmac_key = secret;
    int hmac_key_length = (int)strlen(secret);

    uint8_t master[KEY_BYTES] = {0};

    if (0 < self->iterations) {

        if (!master_acquire(secret, self->iterations, self->kdf_salt,
                            self->kdf_salt && writer, master,
                            &self->pending)) {
            EVP_CIPHER_CTX_free(self->ctx);
            self->ctx = NULL;
            errno = 0;
            return false;
        }
        hmac_key = master;
        hmac_key_length = KEY_BYTES;
    }

    bool ok = (NULL != HMAC(EVP_sha256(), hmac_key, hmac_key_length, text,
                            sizeof(text), self->key, &length)) &&
              (KEY_BYTES == length);

    ov_arch_explicit_bzero(master, sizeof(master));

    if (!ok)
        errno = 0;

    return ok;
}

/*----------------------------------------------------------------------------*/

static void cipher_clear(Cipher *self) {

    cipher_settle(self, false);
    EVP_CIPHER_CTX_free(self->ctx);
    ov_arch_explicit_bzero(self->key, sizeof(self->key));
    self->ctx = NULL;
}

/*----------------------------------------------------------------------------*/

/* Encrypt or decrypt one chunk.
 * @param last  the last one of the file
 * @param tag   written if encrypt, else compared */
static bool cipher_run(Cipher *self, bool encrypt, uint64_t chunk, bool last,
                       const uint8_t *in, size_t size, uint8_t *out,
                       uint8_t tag[TAG_BYTES]) {

    uint8_t nonce[NONCE_BYTES] = {0};
    uint8_t aad[HEADER_MAX + 1] = {0};
    uint8_t end[EVP_MAX_BLOCK_LENGTH] = {0};
    int length = 0;

    for (size_t i = 0; i < 8; i++)
        nonce[NONCE_BYTES - 1 - i] = (uint8_t)(chunk >> (8 * i));

    memcpy(aad, self->header, self->header_bytes);
    aad[self->header_bytes] = last ? 1 : 0;

    bool ok =
        (1 == EVP_CipherInit_ex(self->ctx, EVP_aes_256_gcm(), NULL, self->key,
                                nonce, encrypt ? 1 : 0)) &&
        (encrypt || (1 == EVP_CIPHER_CTX_ctrl(self->ctx, EVP_CTRL_GCM_SET_TAG,
                                              TAG_BYTES, tag))) &&
        (1 == EVP_CipherUpdate(self->ctx, NULL, &length, aad,
                               (int)(self->header_bytes + 1))) &&
        ((0 == size) ||
         (1 == EVP_CipherUpdate(self->ctx, out, &length, in, (int)size))) &&
        (1 == EVP_CipherFinal_ex(self->ctx, end, &length)) &&
        (!encrypt || (1 == EVP_CIPHER_CTX_ctrl(self->ctx, EVP_CTRL_GCM_GET_TAG,
                                               TAG_BYTES, tag)));

    if (!ok && !encrypt && out && (0 < size))
        ov_arch_explicit_bzero(out, size);

    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      WRITER, a format on top of another one
 *
 *      ------------------------------------------------------------------------
 */

static bool write_all(ov_format *lower, uint8_t *data, size_t size) {

    ov_buffer chunk = {.start = data, .length = size};
    return (ssize_t)size == ov_format_payload_write_chunk(lower, &chunk);
}

/*----------------------------------------------------------------------------*/

static bool write_chunk(Writer *self, ov_format *lower, bool last) {

    uint8_t *sealed = self->sealed;

    if (self->finished) return false;

    if (self->failed || (self->chunk >= (uint64_t)UINT32_MAX)) {
        self->failed = true;
        return false;
    }

    if (!self->started &&
        !write_all(lower, self->cipher.header, self->cipher.header_bytes)) {
        self->failed = true;
        return false;
    }

    self->started = true;

    if (!cipher_run(&self->cipher, true, self->chunk, last, self->buffer,
                    self->used, sealed, sealed + self->used) ||
        !write_all(lower, sealed, self->used + TAG_BYTES)) {
        self->failed = true;
        return false;
    }

    self->chunk++;
    self->used = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

static ssize_t impl_write(ov_format *lower, const ov_buffer *chunk,
                          void *data) {

    Writer *self = data;

    if (!self || self->failed || self->finished || !chunk ||
        (!chunk->start && (0 < chunk->length)))
        return -1;

    for (size_t done = 0; done < chunk->length;) {

        // (a full one is kept, it may be the last one)
        const size_t chunk_bytes = self->cipher.chunk_bytes;
        if ((chunk_bytes == self->used) && !write_chunk(self, lower, false))
            return -1;

        size_t size = chunk->length - done;
        if (size > chunk_bytes - self->used) size = chunk_bytes - self->used;

        memcpy(self->buffer + self->used, chunk->start + done, size);
        self->used += size;
        done += size;
    }

    return (ssize_t)chunk->length;
}

/*----------------------------------------------------------------------------*/

static bool impl_ready(ov_format *lower, void *data) {

    Writer *self = data;
    if (!self || self->failed) return false;

    /* Once only, the format may be readied again: by ov_format_get_memory for
     * each call of it, and by its close. The file is complete then. */
    if (!self->finished) self->finished = write_chunk(self, lower, true);

    return self->finished;
}

/*----------------------------------------------------------------------------*/

static void buffers_free(uint8_t **buffer, uint8_t **sealed,
                         size_t chunk_bytes) {

    if (*buffer) ov_arch_explicit_bzero(*buffer, chunk_bytes);
    free(*buffer);
    free(*sealed);
    *buffer = NULL;
    *sealed = NULL;
}

static bool buffers_create(uint8_t **buffer, uint8_t **sealed,
                           size_t chunk_bytes) {

    *buffer = calloc(1, chunk_bytes);
    *sealed = calloc(1, chunk_bytes + TAG_BYTES);
    if (*buffer && *sealed) return true;

    buffers_free(buffer, sealed, chunk_bytes);
    errno = ENOMEM;
    return false;
}

/*----------------------------------------------------------------------------*/

static void *impl_free(void *data) {

    Writer *self = data;
    if (!self) return NULL;

    cipher_clear(&self->cipher);
    buffers_free(&self->buffer, &self->sealed, self->cipher.chunk_bytes);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void *impl_create(ov_format *lower, void *options) {

    (void)lower;

    Writer *self = calloc(1, sizeof(Writer));
    if (!self) return NULL;

    uint8_t *header = self->cipher.header;
    memcpy(header, g_write_magic, MAGIC_BYTES);

    if (0 == memcmp(header, MAGIC_V4, MAGIC_BYTES)) {
        header[V4_KDF_AT] = KDF_PBKDF2_SHA256;
        write_be32(header + V4_ITERATIONS_AT, g_write_iterations);
        write_be32(header + V4_CHUNK_AT, g_write_chunk_bytes);
        memcpy(header + V4_KEY_ID_AT, g_write_key_id, KEY_ID_BYTES);
    }

    // the salt of the file (of PBKDF2 set by cipher_init)
    if (cipher_header(&self->cipher) &&
        (1 == RAND_bytes(header + self->cipher.header_bytes - SALT_BYTES,
                         SALT_BYTES)) &&
        buffers_create(&self->buffer, &self->sealed,
                       self->cipher.chunk_bytes) &&
        cipher_init(&self->cipher, options, true)) {
        cipher_settle(&self->cipher, true);
        return self;
    }

    return impl_free(self);
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_crypt_writer(ov_format *lower, const char *key) {

    ov_format_handler handler = {.write_chunk = impl_write,
                                 .ready_format = impl_ready,
                                 .create_data = impl_create,
                                 .free_data = impl_free};

    if (!lower || !key || (0 == key[0])) return NULL;

    const int cancel = cancel_disable();
    ov_format *self =
        ov_format_wrap(lower, "format_crypt", &handler, (void *)key);
    cancel_restore(cancel);
    return self;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      READER
 *
 *      ------------------------------------------------------------------------
 */

/* @returns false unless all of it was read */
static bool read_all(int fd, uint64_t offset, uint8_t *out, size_t size) {

    while (0 < size) {

        errno = 0;
        ssize_t bytes = pread(fd, out, size, (off_t)offset);

        if ((0 > bytes) && (EINTR == errno)) continue;
        if (0 >= bytes) return false;

        out += bytes;
        offset += (uint64_t)bytes;
        size -= (size_t)bytes;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

/* Read a chunk into the buffer.
 * Sets *io_err to non-zero errno on pread I/O failure, 0 otherwise. */
static bool load_chunk(ov_format_crypt_reader *self, uint64_t chunk,
                       int *io_err) {

    uint8_t *sealed = self->sealed;
    const size_t chunk_bytes = self->cipher.chunk_bytes;

    if (io_err) *io_err = 0;
    if (self->cached && (chunk == self->chunk)) return true;

    const uint64_t at = chunk * chunk_bytes;
    size_t size = chunk_bytes;
    if (size > self->size - at) size = (size_t)(self->size - at);

    const bool last = self->complete && (chunk + 1 == self->chunks);

    if (!read_all(self->fd,
                  self->cipher.header_bytes + chunk * (chunk_bytes + TAG_BYTES),
                  sealed, size + TAG_BYTES)) {
        const int err = errno;
        self->cached = false;
        if (io_err) *io_err = err;
        errno = err;
        return false;
    }

    if (!cipher_run(&self->cipher, false, chunk, last, sealed, size,
                    self->buffer, sealed + size)) {
        ov_arch_explicit_bzero(self->buffer, chunk_bytes);
        self->cached = false;
        errno = 0;
        return false;
    }

    self->cached = true;
    self->chunk = chunk;
    self->used = size;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Whether a file of this many bytes behind the header may be opened. If not
 * this is told by its size alone, before a key is derived for it: a complete
 * one ends with a full chunk, or one of a tag at least. */
static bool size_is_valid(uint64_t bytes, size_t chunk_bytes, bool recovery) {

    const uint64_t rest = bytes % (chunk_bytes + TAG_BYTES);

    return recovery || ((0 < bytes) && ((0 == rest) || (TAG_BYTES <= rest)));
}

/*----------------------------------------------------------------------------*/

/* Octets of the end of a file each chunk of which is tried, one after the other,
 * to find the last one which is good. Behind that the search is by halves. */
#define SEARCH_BYTES (16U * 1024U * 1024U)

/* The last chunk of a file which was cut is damaged: more than one may be, e.g.
 * of a file whose size was on the disk before its content (a crash of the host
 * leaves octets which are 0, or old ones). Find the last good one.
 *
 * The file has self->chunks full ones, the last one is not good. */
static bool find_last_good(ov_format_crypt_reader *self, int *io_err) {

    uint64_t bad = self->chunks - 1;
    uint64_t good = 0;

    // the first one tells another key from a damaged end
    if ((0 == bad) || !load_chunk(self, 0, io_err)) return false;

    for (uint64_t tries = SEARCH_BYTES / self->cipher.chunk_bytes;
         (0 < tries) && (good + 1 < bad); tries--) {

        if (load_chunk(self, bad - 1, io_err)) {
            good = bad - 1;
        } else if (0 != *io_err) {
            return false;
        } else {
            bad--;
        }
    }

    /* A lot is damaged: a good one whose next one is not is found by few steps
     * among any number of them. It is the last one unless there are good ones
     * within the damaged part, which nobody writes so. */
    while (good + 1 < bad) {

        const uint64_t middle = good + (bad - good) / 2;

        if (load_chunk(self, middle, io_err)) {
            good = middle;
        } else if (0 != *io_err) {
            return false;
        } else {
            bad = middle;
        }
    }

    if (!load_chunk(self, good, io_err)) return false;

    self->chunks = good + 1;
    self->size = self->chunks * self->cipher.chunk_bytes;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Find out where the content ends */
static bool find_end(ov_format_crypt_reader *self, uint64_t bytes,
                     bool recovery) {

    const size_t chunk_bytes = self->cipher.chunk_bytes;
    const size_t sealed_bytes = chunk_bytes + TAG_BYTES;
    const uint64_t rest = bytes % sealed_bytes;
    int io_err = 0;

    self->chunks = bytes / sealed_bytes;
    self->size = self->chunks * chunk_bytes;

    // nothing but the header, or not even a tag behind the last full one:
    // in strict/non-recovery mode refuse unauthenticated header-only files
    if (0 == bytes) {
        errno = 0;
        return recovery;
    }

    if (TAG_BYTES <= rest) {
        self->chunks++;
        self->size += rest - TAG_BYTES;
    }

    if (0 == self->chunks) {
        errno = 0;
        return recovery;
    }

    // the last chunk of a file which is finished
    if ((0 == rest) || (TAG_BYTES <= rest)) {
        self->complete = true;
        if (load_chunk(self, self->chunks - 1, &io_err)) return true;
        if (0 != io_err) {
            errno = io_err;
            return false;
        }
        self->complete = false;
    }

    // in strict/non-recovery mode, refuse any file whose trailing chunk failed
    // GCM authentication or that has truncated/unauthenticated trailing bytes
    if (!recovery) {
        errno = 0;
        return false;
    }

    // one which was cut
    if (0 < rest) {
        self->chunks = bytes / sealed_bytes;
        self->size = self->chunks * chunk_bytes;
    }

    // short file (< 1 full chunk) whose single chunk failed authentication:
    // never accept as empty unless explicitly in crash-recovery mode
    if (0 == self->chunks) {
        errno = 0;
        return recovery;
    }

    // (the key is checked against the last complete chunk)
    if (load_chunk(self, self->chunks - 1, &io_err) ||
        ((0 == io_err) && find_last_good(self, &io_err)))
        return true;

    errno = io_err;
    return false;
}

/*----------------------------------------------------------------------------*/

static ov_format_crypt_reader *reader_open(const char *path, const char *key,
                                           bool require_encrypted,
                                           bool recovery) {

    struct stat st = {0};

    ov_format_crypt_reader *self = calloc(1, sizeof(ov_format_crypt_reader));
    if (!self) return NULL;

    self->fd = path ? open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)
                    : -1;

    if ((-1 == self->fd) || (0 != fstat(self->fd, &st)) ||
        !S_ISREG(st.st_mode))
        goto error;

    self->size = (uint64_t)st.st_size;
    self->complete = true;

    /* Unencrypted legacy files have no OVRECENC magic and are read as plaintext
     * only when require_encrypted is false. Fail closed on read errors, missing
     * magic when required, or a truncated header behind one of the magics
     * (OVRECEN4, OVRECEN3, OVRECEN2, OVRECENC). */
    size_t header_bytes = 0;

    if (MAGIC_BYTES <= st.st_size) {
        if (!read_all(self->fd, 0, self->cipher.header, MAGIC_BYTES))
            goto error;
        header_bytes = header_bytes_of(self->cipher.header);
    }

    /* One of a later version: it was read as plaintext, which is an encrypted
     * content taken for audio */
    if ((0 == header_bytes) && (MAGIC_BYTES <= st.st_size) &&
        (0 == memcmp(self->cipher.header, MAGIC, MAGIC_PREFIX_BYTES))) {
        ov_log_error("format_crypt: %s is encrypted in a version of the format "
                     "which is not known here (0x%02x): a later release of "
                     "openvocs may read it",
                     path, self->cipher.header[MAGIC_PREFIX_BYTES]);
        errno = ENOTSUP;
        goto error;
    }

    if (0 == header_bytes) {
        if (require_encrypted) {
            errno = 0;
            goto error;
        }
        return self;
    }

    // a magic of a header which was cut
    if ((off_t)header_bytes > st.st_size) {
        errno = 0;
        goto error;
    }

    if (!read_all(self->fd, 0, self->cipher.header, header_bytes)) goto error;

    if (!cipher_header(&self->cipher)) {
        ov_log_error("format_crypt: the header of %s names a key derivation or "
                     "a size of the chunks which is not supported here",
                     path);
        errno = ENOTSUP;
        goto error;
    }

    const size_t chunk_bytes = self->cipher.chunk_bytes;
    if (!buffers_create(&self->buffer, &self->sealed, chunk_bytes)) goto error;

    self->encrypted = true;
    self->complete = false;
    errno = 0;

    const uint64_t bytes = (uint64_t)st.st_size - header_bytes;

    if (secret_is_valid(key) && size_is_valid(bytes, chunk_bytes, recovery)) {

        // nothing which could be authenticated: empty, without a key
        if (TAG_BYTES > bytes) {
            self->size = 0;
            return self;
        }

        const bool ok = cipher_init(&self->cipher, key, false) &&
                        find_end(self, bytes, recovery);

        // (a chunk is loaded: it was authenticated)
        const int saved = errno;
        cipher_settle(&self->cipher, ok && self->cached);
        errno = saved;

        const uint64_t full = bytes / (chunk_bytes + TAG_BYTES);
        if (ok && !self->complete && (self->chunks < full))
            ov_log_warning("format_crypt: the end of %s is damaged, %" PRIu64
                           " of %" PRIu64 " octets of its content are read",
                           path, self->size, full * chunk_bytes);

        if (ok) return self;
    }

    const int err = errno;

    // which key it was written with, if its header tells
    char id[2 * KEY_ID_BYTES + 1] = "none";
    if (HEADER_BYTES_V4 == header_bytes) {
        for (size_t i = 0; i < KEY_ID_BYTES; i++)
            snprintf(id + 2 * i, 3, "%02x",
                     self->cipher.header[V4_KEY_ID_AT + i]);
    }

    ov_log_error("format_crypt: %s cannot be decrypted, it was changed or the "
                 "key is another one (key id of the file: %s)",
                 path, id);
    errno = err;

error:;
    const int saved = errno;
    ov_format_crypt_reader_free(self);
    errno = saved;
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_format_crypt_reader *ov_format_crypt_reader_open_strict(
    const char *path, const char *key, bool require_encrypted, bool recovery) {

    const int cancel = cancel_disable();
    ov_format_crypt_reader *self =
        reader_open(path, key, require_encrypted, recovery);
    cancel_restore(cancel);
    return self;
}

/*----------------------------------------------------------------------------*/

ov_format_crypt_reader *ov_format_crypt_reader_open(const char *path,
                                                    const char *key) {

    return ov_format_crypt_reader_open_strict(path, key, false, true);
}

/*----------------------------------------------------------------------------*/

ov_format_crypt_reader *ov_format_crypt_reader_free(
    ov_format_crypt_reader *self) {

    if (!self) return NULL;

    if (-1 != self->fd) close(self->fd);
    cipher_clear(&self->cipher);
    buffers_free(&self->buffer, &self->sealed, self->cipher.chunk_bytes);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

uint64_t ov_format_crypt_reader_size(const ov_format_crypt_reader *self) {

    return self ? self->size : 0;
}

/*----------------------------------------------------------------------------*/

bool ov_format_crypt_reader_is_complete(const ov_format_crypt_reader *self) {

    return self && self->complete;
}

/*----------------------------------------------------------------------------*/

bool ov_format_crypt_reader_is_encrypted(const ov_format_crypt_reader *self) {

    return self && self->encrypted;
}

/*----------------------------------------------------------------------------*/

ssize_t ov_format_crypt_reader_read(ov_format_crypt_reader *self,
                                    uint64_t offset, uint8_t *buffer,
                                    size_t size) {

    if (!self || !buffer || (SSIZE_MAX < size)) return -1;

    if (offset >= self->size) return 0;
    if (size > self->size - offset) size = (size_t)(self->size - offset);

    if (!self->encrypted)
        return read_all(self->fd, offset, buffer, size) ? (ssize_t)size : -1;

    for (size_t done = 0; done < size;) {

        const size_t chunk_bytes = self->cipher.chunk_bytes;
        const size_t from = (size_t)((offset + done) % chunk_bytes);

        if (!load_chunk(self, (offset + done) / chunk_bytes, NULL)) return -1;

        size_t bytes = self->used - from;
        if (bytes > size - done) bytes = size - done;

        memcpy(buffer + done, self->buffer + from, bytes);
        done += bytes;
    }

    return (ssize_t)size;
}
