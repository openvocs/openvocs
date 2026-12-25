/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_dtls_test.c
        @author         Markus

        @date           2023-12-13


        ------------------------------------------------------------------------
*/
#include "ov_dtls.c"
#include <ov_test/testrun.h>

#if defined(__APPLE__)
#include <pwd.h>
#elif defined(__linux__)
#include <sys/xattr.h>
#endif

/* The certificates and keys of the checkout, copied to a directory of the
 * user who runs the test, which is the working directory of it: root (sudo
 * make) uses no key of the user the checkout belongs to */
static const char *const checkout_files[] = {
    OV_TEST_CERT,
    OV_TEST_CERT_KEY,
};

#undef OV_TEST_CERT
#define OV_TEST_CERT "openvocs.test.crt"
#undef OV_TEST_CERT_KEY
#define OV_TEST_CERT_KEY "openvocs.test.key"

static const char *const copied_files[] = {
    OV_TEST_CERT,
    OV_TEST_CERT_KEY,
};

#define COPIED_FILES (sizeof(copied_files) / sizeof(copied_files[0]))

static char copied_dir[] = "/tmp/ov_dtls_test_cert_XXXXXX";

/*----------------------------------------------------------------------------*/

static bool copy_file(const char *from, const char *to) {

    char data[4096] = {0};
    bool ok = false;

    int in = open(from, O_RDONLY | O_CLOEXEC);
    int out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

    while ((0 <= in) && (0 <= out)) {

        ssize_t got = read(in, data, sizeof(data));
        ok = (0 == got);
        if ((0 >= got) || (got != write(out, data, (size_t)got)))
            break;
    }

    if (0 <= in)
        close(in);
    if (0 <= out)
        close(out);
    return ok;
}

/*----------------------------------------------------------------------------*/

