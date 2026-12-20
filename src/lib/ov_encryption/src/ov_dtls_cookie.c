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
        @file           ov_dtls_cookie.c

        Canonical thread-safe, peer-bound HMAC-SHA256 DTLS cookie store
        (RFC 6347 §4.2.1).

        ------------------------------------------------------------------------
*/
#include "../include/ov_dtls_cookie.h"
#include "../include/ov_hash.h"
#include "../include/ov_hmac.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/crypto.h>

#include <ov_base/ov_data_function.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_utils.h>

#define OV_DTLS_COOKIE_MAGIC_BYTES 0xcc01
#define OV_DTLS_COOKIE_LOCK_TIMEOUT_USEC 100000
#define GEN_SECRET_OCTETS 32

typedef enum {
    COOKIE_MODE_NONE = 0,
    COOKIE_MODE_BANKS = 1,
    COOKIE_MODE_GENERATIONS = 2,
} cookie_mode;

typedef struct {
    size_t quantity;
    size_t length;
    uint8_t *bytes;
} key_bank;

struct ov_dtls_cookie_store {

    _Atomic uint16_t magic_bytes;
    _Atomic uint32_t refcount;
    ov_thread_lock lock;
    cookie_mode mode;

    /* Bank-rotation state (ov_dtls, ov_ice_proxy) */
    key_bank current;
    key_bank previous;

    /* Generation-rotation state (ov_ice) */
    size_t gen_count;
    size_t gen_cookie_octets;
    uint8_t gen_secret[OV_DTLS_COOKIE_GENERATIONS_MAX][GEN_SECRET_OCTETS];
};

struct cookie_peer {
    char host[OV_HOST_NAME_MAX];
    uint16_t port;
};

static pthread_once_t g_index_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_store_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_peer_index = -1;
static int g_store_index = -1;
static int g_returned_index = -1;

/* the value of the ex_data of an SSL a cookie was returned to: not freed */
static char g_returned = 1;

static void bank_clear(key_bank *bank);
static void generations_clear(ov_dtls_cookie_store *self);

static void store_release(ov_dtls_cookie_store *self) {

    if (!self)
        return;

    if (1 == atomic_fetch_sub(&self->refcount, 1)) {
        bank_clear(&self->current);
        bank_clear(&self->previous);
        generations_clear(self);
        ov_thread_lock_clear(&self->lock);
        free(self);
    }
}

/*----------------------------------------------------------------------------*/

static void free_peer(void *parent, void *ptr, CRYPTO_EX_DATA *ad, int idx,
                      long argl, void *argp) {

    UNUSED(parent);
    UNUSED(ad);
    UNUSED(idx);
    UNUSED(argl);
    UNUSED(argp);

    free(ptr);
}

static void free_store_ex_data(void *parent, void *ptr, CRYPTO_EX_DATA *ad,
                               int idx, long argl, void *argp) {

    UNUSED(parent);
    UNUSED(ad);
    UNUSED(idx);
    UNUSED(argl);
    UNUSED(argp);

    store_release((ov_dtls_cookie_store *)ptr);
}

static void create_indices(void) {

    g_peer_index = SSL_get_ex_new_index(0, NULL, NULL, NULL, free_peer);
    g_store_index =
        SSL_CTX_get_ex_new_index(0, NULL, NULL, NULL, free_store_ex_data);
    g_returned_index = SSL_get_ex_new_index(0, NULL, NULL, NULL, NULL);
}

/*----------------------------------------------------------------------------*/

static void bank_clear(key_bank *bank) {

    if (!bank)
        return;

    if (bank->bytes) {
        OPENSSL_cleanse(bank->bytes, bank->quantity * bank->length);
        free(bank->bytes);
    }

    *bank = (key_bank){0};
}

static void generations_clear(ov_dtls_cookie_store *self) {

    if (!self)
        return;

    OPENSSL_cleanse(self->gen_secret, sizeof(self->gen_secret));
    self->gen_count = 0;
    self->gen_cookie_octets = 0;
}

/*----------------------------------------------------------------------------*/

ov_dtls_cookie_store *ov_dtls_cookie_store_create(void) {

    ov_dtls_cookie_store *store = calloc(1, sizeof(ov_dtls_cookie_store));
    if (!store)
        return NULL;

    store->magic_bytes = OV_DTLS_COOKIE_MAGIC_BYTES;
    atomic_init(&store->refcount, 1);

    if (!ov_thread_lock_init(&store->lock, OV_DTLS_COOKIE_LOCK_TIMEOUT_USEC)) {
        free(store);
        return NULL;
    }

    return store;
}

