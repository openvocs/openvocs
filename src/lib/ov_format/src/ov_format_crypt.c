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
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAGIC_BYTES 8
#define SALT_BYTES 24
#define HEADER_BYTES (MAGIC_BYTES + SALT_BYTES)

#define CHUNK_BYTES 1024
#define TAG_BYTES 16
#define SEALED_BYTES (CHUNK_BYTES + TAG_BYTES)

#define KEY_BYTES 32
#define NONCE_BYTES 12

/* Separate domain from ov_worm, which may share the same secret */
#define KEY_DOMAIN "openvocs recording"

/* Bytes, no string: there is no closing 0 within the file */
static const uint8_t MAGIC[MAGIC_BYTES] = {'O', 'V', 'R', 'E',
                                           'C', 'E', 'N', 'C'};

/* Files written since: the key is derived from the secret with PBKDF2, as
 * the secret may be a password. Of the first ones by HMAC only, which makes
 * guessing it cheap. Those are read still. */
static const uint8_t MAGIC_PBKDF2[MAGIC_BYTES] = {'O', 'V', 'R', 'E',
                                                  'C', 'E', 'N', '2'};

#define KDF_ITERATIONS 600000

/* Who wrote it, for tests of files of the first version */
static const uint8_t *g_write_magic = MAGIC_PBKDF2;

/*----------------------------------------------------------------------------*/

/* PBKDF2 is slow on purpose: it is run once for each secret, not for each
 * file. A file has its own key by its salt (see cipher_init). */

#define MASTER_CACHE 4

typedef struct Master {

    bool used;
    uint8_t secret[KEY_BYTES]; // SHA-256 of it, not the secret itself
    uint8_t key[KEY_BYTES];

} Master;

static pthread_mutex_t g_master_lock = PTHREAD_MUTEX_INITIALIZER;
static Master g_master[MASTER_CACHE];
static size_t g_master_next = 0;

static void master_cache_teardown(void) {

    pthread_mutex_lock(&g_master_lock);
    ov_arch_explicit_bzero(g_master, sizeof(g_master));
    g_master_next = 0;
    pthread_mutex_unlock(&g_master_lock);
}

/* With each entry: ov_teardown forgets what it ran, a key derived after it
 * is wiped by the next one. A second register of it is no second entry. */
static void master_cache_register_teardown(void) {

    ov_teardown_register(master_cache_teardown, "ov_format_crypt_master_cache");
}

static bool master_key(const char *secret, uint8_t key[KEY_BYTES]) {

    uint8_t id[KEY_BYTES] = {0};
    uint8_t derived[KEY_BYTES] = {0};
    unsigned int length = 0;
    bool ok = false;

    if (1 != EVP_Digest(secret, strlen(secret), id, &length, EVP_sha256(),
                        NULL))
        return false;

    pthread_mutex_lock(&g_master_lock);

    for (size_t i = 0; i < MASTER_CACHE; i++) {
        if (g_master[i].used &&
            (0 == CRYPTO_memcmp(g_master[i].secret, id, KEY_BYTES))) {
            memcpy(key, g_master[i].key, KEY_BYTES);
            ok = true;
            break;
        }
    }

    pthread_mutex_unlock(&g_master_lock);

    if (ok) goto done;

    /* Run expensive PBKDF2 outside g_master_lock so other threads do not stall */
    if (1 != PKCS5_PBKDF2_HMAC(secret, (int)strlen(secret),
                               (const unsigned char *)KEY_DOMAIN,
                               (int)sizeof(KEY_DOMAIN), KDF_ITERATIONS,
                               EVP_sha256(), KEY_BYTES, derived))
        goto done;

    pthread_mutex_lock(&g_master_lock);

    bool present = false;
    for (size_t i = 0; i < MASTER_CACHE; i++) {
        if (g_master[i].used &&
            (0 == CRYPTO_memcmp(g_master[i].secret, id, KEY_BYTES))) {
            present = true;
            break;
        }
    }

    if (!present) {
        Master *m = &g_master[g_master_next];
        g_master_next = (g_master_next + 1) % MASTER_CACHE;
        m->used = true;
        memcpy(m->secret, id, KEY_BYTES);
        memcpy(m->key, derived, KEY_BYTES);
        master_cache_register_teardown();
    }

    pthread_mutex_unlock(&g_master_lock);

    memcpy(key, derived, KEY_BYTES);
    ok = true;

done:
    ov_arch_explicit_bzero(derived, sizeof(derived));
    ov_arch_explicit_bzero(id, sizeof(id));
    return ok;
}