int test_copy_certificates(void) {

    testrun(NULL != mkdtemp(copied_dir));
    testrun(0 == chdir(copied_dir));
    for (size_t i = 0; i < COPIED_FILES; i++)
        testrun(copy_file(checkout_files[i], copied_files[i]));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_remove_certificates(void) {

    for (size_t i = 0; i < COPIED_FILES; i++)
        testrun(0 == unlink(copied_files[i]));
    testrun(0 == chdir("/"));
    testrun(0 == rmdir(copied_dir));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

static ov_event_loop *test_loop = NULL;

/*----------------------------------------------------------------------------*/

static ov_dtls_config test_config(void) {

    ov_dtls_config config = {.loop = test_loop};

    snprintf(config.cert, PATH_MAX, "%s", OV_TEST_CERT);
    snprintf(config.key, PATH_MAX, "%s", OV_TEST_CERT_KEY);

    return config;
}

/*----------------------------------------------------------------------------*/

static ov_dtls *test_dtls(size_t quantity, size_t length) {

    ov_dtls_config config = test_config();
    config.dtls.keys.quantity = quantity;
    config.dtls.keys.length = length;

    return ov_dtls_create(config);
}

/*----------------------------------------------------------------------------*/

int test_init(void) {

    test_loop = ov_event_loop_default(ov_event_loop_config_default());
    testrun(test_loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_cleanup(void) {

    test_loop = ov_event_loop_free(test_loop);
    testrun(NULL == test_loop);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cookie_keys(void) {

    /* An instance has the cookie keys of its config. */
    ov_dtls *dtls = test_dtls(7, 32);
    testrun(dtls);
    testrun(dtls->dtls.cookies);
    testrun(7 == ov_dtls_cookie_store_key_count(dtls->dtls.cookies));
    testrun(0 == ov_dtls_cookie_store_previous_key_count(dtls->dtls.cookies));
    testrun(32 == ov_dtls_cookie_store_key_length(dtls->dtls.cookies));

    testrun(!renew_cookie_keys(NULL));

    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cookie_key_selection(void) {

    /* The key for a cookie was selected with rand(), reseeded with the time
     * in seconds for every cookie: all cookies within one second used the
     * same key. */

    const size_t quantity = 10;
    const size_t cookies = 2000;

    ov_dtls *dtls = test_dtls(quantity, 20);
    testrun(dtls);

    SSL *ssl = SSL_new(ov_dtls_get_ctx(dtls));
    testrun(ssl);

    ov_socket_data peer = {.host = "192.0.2.1", .port = 4000};
    testrun(ov_dtls_set_peer(ssl, &peer));

    unsigned char seen[10][DTLS1_COOKIE_LENGTH] = {0};
    unsigned int seen_len[10] = {0};
    size_t different = 0;

    // rand() is neither reseeded nor used
    srand(1);
    int expect = rand();
    srand(1);

    for (size_t i = 0; i < cookies; i++) {

        unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
        unsigned int len = 0;

        testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));
        testrun(0 < len);
        testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));

        bool known = false;
        for (size_t k = 0; k < different; k++) {
            if ((seen_len[k] == len) && (0 == memcmp(seen[k], cookie, len)))
                known = true;
        }

        if (!known) {
            testrun(different < quantity);
            memcpy(seen[different], cookie, len);
            seen_len[different] = len;
            different++;
        }
    }

    testrun(expect == rand());

    // every key is used, the first one included
    testrun(quantity == different);

    // a cookie of no key is refused
    unsigned char wrong[DTLS1_COOKIE_LENGTH] = {0};
    testrun(0 == ov_dtls_cookie_verify(ssl, wrong, seen_len[0]));

    SSL_free(ssl);
    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cookie_peer_binding(void) {

    /* The cookie was the MD5 of the key alone: a cookie was valid for every
     * source address. It MUST only be valid for the host and port it was
     * generated for. */

    // one key: the same key is used for every cookie
    ov_dtls *dtls = test_dtls(1, 20);
    testrun(dtls);

    SSL *ssl = SSL_new(ov_dtls_get_ctx(dtls));
    testrun(ssl);
    SSL *other = SSL_new(ov_dtls_get_ctx(dtls));
    testrun(other);

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;

    ov_socket_data peer = {.host = "192.0.2.1", .port = 4000};
    ov_socket_data empty = {0};

    testrun(!ov_dtls_set_peer(NULL, &peer));
    testrun(!ov_dtls_set_peer(ssl, NULL));
    testrun(!ov_dtls_set_peer(ssl, &empty));

    // no cookie without the address of the peer
    testrun(0 == ov_dtls_cookie_generate(ssl, cookie, &len));

    testrun(ov_dtls_set_peer(ssl, &peer));
    testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(OV_SHA256_SIZE == len);
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));

    // same peer, same key: same cookie
    unsigned char again[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int again_len = 0;
    testrun(1 == ov_dtls_cookie_generate(ssl, again, &again_len));
    testrun(len == again_len);
    testrun(0 == memcmp(cookie, again, len));

    // truncated or changed cookies are refused
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len - 1));
    again[0] ^= 0x01;
    testrun(0 == ov_dtls_cookie_verify(ssl, again, again_len));

    // a stream without peer accepts no cookie
    testrun(0 == ov_dtls_cookie_verify(other, cookie, len));

    // other port
    ov_socket_data spoofed = peer;
    spoofed.port = 4001;
    testrun(ov_dtls_set_peer(other, &spoofed));
    testrun(0 == ov_dtls_cookie_verify(other, cookie, len));

    // other host
    spoofed = (ov_socket_data){.host = "192.0.2.2", .port = 4000};
    testrun(ov_dtls_set_peer(other, &spoofed));
    testrun(0 == ov_dtls_cookie_verify(other, cookie, len));

    // host and port are not just concatenated: 192.0.2.1:4000 / 192.0.2.14:000
    spoofed = (ov_socket_data){.host = "192.0.2.14", .port = 0};
    testrun(ov_dtls_set_peer(other, &spoofed));
    testrun(0 == ov_dtls_cookie_verify(other, cookie, len));

    // the peer the cookie was generated for
    testrun(ov_dtls_set_peer(other, &peer));
    testrun(1 == ov_dtls_cookie_verify(other, cookie, len));

    // the peer of a stream changes
    testrun(ov_dtls_set_peer(ssl, &spoofed));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));

    SSL_free(ssl);
    SSL_free(other);
    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cookie_key_renewal(void) {

    /* A cookie is accepted for the keys it was generated with and for one
     * renewal more: a handshake which started just before the keys were
     * renewed completes. */

    ov_dtls *dtls = test_dtls(1, 20);
    testrun(dtls);

    SSL *ssl = SSL_new(ov_dtls_get_ctx(dtls));
    testrun(ssl);

    ov_socket_data peer = {.host = "192.0.2.1", .port = 4000};
    testrun(ov_dtls_set_peer(ssl, &peer));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;

    testrun(1 == ov_dtls_cookie_generate(ssl, cookie, &len));
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));

    testrun(renew_cookie_keys(dtls));
    testrun(1 == ov_dtls_cookie_store_previous_key_count(dtls->dtls.cookies));
    testrun(1 == ov_dtls_cookie_store_key_count(dtls->dtls.cookies));

    // still accepted, but new cookies are of the new key
    testrun(1 == ov_dtls_cookie_verify(ssl, cookie, len));

    unsigned char next[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int next_len = 0;

    testrun(1 == ov_dtls_cookie_generate(ssl, next, &next_len));
    testrun(len == next_len);
    testrun(0 != memcmp(cookie, next, len));

    // renewed again: the first keys are gone
    testrun(renew_cookie_keys(dtls));
    testrun(0 == ov_dtls_cookie_verify(ssl, cookie, len));
    testrun(1 == ov_dtls_cookie_verify(ssl, next, next_len));

    testrun(renew_cookie_keys(dtls));
    testrun(0 == ov_dtls_cookie_verify(ssl, next, next_len));

    SSL_free(ssl);
    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_key_renew_timer(void) {

    /* The timer renews the keys again and again. Its id was not stored when
     * it was set again: freeing the ov_dtls left the timer running, which
     * then used the freed ov_dtls. */

    ov_dtls *dtls = test_dtls(2, 20);
    testrun(dtls);

    // shorter than a config may ask for
    testrun(OV_DTLS_KEYS_LIFETIME_MIN <= dtls->config.dtls.keys.lifetime_usec);
    dtls->config.dtls.keys.lifetime_usec = 20 * 1000;

    uint32_t id = dtls->dtls.timer.key_renew;
    testrun(OV_TIMER_INVALID != id);

    // run the timer once by hand to get the short lifetime
    testrun(test_loop->timer.unset(test_loop, id, NULL));
    testrun(renew_dtls_keys(id, dtls));

    uint32_t second = dtls->dtls.timer.key_renew;
    testrun(OV_TIMER_INVALID != second);

    /* Generate a cookie under the current keys; once the timer renews twice,
     * the cookie is no longer valid under either current or previous keys. */
    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int cookie_len = 0;
    testrun(ov_dtls_cookie_store_generate_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, &cookie_len));
    testrun(ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));

    // until renewed twice, a busy machine may need longer
    bool renewed = false;

    for (size_t i = 0; !renewed && (i < 50); ++i) {

        testrun(test_loop->run(test_loop, 100 * 1000));

        renewed = !ov_dtls_cookie_store_verify_for_peer(
            dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len);
    }

    // renewed several times, the id of the timer which is set is known
    testrun(renewed);
    testrun(OV_TIMER_INVALID != dtls->dtls.timer.key_renew);

    // the timer which is set is the one which is unset
    dtls = ov_dtls_free(dtls);
    testrun(NULL == dtls);

    // a timer left over would use the freed ov_dtls (seen by a sanitizer)
    testrun(test_loop->run(test_loop, 100 * 1000));

    // not a timer id
    testrun(!renew_dtls_keys(0, NULL));
    testrun(!renew_dtls_keys(1, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_instances(void) {

    /* Each instance has its own keys. They were global: creating an
     * instance replaced the keys of all others, freeing one freed them. */

    ov_dtls *one = test_dtls(1, 20);
    testrun(one);

    SSL *ssl_one = SSL_new(ov_dtls_get_ctx(one));
    testrun(ssl_one);

    ov_socket_data peer = {.host = "192.0.2.1", .port = 4000};
    testrun(ov_dtls_set_peer(ssl_one, &peer));

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len = 0;
    testrun(1 == ov_dtls_cookie_generate(ssl_one, cookie, &len));

    ov_dtls_cookie_store *store_one = one->dtls.cookies;

    ov_dtls *two = test_dtls(1, 20);
    testrun(two);
    testrun(store_one == one->dtls.cookies);
    testrun(store_one != two->dtls.cookies);

    SSL *ssl_two = SSL_new(ov_dtls_get_ctx(two));
    testrun(ssl_two);
    testrun(ov_dtls_set_peer(ssl_two, &peer));

    // a cookie of one is none of the other
    testrun(1 == ov_dtls_cookie_verify(ssl_one, cookie, len));
    testrun(0 == ov_dtls_cookie_verify(ssl_two, cookie, len));

    unsigned char cookie_two[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int len_two = 0;
    testrun(1 == ov_dtls_cookie_generate(ssl_two, cookie_two, &len_two));
    testrun(0 != memcmp(cookie, cookie_two, len));

    // freeing one leaves the other alone
    two = ov_dtls_free(two);
    testrun(NULL == two);
    testrun(store_one == one->dtls.cookies);
    testrun(1 == ov_dtls_cookie_verify(ssl_one, cookie, len));

    // a stream which outlives its ov_dtls: no cookies, no use of freed memory
    testrun(0 == ov_dtls_cookie_generate(ssl_two, cookie_two, &len_two));
    testrun(0 == ov_dtls_cookie_verify(ssl_two, cookie_two, len_two));
    SSL_free(ssl_two);

    // a context which is not ours
    SSL_CTX *ctx = SSL_CTX_new(DTLS_method());
    testrun(ctx);
    SSL *foreign = SSL_new(ctx);
    testrun(foreign);
    testrun(ov_dtls_set_peer(foreign, &peer));
    testrun(0 == ov_dtls_cookie_generate(foreign, cookie_two, &len_two));
    testrun(0 == ov_dtls_cookie_verify(foreign, cookie, len));
    SSL_free(foreign);
    SSL_CTX_free(ctx);

    SSL_free(ssl_one);
    one = ov_dtls_free(one);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dtls_create(void) {

    ov_dtls_config config = test_config();

    testrun(NULL == ov_dtls_create((ov_dtls_config){0}));

    ov_dtls_config bad = config;
    bad.loop = NULL;
    testrun(NULL == ov_dtls_create(bad));

    bad = config;
    bad.cert[0] = 0;
    testrun(NULL == ov_dtls_create(bad));

    bad = config;
    bad.key[0] = 0;
    testrun(NULL == ov_dtls_create(bad));

    // files which are not there, or no certificate / key
    bad = config;
    snprintf(bad.cert, PATH_MAX, "/nonexistent/cert.pem");
    testrun(NULL == ov_dtls_create(bad));

    bad = config;
    snprintf(bad.key, PATH_MAX, "/nonexistent/key.pem");
    testrun(NULL == ov_dtls_create(bad));

    bad = config;
    snprintf(bad.cert, PATH_MAX, "%s", OV_TEST_CERT_KEY);
    testrun(NULL == ov_dtls_create(bad));

    bad = config;
    snprintf(bad.srtp.profile, OV_DTLS_PROFILE_MAX, "NO_SUCH_PROFILE");
    testrun(NULL == ov_dtls_create(bad));

    // nothing of a failed create is left over
    testrun(test_loop->run(test_loop, 10 * 1000));

    ov_dtls *dtls = ov_dtls_create(config);
    testrun(dtls);

    // defaults
    testrun(OV_DTLS_KEYS_QUANTITY_DEFAULT == dtls->config.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_DEFAULT == dtls->config.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_DEFAULT ==
            dtls->config.dtls.keys.lifetime_usec);
    testrun(0 == strcmp(OV_DTLS_SRTP_PROFILES, ov_dtls_get_srtp_profile(dtls)));
    testrun(ov_dtls_get_ctx(dtls));
    testrun(0 == ov_dtls_get_verify_file(dtls)[0]);
    testrun(0 == ov_dtls_get_verify_path(dtls)[0]);

    testrun(DTLS1_2_VERSION ==
            SSL_CTX_get_min_proto_version(ov_dtls_get_ctx(dtls)));
#ifdef DTLS1_3_VERSION
    testrun(DTLS1_3_VERSION ==
            SSL_CTX_get_max_proto_version(ov_dtls_get_ctx(dtls)));
#else
    testrun(DTLS1_2_VERSION ==
            SSL_CTX_get_max_proto_version(ov_dtls_get_ctx(dtls)));
#endif

    testrun(NULL == ov_dtls_free(dtls));
    testrun(NULL == ov_dtls_free(NULL));

    testrun(NULL == ov_dtls_get_ctx(NULL));
    testrun(NULL == ov_dtls_get_fingerprint(NULL));
    testrun(NULL == ov_dtls_get_srtp_profile(NULL));
    testrun(NULL == ov_dtls_get_verify_file(NULL));
    testrun(NULL == ov_dtls_get_verify_path(NULL));

    // limits
    config.dtls.keys.quantity = SIZE_MAX;
    config.dtls.keys.length = 1;
    config.dtls.keys.lifetime_usec = 1;

    dtls = ov_dtls_create(config);
    testrun(dtls);
    testrun(OV_DTLS_KEYS_QUANTITY_MAX == dtls->config.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_MIN == dtls->config.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_MIN == dtls->config.dtls.keys.lifetime_usec);
    testrun(OV_DTLS_KEYS_QUANTITY_MAX ==
            ov_dtls_cookie_store_key_count(dtls->dtls.cookies));
    dtls = ov_dtls_free(dtls);

    config.dtls.keys.length = SIZE_MAX;
    dtls = ov_dtls_create(config);
    testrun(dtls);
    testrun(OV_DTLS_KEYS_LENGTH_MAX == dtls->config.dtls.keys.length);
    dtls = ov_dtls_free(dtls);

    testrun(0 == strcmp("active", ov_dtls_type_to_string(OV_DTLS_ACTIVE)));
    testrun(0 == strcmp("passive", ov_dtls_type_to_string(OV_DTLS_PASSIVE)));
    testrun(ov_dtls_type_to_string(0));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_dtls_get_fingerprint(void) {

    ov_dtls *dtls = ov_dtls_create(test_config());
    testrun(dtls);

    const char *fingerprint = ov_dtls_get_fingerprint(dtls);
    testrun(fingerprint);

    // sha-256 SP 32 bytes as upper-case hex, separated by colons
    testrun(8 + 32 * 3 - 1 == strlen(fingerprint));
    testrun(0 == strncmp("sha-256 ", fingerprint, 8));

    // what openssl says about the certificate
    FILE *fp = fopen(OV_TEST_CERT, "r");
    testrun(fp);
    X509 *x = PEM_read_X509(fp, NULL, NULL, NULL);
    fclose(fp);
    testrun(x);

    unsigned char digest[EVP_MAX_MD_SIZE] = {0};
    unsigned int size = 0;
    testrun(1 == X509_digest(x, EVP_sha256(), digest, &size));
    X509_free(x);
    testrun(32 == size);

    const char *ptr = fingerprint + 8;

    for (size_t i = 0; i < size; i++) {

        char expect[4] = {0};
        snprintf(expect, sizeof(expect), "%02X", digest[i]);

        testrun(0 == strncmp(expect, ptr, 2));
        testrun(((i + 1 < size) ? ':' : 0) == ptr[2]);
        ptr += 3;
    }

    dtls = ov_dtls_free(dtls);

    // the format itself
    char out[OV_DTLS_FINGERPRINT_MAX] = {0};
    unsigned char bytes[] = {0x00, 0x0a, 0xff, 0x10};

    testrun(fingerprint_format_RFC8122("sha-1", bytes, 4, out, sizeof(out)));
    testrun(0 == strcmp("sha-1 00:0A:FF:10", out));

    testrun(fingerprint_format_RFC8122("x", bytes, 1, out, sizeof(out)));
    testrun(0 == strcmp("x 00", out));

    // exactly as much as needed, and one less
    testrun(fingerprint_format_RFC8122("sha-1", bytes, 4, out, 18));
    testrun(0 == strcmp("sha-1 00:0A:FF:10", out));
    testrun(!fingerprint_format_RFC8122("sha-1", bytes, 4, out, 17));

    testrun(!fingerprint_format_RFC8122(NULL, bytes, 4, out, sizeof(out)));
    testrun(!fingerprint_format_RFC8122("sha-1", NULL, 4, out, sizeof(out)));
    testrun(!fingerprint_format_RFC8122("sha-1", bytes, 0, out, sizeof(out)));
    testrun(!fingerprint_format_RFC8122("sha-1", bytes, 4, NULL, sizeof(out)));

    // the biggest hash fits
    unsigned char big[OV_SHA512_SIZE] = {0};
    testrun(fingerprint_format_RFC8122("sha-512", big, sizeof(big), out,
                                       sizeof(out)));
    testrun(8 + 64 * 3 - 1 == strlen(out));

    // no certificate
    testrun(
        !create_fingerprint_cert("/nonexistent/cert.pem", OV_HASH_SHA256, out));
    testrun(!create_fingerprint_cert(OV_TEST_CERT_KEY, OV_HASH_SHA256, out));
    testrun(!create_fingerprint_cert(OV_TEST_CERT, OV_HASH_UNSPEC, out));
    testrun(!create_fingerprint_cert(NULL, OV_HASH_SHA256, out));
    testrun(!create_fingerprint_cert(OV_TEST_CERT, OV_HASH_SHA256, NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_dtls_config config_from_string(const char *keys) {

    char string[2 * PATH_MAX + 500] = {0};

    snprintf(string, sizeof(string),
             "{\"certificate\":\"%s\",\"key\":\"%s\"%s%s}", OV_TEST_CERT,
             OV_TEST_CERT_KEY, keys ? "," : "", keys ? keys : "");

    ov_value *json = ov_value_json_parse(string, strlen(string), ov_value_config_default(), NULL);

    ov_dtls_config config = ov_dtls_config_from_value(json);
    ov_value_free(json);

    return config;
}

/*----------------------------------------------------------------------------*/

int test_ov_dtls_config_from_value(void) {

    ov_dtls_config empty = {0};
    ov_dtls_config config = ov_dtls_config_from_value(NULL);
    testrun(0 == memcmp(&empty, &config, sizeof(config)));

    // without keys: defaults
    config = config_from_string(NULL);
    testrun(0 == strcmp(OV_TEST_CERT, config.cert));
    testrun(0 == strcmp(OV_TEST_CERT_KEY, config.key));
    testrun(OV_DTLS_KEYS_QUANTITY_DEFAULT == config.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_DEFAULT == config.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_DEFAULT == config.dtls.keys.lifetime_usec);

    config = config_from_string(
        "\"keys\":{\"quantity\":5,\"length\":32,\"lifetime\":60000000}");
    testrun(5 == config.dtls.keys.quantity);
    testrun(32 == config.dtls.keys.length);
    testrun(60000000 == config.dtls.keys.lifetime_usec);

    // the misspelled key of ov_config_keys.h is still read
    config = config_from_string("\"keys\":{\"" OV_KEY_QUANTITY "\":6}");
    testrun(6 == config.dtls.keys.quantity);

    config = config_from_string("\"keys\":{\"quantity\":7,\"" OV_KEY_QUANTITY
                                "\":6}");
    testrun(7 == config.dtls.keys.quantity);

    // negative, no numbers: defaults
    config = config_from_string(
        "\"keys\":{\"quantity\":-5,\"length\":\"32\",\"lifetime\":-1e300}");
    testrun(OV_DTLS_KEYS_QUANTITY_DEFAULT == config.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_DEFAULT == config.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_DEFAULT == config.dtls.keys.lifetime_usec);

    // too big, too small: limits
    config = config_from_string(
        "\"keys\":{\"quantity\":1e300,\"length\":1e300,\"lifetime\":1e300}");
    testrun(OV_DTLS_KEYS_QUANTITY_MAX == config.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_MAX == config.dtls.keys.length);
    testrun((UINT64_C(1) << 53) == config.dtls.keys.lifetime_usec);

    config = config_from_string(
        "\"keys\":{\"quantity\":1,\"length\":1,\"lifetime\":1}");
    testrun(1 == config.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_MIN == config.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_MIN == config.dtls.keys.lifetime_usec);

    // what was read can be used
    config.loop = test_loop;
    ov_dtls *dtls = ov_dtls_create(config);
    testrun(dtls);
    dtls = ov_dtls_free(dtls);

    // no certificate, no key, files which are not there
    const char *bad[] = {
        "{}",
        "{\"certificate\":\"" OV_TEST_CERT "\"}",
        "{\"key\":\"" OV_TEST_CERT_KEY "\"}",
        "{\"certificate\":\"/nonexistent/c\",\"key\":\"" OV_TEST_CERT_KEY "\"}",
        "{\"certificate\":\"" OV_TEST_CERT "\",\"key\":\"/nonexistent/k\"}",
        "{\"certificate\":1,\"key\":2}",
    };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {

        ov_value *json = ov_value_json_parse(bad[i], strlen(bad[i]), ov_value_config_default(), NULL);
        testrun(json);
        config = ov_dtls_config_from_value(json);
        testrun(0 == memcmp(&empty, &config, sizeof(config)));
        json = ov_value_free(json);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

struct handshake {

    SSL_CTX *server_ctx;
    SSL_CTX *client_ctx;
    SSL *server;
    SSL *client;
};

/*----------------------------------------------------------------------------*/

static SSL *handshake_stream(SSL_CTX *ctx) {

    // not connected to sockets, like the users of ov_dtls
    SSL *ssl = SSL_new(ctx);
    if (!ssl)
        return NULL;

    BIO *read = BIO_new(BIO_s_mem());
    BIO *write = BIO_new(BIO_s_mem());
    BIO_set_mem_eof_return(read, -1);
    BIO_set_mem_eof_return(write, -1);
    SSL_set_bio(ssl, read, write);

    SSL_set_options(ssl, SSL_OP_NO_QUERY_MTU);
    SSL_set_mtu(ssl, 1200);

    return ssl;
}

/*----------------------------------------------------------------------------*/

static bool handshake_create(struct handshake *h, ov_dtls *dtls) {

    // the server is a stream of the context of an ov_dtls, as for its users
    h->server_ctx = ov_dtls_get_ctx(dtls);
    h->client_ctx = SSL_CTX_new(DTLS_client_method());

    if (!h->server_ctx || !h->client_ctx)
        return false;

    // 0 is success: the client offers the SRTP profiles, as peers do
    if (0 != SSL_CTX_set_tlsext_use_srtp(h->client_ctx, OV_DTLS_SRTP_PROFILES))
        return false;

    h->server = handshake_stream(h->server_ctx);
    h->client = handshake_stream(h->client_ctx);

    if (!h->server || !h->client)
        return false;

    SSL_set_accept_state(h->server);
    SSL_set_options(h->server, SSL_OP_COOKIE_EXCHANGE);
    SSL_set_connect_state(h->client);

    return true;
}

/*----------------------------------------------------------------------------*/

static void handshake_free(struct handshake *h) {

    SSL_free(h->server);
    SSL_free(h->client);
    // the context of the server belongs to the ov_dtls
    SSL_CTX_free(h->client_ctx);
    *h = (struct handshake){0};
}

/*----------------------------------------------------------------------------*/

// everything one side wrote is received by the other side
static size_t handshake_transfer(SSL *from, SSL *to) {

    char buffer[8192] = {0};
    size_t bytes = 0;

    int r = BIO_read(SSL_get_wbio(from), buffer, sizeof(buffer));

    while (r > 0) {
        bytes += r;
        BIO_write(SSL_get_rbio(to), buffer, r);
        r = BIO_read(SSL_get_wbio(from), buffer, sizeof(buffer));
    }

    return bytes;
}

/*----------------------------------------------------------------------------*/

/* ClientHello - HelloVerifyRequest - ClientHello with cookie.
 * The server stream has the peer @first for the first ClientHello and the
 * peer @second for the ClientHello with the cookie.
 * @returns the result of DTLSv1_listen for the ClientHello with cookie */
static int handshake_cookie_exchange(struct handshake *h,
                                     const ov_socket_data *first,
                                     const ov_socket_data *second) {

    BIO_ADDR *addr = BIO_ADDR_new();
    int result = -2;

    // ClientHello
    SSL_do_handshake(h->client);
    if (0 == handshake_transfer(h->client, h->server))
        goto done;

    if (first && !ov_dtls_set_peer(h->server, first))
        goto done;

    // answered with a HelloVerifyRequest, which carries the cookie
    if (0 < DTLSv1_listen(h->server, addr))
        goto done;

    if (0 == handshake_transfer(h->server, h->client)) {
        // no cookie was generated
        result = -1;
        goto done;
    }

    // ClientHello with cookie
    SSL_do_handshake(h->client);
    if (0 == handshake_transfer(h->client, h->server))
        goto done;

    if (second && !ov_dtls_set_peer(h->server, second))
        goto done;

    result = DTLSv1_listen(h->server, addr);

done:
    BIO_ADDR_free(addr);
    return result;
}

/*----------------------------------------------------------------------------*/

int check_handshake_with_cookie(void) {

    /* A complete handshake over streams not connected to sockets, with
     * the cookie callbacks of ov_dtls. */

    ov_socket_data peer = {.host = "192.0.2.1", .port = 4000};
    ov_socket_data other = {.host = "192.0.2.1", .port = 4001};

    struct handshake h = {0};

    ov_dtls *dtls = test_dtls(10, 20);
    testrun(dtls);

    // peer set: the cookie is accepted, the handshake completes
    testrun(handshake_create(&h, dtls));
    testrun(1 == handshake_cookie_exchange(&h, &peer, &peer));

    for (size_t i = 0; i < 20; i++) {

        if (SSL_is_init_finished(h.server) && SSL_is_init_finished(h.client))
            break;

        SSL_do_handshake(h.server);
        handshake_transfer(h.server, h.client);
        SSL_do_handshake(h.client);
        handshake_transfer(h.client, h.server);
    }

    testrun(SSL_is_init_finished(h.server));
    testrun(SSL_is_init_finished(h.client));

    // the SRTP profile is one of ours
    testrun(SSL_get_selected_srtp_profile(h.server));

    handshake_free(&h);

    // the cookie comes back from another address: refused
    testrun(handshake_create(&h, dtls));
    testrun(1 > handshake_cookie_exchange(&h, &peer, &other));
    testrun(!SSL_is_init_finished(h.server));
    handshake_free(&h);

    // no peer set: no cookie is generated
    testrun(handshake_create(&h, dtls));
    testrun(-1 == handshake_cookie_exchange(&h, NULL, NULL));
    handshake_free(&h);

    // the keys are renewed between HelloVerifyRequest and the cookie
    testrun(handshake_create(&h, dtls));

    BIO_ADDR *addr = BIO_ADDR_new();
    testrun(addr);

    SSL_do_handshake(h.client);
    testrun(0 < handshake_transfer(h.client, h.server));
    testrun(ov_dtls_set_peer(h.server, &peer));
    testrun(1 > DTLSv1_listen(h.server, addr));
    testrun(0 < handshake_transfer(h.server, h.client));

    testrun(renew_cookie_keys(dtls));

    SSL_do_handshake(h.client);
    testrun(0 < handshake_transfer(h.client, h.server));
    testrun(1 == DTLSv1_listen(h.server, addr));

    BIO_ADDR_free(addr);
    handshake_free(&h);

    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      ClientHello
 *
 *      ------------------------------------------------------------------------
 */

struct hello {

    uint8_t buf[4096];
    size_t size;

    // offsets within buf
    size_t body;
    size_t session_id;
    size_t cookie;
    size_t suites;
    size_t compression;
    size_t extensions;
    size_t end;
};

/*----------------------------------------------------------------------------*/

static void hello_lengths(struct hello *h, size_t msg_len, size_t frag_len,
                          size_t rec_len) {

    uint8_t *hs = h->buf + 13;

    hs[1] = (uint8_t)(msg_len >> 16);
    hs[2] = (uint8_t)(msg_len >> 8);
    hs[3] = (uint8_t)msg_len;

    hs[9] = (uint8_t)(frag_len >> 16);
    hs[10] = (uint8_t)(frag_len >> 8);
    hs[11] = (uint8_t)frag_len;

    h->buf[11] = (uint8_t)(rec_len >> 8);
    h->buf[12] = (uint8_t)rec_len;

    h->size = 13 + rec_len;
}

/*----------------------------------------------------------------------------*/

/* The first fragment of the ClientHello ends at the offset @end of buf,
 * the message is as long as it was. */
static void hello_fragment(struct hello *h, size_t end) {

    size_t frag_len = end - h->body;
    hello_lengths(h, h->end - h->body, frag_len, 12 + frag_len);
}

/*----------------------------------------------------------------------------*/

/* A ClientHello in one record: @filler cipher suites which are none of
 * TLS 1.3 around the suites given, and the extensions given. */
static void hello_build(struct hello *h, size_t cookie_len,
                        const uint8_t *suites, size_t suites_len, size_t filler,
                        const uint8_t *extensions, size_t extensions_len) {

    memset(h, 0, sizeof(*h));

    uint8_t *b = h->buf;

    // record: handshake, DTLS 1.2, epoch 0, sequence number 0
    b[0] = 22;
    b[1] = 0xfe;
    b[2] = 0xfd;

    // handshake: client_hello, message sequence 0, fragment offset 0
    b[13] = 1;

    size_t pos = 25;
    h->body = pos;

    // legacy_version and random
    b[pos++] = 0xfe;
    b[pos++] = 0xfd;
    for (size_t i = 0; i < 32; i++)
        b[pos++] = (uint8_t)(0xa0 + i);

    h->session_id = pos;
    b[pos++] = 0;

    h->cookie = pos;
    b[pos++] = (uint8_t)cookie_len;
    for (size_t i = 0; i < cookie_len; i++)
        b[pos++] = 0xcc;

    h->suites = pos;
    size_t total = suites_len + 2 * filler;
    b[pos++] = (uint8_t)(total >> 8);
    b[pos++] = (uint8_t)total;

    for (size_t i = 0; i < filler; i++) {
        b[pos++] = 0xc0;
        b[pos++] = 0x2b;
    }

    if (suites_len)
        memcpy(b + pos, suites, suites_len);
    pos += suites_len;

    h->compression = pos;
    b[pos++] = 1;
    b[pos++] = 0;

    h->extensions = pos;
    b[pos++] = (uint8_t)(extensions_len >> 8);
    b[pos++] = (uint8_t)extensions_len;

    if (extensions_len)
        memcpy(b + pos, extensions, extensions_len);
    pos += extensions_len;

    h->end = pos;

    size_t body_len = pos - h->body;
    hello_lengths(h, body_len, body_len, 12 + body_len);
}

/*----------------------------------------------------------------------------*/

static bool hello_offers(const struct hello *h) {

    return ov_dtls_client_hello_offers_dtls13(h->buf, h->size);
}

/*----------------------------------------------------------------------------*/

static const uint8_t hello_tls13_suite[] = {0x13, 0x01};

// supported_groups, then supported_versions with DTLS 1.3 and DTLS 1.2
static const uint8_t hello_extensions[] = {0x00, 0x0a, 0x00, 0x04, 0x00, 0x02,
                                           0x00, 0x1d, 0x00, 0x2b, 0x00, 0x05,
                                           0x04, 0xfe, 0xfc, 0xfe, 0xfd};

// where supported_versions starts in hello_extensions
#define HELLO_VERSIONS 8

/*----------------------------------------------------------------------------*/

static void hello_default(struct hello *h) {

    hello_build(h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                hello_extensions, sizeof(hello_extensions));
}

/*----------------------------------------------------------------------------*/

/* more than 512 bytes before the compression methods */
static void hello_big(struct hello *h) {

    hello_build(h, 255, hello_tls13_suite, sizeof(hello_tls13_suite), 150,
                hello_extensions, sizeof(hello_extensions));
}

/*----------------------------------------------------------------------------*/

int check_client_hello_cookie(void) {

    struct hello h = {0};

    uint16_t seq = 0xffff;
    const uint8_t *cookie = NULL;
    size_t length = 1000;

    // without a cookie
    hello_default(&h);
    testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));
    testrun(0 == seq);
    testrun(NULL == cookie);
    testrun(0 == length);
    testrun(ov_dtls_client_hello_cookie(h.buf, h.size, NULL, NULL, NULL));

    testrun(!ov_dtls_client_hello_cookie(NULL, h.size, &seq, &cookie, &length));
    testrun(!ov_dtls_client_hello_cookie(h.buf, 0, &seq, &cookie, &length));

    // the answer to a HelloVerifyRequest: message_seq 1, the cookie
    hello_build(&h, 20, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                hello_extensions, sizeof(hello_extensions));
    h.buf[17] = 0;
    h.buf[18] = 1;
    testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));
    testrun(1 == seq);
    testrun(h.buf + h.cookie + 1 == cookie);
    testrun(20 == length);

    h.buf[17] = 1;
    h.buf[18] = 2;
    testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));
    testrun(0x0102 == seq);

    // the largest cookie
    hello_build(&h, 255, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                hello_extensions, sizeof(hello_extensions));
    testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));
    testrun(255 == length);
    testrun(h.buf + h.cookie + 1 == cookie);

    /* The first fragment ends with the cookie (limit), one byte before
     * (limit - 1), or one after (limit + 1) */

    for (size_t cookie_len = 0; cookie_len < 256; cookie_len += 85) {

        hello_build(&h, cookie_len, hello_tls13_suite,
                    sizeof(hello_tls13_suite), 2, hello_extensions,
                    sizeof(hello_extensions));

        size_t limit = h.cookie + 1 + cookie_len;

        hello_fragment(&h, limit - 1);
        testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie,
                                             &length));

        hello_fragment(&h, limit);
        testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie,
                                            &length));
        testrun(cookie_len == length);

        hello_fragment(&h, limit + 1);
        testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie,
                                            &length));
        testrun(cookie_len == length);

        /* the datagram ends before the record (limit - 1), with it
         * (limit), or after it (limit + 1) */

        hello_fragment(&h, limit);
        size_t size = h.size;
        testrun(!ov_dtls_client_hello_cookie(h.buf, size - 1, &seq, &cookie,
                                             &length));
        testrun(ov_dtls_client_hello_cookie(h.buf, size, &seq, &cookie,
                                            &length));
        testrun(ov_dtls_client_hello_cookie(h.buf, size + 1, &seq, &cookie,
                                            &length));
    }

    // the fragment is longer than the record holds: limit - 1, limit
    hello_default(&h);
    size_t rec_len = h.size - 13;
    h.buf[11] = (uint8_t)((rec_len - 1) >> 8);
    h.buf[12] = (uint8_t)(rec_len - 1);
    testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));
    h.buf[11] = (uint8_t)(rec_len >> 8);
    h.buf[12] = (uint8_t)rec_len;
    testrun(ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));

    // the record is shorter than a handshake header
    h.buf[11] = 0;
    h.buf[12] = 11;
    testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));

    // the session id ends after the fragment
    hello_default(&h);
    h.buf[h.session_id] = 0xff;
    testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));

    // a later fragment
    hello_default(&h);
    h.buf[21] = 1;
    testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));

    // no ClientHello
    hello_default(&h);
    h.buf[13] = 2;
    testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));

    // nothing was set by the calls which failed
    hello_default(&h);
    h.buf[13] = 2;
    seq = 7;
    cookie = h.buf;
    length = 7;
    testrun(!ov_dtls_client_hello_cookie(h.buf, h.size, &seq, &cookie, &length));
    testrun((7 == seq) && (h.buf == cookie) && (7 == length));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_client_hello_offers_dtls13(void) {

    struct hello h = {0};

    hello_default(&h);
    testrun(hello_offers(&h));

    testrun(!ov_dtls_client_hello_offers_dtls13(NULL, h.size));
    testrun(!ov_dtls_client_hello_offers_dtls13(h.buf, 0));
    testrun(!ov_dtls_client_hello_offers_dtls13(h.buf, 58));

    // the record is longer than what was received
    testrun(!ov_dtls_client_hello_offers_dtls13(h.buf, h.size - 1));

    // more was received than the record
    testrun(ov_dtls_client_hello_offers_dtls13(h.buf, h.size + 10));

    /* ov_dtls_is_client_hello: record and message type only */

    testrun(!ov_dtls_is_client_hello(NULL, h.size));
    testrun(!ov_dtls_is_client_hello(h.buf, 0));
    testrun(!ov_dtls_is_client_hello(h.buf, 1));
    testrun(!ov_dtls_is_client_hello(h.buf, 13));
    testrun(ov_dtls_is_client_hello(h.buf, 14));
    testrun(ov_dtls_is_client_hello(h.buf, h.size));

    {
        uint8_t rec[14] = {22, 0xfe, 0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1};
        testrun(ov_dtls_is_client_hello(rec, sizeof(rec)));
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec) - 1));

        rec[2] = 0xff; // DTLS 1.0 record version
        testrun(ov_dtls_is_client_hello(rec, sizeof(rec)));

        rec[13] = 2; // ServerHello
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
        rec[13] = 16; // ClientKeyExchange
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
        rec[13] = 1;

        rec[0] = 23; // application data
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
        rec[0] = 20; // ChangeCipherSpec
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
        rec[0] = 22;

        rec[4] = 1; // epoch 1: encrypted handshake
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
        rec[4] = 0;
        rec[3] = 1;
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
        rec[3] = 0;

        rec[1] = 0x03; // TLS
        testrun(!ov_dtls_is_client_hello(rec, sizeof(rec)));
    }

    /* ov_dtls_client_hello_random: of the first fragment, if it is there */

    testrun(NULL == ov_dtls_client_hello_random(NULL, h.size));
    testrun(NULL == ov_dtls_client_hello_random(h.buf, 0));
    testrun(NULL == ov_dtls_client_hello_random(h.buf, 14));
    testrun(NULL == ov_dtls_client_hello_random(h.buf, 58));
    testrun(NULL == ov_dtls_client_hello_random(h.buf, h.size - 1));
    testrun(h.buf + 27 == ov_dtls_client_hello_random(h.buf, h.size));
    testrun(!ov_dtls_starts_other_handshake(NULL, h.buf, h.size));

    {
        uint8_t rec[59] = {22, 0xfe, 0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 46, 1};
        rec[24] = 34;
        testrun(rec + 27 == ov_dtls_client_hello_random(rec, sizeof(rec)));
        testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec) - 1));

        // the record or the fragment ends within the random, or behind
        rec[12] = 45;
        testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec)));
        rec[12] = 47;
        testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec)));
        rec[12] = 46;
        rec[24] = 33;
        testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec)));
        rec[24] = 35;
        testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec)));
        rec[24] = 34;

        // a later fragment has no random
        for (size_t i = 19; i <= 21; i++) {
            rec[i] = 1;
            testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec)));
            testrun(ov_dtls_is_client_hello(rec, sizeof(rec)));
            rec[i] = 0;
        }

        rec[13] = 2; // no ClientHello
        testrun(NULL == ov_dtls_client_hello_random(rec, sizeof(rec)));
    }

    /* the record */

    hello_default(&h);
    h.buf[0] = 23;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[1] = 0x03;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[2] = 0xfc;
    testrun(!hello_offers(&h));

    // the version of the record of a first ClientHello may be DTLS 1.0
    hello_default(&h);
    h.buf[2] = 0xff;
    testrun(hello_offers(&h));

    // not epoch 0
    hello_default(&h);
    h.buf[3] = 1;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[4] = 1;
    testrun(!hello_offers(&h));

    // a record which cannot hold the header of a handshake message
    hello_default(&h);
    h.buf[11] = 0;
    h.buf[12] = 11;
    testrun(!hello_offers(&h));

    /* the handshake message */

    hello_default(&h);
    h.buf[13] = 2;
    testrun(!hello_offers(&h));

    // not the first fragment
    for (size_t i = 6; i <= 8; i++) {

        hello_default(&h);
        h.buf[13 + i] = 1;
        testrun(!hello_offers(&h));
    }

    size_t body_len = 0;

    // a fragment without version and random
    hello_default(&h);
    body_len = h.end - h.body;
    hello_lengths(&h, body_len, 33, 12 + body_len);
    testrun(!hello_offers(&h));

    // a fragment longer than its message
    hello_default(&h);
    hello_lengths(&h, body_len - 1, body_len, 12 + body_len);
    testrun(!hello_offers(&h));

    // a fragment longer than its record
    hello_default(&h);
    hello_lengths(&h, body_len, body_len, 12 + body_len - 1);
    testrun(!hello_offers(&h));

    /* legacy_version is the one of DTLS 1.2 */

    hello_default(&h);
    h.buf[h.body] = 0x03;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[h.body + 1] = 0xff;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[h.body + 1] = 0xfc;
    testrun(!hello_offers(&h));

    /* session id and cookie within the fragment */

    hello_default(&h);
    h.buf[h.session_id] = 0xff;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[h.cookie] = 0xff;
    testrun(!hello_offers(&h));

    // the fragment ends with the random, or with the session id
    hello_default(&h);
    hello_fragment(&h, h.session_id);
    testrun(!hello_offers(&h));

    hello_default(&h);
    hello_fragment(&h, h.cookie);
    testrun(!hello_offers(&h));

    // with a cookie, as the second ClientHello
    hello_build(&h, 32, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                hello_extensions, sizeof(hello_extensions));
    testrun(hello_offers(&h));

    /* cipher suites */

    // the fragment ends within their length
    hello_default(&h);
    hello_fragment(&h, h.suites + 1);
    testrun(!hello_offers(&h));

    hello_default(&h);
    hello_fragment(&h, h.suites);
    testrun(!hello_offers(&h));

    // odd length
    hello_default(&h);
    h.buf[h.suites + 1] += 1;
    testrun(!hello_offers(&h));

    // longer than the fragment
    hello_default(&h);
    h.buf[h.suites] = 0x10;
    testrun(!hello_offers(&h));

    // each cipher suite of TLS 1.3, and the ones next to them
    for (uint8_t suite = 0; suite <= 7; suite++) {

        uint8_t suites[] = {0x13, suite};

        hello_build(&h, 0, suites, sizeof(suites), 3, hello_extensions,
                    sizeof(hello_extensions));

        testrun(((suite >= 1) && (suite <= 5)) == hello_offers(&h));
    }

    // no cipher suites at all, or none of TLS 1.3
    hello_build(&h, 0, NULL, 0, 0, hello_extensions, sizeof(hello_extensions));
    testrun(!hello_offers(&h));

    hello_build(&h, 0, NULL, 0, 4, hello_extensions, sizeof(hello_extensions));
    testrun(!hello_offers(&h));

    // 0x13 0x01 over two cipher suites is none
    const uint8_t shifted[] = {0x00, 0x13, 0x01, 0x00};
    hello_build(&h, 0, shifted, sizeof(shifted), 0, hello_extensions,
                sizeof(hello_extensions));
    testrun(!hello_offers(&h));

    /* compression: the null method and nothing else */

    hello_default(&h);
    h.buf[h.compression] = 2;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[h.compression] = 0;
    testrun(!hello_offers(&h));

    hello_default(&h);
    h.buf[h.compression + 1] = 1;
    testrun(!hello_offers(&h));

    // more methods than the fragment holds
    hello_default(&h);
    h.buf[h.compression] = 0xff;
    testrun(!hello_offers(&h));

    /* extensions */

    // without extensions
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, NULL,
                0);
    testrun(!hello_offers(&h));

    // the message ends with the compression methods
    hello_default(&h);
    body_len = h.extensions - h.body;
    hello_lengths(&h, body_len, body_len, 12 + body_len);
    testrun(!hello_offers(&h));

    // the message ends with the cipher suites
    hello_default(&h);
    body_len = h.compression - h.body;
    hello_lengths(&h, body_len, body_len, 12 + body_len);
    testrun(!hello_offers(&h));

    // extensions longer than the message
    hello_default(&h);
    h.buf[h.extensions + 1] += 1;
    testrun(!hello_offers(&h));

    // an extension longer than the extensions
    hello_default(&h);
    h.buf[h.extensions + 2 + 3] = 0x40;
    testrun(!hello_offers(&h));

    // less than the header of an extension is left
    const uint8_t trailing[] = {0x00, 0x0a, 0x00, 0x02, 0x00,
                                0x1d, 0x00, 0x2b, 0x00};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                trailing, sizeof(trailing));
    testrun(!hello_offers(&h));

    // no supported_versions
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                hello_extensions, HELLO_VERSIONS);
    testrun(!hello_offers(&h));

    /* supported_versions */

    size_t versions = 0;

    // DTLS 1.3 only, and as the last one
    const uint8_t only13[] = {0x00, 0x2b, 0x00, 0x03, 0x02, 0xfe, 0xfc};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, only13,
                sizeof(only13));
    testrun(hello_offers(&h));

    const uint8_t last13[] = {0x00, 0x2b, 0x00, 0x07, 0x06, 0xfe,
                              0xff, 0xfe, 0xfd, 0xfe, 0xfc};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, last13,
                sizeof(last13));
    testrun(hello_offers(&h));

    // DTLS 1.2 only, TLS 1.3 (0x0304) is not DTLS 1.3
    const uint8_t only12[] = {0x00, 0x2b, 0x00, 0x03, 0x02, 0xfe, 0xfd};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, only12,
                sizeof(only12));
    testrun(!hello_offers(&h));

    const uint8_t tls13[] = {0x00, 0x2b, 0x00, 0x03, 0x02, 0x03, 0x04};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, tls13,
                sizeof(tls13));
    testrun(!hello_offers(&h));

    // 0xfe 0xfc over two versions is none
    const uint8_t shifted13[] = {0x00, 0x2b, 0x00, 0x05, 0x04,
                                 0x03, 0xfe, 0xfc, 0x03};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2,
                shifted13, sizeof(shifted13));
    testrun(!hello_offers(&h));

    // too short for one version
    const uint8_t short13[] = {0x00, 0x2b, 0x00, 0x02, 0x01, 0xfe};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, short13,
                sizeof(short13));
    testrun(!hello_offers(&h));

    // the length of the list is not the one of the extension
    hello_default(&h);
    versions = h.extensions + 2 + HELLO_VERSIONS;
    testrun(0x2b == h.buf[versions + 1]);
    h.buf[versions + 4] = 2;
    testrun(!hello_offers(&h));

    // an odd list
    const uint8_t odd13[] = {0x00, 0x2b, 0x00, 0x04, 0x03, 0xfe, 0xfc, 0xfe};
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, odd13,
                sizeof(odd13));
    testrun(!hello_offers(&h));

    /* A fragmented ClientHello: the extensions may be within the next
     * fragment, if the first one is no small one (512 bytes) */

    hello_big(&h);
    testrun(hello_offers(&h));
    testrun(h.compression - h.body >= 512);

    // ends with the cipher suites
    hello_fragment(&h, h.compression);
    testrun(hello_offers(&h));

    // ends within the compression methods
    hello_big(&h);
    hello_fragment(&h, h.compression + 1);
    testrun(hello_offers(&h));

    // ends with the compression methods, or within the length of the
    // extensions
    hello_big(&h);
    hello_fragment(&h, h.extensions);
    testrun(hello_offers(&h));

    hello_big(&h);
    hello_fragment(&h, h.extensions + 1);
    testrun(hello_offers(&h));

    // ends with the length of the extensions
    hello_big(&h);
    hello_fragment(&h, h.extensions + 2);
    testrun(hello_offers(&h));

    // ends within the header of the first extension, or within it
    hello_big(&h);
    hello_fragment(&h, h.extensions + 2 + 3);
    testrun(hello_offers(&h));

    hello_big(&h);
    hello_fragment(&h, h.extensions + 2 + 6);
    testrun(hello_offers(&h));

    // ends before supported_versions, or within it
    hello_big(&h);
    hello_fragment(&h, h.extensions + 2 + HELLO_VERSIONS);
    testrun(hello_offers(&h));

    hello_big(&h);
    hello_fragment(&h, h.extensions + 2 + HELLO_VERSIONS + 6);
    testrun(hello_offers(&h));

    /* what the fragment shows is checked anyway */

    // compression methods which are not the null method
    hello_big(&h);
    h.buf[h.compression + 1] = 1;
    hello_fragment(&h, h.extensions + 2);
    testrun(!hello_offers(&h));

    // no cipher suite of TLS 1.3
    hello_build(&h, 255, NULL, 0, 151, hello_extensions,
                sizeof(hello_extensions));
    testrun(h.compression - h.body >= 512);
    hello_fragment(&h, h.compression);
    testrun(!hello_offers(&h));

    // supported_versions without DTLS 1.3 within the fragment
    hello_build(&h, 255, hello_tls13_suite, sizeof(hello_tls13_suite), 150,
                only12, sizeof(only12));
    hello_lengths(&h, (h.end - h.body) + 100, h.end - h.body,
                  12 + (h.end - h.body));
    testrun(!hello_offers(&h));

    /* The guess is wrong for a ClientHello with supported_versions without
     * DTLS 1.3 after the first fragment: it is taken for DTLS 1.3, as
     * nothing of the next fragments is known. Callers bound the state they
     * keep for it. */

    hello_build(&h, 255, hello_tls13_suite, sizeof(hello_tls13_suite), 150,
                only12, sizeof(only12));
    testrun(!hello_offers(&h));
    hello_fragment(&h, h.extensions + 2);
    testrun(hello_offers(&h));

    // not for a small first fragment
    hello_build(&h, 0, hello_tls13_suite, sizeof(hello_tls13_suite), 2, only12,
                sizeof(only12));
    hello_fragment(&h, h.extensions + 2);
    testrun(!hello_offers(&h));

    /* All extensions are within the fragment, something else of the
     * message is missing: nothing is left to offer DTLS 1.3 */

    hello_build(&h, 255, hello_tls13_suite, sizeof(hello_tls13_suite), 150,
                hello_extensions, HELLO_VERSIONS);
    hello_lengths(&h, (h.end - h.body) + 100, h.end - h.body,
                  12 + (h.end - h.body));
    testrun(!hello_offers(&h));

    // an extension longer than the extensions, all of them received
    hello_big(&h);
    h.buf[h.extensions + 2 + 3] = 0x40;
    hello_lengths(&h, (h.end - h.body) + 100, h.end - h.body,
                  12 + (h.end - h.body));
    testrun(!hello_offers(&h));

    /* a message longer than a ClientHello is (16384) */

    hello_big(&h);
    hello_fragment(&h, h.extensions + 2);
    testrun(hello_offers(&h));

    hello_lengths(&h, 16384, h.extensions + 2 - h.body,
                  12 + h.extensions + 2 - h.body);
    testrun(hello_offers(&h));

    hello_lengths(&h, 16385, h.extensions + 2 - h.body,
                  12 + h.extensions + 2 - h.body);
    testrun(!hello_offers(&h));

    /* a small first fragment */

    hello_default(&h);
    testrun(h.end - h.body < 512);

    size_t cuts[] = {h.compression,
                     h.compression + 1,
                     h.extensions,
                     h.extensions + 1,
                     h.extensions + 2,
                     h.extensions + 2 + 3,
                     h.extensions + 2 + 6,
                     h.extensions + 2 + HELLO_VERSIONS,
                     h.extensions + 2 + HELLO_VERSIONS + 6};

    for (size_t i = 0; i < sizeof(cuts) / sizeof(cuts[0]); i++) {

        hello_default(&h);
        hello_fragment(&h, cuts[i]);
        testrun(!hello_offers(&h));
    }

    // supported_versions within a small first fragment
    hello_default(&h);
    hello_lengths(&h, (h.end - h.body) + 2000, h.end - h.body,
                  12 + (h.end - h.body));
    testrun(hello_offers(&h));

    /* A ClientHello of openssl without DTLS 1.3 is not taken for one, a
     * server hello is none */

    SSL_CTX *ctx = SSL_CTX_new(DTLS_client_method());
    testrun(ctx);
    testrun(1 == SSL_CTX_set_max_proto_version(ctx, DTLS1_2_VERSION));

    SSL *ssl = SSL_new(ctx);
    testrun(ssl);

    BIO *rbio = BIO_new(BIO_s_mem());
    BIO *wbio = BIO_new(BIO_s_mem());
    BIO_set_mem_eof_return(rbio, -1);
    BIO_set_mem_eof_return(wbio, -1);
    SSL_set_bio(ssl, rbio, wbio);
    SSL_set_connect_state(ssl);
    SSL_do_handshake(ssl);

    uint8_t real[4096] = {0};
    int bytes = BIO_read(wbio, real, sizeof(real));
    testrun(bytes > 59);
    testrun(22 == real[0]);
    testrun(1 == real[13]);
    testrun(!ov_dtls_client_hello_offers_dtls13(real, (size_t)bytes));

    SSL_free(ssl);
    SSL_CTX_free(ctx);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      BIO
 *
 *      ------------------------------------------------------------------------
 */

