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
        @file           fuzz_dtls.c

        Deep stateful fuzzer for ov_encryption:
        - X.509 RFC 8122 fingerprint formatting & verification (weak-hash refusal)
        - DTLS JSON config parsing (ov_dtls_config_from_value & parse_object)
        - Shared ov_dtls_cookie_store (bank-rotation, generation-rotation,
          OpenSSL SSL/SSL_CTX ex_data callbacks, peer binding, rotation eviction)
        - Live in-memory OpenSSL DTLS server handshake & DTLSv1_listen record
          feeding with ov_pqc_configure_dtls_ctx and cookie exchange enabled
        - ov_hash / ov_hmac across all hash functions

        ------------------------------------------------------------------------
*/
#include "fuzz.h"
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <ov_encryption/ov_dtls.h>
#include <ov_encryption/ov_dtls_cookie.h>
#include <ov_encryption/ov_hash.h>
#include <ov_encryption/ov_hmac.h>
#include <ov_encryption/ov_pqc.h>
#include <ov_value/ov_value.h>

static X509 *g_cert = NULL;
static EVP_PKEY *g_pkey = NULL;
static SSL_CTX *g_dtls_ctx = NULL;
static ov_dtls_cookie_store *g_ctx_cookies = NULL;

static bool init_dtls_fixture(void) {

    if (g_dtls_ctx)
        return true;

    g_pkey = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
    if (!g_pkey)
        return false;

    g_cert = X509_new();
    if (!g_cert)
        return false;

    X509_set_version(g_cert, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(g_cert), 1);
    X509_gmtime_adj(X509_get_notBefore(g_cert), 0);
    X509_gmtime_adj(X509_get_notAfter(g_cert), 86400);
    X509_set_pubkey(g_cert, g_pkey);
    if (0 == X509_sign(g_cert, g_pkey, EVP_sha256()))
        return false;

    g_dtls_ctx = SSL_CTX_new(DTLS_server_method());
    if (!g_dtls_ctx)
        return false;

    if (1 != SSL_CTX_use_certificate(g_dtls_ctx, g_cert) ||
        1 != SSL_CTX_use_PrivateKey(g_dtls_ctx, g_pkey))
        return false;

    (void)ov_pqc_configure_dtls_ctx(g_dtls_ctx);

    g_ctx_cookies = ov_dtls_cookie_store_create();
    if (!g_ctx_cookies ||
        !ov_dtls_cookie_store_initialize(g_ctx_cookies, 4, 20) ||
        !ov_dtls_cookie_store_attach(g_ctx_cookies, g_dtls_ctx))
        return false;

    SSL_CTX_set_cookie_generate_cb(g_dtls_ctx, ov_dtls_cookie_generate);
    SSL_CTX_set_cookie_verify_cb(g_dtls_ctx, ov_dtls_cookie_verify);
    SSL_CTX_set_stateless_cookie_generate_cb(g_dtls_ctx,
                                             ov_dtls_cookie_stateless_generate);
    SSL_CTX_set_stateless_cookie_verify_cb(g_dtls_ctx,
                                           ov_dtls_cookie_stateless_verify);
    (void)SSL_CTX_set_tlsext_use_srtp(g_dtls_ctx, OV_DTLS_SRTP_PROFILES);

    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {

    fuzz_setup();
    if (size < 4 || size > 4096)
        return 0;

    FUZZ_CHECK(init_dtls_fixture());

    /* 0. Stateless DTLS 1.3 ClientHello heuristic on arbitrary UDP bytes */
    (void)ov_dtls_client_hello_offers_dtls13(data, size);

    /* 1. X.509 fingerprint formatting & verification (including weak-hash refusal) */
    char fp[OV_DTLS_FINGERPRINT_MAX] = {0};
    static const ov_hash_function hashes[] = {OV_HASH_SHA256, OV_HASH_SHA384,
                                              OV_HASH_SHA512};
    ov_hash_function hf = hashes[data[0] % 3];
    FUZZ_CHECK(ov_dtls_x509_fingerprint(g_cert, hf, fp, sizeof(fp)));
    FUZZ_CHECK(ov_dtls_verify_peer_fingerprint(g_cert, fp));

    /* Weak digests (SHA-1, SHA-224) must always be refused */
    char weak_fp[OV_DTLS_FINGERPRINT_MAX] = {0};
    ov_hash_function weak_hf = (data[0] & 1) ? OV_HASH_SHA1 : OV_HASH_SHA224;
    if (ov_dtls_x509_fingerprint(g_cert, weak_hf, weak_fp, sizeof(weak_fp))) {
        FUZZ_CHECK(!ov_dtls_verify_peer_fingerprint(g_cert, weak_fp));
    }

    char *fuzzed_fp = fuzz_copy_string(data, size > 512 ? 512 : size);
    if (fuzzed_fp) {
        (void)ov_dtls_verify_peer_fingerprint(g_cert, fuzzed_fp);
        free(fuzzed_fp);
    }

    /* 2. Stateful ov_dtls_cookie_store: bank mode + generation mode invariants */
    ov_dtls_cookie_store *store = ov_dtls_cookie_store_create();
    FUZZ_CHECK(NULL != store);

    uint16_t port = (uint16_t)(((uint16_t)data[1] << 8) | data[2]);
    const char *host = (data[0] & 1) ? "192.0.2.10" : "2001:db8::1";
    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int clen = 0;

    if (data[0] & 2) {
        size_t qty = (size_t)(data[1] % 16) + 1;
        size_t klen =
            (size_t)(data[2] % 48) + OV_DTLS_COOKIE_KEY_MIN_LENGTH;
        FUZZ_CHECK(ov_dtls_cookie_store_initialize(store, qty, klen));
        FUZZ_CHECK(ov_dtls_cookie_store_generate_for_peer(store, host, port,
                                                          cookie, &clen));
        FUZZ_CHECK(OV_SHA256_SIZE == clen);
        FUZZ_CHECK(ov_dtls_cookie_store_verify_for_peer(store, host, port,
                                                        cookie, clen));
        /* Peer binding invariant */
        FUZZ_CHECK(!ov_dtls_cookie_store_verify_for_peer(
            store, host, (uint16_t)(port + 1), cookie, clen));
        /* Mutated cookie invariant */
        cookie[0] ^= 0x80;
        FUZZ_CHECK(!ov_dtls_cookie_store_verify_for_peer(store, host, port,
                                                         cookie, clen));
        cookie[0] ^= 0x80;
        /* Rotation retention + eviction */
        FUZZ_CHECK(ov_dtls_cookie_store_initialize(store, qty, klen));
        FUZZ_CHECK(ov_dtls_cookie_store_verify_for_peer(store, host, port,
                                                        cookie, clen));
        FUZZ_CHECK(ov_dtls_cookie_store_initialize(store, qty, klen));
        FUZZ_CHECK(!ov_dtls_cookie_store_verify_for_peer(store, host, port,
                                                         cookie, clen));
    } else {
        size_t gens = (size_t)(data[1] % 4) + 1;
        size_t octets = (size_t)(data[2] % 40) + 2;
        FUZZ_CHECK(ov_dtls_cookie_store_rotate(store, gens, octets));
        FUZZ_CHECK(ov_dtls_cookie_store_generate_for_peer(store, host, port,
                                                          cookie, &clen));
        FUZZ_CHECK(clen >= OV_DTLS_COOKIE_OCTETS_MIN &&
                   clen <= OV_DTLS_COOKIE_OCTETS_MAX);
        FUZZ_CHECK(ov_dtls_cookie_store_verify_for_peer(store, host, port,
                                                        cookie, clen));
        /* Verify arbitrary fuzzed cookie bytes never crash */
        (void)ov_dtls_cookie_store_verify_for_peer(
            store, host, port, data,
            (unsigned int)(size > DTLS1_COOKIE_LENGTH ? DTLS1_COOKIE_LENGTH
                                                      : size));
    }
    store = ov_dtls_cookie_store_free(store);

    /* 3. Live in-memory OpenSSL DTLS server record & cookie exchange fuzzing */
    SSL *ssl = SSL_new(g_dtls_ctx);
    if (ssl) {
        BIO *rbio = BIO_new(BIO_s_mem());
        BIO *wbio = BIO_new(BIO_s_mem());
        BIO_set_mem_eof_return(rbio, -1);
        BIO_set_mem_eof_return(wbio, -1);
        SSL_set_bio(ssl, rbio, wbio);
        SSL_set_accept_state(ssl);
        SSL_set_options(ssl, SSL_OP_COOKIE_EXCHANGE | SSL_OP_NO_QUERY_MTU);
        SSL_set_mtu(ssl, 1200);

        ov_socket_data peer = {.port = port};
        snprintf(peer.host, sizeof(peer.host), "%s", host);
        FUZZ_CHECK(ov_dtls_cookie_set_peer(ssl, &peer));

        BIO_write(rbio, data, (int)size);
        if (data[0] & 4) {
            BIO_ADDR *addr = BIO_ADDR_new();
            if (addr) {
                (void)DTLSv1_listen(ssl, addr);
                BIO_ADDR_free(addr);
            }
        } else {
            (void)SSL_do_handshake(ssl);
        }
        uint8_t plain[64] = {0};
        (void)SSL_read(ssl, plain, sizeof(plain));
        ERR_clear_error();
        SSL_free(ssl);
    }

    /* 4. ov_hash & ov_hmac on fuzzed payload */
    uint8_t digest[EVP_MAX_MD_SIZE] = {0};
    uint8_t *digest_ptr = digest;
    size_t dlen = sizeof(digest);
    char *hash_str = fuzz_copy_string(data, size > 256 ? 256 : size);
    if (hash_str) {
        const char *arr[1] = {hash_str};
        (void)ov_hash(hf, arr, 1, &digest_ptr, &dlen);
        free(hash_str);
    }
    dlen = sizeof(digest);
    (void)ov_hmac(hf, data + 1, size - 1, data, size > 32 ? 32 : size, digest,
                  &dlen);

    /* 5. DTLS JSON config parsing (both ov_dtls_config_from_value & parse_object) */
    ov_value *json = ov_value_json_parse((const char *)data, size,
                                         ov_value_config_default(), NULL);
    if (json) {
        ov_dtls_config cfg = ov_dtls_config_from_value(json);
        FUZZ_CHECK(cfg.cert[sizeof(cfg.cert) - 1] == '\0');
        FUZZ_CHECK(cfg.key[sizeof(cfg.key) - 1] == '\0');
        FUZZ_CHECK(cfg.srtp.profile[sizeof(cfg.srtp.profile) - 1] == '\0');

        ov_dtls_config parsed = {0};
        (void)ov_dtls_config_parse_object(json, "dtls", OV_DTLS_SRTP_PROFILES,
                                          (data[0] & 1) != 0, &parsed);
        FUZZ_CHECK(parsed.cert[sizeof(parsed.cert) - 1] == '\0');
        FUZZ_CHECK(parsed.srtp.profile[sizeof(parsed.srtp.profile) - 1] ==
                   '\0');
        json = ov_value_free(json);
    }

    return 0;
}