/*----------------------------------------------------------------------------*/

ov_dtls_cookie_store *ov_dtls_cookie_store_free(ov_dtls_cookie_store *self) {

    if (!self)
        return NULL;

    pthread_mutex_lock(&g_store_lock);
    if (OV_DTLS_COOKIE_MAGIC_BYTES != atomic_load(&self->magic_bytes)) {
        pthread_mutex_unlock(&g_store_lock);
        return self;
    }
    atomic_store(&self->magic_bytes, 0);
    pthread_mutex_unlock(&g_store_lock);

    store_release(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_store_initialize(ov_dtls_cookie_store *self,
                                     size_t quantity, size_t length) {

    key_bank keys = {0};

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes) ||
        (quantity < 1) || (quantity > OV_DTLS_COOKIE_KEYS_MAX) ||
        (length < OV_DTLS_COOKIE_KEY_MIN_LENGTH) ||
        (length > DTLS1_COOKIE_LENGTH))
        goto error;

    keys.quantity = quantity;
    keys.length = length;
    keys.bytes = calloc(quantity, length);
    if (!keys.bytes)
        goto error;

    if (!ov_random_bytes_with_zeros(keys.bytes, quantity * length))
        goto error;

    if (!ov_thread_lock_lock(&self->lock))
        goto error;

    generations_clear(self);
    bank_clear(&self->previous);
    self->previous = self->current;
    self->current = keys;
    self->mode = COOKIE_MODE_BANKS;

    ov_thread_lock_unlock(&self->lock);
    return true;

error:
    bank_clear(&keys);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_store_rotate(ov_dtls_cookie_store *self,
                                 size_t max_generations, size_t cookie_octets) {

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes) ||
        (max_generations < 1) || (cookie_octets < 2))
        return false;

    if (max_generations > OV_DTLS_COOKIE_GENERATIONS_MAX)
        max_generations = OV_DTLS_COOKIE_GENERATIONS_MAX;

    if (cookie_octets < OV_DTLS_COOKIE_OCTETS_MIN)
        cookie_octets = OV_DTLS_COOKIE_OCTETS_MIN;
    if (cookie_octets > OV_DTLS_COOKIE_OCTETS_MAX)
        cookie_octets = OV_DTLS_COOKIE_OCTETS_MAX;

    uint8_t secret[GEN_SECRET_OCTETS] = {0};
    if (!ov_random_bytes_with_zeros(secret, sizeof(secret)))
        return false;

    if (!ov_thread_lock_lock(&self->lock)) {
        OPENSSL_cleanse(secret, sizeof(secret));
        return false;
    }

    bank_clear(&self->current);
    bank_clear(&self->previous);

    if (self->gen_count < max_generations)
        self->gen_count++;
    if (self->gen_count > max_generations) {
        OPENSSL_cleanse(
            self->gen_secret[max_generations],
            (self->gen_count - max_generations) * GEN_SECRET_OCTETS);
        self->gen_count = max_generations;
    }

    if (self->gen_count > 1) {
        memmove(self->gen_secret[1], self->gen_secret[0],
                (self->gen_count - 1) * GEN_SECRET_OCTETS);
    }

    memcpy(self->gen_secret[0], secret, GEN_SECRET_OCTETS);
    OPENSSL_cleanse(secret, sizeof(secret));

    self->gen_cookie_octets = cookie_octets;
    self->mode = COOKIE_MODE_GENERATIONS;

    ov_thread_lock_unlock(&self->lock);
    return true;
}

/*----------------------------------------------------------------------------*/

size_t ov_dtls_cookie_store_key_count(const ov_dtls_cookie_store *self) {

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes))
        return 0;

    ov_dtls_cookie_store *mut = (ov_dtls_cookie_store *)self;
    if (!ov_thread_lock_lock(&mut->lock))
        return 0;

    size_t count = (COOKIE_MODE_GENERATIONS == self->mode)
                       ? self->gen_count
                       : self->current.quantity;

    ov_thread_lock_unlock(&mut->lock);
    return count;
}