struct bio_written {

    int calls;
    int size;
    char data[32];
    int result;
};

static int bio_test_write(BIO *bio, const char *in, int size) {

    struct bio_written *written = BIO_get_data(bio);
    if (!written)
        return -1;

    written->calls++;
    written->size = size;
    memset(written->data, 0, sizeof(written->data));
    if ((size > 0) && ((size_t)size < sizeof(written->data)))
        memcpy(written->data, in, (size_t)size);

    return ov_dtls_bio_write_result(bio, written->result);
}

/*----------------------------------------------------------------------------*/

int check_bio_filter(void) {

    struct bio_written written = {0};

    /* the method */

    testrun(NULL == ov_dtls_bio_method_create("name", NULL));
    testrun(0 == ov_dtls_bio_free_cb(NULL));

    BIO_METHOD *method = ov_dtls_bio_method_create(NULL, bio_test_write);
    testrun(method);

    BIO *bio = BIO_new(method);
    testrun(bio);
    testrun(NULL == BIO_get_data(bio));
    BIO_set_data(bio, &written);

    written.result = 3;
    testrun(3 == BIO_write(bio, "abc", 3));
    testrun(1 == written.calls);
    testrun(3 == written.size);
    testrun(0 == strcmp(written.data, "abc"));
    testrun(!BIO_should_retry(bio));

    testrun(1 == BIO_flush(bio));
    testrun(0 == BIO_pending(bio));
    testrun(0 == BIO_wpending(bio));
    testrun(0 == BIO_ctrl(bio, BIO_CTRL_RESET, 0, NULL));

    /* a write which would block is to be done again, an error is not */

    written.result = -1;

    errno = EAGAIN;
    testrun(0 > BIO_write(bio, "abc", 3));
    testrun(BIO_should_write(bio));

    errno = EINTR;
    testrun(0 > BIO_write(bio, "abc", 3));
    testrun(BIO_should_write(bio));

    errno = ECONNREFUSED;
    testrun(0 > BIO_write(bio, "abc", 3));
    testrun(!BIO_should_retry(bio));

    // the retry of an earlier write is gone with the next one
    errno = EAGAIN;
    testrun(0 > BIO_write(bio, "abc", 3));
    testrun(BIO_should_write(bio));
    written.result = 2;
    testrun(2 == BIO_write(bio, "ab", 2));
    testrun(!BIO_should_retry(bio));

    // written, whatever errno is left of something else
    errno = EAGAIN;
    testrun(5 == ov_dtls_bio_write_result(bio, 5));
    testrun(!BIO_should_retry(bio));
    testrun(0 == ov_dtls_bio_write_result(bio, 0));
    testrun(!BIO_should_retry(bio));

    errno = 0;
    testrun(-1 == ov_dtls_bio_write_result(NULL, 5));

    /* The error given is the one which decides, whatever errno is left of
     * something else: a failure without a system call is no write to be
     * repeated, a send which would block is one with errno cleared */

    errno = EAGAIN;
    testrun(-1 == ov_dtls_bio_write_result_error(bio, -1, 0));
    testrun(!BIO_should_retry(bio));
    testrun(-1 == ov_dtls_bio_write_result_error(bio, -1, EPIPE));
    testrun(!BIO_should_retry(bio));

    errno = 0;
    testrun(-1 == ov_dtls_bio_write_result_error(bio, -1, EAGAIN));
    testrun(BIO_should_write(bio));
    testrun(-1 == ov_dtls_bio_write_result_error(bio, -1, EWOULDBLOCK));
    testrun(BIO_should_write(bio));
    testrun(-2 == ov_dtls_bio_write_result_error(bio, -2, EINTR));
    testrun(BIO_should_write(bio));

    // written: the flag of the write before is cleared, the error ignored
    testrun(4 == ov_dtls_bio_write_result_error(bio, 4, EAGAIN));
    testrun(!BIO_should_retry(bio));
    testrun(0 == ov_dtls_bio_write_result_error(bio, 0, EAGAIN));
    testrun(!BIO_should_retry(bio));

    testrun(-1 == ov_dtls_bio_write_result_error(NULL, 5, 0));
    testrun(-1 == ov_dtls_bio_write_result_error(NULL, -1, EAGAIN));
    testrun(0 == errno);

    testrun(1 == BIO_free(bio));
    BIO_meth_free(method);

    /* The filter: its method lives as long as somebody uses it or a BIO
     * of it is left */

    ov_dtls_bio_filter filter =
        OV_DTLS_BIO_FILTER_INIT("test filter", bio_test_write);
    ov_dtls_bio_filter no_write = OV_DTLS_BIO_FILTER_INIT("no write", NULL);

    testrun(!ov_dtls_bio_filter_init(NULL));
    testrun(!ov_dtls_bio_filter_init(&no_write));
    testrun(NULL == no_write.method);

    testrun(NULL == ov_dtls_bio_filter_create_bio(NULL, &written));

    // not used by anybody: no BIO
    testrun(NULL == ov_dtls_bio_filter_create_bio(&filter, &written));
    testrun(NULL == filter.method);

    ov_dtls_bio_filter_deinit(NULL);
    ov_dtls_bio_filter_deinit(&filter);
    testrun(0 == filter.users);

    testrun(ov_dtls_bio_filter_init(&filter));
    testrun(1 == filter.users);
    testrun(filter.method);

    BIO_METHOD *first = filter.method;

    testrun(ov_dtls_bio_filter_init(&filter));
    testrun(2 == filter.users);
    testrun(first == filter.method);

    written = (struct bio_written){.result = 4};

    BIO *one = ov_dtls_bio_filter_create_bio(&filter, &written);
    BIO *two = ov_dtls_bio_filter_create_bio(&filter, NULL);
    testrun(one);
    testrun(two);
    testrun(2 == filter.active_bios);
    testrun(&written == BIO_get_data(one));
    testrun(NULL == BIO_get_data(two));

    testrun(4 == BIO_write(one, "data", 4));
    testrun(1 == written.calls);
    testrun(0 == strcmp(written.data, "data"));

    // the BIO without data of its own
    testrun(0 > BIO_write(two, "data", 4));
    testrun(1 == written.calls);

    ov_dtls_bio_filter_deinit(&filter);
    testrun(1 == filter.users);
    testrun(first == filter.method);

    ov_dtls_bio_filter_deinit(&filter);
    testrun(0 == filter.users);

    // the BIOs are still usable
    testrun(first == filter.method);
    testrun(4 == BIO_write(one, "more", 4));
    testrun(2 == written.calls);

    // but no new ones are created
    testrun(NULL == ov_dtls_bio_filter_create_bio(&filter, &written));
    testrun(2 == filter.active_bios);

    testrun(1 == BIO_free(two));
    testrun(1 == filter.active_bios);
    testrun(first == filter.method);

    testrun(1 == BIO_free(one));
    testrun(0 == filter.active_bios);
    testrun(NULL == filter.method);

    // nothing below zero
    ov_dtls_bio_filter_deinit(&filter);
    testrun(0 == filter.users);

    /* the other order: the last BIO is gone before the last user */

    testrun(ov_dtls_bio_filter_init(&filter));
    testrun(filter.method);
    testrun(1 == filter.users);
    testrun(0 == filter.active_bios);

    one = ov_dtls_bio_filter_create_bio(&filter, &written);
    testrun(one);
    testrun(1 == filter.active_bios);
    testrun(1 == BIO_free(one));
    testrun(0 == filter.active_bios);
    testrun(filter.method);

    ov_dtls_bio_filter_deinit(&filter);
    testrun(NULL == filter.method);
    testrun(0 == filter.users);

    bio_filter_ex_free(NULL, NULL, NULL, 0, 0, NULL);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      SRTP, fingerprints, certificates
 *
 *      ------------------------------------------------------------------------
 */

int check_srtp_keys(void) {

    uint32_t keylen = 0;
    uint32_t saltlen = 0;

    SRTP_PROTECTION_PROFILE profile = {.name = "x",
                                       .id = SRTP_AES128_CM_SHA1_80};

    testrun(!srtp_get_key_length_of_profile(NULL, &keylen, &saltlen));
    testrun(!srtp_get_key_length_of_profile(&profile, NULL, &saltlen));
    testrun(!srtp_get_key_length_of_profile(&profile, &keylen, NULL));

    testrun(srtp_get_key_length_of_profile(&profile, &keylen, &saltlen));
    testrun((16 == keylen) && (14 == saltlen));

    keylen = saltlen = 0;
    profile.id = SRTP_AES128_CM_SHA1_32;
    testrun(srtp_get_key_length_of_profile(&profile, &keylen, &saltlen));
    testrun((16 == keylen) && (14 == saltlen));

    keylen = saltlen = 0;
    profile.id = SRTP_AEAD_AES_128_GCM;
    testrun(srtp_get_key_length_of_profile(&profile, &keylen, &saltlen));
    testrun((16 == keylen) && (12 == saltlen));

    keylen = saltlen = 0;
    profile.id = SRTP_AEAD_AES_256_GCM;
    testrun(srtp_get_key_length_of_profile(&profile, &keylen, &saltlen));
    testrun((32 == keylen) && (12 == saltlen));

    // a profile nobody knows the keys of
    keylen = saltlen = 77;
    profile.id = 0x7777;
    testrun(!srtp_get_key_length_of_profile(&profile, &keylen, &saltlen));
    profile.id = 0;
    testrun(!srtp_get_key_length_of_profile(&profile, &keylen, &saltlen));
    testrun((77 == keylen) && (77 == saltlen));

    /* The keys of a handshake: both sides export the same ones, the key
     * of the server is the key of the server for both. */

    ov_socket_data peer = {.host = "192.0.2.1", .port = 4000};

    struct handshake h = {0};

    ov_dtls *dtls = test_dtls(10, 20);
    testrun(dtls);

    testrun(handshake_create(&h, dtls));

    uint8_t server_key[2][OV_DTLS_KEY_MAX] = {0};
    uint8_t client_key[2][OV_DTLS_KEY_MAX] = {0};
    uint8_t server_salt[2][OV_DTLS_SALT_MAX] = {0};
    uint8_t client_salt[2][OV_DTLS_SALT_MAX] = {0};

    uint32_t key_len = OV_DTLS_KEY_MAX;
    uint32_t salt_len = OV_DTLS_SALT_MAX;

    // no handshake yet: no profile, no keys
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             server_key[0], server_salt[0],
                                             client_key[0], client_salt[0]));
    testrun(OV_DTLS_KEY_MAX == key_len);
    testrun(OV_DTLS_SALT_MAX == salt_len);

    testrun(1 == handshake_cookie_exchange(&h, &peer, &peer));

    for (size_t i = 0; i < 20; i++) {

        if (SSL_is_init_finished(h.server) && SSL_is_init_finished(h.client))
            break;

        SSL_do_handshake(h.server);
        handshake_transfer(h.server, h.client);
        SSL_do_handshake(h.client);
        handshake_transfer(h.client, h.server);
    }

    testrun(SSL_is_init_finished(h.server));
    testrun(SSL_is_init_finished(h.client));

    SRTP_PROTECTION_PROFILE *selected = SSL_get_selected_srtp_profile(h.server);
    testrun(selected);

    uint32_t expect_key = 0;
    uint32_t expect_salt = 0;
    testrun(srtp_get_key_length_of_profile(selected, &expect_key, &expect_salt));

    // what is missing
    testrun(NULL == ov_dtls_export_srtp_keys(NULL, &key_len, &salt_len,
                                             server_key[0], server_salt[0],
                                             client_key[0], client_salt[0]));
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, NULL, &salt_len,
                                             server_key[0], server_salt[0],
                                             client_key[0], client_salt[0]));
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, NULL,
                                             server_key[0], server_salt[0],
                                             client_key[0], client_salt[0]));
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             NULL, server_salt[0],
                                             client_key[0], client_salt[0]));
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             server_key[0], NULL,
                                             client_key[0], client_salt[0]));
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             server_key[0], server_salt[0],
                                             NULL, client_salt[0]));
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             server_key[0], server_salt[0],
                                             client_key[0], NULL));

    // buffers which are too small: nothing is written
    key_len = expect_key - 1;
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             server_key[0], server_salt[0],
                                             client_key[0], client_salt[0]));
    testrun(expect_key - 1 == key_len);

    key_len = OV_DTLS_KEY_MAX;
    salt_len = expect_salt - 1;
    testrun(NULL == ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                             server_key[0], server_salt[0],
                                             client_key[0], client_salt[0]));

    uint8_t zero[OV_DTLS_KEY_MAX] = {0};
    testrun(0 == memcmp(zero, server_key[0], sizeof(zero)));
    testrun(0 == memcmp(zero, client_key[0], sizeof(zero)));

    // the server
    key_len = OV_DTLS_KEY_MAX;
    salt_len = OV_DTLS_SALT_MAX;

    const char *name = ov_dtls_export_srtp_keys(h.server, &key_len, &salt_len,
                                                server_key[0], server_salt[0],
                                                client_key[0], client_salt[0]);
    testrun(name);
    testrun(0 == strcmp(name, selected->name));
    testrun(expect_key == key_len);
    testrun(expect_salt == salt_len);

    // the client, with buffers which fit exactly
    uint32_t client_key_len = expect_key;
    uint32_t client_salt_len = expect_salt;

    name = ov_dtls_export_srtp_keys(h.client, &client_key_len,
                                    &client_salt_len, server_key[1],
                                    server_salt[1], client_key[1],
                                    client_salt[1]);
    testrun(name);
    testrun(0 == strcmp(name, selected->name));
    testrun(expect_key == client_key_len);
    testrun(expect_salt == client_salt_len);

    testrun(0 == memcmp(server_key[0], server_key[1], OV_DTLS_KEY_MAX));
    testrun(0 == memcmp(client_key[0], client_key[1], OV_DTLS_KEY_MAX));
    testrun(0 == memcmp(server_salt[0], server_salt[1], OV_DTLS_SALT_MAX));
    testrun(0 == memcmp(client_salt[0], client_salt[1], OV_DTLS_SALT_MAX));

    // keys, and not the same ones for both directions
    testrun(0 != memcmp(zero, server_key[0], expect_key));
    testrun(0 != memcmp(zero, client_key[0], expect_key));
    testrun(0 != memcmp(server_key[0], client_key[0], expect_key));
    testrun(0 != memcmp(server_salt[0], client_salt[0], expect_salt));

    // nothing behind the lengths
    testrun(0 == memcmp(zero, server_key[0] + expect_key,
                        OV_DTLS_KEY_MAX - expect_key));

    handshake_free(&h);
    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_fingerprints(void) {

    FILE *fp = fopen(OV_TEST_CERT, "r");
    testrun(fp);
    X509 *cert = PEM_read_X509(fp, NULL, NULL, NULL);
    fclose(fp);
    testrun(cert);

    char out[OV_DTLS_FINGERPRINT_MAX] = {0};

    /* the format */

    const unsigned char digest[] = {0x00, 0x0a, 0xff};

    testrun(fingerprint_format_RFC8122("sha-256", digest, 3, out, sizeof(out)));
    testrun(0 == strcmp(out, "sha-256 00:0A:FF"));

    testrun(fingerprint_format_RFC8122("x", digest, 1, out, sizeof(out)));
    testrun(0 == strcmp(out, "x 00"));

    testrun(!fingerprint_format_RFC8122(NULL, digest, 3, out, sizeof(out)));
    testrun(!fingerprint_format_RFC8122("sha-256", NULL, 3, out, sizeof(out)));
    testrun(!fingerprint_format_RFC8122("sha-256", digest, 0, out, sizeof(out)));
    testrun(!fingerprint_format_RFC8122("sha-256", digest, 3, NULL, sizeof(out)));

    // "sha-256 00:0A:FF" and the zero are 17 bytes
    memset(out, 'x', sizeof(out));
    testrun(!fingerprint_format_RFC8122("sha-256", digest, 3, out, 16));
    testrun('x' == out[0]);
    testrun(fingerprint_format_RFC8122("sha-256", digest, 3, out, 17));
    testrun(0 == strcmp(out, "sha-256 00:0A:FF"));

    /* of a certificate */

    testrun(!ov_dtls_x509_fingerprint(NULL, OV_HASH_SHA256, out, sizeof(out)));
    testrun(!ov_dtls_x509_fingerprint(cert, OV_HASH_SHA256, NULL, sizeof(out)));
    testrun(!ov_dtls_x509_fingerprint(cert, OV_HASH_SHA256, out, 0));
    testrun(!ov_dtls_x509_fingerprint(cert, OV_HASH_UNSPEC, out, sizeof(out)));

    // 7 + 1 + 3 * 32 bytes
    testrun(!ov_dtls_x509_fingerprint(cert, OV_HASH_SHA256, out, 103));
    testrun(ov_dtls_x509_fingerprint(cert, OV_HASH_SHA256, out, 104));
    testrun(103 == strlen(out));
    testrun(0 == strncmp(out, "sha-256 ", 8));

    char from_file[OV_DTLS_FINGERPRINT_MAX] = {0};
    testrun(ov_dtls_cert_file_fingerprint(OV_TEST_CERT, OV_HASH_SHA256,
                                          from_file, sizeof(from_file)));
    testrun(0 == strcmp(out, from_file));

    testrun(!ov_dtls_cert_file_fingerprint(NULL, OV_HASH_SHA256, from_file,
                                           sizeof(from_file)));
    testrun(!ov_dtls_cert_file_fingerprint(OV_TEST_CERT, OV_HASH_SHA256,
                                           from_file, 0));
    testrun(!ov_dtls_cert_file_fingerprint("/nonexistent/cert.pem",
                                           OV_HASH_SHA256, from_file,
                                           sizeof(from_file)));

    /* The fingerprint of a peer: each hash which is accepted */

    ov_hash_function accepted[] = {OV_HASH_SHA256, OV_HASH_SHA384,
                                   OV_HASH_SHA512};

    /* Weak / deprecated fingerprint hashes (SHA-224) are rejected */
    {
        char sha224_fp[OV_DTLS_FINGERPRINT_MAX] = {0};
        testrun(ov_dtls_x509_fingerprint(cert, OV_HASH_SHA224, sha224_fp,
                                         sizeof(sha224_fp)));
        testrun(!ov_dtls_verify_peer_fingerprint(cert, sha224_fp));
    }

    for (size_t i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {

        char fingerprint[OV_DTLS_FINGERPRINT_MAX] = {0};

        testrun(ov_dtls_x509_fingerprint(cert, accepted[i], fingerprint,
                                         sizeof(fingerprint)));
        testrun(ov_dtls_verify_peer_fingerprint(cert, fingerprint));

        // lower case, as some peers send it
        char lower[OV_DTLS_FINGERPRINT_MAX] = {0};
        for (size_t k = 0; fingerprint[k]; k++)
            lower[k] = (char)tolower((unsigned char)fingerprint[k]);
        testrun(ov_dtls_verify_peer_fingerprint(cert, lower));

        // upper case
        for (size_t k = 0; fingerprint[k]; k++)
            lower[k] = (char)toupper((unsigned char)fingerprint[k]);
        testrun(ov_dtls_verify_peer_fingerprint(cert, lower));

        // each digit which differs
        size_t length = strlen(fingerprint);
        const char *hex = strchr(fingerprint, ' ') + 1;

        for (size_t k = (size_t)(hex - fingerprint); k < length; k++) {

            char changed[OV_DTLS_FINGERPRINT_MAX] = {0};
            memcpy(changed, fingerprint, length);
            changed[k] = ('0' == changed[k]) ? '1' : '0';
            testrun(!ov_dtls_verify_peer_fingerprint(cert, changed));
        }

        // a part of it
        char part[OV_DTLS_FINGERPRINT_MAX] = {0};
        memcpy(part, fingerprint, length - 3);
        testrun(!ov_dtls_verify_peer_fingerprint(cert, part));

        // more than it
        char more[OV_DTLS_FINGERPRINT_MAX + 8] = {0};
        snprintf(more, sizeof(more), "%s:00", fingerprint);
        testrun(!ov_dtls_verify_peer_fingerprint(cert, more));
    }

    testrun(ov_dtls_x509_fingerprint(cert, OV_HASH_SHA256, out, sizeof(out)));
    const char *hex = strchr(out, ' ') + 1;

    char string[2 * OV_DTLS_FINGERPRINT_MAX] = {0};

    testrun(!ov_dtls_verify_peer_fingerprint(NULL, out));
    testrun(!ov_dtls_verify_peer_fingerprint(cert, NULL));
    testrun(!ov_dtls_verify_peer_fingerprint(cert, ""));

    // without hash, without fingerprint
    testrun(!ov_dtls_verify_peer_fingerprint(cert, hex));
    testrun(!ov_dtls_verify_peer_fingerprint(cert, "sha-256"));
    testrun(!ov_dtls_verify_peer_fingerprint(cert, "sha-256 "));

    // the digest of some other hash under the name of this one
    snprintf(string, sizeof(string), "sha-384 %s", hex);
    testrun(!ov_dtls_verify_peer_fingerprint(cert, string));

    // names which are none of the accepted ones
    const char *names[] = {"sha-1", "md5",    "sha-25", "sha-2567",
                           "sha256", "sha-256x", "",     "x"};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {

        snprintf(string, sizeof(string), "%s %s", names[i], hex);
        testrun(!ov_dtls_verify_peer_fingerprint(cert, string));
    }

    // a weak hash is not accepted, even if its digest is the right one
    char sha1[OV_DTLS_FINGERPRINT_MAX] = {0};
    if (ov_dtls_x509_fingerprint(cert, OV_HASH_SHA1, sha1, sizeof(sha1)))
        testrun(!ov_dtls_verify_peer_fingerprint(cert, sha1));

    // a fingerprint longer than any
    memset(string, 0, sizeof(string));
    snprintf(string, sizeof(string), "sha-256 ");
    memset(string + 8, 'A', sizeof(string) - 9);
    testrun(!ov_dtls_verify_peer_fingerprint(cert, string));

    // the name without case
    snprintf(string, sizeof(string), "SHA-256 %s", hex);
    testrun(ov_dtls_verify_peer_fingerprint(cert, string));

    X509_free(cert);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_certificates(void) {

    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);

    testrun(!ov_dtls_ctx_load_certificates(NULL, OV_TEST_CERT, OV_TEST_CERT_KEY,
                                           "test"));
    testrun(!ov_dtls_ctx_load_certificates(ctx, NULL, OV_TEST_CERT_KEY, "test"));
    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, NULL, "test"));

    testrun(!load_certificates(NULL, NULL));
    testrun(!load_certificates(ctx, NULL));

    testrun(!ov_dtls_ctx_load_certificates(ctx, "/nonexistent/cert.pem",
                                           OV_TEST_CERT_KEY, "test"));
    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT,
                                           "/nonexistent/key.pem", "test"));

    // a key is no certificate, a certificate is no key
    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT_KEY,
                                           OV_TEST_CERT_KEY, "test"));
    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, OV_TEST_CERT,
                                           NULL));

    // nothing of the failures is left for the next call
    testrun(0 == ERR_peek_error());

    /* a key which is a key, but not the one of the certificate */

    char path[] = "/tmp/ov_dtls_test_key_XXXXXX";
    int fd = mkstemp(path);
    testrun(fd >= 0);

    EVP_PKEY *pkey = EVP_PKEY_Q_keygen(NULL, NULL, "EC", "P-256");
    testrun(pkey);

    FILE *fp = fdopen(fd, "w");
    testrun(fp);
    testrun(1 == PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL));
    fclose(fp);
    EVP_PKEY_free(pkey);

    SSL_CTX_free(ctx);
    ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);

    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, path, "test"));
    testrun(0 == ERR_peek_error());

    ov_dtls_config config = test_config();
    snprintf(config.key, PATH_MAX, "%s", path);
    testrun(NULL == ov_dtls_create(config));

    unlink(path);

    SSL_CTX_free(ctx);
    ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);

    // without label
    testrun(ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, OV_TEST_CERT_KEY,
                                          NULL));
    testrun(1 == SSL_CTX_check_private_key(ctx));
    testrun(SSL_CTX_get0_certificate(ctx));

    SSL_CTX_free(ctx);

    /* create: CA, SRTP profiles */

    config = test_config();
    snprintf(config.ca.file, PATH_MAX, "%s", OV_TEST_CERT);
    config.reconnect_interval_usec = 12345;

    ov_dtls *dtls = ov_dtls_create(config);
    testrun(dtls);
    testrun(0 == strcmp(OV_TEST_CERT, ov_dtls_get_verify_file(dtls)));
    testrun(0 == ov_dtls_get_verify_path(dtls)[0]);
    testrun(0 == strcmp(OV_DTLS_SRTP_PROFILES, ov_dtls_get_srtp_profile(dtls)));
    testrun(12345 == dtls->config.reconnect_interval_usec);
    testrun(OV_TIMER_INVALID != dtls->dtls.timer.key_renew);
    dtls = ov_dtls_free(dtls);

    // a CA which is none
    config = test_config();
    snprintf(config.ca.file, PATH_MAX, "%s", OV_TEST_CERT_KEY);
    testrun(NULL == ov_dtls_create(config));

    config = test_config();
    snprintf(config.ca.file, PATH_MAX, "/nonexistent/ca.pem");
    testrun(NULL == ov_dtls_create(config));

    // a directory of CAs
    config = test_config();
    snprintf(config.ca.path, PATH_MAX, "/tmp");
    dtls = ov_dtls_create(config);
    testrun(dtls);
    testrun(0 == strcmp("/tmp", ov_dtls_get_verify_path(dtls)));
    testrun(0 == ov_dtls_get_verify_file(dtls)[0]);
    dtls = ov_dtls_free(dtls);

    // one SRTP profile, and one nobody knows
    config = test_config();
    snprintf(config.srtp.profile, OV_DTLS_PROFILE_MAX, "SRTP_AES128_CM_SHA1_80");
    dtls = ov_dtls_create(config);
    testrun(dtls);
    testrun(0 == strcmp("SRTP_AES128_CM_SHA1_80",
                        ov_dtls_get_srtp_profile(dtls)));
    dtls = ov_dtls_free(dtls);

    config = test_config();
    snprintf(config.srtp.profile, OV_DTLS_PROFILE_MAX, "SRTP_NO_SUCH_PROFILE");
    testrun(NULL == ov_dtls_create(config));

    testrun(NULL == ov_dtls_get_verify_file(NULL));
    testrun(NULL == ov_dtls_get_verify_path(NULL));
    testrun(NULL == ov_dtls_get_srtp_profile(NULL));
    testrun(NULL == ov_dtls_get_ctx(NULL));

    /* the timer of the keys without what it needs */

    testrun(!renew_dtls_keys(1, NULL));
    testrun(!renew_cookie_keys(NULL));

    dtls = test_dtls(3, 20);
    testrun(dtls);

    uint32_t timer = dtls->dtls.timer.key_renew;
    testrun(!renew_dtls_keys(0, dtls));
    testrun(timer == dtls->dtls.timer.key_renew);
    testrun(0 == ov_dtls_cookie_store_previous_key_count(dtls->dtls.cookies));

    dtls = ov_dtls_free(dtls);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_value *config_object(const char *more) {

    char string[2 * PATH_MAX + 2048] = {0};

    snprintf(string, sizeof(string),
             "{\"certificate\":\"%s\",\"key\":\"%s\"%s%s}", OV_TEST_CERT,
             OV_TEST_CERT_KEY, more ? "," : "", more ? more : "");

    return ov_value_json_parse(string, strlen(string), ov_value_config_default(),
                               NULL);
}