static bool is_magic(const uint8_t *header) {

    return (0 == memcmp(header, MAGIC, MAGIC_BYTES)) ||
           (0 == memcmp(header, MAGIC_PBKDF2, MAGIC_BYTES));
}

/*----------------------------------------------------------------------------*/

typedef struct Cipher {

    EVP_CIPHER_CTX *ctx;
    uint8_t key[KEY_BYTES];
    uint8_t header[HEADER_BYTES];

} Cipher;

/*----------------------------------------------------------------------------*/

typedef struct Writer {

    Cipher cipher;

    uint64_t chunk; // number of the next one
    uint8_t buffer[CHUNK_BYTES];
    size_t used;
    bool started; // the header is written
    bool failed;  // a write failed: never encrypt again with the same nonce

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
    uint8_t buffer[CHUNK_BYTES];
    size_t used;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      CIPHER
 *
 *      ------------------------------------------------------------------------
 */

/* The header is set */
static bool cipher_init(Cipher *self, const char *secret) {

    uint8_t text[sizeof(KEY_DOMAIN) + SALT_BYTES] = {0};
    unsigned int length = 0;

    if (!secret || !secret[0] || (INT_MAX <= strlen(secret))) {
        errno = 0;
        return false;
    }

    memcpy(text, KEY_DOMAIN, sizeof(KEY_DOMAIN));
    memcpy(text + sizeof(KEY_DOMAIN), self->header + MAGIC_BYTES, SALT_BYTES);

    self->ctx = EVP_CIPHER_CTX_new();
    if (!self->ctx) {
        errno = ENOMEM;
        return false;
    }

    // the first version: HMAC of the secret itself
    const void *hmac_key = secret;
    int hmac_key_length = (int)strlen(secret);

    uint8_t master[KEY_BYTES] = {0};

    if (0 == memcmp(self->header, MAGIC_PBKDF2, MAGIC_BYTES)) {
        if (!master_key(secret, master)) {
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
    uint8_t aad[HEADER_BYTES + 1] = {0};
    uint8_t end[EVP_MAX_BLOCK_LENGTH] = {0};
    int length = 0;

    for (size_t i = 0; i < 8; i++)
        nonce[NONCE_BYTES - 1 - i] = (uint8_t)(chunk >> (8 * i));

    memcpy(aad, self->header, HEADER_BYTES);
    aad[HEADER_BYTES] = last ? 1 : 0;

    bool ok =
        (1 == EVP_CipherInit_ex(self->ctx, EVP_aes_256_gcm(), NULL, self->key,
                                nonce, encrypt ? 1 : 0)) &&
        (encrypt || (1 == EVP_CIPHER_CTX_ctrl(self->ctx, EVP_CTRL_GCM_SET_TAG,
                                              TAG_BYTES, tag))) &&
        (1 == EVP_CipherUpdate(self->ctx, NULL, &length, aad,
                               (int)sizeof(aad))) &&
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

    uint8_t sealed[SEALED_BYTES] = {0};

    if (self->failed || (self->chunk >= (uint64_t)UINT32_MAX)) {
        self->failed = true;
        return false;
    }

    if (!self->started &&
        !write_all(lower, self->cipher.header, HEADER_BYTES)) {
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

    if (!self || self->failed || !chunk ||
        (!chunk->start && (0 < chunk->length)))
        return -1;

    for (size_t done = 0; done < chunk->length;) {

        // (a full one is kept, it may be the last one)
        if ((CHUNK_BYTES == self->used) && !write_chunk(self, lower, false))
            return -1;

        size_t size = chunk->length - done;
        if (size > CHUNK_BYTES - self->used) size = CHUNK_BYTES - self->used;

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

    bool ok = write_chunk(self, lower, true);
    self->failed = true;
    return ok;
}

/*----------------------------------------------------------------------------*/

static void *impl_create(ov_format *lower, void *options) {

    (void)lower;

    Writer *self = calloc(1, sizeof(Writer));
    if (!self) return NULL;

    memcpy(self->cipher.header, g_write_magic, MAGIC_BYTES);

    if ((1 == RAND_bytes(self->cipher.header + MAGIC_BYTES, SALT_BYTES)) &&
        cipher_init(&self->cipher, options))
        return self;

    cipher_clear(&self->cipher);
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static void *impl_free(void *data) {

    Writer *self = data;
    if (!self) return NULL;

    cipher_clear(&self->cipher);
    ov_arch_explicit_bzero(self->buffer, sizeof(self->buffer));
    free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_format *ov_format_crypt_writer(ov_format *lower, const char *key) {

    ov_format_handler handler = {.write_chunk = impl_write,
                                 .ready_format = impl_ready,
                                 .create_data = impl_create,
                                 .free_data = impl_free};

    if (!lower || !key || (0 == key[0])) return NULL;
    return ov_format_wrap(lower, "format_crypt", &handler, (void *)key);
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

    uint8_t sealed[SEALED_BYTES] = {0};

    if (io_err) *io_err = 0;
    if (self->cached && (chunk == self->chunk)) return true;

    const uint64_t at = chunk * CHUNK_BYTES;
    size_t size = CHUNK_BYTES;
    if (size > self->size - at) size = (size_t)(self->size - at);

    const bool last = self->complete && (chunk + 1 == self->chunks);

    if (!read_all(self->fd, HEADER_BYTES + chunk * SEALED_BYTES, sealed,
                  size + TAG_BYTES)) {
        const int err = errno;
        self->cached = false;
        if (io_err) *io_err = err;
        errno = err;
        return false;
    }

    if (!cipher_run(&self->cipher, false, chunk, last, sealed, size,
                    self->buffer, sealed + size)) {
        ov_arch_explicit_bzero(self->buffer, sizeof(self->buffer));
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

/* Find out where the content ends */
static bool find_end(ov_format_crypt_reader *self, uint64_t bytes,
                     bool recovery) {

    const uint64_t rest = bytes % SEALED_BYTES;
    int io_err = 0;

    self->chunks = bytes / SEALED_BYTES;
    self->size = self->chunks * CHUNK_BYTES;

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
        self->chunks = bytes / SEALED_BYTES;
        self->size = self->chunks * CHUNK_BYTES;
    }

    // short file (< 1 full chunk) whose single chunk failed authentication:
    // never accept as empty unless explicitly in crash-recovery mode
    if (0 == self->chunks) {
        errno = 0;
        return recovery;
    }

    // (the key is checked against the last complete chunk)
    if (!load_chunk(self, self->chunks - 1, &io_err)) {
        if (0 != io_err) errno = io_err;
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

ov_format_crypt_reader *ov_format_crypt_reader_open_strict(
    const char *path, const char *key, bool require_encrypted, bool recovery) {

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
     * magic when required, or a truncated OVRECENC header. */
    if (HEADER_BYTES > st.st_size) {
        if (require_encrypted) {
            errno = 0;
            goto error;
        }
        if (MAGIC_BYTES <= st.st_size) {
            if (!read_all(self->fd, 0, self->cipher.header, MAGIC_BYTES))
                goto error;
            if (is_magic(self->cipher.header)) {
                errno = 0;
                goto error;
            }
        }
        return self;
    }

    if (!read_all(self->fd, 0, self->cipher.header, HEADER_BYTES)) goto error;

    if (!is_magic(self->cipher.header)) {
        if (require_encrypted) {
            errno = 0;
            goto error;
        }
        return self;
    }

    self->encrypted = true;
    self->complete = false;
    errno = 0;

    if (cipher_init(&self->cipher, key) &&
        find_end(self, (uint64_t)st.st_size - HEADER_BYTES, recovery))
        return self;

    const int err = errno;
    ov_log_error("format_crypt: %s cannot be decrypted, it was changed or the "
                 "key is another one",
                 path);
    errno = err;

error:;
    const int saved = errno;
    ov_format_crypt_reader_free(self);
    errno = saved;
    return NULL;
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
    ov_arch_explicit_bzero(self->buffer, sizeof(self->buffer));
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

        const size_t from = (size_t)((offset + done) % CHUNK_BYTES);

        if (!load_chunk(self, (offset + done) / CHUNK_BYTES, NULL)) return -1;

        size_t bytes = self->used - from;
        if (bytes > size - done) bytes = size - done;

        memcpy(buffer + done, self->buffer + from, bytes);
        done += bytes;
    }

    return (ssize_t)size;
}