size_t ov_dtls_cookie_store_previous_key_count(
    const ov_dtls_cookie_store *self) {

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes))
        return 0;

    ov_dtls_cookie_store *mut = (ov_dtls_cookie_store *)self;
    if (!ov_thread_lock_lock(&mut->lock))
        return 0;

    size_t count =
        (COOKIE_MODE_BANKS == self->mode) ? self->previous.quantity : 0;

    ov_thread_lock_unlock(&mut->lock);
    return count;
}

size_t ov_dtls_cookie_store_key_length(const ov_dtls_cookie_store *self) {

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes))
        return 0;

    ov_dtls_cookie_store *mut = (ov_dtls_cookie_store *)self;
    if (!ov_thread_lock_lock(&mut->lock))
        return 0;

    size_t len = (COOKIE_MODE_GENERATIONS == self->mode)
                     ? GEN_SECRET_OCTETS
                     : self->current.length;

    ov_thread_lock_unlock(&mut->lock);
    return len;
}

size_t ov_dtls_cookie_store_cookie_length(const ov_dtls_cookie_store *self) {

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes))
        return 0;

    ov_dtls_cookie_store *mut = (ov_dtls_cookie_store *)self;
    if (!ov_thread_lock_lock(&mut->lock))
        return 0;

    size_t len = 0;
    if (COOKIE_MODE_GENERATIONS == self->mode)
        len = self->gen_cookie_octets;
    else if (COOKIE_MODE_BANKS == self->mode && self->current.quantity > 0)
        len = OV_SHA256_SIZE;

    ov_thread_lock_unlock(&mut->lock);
    return len;
}

/*----------------------------------------------------------------------------*/

static bool hmac_peer(const char *host, uint16_t port, const uint8_t *key,
                      size_t key_len, uint8_t *out, size_t out_len) {

    if (!host || (0 == host[0]) || !key || (0 == key_len) || !out ||
        (0 == out_len) || (out_len > OV_SHA256_SIZE))
        return false;

    char address[OV_HOST_NAME_MAX + 16] = {0};
    int len = snprintf(address, sizeof(address), "%s:%" PRIu16, host, port);
    if ((len < 1) || ((size_t)len >= sizeof(address)))
        return false;

    uint8_t mac[OV_SHA256_SIZE] = {0};
    size_t mac_len = sizeof(mac);

    if (!ov_hmac(OV_HASH_SHA256, (const uint8_t *)address, (size_t)len, key,
                 key_len, mac, &mac_len) ||
        (OV_SHA256_SIZE != mac_len)) {
        OPENSSL_cleanse(mac, sizeof(mac));
        return false;
    }

    memcpy(out, mac, out_len);
    OPENSSL_cleanse(mac, sizeof(mac));
    return true;
}

static bool hmac_peer_indexed(const char *host, uint16_t port, uint16_t idx,
                              const uint8_t *key, size_t key_len, uint8_t *out,
                              size_t out_len) {

    if (!host || (0 == host[0]) || !key || (0 == key_len) || !out ||
        (0 == out_len) || (out_len > OV_SHA256_SIZE))
        return false;

    char address[OV_HOST_NAME_MAX + 24] = {0};
    int len = snprintf(address, sizeof(address), "%s:%" PRIu16 ":%" PRIu16,
                       host, port, idx);
    if ((len < 1) || ((size_t)len >= sizeof(address)))
        return false;

    uint8_t mac[OV_SHA256_SIZE] = {0};
    size_t mac_len = sizeof(mac);

    if (!ov_hmac(OV_HASH_SHA256, (const uint8_t *)address, (size_t)len, key,
                 key_len, mac, &mac_len) ||
        (OV_SHA256_SIZE != mac_len)) {
        OPENSSL_cleanse(mac, sizeof(mac));
        return false;
    }

    memcpy(out, mac, out_len);
    OPENSSL_cleanse(mac, sizeof(mac));
    return true;
}