/*----------------------------------------------------------------------------*/

int check_config_parse_object(void) {

    ov_dtls_config out = {0};
    ov_dtls_config empty = {0};

    ov_value *conf = config_object(NULL);
    testrun(conf);

    testrun(!ov_dtls_config_parse_object(NULL, "keys", NULL, true, &out));
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, NULL));

    /* without limits: what is not set is 0, to be set by the caller */

    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, false, &out));
    testrun(0 == strcmp(OV_TEST_CERT, out.cert));
    testrun(0 == strcmp(OV_TEST_CERT_KEY, out.key));
    testrun(0 == out.srtp.profile[0]);
    testrun(0 == out.ca.file[0]);
    testrun(0 == out.ca.path[0]);
    testrun(0 == out.dtls.keys.quantity);
    testrun(0 == out.dtls.keys.length);
    testrun(0 == out.dtls.keys.lifetime_usec);

    // with limits: the defaults
    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(OV_DTLS_KEYS_QUANTITY_DEFAULT == out.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_DEFAULT == out.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_DEFAULT == out.dtls.keys.lifetime_usec);

    // the SRTP profiles of the caller, if none are configured
    testrun(ov_dtls_config_parse_object(conf, "keys", "SRTP_DEFAULT", true,
                                        &out));
    testrun(0 == strcmp("SRTP_DEFAULT", out.srtp.profile));

    // which do not fit
    char profile[OV_DTLS_PROFILE_MAX + 2] = {0};
    memset(profile, 'p', OV_DTLS_PROFILE_MAX);
    testrun(!ov_dtls_config_parse_object(conf, "keys", profile, true, &out));
    testrun(0 == memcmp(&out, &empty, sizeof(out)));

    profile[OV_DTLS_PROFILE_MAX - 1] = 0;
    testrun(ov_dtls_config_parse_object(conf, "keys", profile, true, &out));
    testrun(OV_DTLS_PROFILE_MAX - 1 == strlen(out.srtp.profile));

    conf = ov_value_free(conf);

    conf = config_object("\"srtp\":\"SRTP_CONFIGURED\"");
    testrun(conf);
    testrun(ov_dtls_config_parse_object(conf, "keys", "SRTP_DEFAULT", true,
                                        &out));
    testrun(0 == strcmp("SRTP_CONFIGURED", out.srtp.profile));
    conf = ov_value_free(conf);

    /* CA: a file which is readable, a path which is a directory */

    conf = config_object("\"CA file\":\"" OV_TEST_CERT "\",\"CA path\":\"/tmp\"");
    testrun(conf);
    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(0 == strcmp(OV_TEST_CERT, out.ca.file));
    testrun(0 == strcmp("/tmp", out.ca.path));
    conf = ov_value_free(conf);

    conf = config_object("\"CA file\":\"/nonexistent/ca.pem\"");
    testrun(conf);
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(0 == memcmp(&out, &empty, sizeof(out)));
    conf = ov_value_free(conf);

    // a directory is no file
    conf = config_object("\"CA file\":\"/tmp\"");
    testrun(conf);
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    conf = ov_value_free(conf);

    // a file is no directory
    conf = config_object("\"CA path\":\"" OV_TEST_CERT "\"");
    testrun(conf);
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(0 == memcmp(&out, &empty, sizeof(out)));
    conf = ov_value_free(conf);

    conf = config_object("\"CA path\":\"/nonexistent/ca\"");
    testrun(conf);
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    conf = ov_value_free(conf);

    /* keys */

    conf = config_object(
        "\"keys\":{\"quantity\":7,\"length\":24,\"lifetime usec\":5000000},"
        "\"other\":{\"quantiy\":9,\"length\":30,\"lifetime\":7000000}");
    testrun(conf);

    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(7 == out.dtls.keys.quantity);
    testrun(24 == out.dtls.keys.length);
    testrun(5000000 == out.dtls.keys.lifetime_usec);

    // the keys of some other name, with the keys as they were written
    testrun(ov_dtls_config_parse_object(conf, "other", NULL, true, &out));
    testrun(9 == out.dtls.keys.quantity);
    testrun(30 == out.dtls.keys.length);
    testrun(7000000 == out.dtls.keys.lifetime_usec);

    // no name for the keys: none are read
    testrun(ov_dtls_config_parse_object(conf, NULL, NULL, false, &out));
    testrun(0 == out.dtls.keys.quantity);
    testrun(0 == out.dtls.keys.length);
    testrun(0 == out.dtls.keys.lifetime_usec);

    testrun(ov_dtls_config_parse_object(conf, "nothing", NULL, false, &out));
    testrun(0 == out.dtls.keys.quantity);

    conf = ov_value_free(conf);

    /* numbers which are too big: limited with limits, not set without */

    conf = config_object("\"keys\":{\"quantity\":1e30,\"length\":1e30,"
                         "\"lifetime usec\":1e30}");
    testrun(conf);

    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(OV_DTLS_KEYS_QUANTITY_MAX == out.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_MAX == out.dtls.keys.length);
    testrun((UINT64_C(1) << 53) == out.dtls.keys.lifetime_usec);

    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, false, &out));
    testrun(0 == out.dtls.keys.quantity);
    testrun(0 == out.dtls.keys.length);
    testrun(0 == out.dtls.keys.lifetime_usec);

    conf = ov_value_free(conf);

    // without limits the numbers are the ones of the config
    conf = config_object("\"keys\":{\"quantity\":100000,\"length\":1,"
                         "\"lifetime usec\":1}");
    testrun(conf);

    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, false, &out));
    testrun(100000 == out.dtls.keys.quantity);
    testrun(1 == out.dtls.keys.length);
    testrun(1 == out.dtls.keys.lifetime_usec);

    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(OV_DTLS_KEYS_QUANTITY_MAX == out.dtls.keys.quantity);
    testrun(OV_DTLS_KEYS_LENGTH_MIN == out.dtls.keys.length);
    testrun(OV_DTLS_KEYS_LIFETIME_MIN == out.dtls.keys.lifetime_usec);

    conf = ov_value_free(conf);

    /* number_from_value */

    ov_value *number = ov_value_number(-1);
    testrun(0 == number_from_value(number, 100, true));
    testrun(0 == number_from_value(number, 100, false));
    number = ov_value_free(number);

    number = ov_value_number(0.5);
    testrun(0 == number_from_value(number, 100, true));
    testrun(0 == number_from_value(number, 100, false));
    number = ov_value_free(number);

    number = ov_value_number(0);
    testrun(0 == number_from_value(number, 100, true));
    testrun(0 == number_from_value(number, 100, false));
    number = ov_value_free(number);

    number = ov_value_number(99.9);
    testrun(99 == number_from_value(number, 100, true));
    testrun(99 == number_from_value(number, 100, false));
    number = ov_value_free(number);

    number = ov_value_number(100);
    testrun(100 == number_from_value(number, 100, true));
    testrun(100 == number_from_value(number, 100, false));
    number = ov_value_free(number);

    number = ov_value_number(101);
    testrun(100 == number_from_value(number, 100, true));
    testrun(0 == number_from_value(number, 100, false));
    number = ov_value_free(number);

    ov_value *string = ov_value_string("17");
    testrun(0 == number_from_value(string, 100, true));
    testrun(0 == number_from_value(string, 100, false));
    string = ov_value_free(string);

    testrun(0 == number_from_value(NULL, 100, true));

    /* the config within the config of the interconnect */

    char nested[2 * PATH_MAX + 512] = {0};
    snprintf(nested, sizeof(nested),
             "{\"certificate\":\"/nonexistent/c\",\"key\":\"/nonexistent/k\","
             "\"interconnect\":{\"tls\":{\"dtls\":{\"certificate\":\"%s\","
             "\"key\":\"%s\",\"keys\":{\"quantity\":3}}}}}",
             OV_TEST_CERT, OV_TEST_CERT_KEY);

    conf = ov_value_json_parse(nested, strlen(nested), ov_value_config_default(),
                               NULL);
    testrun(conf);

    out = ov_dtls_config_from_value(conf);
    testrun(0 == strcmp(OV_TEST_CERT, out.cert));
    testrun(0 == strcmp(OV_TEST_CERT_KEY, out.key));
    testrun(3 == out.dtls.keys.quantity);

    conf = ov_value_free(conf);

    out = ov_dtls_config_from_value(NULL);
    testrun(0 == memcmp(&out, &empty, sizeof(out)));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      A loop which sets no timer (or records what it is asked for)
 *
 *      ------------------------------------------------------------------------
 */

static struct {

    uint32_t next; // id of the next timer set
    int calls;
    uint64_t usecs;
    void *data;
    bool (*callback)(uint32_t, void *);

} timer_spy;

static uint32_t timer_spy_set(ov_event_loop *loop, uint64_t usecs, void *data,
                              bool (*callback)(uint32_t, void *)) {

    UNUSED(loop);

    timer_spy.calls++;
    timer_spy.usecs = usecs;
    timer_spy.data = data;
    timer_spy.callback = callback;
    return timer_spy.next;
}

/* Sets the timer of a retry only, not the one of the lifetime */
static uint32_t timer_spy_set_retry_only(ov_event_loop *loop, uint64_t usecs,
                                         void *data,
                                         bool (*callback)(uint32_t, void *)) {

    uint32_t id = timer_spy_set(loop, usecs, data, callback);
    return (renew_dtls_keys == callback) ? OV_TIMER_INVALID : id;
}

/*----------------------------------------------------------------------------*/

int check_loop_without_timers(void) {

    ov_event_loop *fake = calloc(1, sizeof(ov_event_loop));
    testrun(fake);

    ov_dtls_config config = test_config();
    config.loop = fake;
    config.dtls.keys.quantity = 2;
    config.dtls.keys.length = 20;

    /* nothing to configure, and a loop which cannot set a timer */

    testrun(!configure_dtls(NULL));

    ov_dtls *none = calloc(1, sizeof(ov_dtls));
    testrun(none);
    testrun(!configure_dtls(none));
    testrun(NULL == none->dtls.ctx);
    testrun(NULL == none->dtls.cookies);
    none->config.loop = fake;
    testrun(!configure_dtls(none));
    testrun(NULL == none->dtls.ctx);
    testrun(NULL == none->dtls.cookies);
    free(none);

    testrun(NULL == ov_dtls_create(config));

    /* a loop which does not set the timer */

    memset(&timer_spy, 0, sizeof(timer_spy));
    timer_spy.next = OV_TIMER_INVALID;
    fake->timer.set = timer_spy_set;

    testrun(NULL == ov_dtls_create(config));
    testrun(1 == timer_spy.calls);

    /* a loop which does: the timer is the one to renew the keys */

    memset(&timer_spy, 0, sizeof(timer_spy));
    timer_spy.next = 7;

    ov_dtls *dtls = ov_dtls_create(config);
    testrun(dtls);
    testrun(1 == timer_spy.calls);
    testrun(7 == dtls->dtls.timer.key_renew);
    testrun(dtls == timer_spy.data);
    testrun(renew_dtls_keys == timer_spy.callback);
    testrun(dtls->config.dtls.keys.lifetime_usec == timer_spy.usecs);
    testrun(OV_DTLS_KEYS_LIFETIME_MIN <= timer_spy.usecs);

    unsigned char cookie[DTLS1_COOKIE_LENGTH] = {0};
    unsigned int cookie_len = 0;
    testrun(ov_dtls_cookie_store_generate_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, &cookie_len));

    // no timer id: nothing is renewed, no timer is set
    timer_spy.next = 8;
    testrun(!renew_dtls_keys(0, dtls));
    testrun(1 == timer_spy.calls);
    testrun(7 == dtls->dtls.timer.key_renew);

    // renewed once: the cookie is one of the previous keys
    testrun(renew_dtls_keys(7, dtls));
    testrun(2 == timer_spy.calls);
    testrun(8 == dtls->dtls.timer.key_renew);
    testrun(dtls == timer_spy.data);
    testrun(renew_dtls_keys == timer_spy.callback);
    testrun(ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));

    /* Keys which cannot be renewed are kept, and the timer is set again */

    testrun(!renew_cookie_keys(NULL));

    ov_dtls_cookie_store *cookies = dtls->dtls.cookies;
    dtls->dtls.cookies = NULL;
    testrun(!renew_cookie_keys(dtls));

    timer_spy.next = 9;
    testrun(renew_dtls_keys(8, dtls));
    testrun(3 == timer_spy.calls);
    testrun(9 == dtls->dtls.timer.key_renew);

    dtls->dtls.cookies = cookies;
    testrun(ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));

    size_t quantity = dtls->config.dtls.keys.quantity;
    dtls->config.dtls.keys.quantity = 0;
    timer_spy.next = 10;
    testrun(renew_dtls_keys(9, dtls));
    testrun(4 == timer_spy.calls);
    testrun(10 == dtls->dtls.timer.key_renew);
    testrun(ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));
    dtls->config.dtls.keys.quantity = quantity;

    /* The timer which is not set again: the keys are renewed, the id of
     * the timer which is done is not kept */

    timer_spy.next = OV_TIMER_INVALID;
    testrun(!renew_dtls_keys(10, dtls));
    // the timer of the lifetime, then the one of the retry
    testrun(6 == timer_spy.calls);
    testrun(rearm_renew_timer == timer_spy.callback);
    testrun(OV_DTLS_KEYS_RENEW_RETRY_USEC == timer_spy.usecs);
    testrun(OV_TIMER_INVALID == dtls->dtls.timer.key_renew);

    // (renewed twice: the cookie is none any more)
    testrun(!ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));

    timer_spy.next = 11;
    testrun(renew_dtls_keys(10, dtls));
    testrun(7 == timer_spy.calls);
    testrun(11 == dtls->dtls.timer.key_renew);

    /* The timer of the lifetime fails, its retry is set: it sets the timer
     * of the lifetime later, without renewing the keys again */

    testrun(ov_dtls_cookie_store_generate_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, &cookie_len));

    timer_spy.next = OV_TIMER_INVALID;
    testrun(!arm_renew_timer(dtls));
    testrun(9 == timer_spy.calls);
    timer_spy.next = 12;
    fake->timer.set = timer_spy_set_retry_only;
    testrun(!arm_renew_timer(dtls));
    fake->timer.set = timer_spy_set;
    testrun(11 == timer_spy.calls);
    testrun(12 == dtls->dtls.timer.key_renew);
    testrun(rearm_renew_timer == timer_spy.callback);
    testrun(dtls == timer_spy.data);

    testrun(!rearm_renew_timer(0, dtls));
    testrun(!rearm_renew_timer(12, NULL));
    timer_spy.next = 13;
    testrun(rearm_renew_timer(12, dtls));
    testrun(12 == timer_spy.calls);
    testrun(13 == dtls->dtls.timer.key_renew);
    testrun(renew_dtls_keys == timer_spy.callback);
    testrun(dtls->config.dtls.keys.lifetime_usec == timer_spy.usecs);
    // the keys are the same
    testrun(ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));

    /* Neither is set: the next handshake (ov_dtls_get_ctx) renews the keys
     * and sets the timer */

    timer_spy.next = OV_TIMER_INVALID;
    testrun(!renew_dtls_keys(13, dtls));
    testrun(14 == timer_spy.calls);
    testrun(OV_TIMER_INVALID == dtls->dtls.timer.key_renew);

    testrun(ov_dtls_cookie_store_generate_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, &cookie_len));

    timer_spy.next = 14;
    testrun(dtls->dtls.ctx == ov_dtls_get_ctx(dtls));
    testrun(15 == timer_spy.calls);
    testrun(14 == dtls->dtls.timer.key_renew);
    testrun(renew_dtls_keys == timer_spy.callback);

    // with a timer, nothing more
    testrun(dtls->dtls.ctx == ov_dtls_get_ctx(dtls));
    testrun(15 == timer_spy.calls);

    // renewed once
    testrun(ov_dtls_cookie_store_verify_for_peer(
        dtls->dtls.cookies, "192.0.2.1", 4000, cookie, cookie_len));

    // without loop there is no timer to set
    dtls->config.loop = NULL;
    testrun(!renew_dtls_keys(14, dtls));
    testrun(15 == timer_spy.calls);
    testrun(OV_TIMER_INVALID == dtls->dtls.timer.key_renew);
    testrun(dtls->dtls.ctx == ov_dtls_get_ctx(dtls));
    testrun(15 == timer_spy.calls);
    dtls->config.loop = fake;

    /* freed with a timer set, which the loop cannot unset */

    dtls->dtls.timer.key_renew = 11;
    testrun(NULL == fake->timer.unset);
    testrun(NULL == ov_dtls_free(dtls));
    testrun(15 == timer_spy.calls);

    free(fake);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_small_things(void) {

    /* log_openssl_error: takes the errors of openssl, all of them */

    ERR_clear_error();
    log_openssl_error("nothing queued", NULL);
    testrun(0 == ERR_peek_error());

    ERR_raise(ERR_LIB_USER, ERR_R_INTERNAL_ERROR);
    ERR_raise(ERR_LIB_USER, ERR_R_PASSED_NULL_PARAMETER);
    testrun(0 != ERR_peek_error());
    log_openssl_error("two queued", "/some/path");
    testrun(0 == ERR_peek_error());

    ERR_raise(ERR_LIB_USER, ERR_R_INTERNAL_ERROR);
    log_openssl_error("one queued", NULL);
    testrun(0 == ERR_peek_error());

    /* ov_dtls_bio_write_result: to be done again if it would block */

    BIO *bio = BIO_new(BIO_s_mem());
    testrun(bio);

    errno = EINTR;
    testrun(-1 == ov_dtls_bio_write_result(bio, -1));
    testrun(BIO_should_write(bio));

    errno = EPIPE;
    testrun(-1 == ov_dtls_bio_write_result(bio, -1));
    testrun(!BIO_should_retry(bio));

    errno = EWOULDBLOCK;
    testrun(-7 == ov_dtls_bio_write_result(bio, -7));
    testrun(BIO_should_write(bio));

    errno = EAGAIN;
    testrun(-1 == ov_dtls_bio_write_result(bio, -1));
    testrun(BIO_should_write(bio));

    errno = 0;
    testrun(-1 == ov_dtls_bio_write_result(bio, -1));
    testrun(!BIO_should_retry(bio));

    // nothing written is no error
    errno = EINTR;
    testrun(0 == ov_dtls_bio_write_result(bio, 0));
    testrun(!BIO_should_retry(bio));
    errno = 0;

    testrun(1 == BIO_free(bio));

    /* number_from_value: numbers which are none */

    double no_number[] = {INFINITY, -INFINITY, NAN};

    for (size_t i = 0; i < sizeof(no_number) / sizeof(no_number[0]); i++) {

        ov_value *number = ov_value_number(no_number[i]);
        testrun(number);
        testrun(0 == number_from_value(number, 100, true));
        testrun(0 == number_from_value(number, 100, false));
        number = ov_value_free(number);
    }

    /* SRTP profiles of a config which are longer than any list of them */

    char profile[OV_DTLS_PROFILE_MAX + 16] = {0};
    char more[OV_DTLS_PROFILE_MAX + 64] = {0};
    ov_dtls_config out = {0};

    memset(profile, 'P', OV_DTLS_PROFILE_MAX - 1);
    snprintf(more, sizeof(more), "\"srtp\":\"%s\"", profile);

    ov_value *conf = config_object(more);
    testrun(conf);
    testrun(ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(0 == strcmp(profile, out.srtp.profile));
    conf = ov_value_free(conf);

    memset(profile, 'P', OV_DTLS_PROFILE_MAX);
    snprintf(more, sizeof(more), "\"srtp\":\"%s\"", profile);

    conf = config_object(more);
    testrun(conf);
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
    testrun(!ov_dtls_config_parse_object(conf, NULL, "ignored", false, &out));
    conf = ov_value_free(conf);

    // the same for the default of the caller
    conf = config_object(NULL);
    testrun(conf);
    testrun(!ov_dtls_config_parse_object(conf, "keys", profile, true, &out));
    profile[OV_DTLS_PROFILE_MAX - 1] = 0;
    testrun(ov_dtls_config_parse_object(conf, "keys", profile, true, &out));
    testrun(0 == strcmp(profile, out.srtp.profile));
    conf = ov_value_free(conf);

    /* A BIO of a filter which is gone, without any counted: nothing below
     * zero, and the method is kept for its user */

    ov_dtls_bio_filter filter =
        OV_DTLS_BIO_FILTER_INIT("small filter", bio_test_write);

    testrun(ov_dtls_bio_filter_init(&filter));
    testrun(filter.method);
    testrun(1 == filter.users);
    testrun(0 == filter.active_bios);

    bio_filter_ex_free(NULL, &filter, NULL, 0, 0, NULL);
    testrun(0 == filter.active_bios);
    testrun(1 == filter.users);
    testrun(filter.method);

    // no BIO of a filter nobody uses
    ov_dtls_bio_filter_deinit(&filter);
    testrun(NULL == filter.method);
    testrun(NULL == ov_dtls_bio_filter_create_bio(&filter, NULL));
    testrun(0 == filter.active_bios);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Why a key is refused is told by errno: of any it was said that it is no
 * regular file, or others may access it (also of one of another owner) */
int check_config_key_reason(void) {

    char path[] = "/tmp/ov_dtls_key_reason_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    ov_value *conf = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE,
                                ov_value_string(OV_TEST_CERT)));
    testrun(ov_value_object_set(conf, OV_KEY_KEY, ov_value_string(path)));

    FILE *file = tmpfile();
    testrun(file);
    ov_log_output output = {.filehandle = fileno(file)};
    ov_log_set_output("ov_dtls.c", "ov_dtls_config_parse_object", OV_LOG_ERR,
                      output);

    // refused by its owner (as root only), else by its mode
    if (0 == geteuid()) {
        testrun(0 == fchown(fd, 1, (gid_t)-1));
    } else {
        testrun(0 == fchmod(fd, 0644));
    }

    ov_dtls_config out = {0};
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));

    output.filehandle = STDERR_FILENO;
    ov_log_set_output("ov_dtls.c", "ov_dtls_config_parse_object", OV_LOG_ERR,
                      output);

    char log[4096] = {0};
    char expect[128] = {0};
    rewind(file);
    testrun(0 < fread(log, 1, sizeof(log) - 1, file));
    testrun(strstr(log, "SSL config cannot read key"));
    testrun(strstr(log, ov_arch_strerror(EPERM, expect, sizeof(expect))));
    testrun(!strstr(log, "regular file"));
    fclose(file);

    conf = ov_value_free(conf);
    close(fd);
    unlink(path);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A key others may access, or its group may write to, is refused (it was
 * loaded silently up to 4.6.7, unlike the ones of ov_io); the key used is
 * read from the descriptor checked */