static bool check_bank(const uint8_t *cookie, size_t cookie_len,
                       const key_bank *bank, const char *host, uint16_t port) {

    if (!bank || (0 == bank->quantity) || !bank->bytes ||
        (OV_SHA256_SIZE != cookie_len))
        return false;

    uint16_t idx = (uint16_t)(((uint16_t)cookie[0] << 8) | cookie[1]);
    if (idx >= bank->quantity)
        return false;

    uint8_t expect[OV_SHA256_SIZE - 2] = {0};
    bool valid = false;

    if (hmac_peer_indexed(host, port, idx, bank->bytes + idx * bank->length,
                          bank->length, expect, sizeof(expect))) {
        if (0 == CRYPTO_memcmp(expect, cookie + 2, sizeof(expect)))
            valid = true;
    }

    OPENSSL_cleanse(expect, sizeof(expect));
    return valid;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_store_generate_for_peer(ov_dtls_cookie_store *self,
                                            const char *host, uint16_t port,
                                            unsigned char *cookie,
                                            unsigned int *cookie_len) {

    bool done = false;

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes) || !host ||
        (0 == host[0]) || !cookie || !cookie_len)
        return false;

    if (!ov_thread_lock_lock(&self->lock))
        return false;

    if (COOKIE_MODE_BANKS == self->mode && self->current.quantity > 0) {

        uint64_t idx = (self->current.quantity > 1)
                           ? ov_random_range(0, self->current.quantity - 1)
                           : 0;
        if (idx >= self->current.quantity)
            idx = 0;

        uint16_t key_idx = (uint16_t)idx;
        cookie[0] = (uint8_t)(key_idx >> 8);
        cookie[1] = (uint8_t)(key_idx & 0xff);

        if (hmac_peer_indexed(host, port, key_idx,
                              self->current.bytes + idx * self->current.length,
                              self->current.length, cookie + 2,
                              OV_SHA256_SIZE - 2)) {
            *cookie_len = OV_SHA256_SIZE;
            done = true;
        }

    } else if (COOKIE_MODE_GENERATIONS == self->mode && self->gen_count > 0) {

        if (hmac_peer(host, port, self->gen_secret[0], GEN_SECRET_OCTETS,
                      cookie, self->gen_cookie_octets)) {
            *cookie_len = (unsigned int)self->gen_cookie_octets;
            done = true;
        }
    }

    ov_thread_lock_unlock(&self->lock);
    return done;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_store_verify_for_peer(ov_dtls_cookie_store *self,
                                          const char *host, uint16_t port,
                                          const unsigned char *cookie,
                                          unsigned int cookie_len) {

    bool valid = false;

    if (!self || (OV_DTLS_COOKIE_MAGIC_BYTES != self->magic_bytes) || !host ||
        (0 == host[0]) || !cookie || (0 == cookie_len))
        return false;

    if (!ov_thread_lock_lock(&self->lock))
        return false;

    if (COOKIE_MODE_BANKS == self->mode) {

        bool cur = check_bank(cookie, cookie_len, &self->current, host, port);
        bool prev = check_bank(cookie, cookie_len, &self->previous, host, port);
        valid = cur || prev;

    } else if (COOKIE_MODE_GENERATIONS == self->mode && self->gen_count > 0 &&
               cookie_len == self->gen_cookie_octets) {

        uint8_t expect[OV_DTLS_COOKIE_OCTETS_MAX] = {0};

        /* Each generation is tried, a match is kept: a generation whose
         * HMAC fails is one the cookie is not of. */
        for (size_t i = 0; i < self->gen_count; i++) {
            if (!hmac_peer(host, port, self->gen_secret[i], GEN_SECRET_OCTETS,
                           expect, self->gen_cookie_octets))
                continue;
            if (0 == CRYPTO_memcmp(expect, cookie, cookie_len))
                valid = true;
        }
        OPENSSL_cleanse(expect, sizeof(expect));
    }

    ov_thread_lock_unlock(&self->lock);
    return valid;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_store_attach(ov_dtls_cookie_store *self, SSL_CTX *ctx) {

    if (!ctx)
        return false;

    pthread_once(&g_index_once, create_indices);
    if (g_store_index < 0)
        return false;

    pthread_mutex_lock(&g_store_lock);
    if (self &&
        (OV_DTLS_COOKIE_MAGIC_BYTES != atomic_load(&self->magic_bytes))) {
        pthread_mutex_unlock(&g_store_lock);
        return false;
    }
    ov_dtls_cookie_store *old = SSL_CTX_get_ex_data(ctx, g_store_index);
    if (self)
        atomic_fetch_add(&self->refcount, 1);

    int ok = SSL_CTX_set_ex_data(ctx, g_store_index, self);
    if (1 != ok) {
        if (self)
            atomic_fetch_sub(&self->refcount, 1);
        pthread_mutex_unlock(&g_store_lock);
        return false;
    }
    pthread_mutex_unlock(&g_store_lock);

    if (old)
        store_release(old);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_set_peer(SSL *ssl, const ov_socket_data *peer) {

    if (!ssl || !peer || (0 == peer->host[0]))
        return false;

    pthread_once(&g_index_once, create_indices);
    if (g_peer_index < 0)
        return false;

    struct cookie_peer *data = SSL_get_ex_data(ssl, g_peer_index);
    if (!data) {
        data = calloc(1, sizeof(struct cookie_peer));
        if (!data)
            return false;

        if (1 != SSL_set_ex_data(ssl, g_peer_index, data)) {
            free(data);
            return false;
        }
    }

    memset(data->host, 0, sizeof(data->host));
    snprintf(data->host, sizeof(data->host), "%s", peer->host);
    data->port = peer->port;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_mark_returned(SSL *ssl) {

    pthread_once(&g_index_once, create_indices);
    if (!ssl || (g_returned_index < 0))
        return false;

    return 1 == SSL_set_ex_data(ssl, g_returned_index, &g_returned);
}

/*----------------------------------------------------------------------------*/

bool ov_dtls_cookie_is_returned(const SSL *ssl) {

    pthread_once(&g_index_once, create_indices);
    if (!ssl || (g_returned_index < 0))
        return false;

    return &g_returned == SSL_get_ex_data(ssl, g_returned_index);
}

/*----------------------------------------------------------------------------*/

static const struct cookie_peer *get_peer(SSL *ssl) {

    pthread_once(&g_index_once, create_indices);
    if (!ssl || (g_peer_index < 0))
        return NULL;

    return SSL_get_ex_data(ssl, g_peer_index);
}

static ov_dtls_cookie_store *get_store_retained(SSL *ssl) {

    pthread_once(&g_index_once, create_indices);
    if (!ssl || (g_store_index < 0))
        return NULL;

    SSL_CTX *ctx = SSL_get_SSL_CTX(ssl);
    if (!ctx)
        return NULL;

    pthread_mutex_lock(&g_store_lock);
    ov_dtls_cookie_store *store = SSL_CTX_get_ex_data(ctx, g_store_index);
    if (!store || (OV_DTLS_COOKIE_MAGIC_BYTES != store->magic_bytes)) {
        pthread_mutex_unlock(&g_store_lock);
        return NULL;
    }
    atomic_fetch_add(&store->refcount, 1);
    pthread_mutex_unlock(&g_store_lock);

    return store;
}

/*----------------------------------------------------------------------------*/

int ov_dtls_cookie_generate(SSL *ssl, unsigned char *cookie,
                            unsigned int *cookie_len) {

    const struct cookie_peer *peer = get_peer(ssl);
    ov_dtls_cookie_store *store = get_store_retained(ssl);

    if (!peer || !store) {
        store_release(store);
        return 0;
    }

    int res = ov_dtls_cookie_store_generate_for_peer(
                  store, peer->host, peer->port, cookie, cookie_len)
                  ? 1
                  : 0;
    store_release(store);
    return res;
}

/*----------------------------------------------------------------------------*/

int ov_dtls_cookie_verify(SSL *ssl, const unsigned char *cookie,
                          unsigned int cookie_len) {

    const struct cookie_peer *peer = get_peer(ssl);
    ov_dtls_cookie_store *store = get_store_retained(ssl);

    if (!peer || !store) {
        store_release(store);
        return 0;
    }

    int res = ov_dtls_cookie_store_verify_for_peer(
                  store, peer->host, peer->port, cookie, cookie_len)
                  ? 1
                  : 0;
    store_release(store);

    // whoever has an SSL of a server tells by it that the peer answered
    if ((1 == res) && !ov_dtls_cookie_mark_returned(ssl))
        res = 0;

    return res;
}

/*----------------------------------------------------------------------------*/

int ov_dtls_cookie_stateless_generate(SSL *ssl, unsigned char *cookie,
                                      size_t *cookie_len) {

    if (!cookie_len)
        return 0;

    unsigned int len = 0;
    int r = ov_dtls_cookie_generate(ssl, cookie, &len);
    if (1 == r)
        *cookie_len = len;
    return r;
}

/*----------------------------------------------------------------------------*/

int ov_dtls_cookie_stateless_verify(SSL *ssl, const unsigned char *cookie,
                                    size_t cookie_len) {

    if (cookie_len > DTLS1_COOKIE_LENGTH)
        return 0;

    return ov_dtls_cookie_verify(ssl, cookie, (unsigned int)cookie_len);
}