int check_private_key_mode(void) {

    char path[] = "/tmp/ov_dtls_key_mode_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);

    uint8_t *key = NULL;
    size_t size = 0;
    testrun(OV_FILE_SUCCESS == ov_file_read(OV_TEST_CERT_KEY, &key, &size));
    testrun(size == (size_t)write(fd, key, size));
    close(fd);
    free(key);
    key = NULL;

    testrun(-1 == ov_dtls_private_key_open(NULL));
    testrun(EINVAL == errno);
    testrun(-1 == ov_dtls_private_key_open(""));
    testrun(!ov_dtls_ctx_use_private_key_file(NULL, path));

    static const struct {
        mode_t mode;
        bool accepted;
    } modes[] = {
        {0600, true},  {0400, true},  {0640, true},  {0644, false},
        {0604, false}, {0602, false}, {0601, false}, {0620, false},
        {0660, false}, {0666, false},
    };

    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {

        testrun(0 == chmod(path, modes[i].mode));

        errno = 0;
        fd = ov_dtls_private_key_open(path);
        testrun(modes[i].accepted == (0 <= fd));
        if (0 <= fd) {
            // blocking, close-on-exec
            testrun(0 == (fcntl(fd, F_GETFL) & O_NONBLOCK));
            testrun(0 != (fcntl(fd, F_GETFD) & FD_CLOEXEC));
            close(fd);
        } else {
            testrun(EPERM == errno);
        }

        SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
        testrun(ctx);
        testrun(modes[i].accepted == ov_dtls_ctx_use_private_key_file(ctx, path));
        testrun(modes[i].accepted ==
                ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, path, "test"));
        if (modes[i].accepted)
            testrun(1 == SSL_CTX_check_private_key(ctx));
        testrun(0 == ERR_peek_error());
        SSL_CTX_free(ctx);

        // the config check refuses it too
        ov_value *conf = ov_value_object();
        testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE,
                                    ov_value_string(OV_TEST_CERT)));
        testrun(ov_value_object_set(conf, OV_KEY_KEY, ov_value_string(path)));
        ov_dtls_config out = {0};
        testrun(modes[i].accepted ==
                ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));
        conf = ov_value_free(conf);
    }

    // of another user than root and the effective one: refused
    testrun(0 == chmod(path, 0600));
    if (0 == geteuid()) {
        testrun(0 == chown(path, 1, (gid_t)-1));
        errno = 0;
        testrun(-1 == ov_dtls_private_key_open(path));
        testrun(EPERM == errno);
        testrun(0 == chown(path, 0, (gid_t)-1));
        fd = ov_dtls_private_key_open(path);
        testrun(0 <= fd);
        close(fd);
    } else {
        // of the user running the test
        fd = ov_dtls_private_key_open(path);
        testrun(0 <= fd);
        close(fd);
        testrun_log("not root: key of another user not tested");
    }

    // no key in it: refused by OpenSSL, its errors are queued
    testrun(0 == chmod(path, 0600));
    testrun(0 == truncate(path, 0));
    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);
    testrun(!ov_dtls_ctx_use_private_key_file(ctx, path));
    ERR_clear_error();
    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, path, "test"));
    testrun(0 == ERR_peek_error());
    SSL_CTX_free(ctx);

    testrun(0 == unlink(path));

    // gone
    testrun(-1 == ov_dtls_private_key_open(path));
    testrun(ENOENT == errno);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* An ACL with one named entry (the only one, none for no ACL).
 *
 * @returns false if there are none in /tmp */
static bool set_key_acl(const char *path, const char *who, uint32_t id,
                        uint8_t perm) {

#if defined(__APPLE__)

    char command[256] = {0};
    snprintf(command, sizeof(command), "/bin/chmod -N %s", path);
    if (0 != system(command))
        return false;

    (void)id;
    snprintf(command, sizeof(command), "/bin/chmod +a '%s allow %s' %s", who,
             (4 == perm) ? "read" : "write", path);
    return 0 == system(command);

#elif defined(__linux__)

    /* linux/posix_acl_xattr.h: version, then tag, permissions and id of each
     * entry, sorted by the tag, little endian */
    const bool group = ('g' == who[0]);
    const uint8_t i[4] = {(uint8_t)id, (uint8_t)(id >> 8),
                          (uint8_t)(id >> 16), (uint8_t)(id >> 24)};
    const uint8_t acl[] = {
        2,    0, 0, 0, // version
        0x01, 0, 6, 0, 0xff, 0xff, 0xff, 0xff, // owner
        group ? 0x04 : 0x02, 0, group ? 0 : perm, 0,
        group ? 0xff : i[0], group ? 0xff : i[1], group ? 0xff : i[2],
        group ? 0xff : i[3], // the group of the file, or the user
        group ? 0x08 : 0x04, 0, group ? perm : 0, 0,
        group ? i[0] : 0xff, group ? i[1] : 0xff, group ? i[2] : 0xff,
        group ? i[3] : 0xff, // the named group, or the one of the file
        0x10, 0, 4, 0, 0xff, 0xff, 0xff, 0xff,  // mask, the mode is 0640
        0x20, 0, 0, 0, 0xff, 0xff, 0xff, 0xff}; // others

    return 0 == setxattr(path, "system.posix_acl_access", acl, sizeof(acl), 0);

#else

    (void)path;
    (void)who;
    (void)id;
    (void)perm;
    return false;

#endif
}

/*----------------------------------------------------------------------------*/

/* A key named users or groups may read or write by an ACL */
int check_private_key_acl(void) {

    char path[] = "/tmp/ov_dtls_key_acl_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    close(fd);

    const struct {
        const char *who;
        uint32_t id;
        uint8_t perm;
        bool accepted;
    } cases[] = {
        {"user:nobody", 65534, 4, 65534 == geteuid()},
        {"user:root", 0, 4, true},
        {"user:self", (uint32_t)geteuid(), 4, true},
#if defined(__APPLE__)
        {"user:nobody", 65534, 2, false},
        {"group:everyone", 12, 4, false},
        {"group:staff", 20, 4, false},
#else
        {"group:none", 4294967290u, 4, false},
        {"group:self", (uint32_t)getegid(), 4, true},
#endif
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        const char *who = cases[i].who;

#if defined(__APPLE__)
        char self[128] = {0};
        if (0 == strcmp(who, "user:self")) {
            const struct passwd *user = getpwuid(geteuid());
            testrun(user);
            snprintf(self, sizeof(self), "user:%s", user->pw_name);
            who = self;
        }
#endif

        if (!set_key_acl(path, who, cases[i].id, cases[i].perm)) {
            testrun(0 == i);
            testrun(0 == unlink(path));
            return testrun_log_skipped("no ACLs in /tmp");
        }

        errno = 0;
        fd = ov_dtls_private_key_open(path);
        testrun(cases[i].accepted == (0 <= fd));
        testrun(cases[i].accepted || (EPERM == errno));
        if (0 <= fd)
            close(fd);
    }

    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_reject_fifo_cert_and_key(void) {

    char fifo[128] = {0};
    snprintf(fifo, sizeof(fifo), "/tmp/ov_dtls_fifo_test_%d", (int)getpid());
    unlink(fifo);
    testrun(0 == mkfifo(fifo, 0600));

    char fp[OV_DTLS_FINGERPRINT_MAX] = {0};
    testrun(!ov_dtls_cert_file_fingerprint(fifo, OV_HASH_SHA256, fp,
                                           sizeof(fp)));

    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    testrun(ctx);
    testrun(!ov_dtls_ctx_load_certificates(ctx, fifo, OV_TEST_CERT_KEY,
                                           "TEST"));
    testrun(!ov_dtls_ctx_load_certificates(ctx, OV_TEST_CERT, fifo, "TEST"));
    errno = 0;
    testrun(-1 == ov_dtls_private_key_open(fifo));
    testrun(EINVAL == errno);
    SSL_CTX_free(ctx);

    ov_dtls_config out = {0};
    ov_value *conf = ov_value_object();
    testrun(conf);
    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE,
                                ov_value_string(fifo)));
    testrun(ov_value_object_set(conf, OV_KEY_KEY,
                                ov_value_string(OV_TEST_CERT_KEY)));
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));

    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE,
                                ov_value_string(OV_TEST_CERT)));
    testrun(ov_value_object_set(conf, OV_KEY_KEY, ov_value_string(fifo)));
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));

    testrun(ov_value_object_set(conf, OV_KEY_KEY,
                                ov_value_string(OV_TEST_CERT_KEY)));
    testrun(ov_value_object_set(conf, OV_KEY_CA_FILE, ov_value_string(fifo)));
    testrun(!ov_dtls_config_parse_object(conf, "keys", NULL, true, &out));

    conf = ov_value_free(conf);
    unlink(fifo);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A context with a certificate (and one of a chain) which expire in these
 * seconds; chain 0: none */
static SSL_CTX *context_expires(long seconds, long chain) {

    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    EVP_PKEY *key = EVP_EC_gen("P-256");

    for (int i = 0; ctx && key && (i < 2); i++) {

        if ((1 == i) && (0 == chain))
            break;

        X509 *cert = X509_new();
        ASN1_INTEGER_set(X509_get_serialNumber(cert), i + 1);
        X509_gmtime_adj(X509_getm_notBefore(cert), -100 * 24 * 3600);
        X509_gmtime_adj(X509_getm_notAfter(cert), (0 == i) ? seconds : chain);
        X509_set_pubkey(cert, key);

        X509_NAME *name = X509_NAME_new();
        X509_NAME_add_entry_by_txt(
            name, "CN", MBSTRING_ASC,
            (const unsigned char *)((0 == i) ? "own" : "between"), -1, -1, 0);
        X509_set_subject_name(cert, name);
        X509_NAME_free(name);

        X509_sign(cert, key, EVP_sha256());

        if (0 == i)
            SSL_CTX_use_certificate(ctx, cert);
        else
            SSL_CTX_add1_chain_cert(ctx, cert);

        X509_free(cert);
    }

    EVP_PKEY_free(key);
    return ctx;
}

/*----------------------------------------------------------------------------*/

/* What is logged for it, with none (if any) not in it */
static bool expiry_logs(SSL_CTX *ctx, const char *text, const char *none) {

    char out[1000] = {0};

    FILE *file = tmpfile();
    if (!file)
        return false;

    ov_log_output log = {.filehandle = fileno(file)};
    ov_log_set_output("ov_dtls.c", 0, OV_LOG_INFO, log);

    const bool logged = ov_dtls_ctx_log_expiry(ctx, "some.crt");

    log.filehandle = STDERR_FILENO;
    ov_log_set_output("ov_dtls.c", 0, OV_LOG_INFO, log);

    rewind(file);
    const size_t got = fread(out, 1, sizeof(out) - 1, file);
    fclose(file);

    return logged && (0 < got) && strstr(out, "some.crt") &&
           (NULL != strstr(out, text)) && (!none || !strstr(out, none));
}

/*----------------------------------------------------------------------------*/

int check_certificate_expiry(void) {

    const long day = 24 * 3600;

    struct {
        long seconds;
        long chain;
        int days;
        const char *text;
        const char *none;
    } cases[] = {
        {100 * day + 3600, 0, 100, "expires in 100 days", NULL},
        {30 * day + 3600, 0, 30, "expires in 30 days", NULL},
        {29 * day + 3600, 0, 29, "expires in 29 day(s)", NULL},
        {3600, 0, 0, "expires in 0 day(s)", NULL},
        {-3600, 0, -1, "is EXPIRED since 0 day(s)", NULL},
        {-3 * day - 3600, 0, -4, "is EXPIRED since 3 day(s)", NULL},
        {-3 * day, 0, -4, "is EXPIRED since 3 day(s)", NULL},
        // one of the chain is told on its own: a warning, never an error
        {100 * day + 3600, 5 * day + 3600, 5, "some.crt expires in 100 days", NULL},
        {100 * day + 3600, 5 * day + 3600, 5,
         "/CN=between of its chain expires in 5 day(s)", "EXPIRED"},
        {100 * day + 3600, -3 * day - 3600, -4, "some.crt expires in 100 days",
         "is used once"},
        {100 * day + 3600, -3 * day - 3600, -4,
         "/CN=between of its chain is EXPIRED since 3 day(s)", "is used once"},
        {-3600, -3 * day - 3600, -4, "some.crt is EXPIRED since 0 day(s)", NULL},
        {-3600, -3 * day - 3600, -4,
         "/CN=between of its chain is EXPIRED since 3 day(s)", NULL},
        {5 * day + 3600, 100 * day, 5, "some.crt expires in 5 day(s)",
         "chain"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        SSL_CTX *ctx = context_expires(cases[i].seconds, cases[i].chain);
        testrun(ctx);

        int days = 0;
        testrun(ov_dtls_ctx_certificate_days(ctx, &days));
        testrun(cases[i].days == days);
        testrun(expiry_logs(ctx, cases[i].text, cases[i].none));
        testrun(0 == ERR_peek_error());
        SSL_CTX_free(ctx);
    }

    // none
    int days = 0;
    uint64_t last = 0;
    SSL_CTX *ctx = SSL_CTX_new(DTLS_server_method());
    testrun(!ov_dtls_ctx_certificate_days(NULL, &days));
    testrun(!ov_dtls_ctx_certificate_days(ctx, NULL));
    testrun(!ov_dtls_ctx_certificate_days(ctx, &days));
    testrun(!ov_dtls_ctx_log_expiry(ctx, "none"));
    testrun(!ov_dtls_ctx_log_expiry_daily(ctx, "none", &last));
    testrun(0 == last);
    testrun(0 == ERR_peek_error());
    SSL_CTX_free(ctx);

    // once a day, also if the clock was set back
    ctx = context_expires(day, 0);
    testrun(!ov_dtls_ctx_log_expiry_daily(NULL, "a", &last));
    testrun(!ov_dtls_ctx_log_expiry_daily(ctx, "a", NULL));
    testrun(ov_dtls_ctx_log_expiry_daily(ctx, "a", &last));
    testrun(0 != last);
    testrun(!ov_dtls_ctx_log_expiry_daily(ctx, "a", &last));
    last -= 24ULL * 3600 * 1000 * 1000;
    testrun(ov_dtls_ctx_log_expiry_daily(ctx, "a", &last));
    last += 3600ULL * 1000 * 1000;
    testrun(ov_dtls_ctx_log_expiry_daily(ctx, NULL, &last));
    SSL_CTX_free(ctx);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();
    testrun_test(test_copy_certificates);
    testrun_test(test_init);
    testrun_test(test_ov_dtls_create);
    testrun_test(test_ov_dtls_get_fingerprint);
    testrun_test(test_ov_dtls_config_from_value);
    testrun_test(check_cookie_keys);
    testrun_test(check_cookie_key_selection);
    testrun_test(check_cookie_peer_binding);
    testrun_test(check_cookie_key_renewal);
    testrun_test(check_key_renew_timer);
    testrun_test(check_instances);
    testrun_test(check_handshake_with_cookie);
    testrun_test(check_client_hello_offers_dtls13);
    testrun_test(check_client_hello_cookie);
    testrun_test(check_bio_filter);
    testrun_test(check_srtp_keys);
    testrun_test(check_fingerprints);
    testrun_test(check_certificates);
    testrun_test(check_certificate_expiry);
    testrun_test(check_config_parse_object);
    testrun_test(check_loop_without_timers);
    testrun_test(check_small_things);
    testrun_test(check_reject_fifo_cert_and_key);
    testrun_test(check_private_key_mode);
    testrun_test(check_private_key_acl);
    testrun_test(check_config_key_reason);
    testrun_test(test_cleanup);

    testrun_test(test_remove_certificates);

    return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
