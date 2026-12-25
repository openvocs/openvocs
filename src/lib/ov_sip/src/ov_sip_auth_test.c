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
        @file           ov_sip_auth_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        Unit tests for ov_sip_auth.c.

        ------------------------------------------------------------------------
*/
#include "ov_sip_auth.c"
#include <ctype.h>
#include <ov_test/testrun.h>

#define P(string) ov_sip_pointer_from_string(string)

#define ITEMS(array) (sizeof(array) / sizeof(array[0]))

static const ov_sip_auth_algorithm all_algorithms[] = {
    OV_SIP_AUTH_MD5,        OV_SIP_AUTH_MD5_SESS,
    OV_SIP_AUTH_SHA256,     OV_SIP_AUTH_SHA256_SESS,
    OV_SIP_AUTH_SHA512_256, OV_SIP_AUTH_SHA512_256_SESS};

static const uint8_t test_secret[] = "0123456789abcdef0123456789abcdef";
#define TEST_SECRET_LEN (sizeof(test_secret) - 1)

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

/*
 *      Parse a copy of string which is exactly as long as the string and
 *      NOT zero terminated: a read behind the length is a read behind the
 *      allocation.
 */
static bool challenge_parses(const char *string) {

    ov_sip_auth_challenge challenge = {0};

    size_t length = strlen(string);
    uint8_t *copy = malloc(length ? length : 1);

    if (!copy)
        return false;

    memcpy(copy, string, length);

    bool result = ov_sip_auth_challenge_parse(
        (ov_memory_pointer){.start = copy, .length = length}, &challenge);

    free(copy);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool credentials_parse(const char *string) {

    ov_sip_auth_credentials credentials = {0};

    size_t length = strlen(string);
    uint8_t *copy = malloc(length ? length : 1);

    if (!copy)
        return false;

    memcpy(copy, string, length);

    bool result = ov_sip_auth_credentials_parse(
        (ov_memory_pointer){.start = copy, .length = length}, &credentials);

    free(copy);
    return result;
}

/*----------------------------------------------------------------------------*/

/* H(text) as hex string, with the one shot function of OpenSSL */
static bool ref_hash(const EVP_MD *md, const char *text, char *hex) {

    unsigned char raw[EVP_MAX_MD_SIZE] = {0};
    unsigned int length = 0;

    if (1 != EVP_Digest(text, strlen(text), raw, &length, md, NULL))
        return false;

    for (unsigned int i = 0; i < length; i++)
        snprintf(hex + 2 * i, 3, "%02x", raw[i]);

    return true;
}

/*----------------------------------------------------------------------------*/

/*
 *      The response of RFC 7616 3.4.1, computed step by step and
 *      independent of the implementation.
 *
 *      @param qop  NULL for the response of RFC 2069
 *      @param out  buffer of at least 65 bytes
 */
static bool ref_response(const EVP_MD *md, bool sess, const char *qop,
                         const char *user, const char *realm,
                         const char *password, const char *nonce,
                         const char *nc, const char *cnonce,
                         const char *method, const char *uri,
                         const char *body, char *out) {

    char text[4096] = {0};
    char ha1[65] = {0};
    char ha2[65] = {0};
    char hbody[65] = {0};

    /* A1 = user ":" realm ":" password */

    snprintf(text, sizeof(text), "%s:%s:%s", user, realm, password);

    if (!ref_hash(md, text, ha1))
        return false;

    if (sess) {

        /* A1 = H( user ":" realm ":" password ) ":" nonce ":" cnonce */

        snprintf(text, sizeof(text), "%s:%s:%s", ha1, nonce, cnonce);

        if (!ref_hash(md, text, ha1))
            return false;
    }

    if (qop && (0 == strcmp(qop, "auth-int"))) {

        /* A2 = method ":" uri ":" H(body) */

        if (!ref_hash(md, body ? body : "", hbody))
            return false;

        snprintf(text, sizeof(text), "%s:%s:%s", method, uri, hbody);

    } else {

        /* A2 = method ":" uri */

        snprintf(text, sizeof(text), "%s:%s", method, uri);
    }

    if (!ref_hash(md, text, ha2))
        return false;

    if (qop) {

        /* H(A1) ":" nonce ":" nc ":" cnonce ":" qop ":" H(A2) */

        snprintf(text, sizeof(text), "%s:%s:%s:%s:%s:%s", ha1, nonce, nc,
                 cnonce, qop, ha2);

    } else {

        /* H(A1) ":" nonce ":" H(A2) */

        snprintf(text, sizeof(text), "%s:%s:%s", ha1, nonce, ha2);
    }

    return ref_hash(md, text, out);
}

/*----------------------------------------------------------------------------*/

/* The input of the example of RFC 7616 3.9.1 */
static ov_sip_auth_input input_rfc7616(ov_sip_auth_algorithm algorithm,
                                       ov_sip_auth_qop qop) {

    return (ov_sip_auth_input){
        .algorithm = algorithm,
        .qop = qop,
        .username = P("Mufasa"),
        .realm = P("http-auth@example.org"),
        .password = P("Circle of Life"),
        .nonce = P("7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v"),
        .cnonce = P("f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ"),
        .nonce_count = 1,
        .method = P("GET"),
        .uri = P("/dir/index.html")};
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_sip_auth_algorithm_to_string(void) {

    testrun(NULL ==
            ov_sip_auth_algorithm_to_string(OV_SIP_AUTH_ALGORITHM_UNKNOWN));
    testrun(NULL ==
            ov_sip_auth_algorithm_to_string((ov_sip_auth_algorithm)77));

    testrun(0 ==
            strcmp("MD5", ov_sip_auth_algorithm_to_string(OV_SIP_AUTH_MD5)));
    testrun(0 == strcmp("MD5-sess",
                        ov_sip_auth_algorithm_to_string(OV_SIP_AUTH_MD5_SESS)));
    testrun(0 == strcmp("SHA-256",
                        ov_sip_auth_algorithm_to_string(OV_SIP_AUTH_SHA256)));
    testrun(0 == strcmp("SHA-256-sess", ov_sip_auth_algorithm_to_string(
                                            OV_SIP_AUTH_SHA256_SESS)));
    testrun(0 == strcmp("SHA-512-256", ov_sip_auth_algorithm_to_string(
                                           OV_SIP_AUTH_SHA512_256)));
    testrun(0 == strcmp("SHA-512-256-sess", ov_sip_auth_algorithm_to_string(
                                                OV_SIP_AUTH_SHA512_256_SESS)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_algorithm_from_string(void) {

    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string(NULL, 0));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string(NULL, 3));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string((const uint8_t *)"MD5", 0));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string((const uint8_t *)"SHA-1", 5));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string((const uint8_t *)"MD5-ses", 7));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string((const uint8_t *)"SHA-512", 7));

    /* the length counts, not the terminator */

    testrun(OV_SIP_AUTH_MD5 ==
            ov_sip_auth_algorithm_from_string((const uint8_t *)"MD5-sess", 3));
    testrun(OV_SIP_AUTH_SHA256 == ov_sip_auth_algorithm_from_string(
                                      (const uint8_t *)"SHA-256-sess", 7));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN ==
            ov_sip_auth_algorithm_from_string((const uint8_t *)"MD5-sess", 4));

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        const char *name = ov_sip_auth_algorithm_to_string(all_algorithms[i]);
        testrun(name);

        char buffer[32] = {0};
        size_t length = strlen(name);
        testrun(length < sizeof(buffer));

        testrun(all_algorithms[i] == ov_sip_auth_algorithm_from_string(
                                         (const uint8_t *)name, length));

        for (size_t k = 0; k < length; k++)
            buffer[k] = (char)toupper((unsigned char)name[k]);

        testrun(all_algorithms[i] == ov_sip_auth_algorithm_from_string(
                                         (const uint8_t *)buffer, length));

        for (size_t k = 0; k < length; k++)
            buffer[k] = (char)tolower((unsigned char)name[k]);

        testrun(all_algorithms[i] == ov_sip_auth_algorithm_from_string(
                                         (const uint8_t *)buffer, length));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_challenge_parse(void) {

    ov_sip_auth_challenge c = {0};

    /* RFC 3261 20.44 */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"atlanta.com\","
          " domain=\"sip:ss1.carrier.com\", qop=\"auth\","
          " nonce=\"f84f1cec41e6cbe5aea9c8e88d359\","
          " opaque=\"\", stale=FALSE, algorithm=MD5"),
        &c));

    testrun(ov_sip_pointer_equals(c.realm, "atlanta.com"));
    testrun(ov_sip_pointer_equals(c.domain, "sip:ss1.carrier.com"));
    testrun(ov_sip_pointer_equals(c.nonce, "f84f1cec41e6cbe5aea9c8e88d359"));
    testrun(c.opaque.start);
    testrun(0 == c.opaque.length);
    testrun(OV_SIP_AUTH_MD5 == c.algorithm);
    testrun(c.qop_auth);
    testrun(!c.qop_auth_int);
    testrun(!c.stale);
    testrun(!c.userhash);

    /* minimal: no algorithm is MD5, nothing else is set */

    testrun(ov_sip_auth_challenge_parse(P("Digest realm=\"r\",nonce=\"n\""),
                                        &c));

    testrun(ov_sip_pointer_equals(c.realm, "r"));
    testrun(ov_sip_pointer_equals(c.nonce, "n"));
    testrun(NULL == c.opaque.start);
    testrun(NULL == c.domain.start);
    testrun(OV_SIP_AUTH_MD5 == c.algorithm);
    testrun(!c.qop_auth);
    testrun(!c.qop_auth_int);
    testrun(!c.stale);
    testrun(!c.userhash);

    /* whitespace, folded lines, case of scheme, names and values, commas
     * and escaped quotes within values, unknown parameters, several qop
     * options with an unknown one */

    testrun(ov_sip_auth_challenge_parse(
        P(" \t dIgEsT \r\n REALM = \"a, b=\\\"c\\\" \\\\\" ,\r\n\t"
          "Nonce\t=\r\n \"n1,n2=\",x-unknown=foo , other = \"a,b\\\"\","
          " QOP = \" auth-int ,AUTH, token ,\" , Stale = TRUE,"
          "userhash=True , algorithm = sha-512-256-SESS,"
          " x-unknown=again \r\n "),
        &c));

    /* content between the quotes as it is */

    testrun(ov_sip_pointer_equals(c.realm, "a, b=\\\"c\\\" \\\\"));
    testrun(ov_sip_pointer_equals(c.nonce, "n1,n2="));
    testrun(NULL == c.opaque.start);
    testrun(OV_SIP_AUTH_SHA512_256_SESS == c.algorithm);
    testrun(c.qop_auth);
    testrun(c.qop_auth_int);
    testrun(c.stale);
    testrun(c.userhash);

    /* each known algorithm, as token and quoted */

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        char buffer[256] = {0};
        const char *name = ov_sip_auth_algorithm_to_string(all_algorithms[i]);

        snprintf(buffer, sizeof(buffer),
                 "Digest realm=\"r\", nonce=\"n\", algorithm=%s", name);

        testrun(ov_sip_auth_challenge_parse(P(buffer), &c));
        testrun(all_algorithms[i] == c.algorithm);

        snprintf(buffer, sizeof(buffer),
                 "Digest algorithm=\"%s\", realm=\"r\", nonce=\"n\"", name);

        testrun(ov_sip_auth_challenge_parse(P(buffer), &c));
        testrun(all_algorithms[i] == c.algorithm);
    }

    /* an algorithm which is unknown is a challenge still */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", algorithm=SHA3-256"), &c));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN == c.algorithm);

    /* qop in all spellings */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", qop=\"auth-int\""), &c));
    testrun(!c.qop_auth);
    testrun(c.qop_auth_int);

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", qop=\"auth,auth-int\""), &c));
    testrun(c.qop_auth);
    testrun(c.qop_auth_int);

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", qop=auth"), &c));
    testrun(c.qop_auth);
    testrun(!c.qop_auth_int);

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", qop=\"authx,auth-intx,xauth\""),
        &c));
    testrun(!c.qop_auth);
    testrun(!c.qop_auth_int);

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", qop=\"\""), &c));
    testrun(!c.qop_auth);
    testrun(!c.qop_auth_int);

    /* stale and userhash */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", stale=true, userhash=false"),
        &c));
    testrun(c.stale);
    testrun(!c.userhash);

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"r\", nonce=\"n\", stale=\"False\", userhash=TRUE"),
        &c));
    testrun(!c.stale);
    testrun(c.userhash);

    /* an empty realm is a realm, a realm without quotes is tolerated */

    testrun(ov_sip_auth_challenge_parse(P("Digest realm=\"\", nonce=\"n\""),
                                        &c));
    testrun(c.realm.start);
    testrun(0 == c.realm.length);

    testrun(ov_sip_auth_challenge_parse(P("Digest realm=r, nonce=n"), &c));
    testrun(ov_sip_pointer_equals(c.realm, "r"));
    testrun(ov_sip_pointer_equals(c.nonce, "n"));

    /* directives of credentials are unknown within a challenge, unknown
     * ones may be there twice */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest username=\"a\", username=\"b\", realm=\"r\", nc=1, nc=2,"
          " nonce=\"n\", uri=\"x\", uri=\"y\""),
        &c));

    /* nothing behind the length is read */

    const char *two = "Digest realm=\"r\", nonce=\"n\", nonce=\"m\"";
    size_t first = strlen("Digest realm=\"r\", nonce=\"n\"");

    testrun(!ov_sip_auth_challenge_parse(P(two), &c));
    testrun(ov_sip_auth_challenge_parse(
        (ov_memory_pointer){.start = (const uint8_t *)two, .length = first},
        &c));
    testrun(ov_sip_pointer_equals(c.nonce, "n"));

    /* every prefix of a challenge, in a buffer of exactly that size */

    const char *full = "Digest realm=\"a \\\" b\" , nonce = \"n\" ,"
                       " qop=\"auth,auth-int\", algorithm=SHA-256,"
                       " opaque=\"o\"";

    size_t length = strlen(full);
    char *prefix = calloc(1, length + 1);
    testrun(prefix);

    for (size_t i = 0; i < length; i++) {

        memcpy(prefix, full, i);
        prefix[i] = 0;

        bool result = challenge_parses(prefix);

        /* realm and nonce are complete at 35 at the earliest */

        if (i < 35)
            testrun(!result);
    }

    free(prefix);
    testrun(challenge_parses(full));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_challenge_parse_reject(void) {

    ov_sip_auth_challenge c = {.realm = P("x"), .stale = true};

    testrun(!ov_sip_auth_challenge_parse(P("Digest realm=\"r\", nonce=\"n\""),
                                         NULL));

    /* out is cleared */

    testrun(!ov_sip_auth_challenge_parse((ov_memory_pointer){0}, &c));
    testrun(NULL == c.realm.start);
    testrun(!c.stale);

    testrun(!ov_sip_auth_challenge_parse(
        (ov_memory_pointer){.start = NULL, .length = 10}, &c));

    c.realm = P("x");
    testrun(!ov_sip_auth_challenge_parse(P("Digest realm=\"r\""), &c));
    testrun(NULL == c.realm.start);

    static const char *const rejected[] = {

        /* not a digest challenge */
        "",
        " ",
        "Digest",
        "Digest ",
        "Digest \r\n ",
        "Diges realm=\"r\", nonce=\"n\"",
        "Basic realm=\"r\", nonce=\"n\"",
        "Bearer realm=\"r\", nonce=\"n\"",
        "Digestrealm=\"r\", nonce=\"n\"",
        "Digest2 realm=\"r\", nonce=\"n\"",
        "Digest,realm=\"r\", nonce=\"n\"",
        "realm=\"r\", nonce=\"n\"",

        /* without realm or nonce */
        "Digest nonce=\"n\"",
        "Digest realm=\"r\"",
        "Digest realm=\"r\", nonce=\"\"",
        "Digest realm=\"r\", qop=\"auth\", algorithm=MD5",
        "Digest xrealm=\"r\", nonce=\"n\"",
        "Digest realm=\"r\", nonces=\"n\"",

        /* twice */
        "Digest realm=\"r\", nonce=\"n\", realm=\"r\"",
        "Digest realm=\"r\", nonce=\"n\", REALM=\"s\"",
        "Digest realm=\"r\", nonce=\"n\", nonce=\"n\"",
        "Digest realm=\"r\", nonce=\"n\", Nonce=\"m\"",
        "Digest realm=\"r\", nonce=\"n\", opaque=\"a\", opaque=\"b\"",
        "Digest realm=\"r\", nonce=\"n\", domain=\"a\", domain=\"b\"",
        "Digest realm=\"r\", nonce=\"n\", algorithm=MD5, algorithm=MD5",
        "Digest realm=\"r\", nonce=\"n\", algorithm=FOO, algorithm=BAR",
        "Digest realm=\"r\", nonce=\"n\", qop=\"auth\", qop=\"auth-int\"",
        "Digest realm=\"r\", nonce=\"n\", stale=true, stale=true",
        "Digest realm=\"r\", nonce=\"n\", userhash=true, USERHASH=false",

        /* malformed */
        "Digest realm=\"r, nonce=\"n\"",
        "Digest realm=\"r\", nonce=\"n",
        "Digest realm=\"r\", nonce=\"n\\",
        "Digest realm=\"r\", nonce=\"n\\\"",
        "Digest realm=\"r\", nonce=\"",
        "Digest realm=\"r\", nonce=",
        "Digest realm=\"r\", nonce",
        "Digest realm=\"r\", nonce \"n\"",
        "Digest realm=\"r\", =\"n\", nonce=\"n\"",
        "Digest realm=\"r\", nonce=\"n\",",
        "Digest realm=\"r\", nonce=\"n\" , ",
        "Digest realm=\"r\",, nonce=\"n\"",
        "Digest , realm=\"r\", nonce=\"n\"",
        "Digest realm=\"r\" nonce=\"n\"",
        "Digest realm=\"r\"; nonce=\"n\"",
        "Digest realm=\"r\"x, nonce=\"n\"",
        "Digest realm=\"r\", nonce=\"n\"\"",
        "Digest realm=\"r\", nonce=\"n\", opaque=",
        "Digest realm=\"r\", nonce=\"n\", opaque=,stale=true",
        "Digest realm=\"r\", nonce=\"n\", opaque=a b",
        "Digest realm=\"r\", nonce=\"n\", opaque=a/b",
        "Digest realm=\"r\", nonce=\"n\", opaque=a=b",
        "Digest realm=\"r\", nonce=\"n\", op aque=\"a\"",
        "Digest realm=\"r\", nonce=\"n\", x==y",
        "Digest realm=\"r\", nonce=\"n\", x",
        "Digest realm=\"r\", nonce=\"n\", x=\"y",
        "Digest realm=\"r\x01\", nonce=\"n\"",
        "Digest realm=\"r\x7f\", nonce=\"n\"",
        "Digest realm=\"r\\\r\", nonce=\"n\"",
        "Digest realm=\"r\\\n\", nonce=\"n\"",
        "Digest realm=\"r\\\xc3\", nonce=\"n\"",

        /* neither true nor false */
        "Digest realm=\"r\", nonce=\"n\", stale=maybe",
        "Digest realm=\"r\", nonce=\"n\", stale=1",
        "Digest realm=\"r\", nonce=\"n\", stale=\"\"",
        "Digest realm=\"r\", nonce=\"n\", stale=truee",
        "Digest realm=\"r\", nonce=\"n\", userhash=yes",
        "Digest realm=\"r\", nonce=\"n\", userhash=fals"};

    for (size_t i = 0; i < ITEMS(rejected); i++) {

        if (challenge_parses(rejected[i])) {
            testrun_log_error("accepted: %s", rejected[i]);
            return -1;
        }
    }

    /* a zero byte is a control character */

    const uint8_t zero[] = "Digest realm=\"r\0\", nonce=\"n\"";
    testrun(!ov_sip_auth_challenge_parse(
        (ov_memory_pointer){.start = zero, .length = sizeof(zero) - 1}, &c));

    const uint8_t zero_pair[] = "Digest realm=\"r\\\0\", nonce=\"n\"";
    testrun(!ov_sip_auth_challenge_parse(
        (ov_memory_pointer){.start = zero_pair,
                            .length = sizeof(zero_pair) - 1},
        &c));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_challenge_create(void) {

    ov_sip_auth_challenge c = {0};

    char *value = ov_sip_auth_challenge_create("biloxi.com", "abc", NULL,
                                               OV_SIP_AUTH_MD5, false, false,
                                               false);
    testrun(value);
    testrun(0 == strcmp(value, "Digest realm=\"biloxi.com\", nonce=\"abc\","
                               " algorithm=MD5"));
    free(value);

    value = ov_sip_auth_challenge_create("biloxi.com", "abc", "xyz",
                                         OV_SIP_AUTH_SHA256, true, true, true);
    testrun(value);
    testrun(0 == strcmp(value, "Digest realm=\"biloxi.com\", nonce=\"abc\","
                               " opaque=\"xyz\", algorithm=SHA-256,"
                               " qop=\"auth,auth-int\", stale=true"));
    free(value);

    value = ov_sip_auth_challenge_create("r", "n", "", OV_SIP_AUTH_MD5_SESS,
                                         false, true, false);
    testrun(value);
    testrun(0 == strcmp(value, "Digest realm=\"r\", nonce=\"n\", opaque=\"\","
                               " algorithm=MD5-sess, qop=\"auth-int\""));
    free(value);

    /* errors */

    testrun(!ov_sip_auth_challenge_create(NULL, "n", NULL, OV_SIP_AUTH_MD5,
                                          true, false, false));
    testrun(!ov_sip_auth_challenge_create("r", NULL, NULL, OV_SIP_AUTH_MD5,
                                          true, false, false));
    testrun(!ov_sip_auth_challenge_create("", "n", NULL, OV_SIP_AUTH_MD5, true,
                                          false, false));
    testrun(!ov_sip_auth_challenge_create("r", "", NULL, OV_SIP_AUTH_MD5, true,
                                          false, false));
    testrun(!ov_sip_auth_challenge_create(
        "r", "n", NULL, OV_SIP_AUTH_ALGORITHM_UNKNOWN, true, false, false));
    testrun(!ov_sip_auth_challenge_create("r", "n", NULL,
                                          (ov_sip_auth_algorithm)77, true,
                                          false, false));

    static const char *const bad[] = {"a\"b", "a\\b", "a\rb", "a\nb",
                                      "a\tb", "\x01", "a\x7f"};

    for (size_t i = 0; i < ITEMS(bad); i++) {

        testrun(!ov_sip_auth_challenge_create(bad[i], "n", "o",
                                              OV_SIP_AUTH_MD5, true, false,
                                              false));
        testrun(!ov_sip_auth_challenge_create("r", bad[i], "o",
                                              OV_SIP_AUTH_MD5, true, false,
                                              false));
        testrun(!ov_sip_auth_challenge_create("r", "n", bad[i],
                                              OV_SIP_AUTH_MD5, true, false,
                                              false));
    }

    /* create -> parse, each algorithm with each offer of qop */

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        for (int offer = 0; offer < 16; offer++) {

            bool auth = offer & 1;
            bool auth_int = offer & 2;
            bool stale = offer & 4;
            const char *opaque = (offer & 8) ? "5ccc069c403ebaf9" : NULL;

            value = ov_sip_auth_challenge_create("sip.example.org",
                                                 "nonce+/=.value", opaque,
                                                 all_algorithms[i], auth,
                                                 auth_int, stale);

            if (!auth && !auth_int && (OV_SIP_AUTH_MD5 != all_algorithms[i])) {

                /* without qop there is MD5 only (RFC 2069) */

                testrun(!value);
                continue;
            }

            testrun(value);
            testrun(ov_sip_auth_challenge_parse(P(value), &c));

            testrun(ov_sip_pointer_equals(c.realm, "sip.example.org"));
            testrun(ov_sip_pointer_equals(c.nonce, "nonce+/=.value"));
            testrun(NULL == c.domain.start);
            testrun(all_algorithms[i] == c.algorithm);
            testrun(auth == c.qop_auth);
            testrun(auth_int == c.qop_auth_int);
            testrun(stale == c.stale);
            testrun(!c.userhash);

            if (opaque) {
                testrun(ov_sip_pointer_equals(c.opaque, opaque));
            } else {
                testrun(NULL == c.opaque.start);
            }

            free(value);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_credentials_parse(void) {

    ov_sip_auth_credentials c = {0};

    /* RFC 3261 22.4 / RFC 2617 3.5 */

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"bob\", realm=\"biloxi.com\","
          " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
          " uri=\"sip:bob@biloxi.com\", qop=auth, nc=00000001,"
          " cnonce=\"0a4f113b\","
          " response=\"6629fae49393a05397450978507c4ef1\","
          " opaque=\"5ccc069c403ebaf9f0171e9517f40e41\""),
        &c));

    testrun(ov_sip_pointer_equals(c.username, "bob"));
    testrun(ov_sip_pointer_equals(c.realm, "biloxi.com"));
    testrun(
        ov_sip_pointer_equals(c.nonce, "dcd98b7102dd2f0e8b11d0f600bfb0c093"));
    testrun(ov_sip_pointer_equals(c.uri, "sip:bob@biloxi.com"));
    testrun(
        ov_sip_pointer_equals(c.response, "6629fae49393a05397450978507c4ef1"));
    testrun(ov_sip_pointer_equals(c.cnonce, "0a4f113b"));
    testrun(
        ov_sip_pointer_equals(c.opaque, "5ccc069c403ebaf9f0171e9517f40e41"));
    testrun(ov_sip_pointer_equals(c.nc, "00000001"));
    testrun(1 == c.nonce_count);
    testrun(OV_SIP_AUTH_MD5 == c.algorithm);
    testrun(OV_SIP_AUTH_QOP_AUTH == c.qop);
    testrun(!c.userhash);

    /* RFC 2069: no qop, no cnonce, no nc */

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"u\",realm=\"r\",nonce=\"n\",uri=\"sip:r\","
          "response=\"abc\""),
        &c));

    testrun(OV_SIP_AUTH_QOP_NONE == c.qop);
    testrun(OV_SIP_AUTH_MD5 == c.algorithm);
    testrun(NULL == c.cnonce.start);
    testrun(NULL == c.nc.start);
    testrun(NULL == c.opaque.start);
    testrun(0 == c.nonce_count);
    testrun(!c.userhash);

    /* whitespace, folding, case, quoted qop / nc / algorithm, commas and
     * escaped quotes within values, unknown parameters */

    testrun(ov_sip_auth_credentials_parse(
        P("\tDIGEST\r\n UserName = \"a \\\"b\\\", c\" , REALM=\"r,1\",\r\n"
          " Nonce=\"n=1,2\" ,URI = \"sip:a@b;x=\\\"1,2\\\"\" ,"
          " Response = \"ABCDEF\", auts=\"x,y\", QOP = \"AUTH-INT\" ,"
          " NC = \"0000000A\", CNonce=\"c,1\", Algorithm = \"sha-256-SESS\","
          " UserHash = TRUE, x = y\t"),
        &c));

    testrun(ov_sip_pointer_equals(c.username, "a \\\"b\\\", c"));
    testrun(ov_sip_pointer_equals(c.realm, "r,1"));
    testrun(ov_sip_pointer_equals(c.nonce, "n=1,2"));
    testrun(ov_sip_pointer_equals(c.uri, "sip:a@b;x=\\\"1,2\\\""));
    testrun(ov_sip_pointer_equals(c.response, "ABCDEF"));
    testrun(ov_sip_pointer_equals(c.cnonce, "c,1"));
    testrun(ov_sip_pointer_equals(c.nc, "0000000A"));
    testrun(10 == c.nonce_count);
    testrun(OV_SIP_AUTH_SHA256_SESS == c.algorithm);
    testrun(OV_SIP_AUTH_QOP_AUTH_INT == c.qop);
    testrun(c.userhash);

    /* nonce count */

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
          " response=\"abc\", qop=auth, cnonce=\"c\", nc=fFfFfFfF"),
        &c));
    testrun(UINT32_MAX == c.nonce_count);
    testrun(ov_sip_pointer_equals(c.nc, "fFfFfFfF"));

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
          " response=\"abc\", qop=auth-int, cnonce=\"c\", nc=00010000"),
        &c));
    testrun(0x10000 == c.nonce_count);
    testrun(OV_SIP_AUTH_QOP_AUTH_INT == c.qop);

    /* an unknown algorithm is parsed, an empty username is one */

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"\", realm=\"\", nonce=\"n\", uri=\"sip:r\","
          " response=\"abc\", algorithm=SHA3-256, userhash=false"),
        &c));
    testrun(OV_SIP_AUTH_ALGORITHM_UNKNOWN == c.algorithm);
    testrun(c.username.start);
    testrun(0 == c.username.length);
    testrun(!c.userhash);

    /* directives of a challenge are unknown ones here */

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
          " response=\"abc\", stale=x, stale=y, domain=a, domain=b"),
        &c));

    /* nothing behind the length is read */

    const char *two = "Digest username=\"u\", realm=\"r\", nonce=\"n\","
                      " uri=\"sip:r\", response=\"abc\", response=\"abc\"";
    size_t first = strlen(two) - strlen(", response=\"abc\"");

    testrun(!ov_sip_auth_credentials_parse(P(two), &c));
    testrun(ov_sip_auth_credentials_parse(
        (ov_memory_pointer){.start = (const uint8_t *)two, .length = first},
        &c));

    /* every prefix, in a buffer of exactly that size */

    const char *full =
        "Digest username=\"bob\", realm=\"biloxi.com\", nonce=\"abc\","
        " uri=\"sip:bob@biloxi.com\", response=\"0123\", qop=auth,"
        " nc=00000001, cnonce=\"0a4f113b\"";

    size_t length = strlen(full);
    size_t complete = (size_t)(strstr(full, ", qop=") - full);

    char *prefix = calloc(1, length + 1);
    testrun(prefix);

    for (size_t i = 0; i < length; i++) {

        memcpy(prefix, full, i);
        prefix[i] = 0;

        /* complete without qop (RFC 2069) once the response is there,
         * and with the cnonce again */

        testrun((i == complete) == credentials_parse(prefix));
    }

    free(prefix);
    testrun(credentials_parse(full));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_credentials_parse_reject(void) {

    ov_sip_auth_credentials c = {.username = P("x"), .nonce_count = 5};

    testrun(!ov_sip_auth_credentials_parse(
        P("Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
          " response=\"abc\""),
        NULL));

    /* out is cleared */

    testrun(!ov_sip_auth_credentials_parse((ov_memory_pointer){0}, &c));
    testrun(NULL == c.username.start);
    testrun(0 == c.nonce_count);

    testrun(!ov_sip_auth_credentials_parse(
        (ov_memory_pointer){.start = NULL, .length = 10}, &c));

#define BASE                                                                   \
    "Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","          \
    " response=\"abc\""

#define QOP ", qop=auth, cnonce=\"c\", nc=00000001"

    testrun(credentials_parse(BASE));
    testrun(credentials_parse(BASE QOP));

    static const char *const rejected[] = {

        /* not digest credentials */
        "",
        "Digest",
        "Digest ",
        "Basic dXNlcjpwYXNzd29yZA==",
        "Basic username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
        " response=\"abc\"",
        "Digestusername=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
        " response=\"abc\"",

        /* something is missing */
        "Digest realm=\"r\", nonce=\"n\", uri=\"sip:r\", response=\"abc\"",
        "Digest username=\"u\", nonce=\"n\", uri=\"sip:r\", response=\"abc\"",
        "Digest username=\"u\", realm=\"r\", uri=\"sip:r\", response=\"abc\"",
        "Digest username=\"u\", realm=\"r\", nonce=\"n\", response=\"abc\"",
        "Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\"",
        "Digest username*=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
        " response=\"abc\"",

        /* something is empty */
        "Digest username=\"u\", realm=\"r\", nonce=\"\", uri=\"sip:r\","
        " response=\"abc\"",
        "Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"\","
        " response=\"abc\"",
        "Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
        " response=\"\"",
        BASE ", qop=auth, cnonce=\"\", nc=00000001",

        /* cnonce and nc if and only if there is a qop */
        BASE ", qop=auth",
        BASE ", qop=auth, cnonce=\"c\"",
        BASE ", qop=auth, nc=00000001",
        BASE ", qop=auth-int, cnonce=\"c\"",
        BASE ", qop=auth-int, nc=00000001",
        BASE ", cnonce=\"c\"",
        BASE ", nc=00000001",
        BASE ", cnonce=\"c\", nc=00000001",

        /* qop */
        BASE ", qop=foo, cnonce=\"c\", nc=00000001",
        BASE ", qop=\"auth,auth-int\", cnonce=\"c\", nc=00000001",
        BASE ", qop=auth-in, cnonce=\"c\", nc=00000001",
        BASE ", qop=\"\", cnonce=\"c\", nc=00000001",
        BASE ", qop=\" auth\", cnonce=\"c\", nc=00000001",

        /* nc */
        BASE ", qop=auth, cnonce=\"c\", nc=0000001",
        BASE ", qop=auth, cnonce=\"c\", nc=000000001",
        BASE ", qop=auth, cnonce=\"c\", nc=1",
        BASE ", qop=auth, cnonce=\"c\", nc=0000000g",
        BASE ", qop=auth, cnonce=\"c\", nc=\"\"",
        BASE ", qop=auth, cnonce=\"c\", nc=\" 0000001\"",
        BASE ", qop=auth, cnonce=\"c\", nc=+0000001",
        BASE ", qop=auth, cnonce=\"c\", nc=0x000001",

        /* userhash */
        BASE ", userhash=1",
        BASE ", userhash=\"\"",

        /* twice */
        BASE ", username=\"u\"",
        BASE ", USERNAME=\"v\"",
        BASE ", realm=\"r\"",
        BASE ", nonce=\"n\"",
        BASE ", uri=\"sip:r\"",
        BASE ", response=\"abc\"",
        BASE ", Response=\"abd\"",
        BASE ", opaque=\"a\", opaque=\"a\"",
        BASE ", algorithm=MD5, algorithm=SHA-256",
        BASE ", userhash=false, userhash=false",
        BASE QOP ", qop=auth",
        BASE QOP ", cnonce=\"c\"",
        BASE QOP ", nc=00000001",

        /* malformed */
        BASE ",",
        BASE ",,opaque=\"a\"",
        BASE ", opaque",
        BASE ", opaque=",
        BASE ", opaque=\"a",
        BASE ", opaque=\"a\\",
        BASE ", opaque=\"a\" x",
        BASE " opaque=\"a\"",
        BASE "; opaque=\"a\"",
        BASE ", opaque=a b",
        BASE ", x=\"\x02\""};

    for (size_t i = 0; i < ITEMS(rejected); i++) {

        if (credentials_parse(rejected[i])) {
            testrun_log_error("accepted: %s", rejected[i]);
            return -1;
        }
    }

#undef BASE
#undef QOP

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_response_rfc7616(void) {

    /* RFC 7616 3.9.1 */

    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    ov_sip_auth_input input =
        input_rfc7616(OV_SIP_AUTH_MD5, OV_SIP_AUTH_QOP_AUTH);

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, "8ca523f5e9506fed4657c9700eebdbec"));

    input.algorithm = OV_SIP_AUTH_SHA256;

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 ==
            strcmp(out, "753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf"
                        "8db5856cb6c1"));

    /* The same as credentials of a request */

    ov_sip_auth_credentials c = {0};

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"Mufasa\", realm=\"http-auth@example.org\","
          " uri=\"/dir/index.html\", algorithm=SHA-256,"
          " nonce=\"7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v\","
          " nc=00000001,"
          " cnonce=\"f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ\","
          " qop=auth,"
          " response=\"753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf"
          "8db5856cb6c1\","
          " opaque=\"FQhe/qaU925kfnzjCev0ciny7QMkPqMAFRtzCUYo5tdS\""),
        &c));

    testrun(ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET",
                                           (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of life", "GET",
                                            (ov_memory_pointer){0}));

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"Mufasa\", realm=\"http-auth@example.org\","
          " uri=\"/dir/index.html\", algorithm=MD5,"
          " nonce=\"7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v\","
          " nc=00000001,"
          " cnonce=\"f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ\","
          " qop=auth, response=\"8ca523f5e9506fed4657c9700eebdbec\","
          " opaque=\"FQhe/qaU925kfnzjCev0ciny7QMkPqMAFRtzCUYo5tdS\""),
        &c));

    testrun(ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET",
                                           (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "POST",
                                            (ov_memory_pointer){0}));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_response_rfc2617(void) {

    /* RFC 2617 3.5 */

    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    ov_sip_auth_input input = {.algorithm = OV_SIP_AUTH_MD5,
                               .qop = OV_SIP_AUTH_QOP_AUTH,
                               .username = P("Mufasa"),
                               .realm = P("testrealm@host.com"),
                               .password = P("Circle Of Life"),
                               .nonce = P("dcd98b7102dd2f0e8b11d0f600bfb0c093"),
                               .cnonce = P("0a4f113b"),
                               .nonce_count = 1,
                               .method = P("GET"),
                               .uri = P("/dir/index.html")};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, "6629fae49393a05397450978507c4ef1"));

    /* a body is of no interest for auth */

    input.body = P("body");
    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, "6629fae49393a05397450978507c4ef1"));

    /* the nonce count is part of the response */

    input.nonce_count = 2;
    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 != strcmp(out, "6629fae49393a05397450978507c4ef1"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_response_rfc2069(void) {

    /* RFC 2069 2.4 with the password "CircleOfLife": the response is
     * the one of the errata of the RFC (the one printed is wrong) */

    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char expected[65] = {0};
    char ha1[65] = {0};
    char ha2[65] = {0};
    char text[512] = {0};

    ov_sip_auth_input input = {.algorithm = OV_SIP_AUTH_MD5,
                               .qop = OV_SIP_AUTH_QOP_NONE,
                               .username = P("Mufasa"),
                               .realm = P("testrealm@host.com"),
                               .password = P("CircleOfLife"),
                               .nonce = P("dcd98b7102dd2f0e8b11d0f600bfb0c093"),
                               .method = P("GET"),
                               .uri = P("/dir/index.html")};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, "1949323746fe6a43ef61f9606e7febea"));

    /* response = H( H(A1) ":" nonce ":" H(A2) ) */

    testrun(ref_hash(EVP_md5(), "Mufasa:testrealm@host.com:CircleOfLife", ha1));
    testrun(ref_hash(EVP_md5(), "GET:/dir/index.html", ha2));

    snprintf(text, sizeof(text), "%s:%s:%s", ha1,
             "dcd98b7102dd2f0e8b11d0f600bfb0c093", ha2);

    testrun(ref_hash(EVP_md5(), text, expected));
    testrun(0 == strcmp(out, expected));

    /* neither cnonce, nonce count nor body are of interest */

    input.cnonce = P("0a4f113b");
    input.nonce_count = 7;
    input.body = P("body");

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    /* a SIP request (RFC 3261 22.4: the uri is the Request-URI) */

    input = (ov_sip_auth_input){
        .algorithm = OV_SIP_AUTH_MD5,
        .username = P("bob"),
        .realm = P("biloxi.com"),
        .password = P("zanzibar"),
        .nonce = P("dcd98b7102dd2f0e8b11d0f600bfb0c093"),
        .method = P("REGISTER"),
        .uri = P("sip:registrar.biloxi.com")};

    testrun(ref_response(EVP_md5(), false, NULL, "bob", "biloxi.com",
                         "zanzibar", "dcd98b7102dd2f0e8b11d0f600bfb0c093",
                         NULL, NULL, "REGISTER", "sip:registrar.biloxi.com",
                         NULL, expected));

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    /* RFC 2069 is MD5 only */

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        input.algorithm = all_algorithms[i];
        input.cnonce = P("0a4f113b");
        input.nonce_count = 1;

        if (OV_SIP_AUTH_MD5 == all_algorithms[i]) {
            testrun(ov_sip_auth_response(&input, out, sizeof(out)));
        } else {
            testrun(!ov_sip_auth_response(&input, out, sizeof(out)));
            testrun(0 == out[0]);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_response_sess(void) {

    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char expected[65] = {0};

    static const char *user = "alice";
    static const char *realm = "atlanta.example.com";
    static const char *password = "open sesame";
    static const char *nonce = "ea9c8e88df84f1cec4341ae6cbe5a359";
    static const char *cnonce = "f2/wE4q74E6zIJEtWaHKaf5wv";
    static const char *uri = "sip:bob@biloxi.example.com";

    /* MD5-sess, each step written out:
     *
     * H(A1) = H( H( user ":" realm ":" password ) ":" nonce ":" cnonce )
     * H(A2) = H( method ":" uri )
     * response = H( H(A1) ":" nonce ":" nc ":" cnonce ":" qop ":" H(A2) )
     */

    char inner[65] = {0};
    char ha1[65] = {0};
    char ha2[65] = {0};
    char text[512] = {0};

    testrun(ref_hash(EVP_md5(), "alice:atlanta.example.com:open sesame",
                     inner));

    snprintf(text, sizeof(text), "%s:ea9c8e88df84f1cec4341ae6cbe5a359:"
                                 "f2/wE4q74E6zIJEtWaHKaf5wv",
             inner);
    testrun(ref_hash(EVP_md5(), text, ha1));

    testrun(ref_hash(EVP_md5(), "INVITE:sip:bob@biloxi.example.com", ha2));

    snprintf(text, sizeof(text), "%s:ea9c8e88df84f1cec4341ae6cbe5a359:"
                                 "0000002a:f2/wE4q74E6zIJEtWaHKaf5wv:auth:%s",
             ha1, ha2);
    testrun(ref_hash(EVP_md5(), text, expected));

    ov_sip_auth_input input = {.algorithm = OV_SIP_AUTH_MD5_SESS,
                               .qop = OV_SIP_AUTH_QOP_AUTH,
                               .username = P(user),
                               .realm = P(realm),
                               .password = P(password),
                               .nonce = P(nonce),
                               .cnonce = P(cnonce),
                               .nonce_count = 42,
                               .method = P("INVITE"),
                               .uri = P(uri)};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(32 == strlen(out));
    testrun(0 == strcmp(out, expected));

    /* not the one of MD5 */

    input.algorithm = OV_SIP_AUTH_MD5;
    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 != strcmp(out, expected));

    /* all algorithms with auth and auth-int */

    static const struct {

        ov_sip_auth_algorithm algorithm;
        bool sess;
        size_t length;

    } variant[] = {{OV_SIP_AUTH_MD5, false, 32},
                   {OV_SIP_AUTH_MD5_SESS, true, 32},
                   {OV_SIP_AUTH_SHA256, false, 64},
                   {OV_SIP_AUTH_SHA256_SESS, true, 64},
                   {OV_SIP_AUTH_SHA512_256, false, 64},
                   {OV_SIP_AUTH_SHA512_256_SESS, true, 64}};

    for (size_t i = 0; i < ITEMS(variant); i++) {

        const EVP_MD *md = EVP_md5();

        if ((OV_SIP_AUTH_SHA256 == variant[i].algorithm) ||
            (OV_SIP_AUTH_SHA256_SESS == variant[i].algorithm))
            md = EVP_sha256();

        if ((OV_SIP_AUTH_SHA512_256 == variant[i].algorithm) ||
            (OV_SIP_AUTH_SHA512_256_SESS == variant[i].algorithm))
            md = EVP_sha512_256();

        input.algorithm = variant[i].algorithm;
        input.nonce_count = 0x1a2b3c;
        input.body = P("v=0\r\n");

        input.qop = OV_SIP_AUTH_QOP_AUTH;

        testrun(ref_response(md, variant[i].sess, "auth", user, realm,
                             password, nonce, "001a2b3c", cnonce, "INVITE",
                             uri, NULL, expected));

        testrun(ov_sip_auth_response(&input, out, sizeof(out)));
        testrun(variant[i].length == strlen(out));
        testrun(0 == strcmp(out, expected));

        input.qop = OV_SIP_AUTH_QOP_AUTH_INT;

        testrun(ref_response(md, variant[i].sess, "auth-int", user, realm,
                             password, nonce, "001a2b3c", cnonce, "INVITE",
                             uri, "v=0\r\n", expected));

        testrun(ov_sip_auth_response(&input, out, sizeof(out)));
        testrun(variant[i].length == strlen(out));
        testrun(0 == strcmp(out, expected));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_response_auth_int(void) {

    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char expected[65] = {0};

    static const char *body = "v=0\r\no=bob 2890844526 2890844526 IN IP4 "
                              "media.biloxi.example.com\r\ns=-\r\n";

    /* SHA-256 with auth-int, each step written out:
     *
     * H(A1) = H( user ":" realm ":" password )
     * H(A2) = H( method ":" uri ":" H(body) )
     * response = H( H(A1) ":" nonce ":" nc ":" cnonce ":" qop ":" H(A2) )
     */

    char ha1[65] = {0};
    char ha2[65] = {0};
    char hbody[65] = {0};
    char text[512] = {0};

    testrun(ref_hash(EVP_sha256(),
                     "Mufasa:http-auth@example.org:Circle of Life", ha1));

    testrun(ref_hash(EVP_sha256(), body, hbody));

    snprintf(text, sizeof(text), "GET:/dir/index.html:%s", hbody);
    testrun(ref_hash(EVP_sha256(), text, ha2));

    snprintf(text, sizeof(text),
             "%s:7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v:00000001:"
             "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ:auth-int:%s",
             ha1, ha2);
    testrun(ref_hash(EVP_sha256(), text, expected));

    ov_sip_auth_input input =
        input_rfc7616(OV_SIP_AUTH_SHA256, OV_SIP_AUTH_QOP_AUTH_INT);

    input.body = P(body);

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    /* not the one of auth */

    testrun(0 !=
            strcmp(out, "753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf"
                        "8db5856cb6c1"));

    /* another body, another response */

    char other[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    input.body.length -= 1;
    testrun(ov_sip_auth_response(&input, other, sizeof(other)));
    testrun(0 != strcmp(out, other));

    /* without body the hash of an empty one is used:
     * MD5("") = d41d8cd98f00b204e9800998ecf8427e */

    testrun(ref_hash(EVP_md5(), "", hbody));
    testrun(0 == strcmp(hbody, "d41d8cd98f00b204e9800998ecf8427e"));

    testrun(ref_response(EVP_md5(), false, "auth-int", "Mufasa",
                         "http-auth@example.org", "Circle of Life",
                         "7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v",
                         "00000001",
                         "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ", "GET",
                         "/dir/index.html", "", expected));

    input.algorithm = OV_SIP_AUTH_MD5;
    input.body = (ov_memory_pointer){0};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    input.body = P("");

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    /* the length of a body without start is ignored */

    input.body = (ov_memory_pointer){.start = NULL, .length = 10};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    /* a body with zero bytes */

    const uint8_t binary[] = {'a', 0, 'b', 0, 0, 'c'};
    unsigned char raw[EVP_MAX_MD_SIZE] = {0};
    unsigned int raw_len = 0;

    testrun(1 == EVP_Digest(binary, sizeof(binary), raw, &raw_len, EVP_md5(),
                            NULL));
    testrun(16 == raw_len);

    for (unsigned int i = 0; i < raw_len; i++)
        snprintf(hbody + 2 * i, 3, "%02x", raw[i]);

    testrun(ref_hash(EVP_md5(), "Mufasa:http-auth@example.org:Circle of Life",
                     ha1));

    snprintf(text, sizeof(text), "GET:/dir/index.html:%s", hbody);
    testrun(ref_hash(EVP_md5(), text, ha2));

    snprintf(text, sizeof(text),
             "%s:7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v:00000001:"
             "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ:auth-int:%s",
             ha1, ha2);
    testrun(ref_hash(EVP_md5(), text, expected));

    input.body = (ov_memory_pointer){.start = binary, .length = sizeof(binary)};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == strcmp(out, expected));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_response_errors(void) {

    char out[OV_SIP_AUTH_RESPONSE_SIZE + 8] = {0};

    ov_sip_auth_input valid =
        input_rfc7616(OV_SIP_AUTH_SHA256, OV_SIP_AUTH_QOP_AUTH);
    ov_sip_auth_input input = valid;

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));

    /* NULL */

    testrun(!ov_sip_auth_response(NULL, out, sizeof(out)));
    testrun(!ov_sip_auth_response(&input, NULL, sizeof(out)));
    testrun(!ov_sip_auth_response(NULL, NULL, 0));

    /* buffer too small: nothing is written */

    memset(out, 'x', sizeof(out));

    testrun(!ov_sip_auth_response(&input, out, 0));
    testrun(!ov_sip_auth_response(&input, out, 1));
    testrun(!ov_sip_auth_response(&input, out, 33));
    testrun(!ov_sip_auth_response(&input, out, OV_SIP_AUTH_RESPONSE_SIZE - 1));

    for (size_t i = 0; i < sizeof(out); i++)
        testrun('x' == out[i]);

    /* exactly the size required: nothing is written behind */

    testrun(ov_sip_auth_response(&input, out, OV_SIP_AUTH_RESPONSE_SIZE));
    testrun(64 == strlen(out));

    for (size_t i = OV_SIP_AUTH_RESPONSE_SIZE; i < sizeof(out); i++)
        testrun('x' == out[i]);

    /* algorithm */

    input.algorithm = OV_SIP_AUTH_ALGORITHM_UNKNOWN;
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(0 == out[0]);

    input.algorithm = (ov_sip_auth_algorithm)99;
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    /* qop */

    input = valid;
    input.qop = (ov_sip_auth_qop)3;
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input.qop = OV_SIP_AUTH_QOP_NONE;
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    /* -sess requires a cnonce, which there is none without qop */

    input.algorithm = OV_SIP_AUTH_MD5_SESS;
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input.algorithm = OV_SIP_AUTH_MD5;
    testrun(ov_sip_auth_response(&input, out, sizeof(out)));

    /* missing input */

    input = valid;
    input.username = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input = valid;
    input.realm = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input = valid;
    input.password = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input = valid;
    input.nonce = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input.nonce = P("");
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input = valid;
    input.method = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input.method = P("");
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input = valid;
    input.uri = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    input.uri = P("");
    testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        /* no cnonce or no nonce count with a qop */

        input = valid;
        input.algorithm = all_algorithms[i];
        testrun(ov_sip_auth_response(&input, out, sizeof(out)));

        input.cnonce = (ov_memory_pointer){0};
        testrun(!ov_sip_auth_response(&input, out, sizeof(out)));
        testrun(0 == out[0]);

        input.cnonce = P("");
        testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

        input.qop = OV_SIP_AUTH_QOP_AUTH_INT;
        testrun(!ov_sip_auth_response(&input, out, sizeof(out)));

        input = valid;
        input.algorithm = all_algorithms[i];
        input.nonce_count = 0;
        testrun(!ov_sip_auth_response(&input, out, sizeof(out)));
        testrun(0 == out[0]);
    }

    /* empty username, realm and password are input */

    input = valid;
    input.username = P("");
    input.realm = P("");
    input.password = P("");
    testrun(ov_sip_auth_response(&input, out, sizeof(out)));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_credentials_create(void) {

    ov_sip_auth_challenge challenge = {0};
    ov_sip_auth_credentials c = {0};
    char expected[65] = {0};

    /* RFC 2069 style: no qop offered, exact value */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"biloxi.com\","
          " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
          " opaque=\"5ccc069c403ebaf9f0171e9517f40e41\""),
        &challenge));

    testrun(ref_response(EVP_md5(), false, NULL, "bob", "biloxi.com",
                         "zanzibar", "dcd98b7102dd2f0e8b11d0f600bfb0c093",
                         NULL, NULL, "INVITE", "sip:bob@biloxi.com", NULL,
                         expected));

    char reference[512] = {0};

    snprintf(reference, sizeof(reference),
             "Digest username=\"bob\", realm=\"biloxi.com\","
             " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
             " uri=\"sip:bob@biloxi.com\", response=\"%s\", algorithm=MD5,"
             " opaque=\"5ccc069c403ebaf9f0171e9517f40e41\"",
             expected);

    char *value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                                 "INVITE", "sip:bob@biloxi.com",
                                                 P("ignored"), 1);
    testrun(value);
    testrun(0 == strcmp(value, reference));

    /* no cnonce, no nc, no qop (RFC 3261 22.4) */

    testrun(NULL == strstr(value, "cnonce"));
    testrun(NULL == strstr(value, "nc="));
    testrun(NULL == strstr(value, "qop"));

    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(OV_SIP_AUTH_QOP_NONE == c.qop);
    testrun(ov_sip_auth_credentials_verify(&c, "zanzibar", "INVITE",
                                           (ov_memory_pointer){0}));
    free(value);

    /* without qop the nonce count is of no interest */

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           (ov_memory_pointer){0}, 0);
    testrun(value);
    testrun(0 == strcmp(value, reference));
    free(value);

    /* qop auth: the syntax of RFC 3261 22.4 */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"biloxi.com\", qop=\"auth,auth-int\","
          " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
          " algorithm=SHA-256"),
        &challenge));

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           (ov_memory_pointer){0}, 0x1f);
    testrun(value);

    testrun(value == strstr(value, "Digest username=\"bob\","
                                   " realm=\"biloxi.com\","
                                   " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c"
                                   "093\", uri=\"sip:bob@biloxi.com\","
                                   " response=\""));

    /* algorithm, qop and nc without quotes, nc of 8 hex digits */

    testrun(strstr(value, ", algorithm=SHA-256,"));
    testrun(strstr(value, ", qop=auth,"));
    testrun(strstr(value, ", nc=0000001f"));
    testrun(strstr(value, ", cnonce=\""));
    testrun(NULL == strstr(value, "opaque"));
    testrun(NULL == strstr(value, "userhash"));

    testrun(ov_sip_auth_credentials_parse(P(value), &c));

    testrun(ov_sip_pointer_equals(c.username, "bob"));
    testrun(ov_sip_pointer_equals(c.realm, "biloxi.com"));
    testrun(
        ov_sip_pointer_equals(c.nonce, "dcd98b7102dd2f0e8b11d0f600bfb0c093"));
    testrun(ov_sip_pointer_equals(c.uri, "sip:bob@biloxi.com"));
    testrun(ov_sip_pointer_equals(c.nc, "0000001f"));
    testrun(0x1f == c.nonce_count);
    testrun(OV_SIP_AUTH_SHA256 == c.algorithm);
    testrun(OV_SIP_AUTH_QOP_AUTH == c.qop);
    testrun(64 == c.response.length);
    testrun(32 == c.cnonce.length);
    testrun(NULL == c.opaque.start);
    testrun(!c.userhash);

    /* the response is the one of the cnonce created */

    char *cnonce = ov_sip_pointer_dup(c.cnonce);
    char *response = ov_sip_pointer_dup(c.response);
    testrun(cnonce);
    testrun(response);

    testrun(ref_response(EVP_sha256(), false, "auth", "bob", "biloxi.com",
                         "zanzibar", "dcd98b7102dd2f0e8b11d0f600bfb0c093",
                         "0000001f", cnonce, "INVITE", "sip:bob@biloxi.com",
                         NULL, expected));
    testrun(0 == strcmp(response, expected));

    free(response);
    free(value);

    /* a new cnonce each time */

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           (ov_memory_pointer){0}, 0x1f);
    testrun(value);
    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(!ov_sip_pointer_equals(c.cnonce, cnonce));

    free(cnonce);
    free(value);

    /* auth-int is used with a body */

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           P("v=0\r\n"), 1);
    testrun(value);
    testrun(strstr(value, ", qop=auth-int,"));
    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(OV_SIP_AUTH_QOP_AUTH_INT == c.qop);

    cnonce = ov_sip_pointer_dup(c.cnonce);
    response = ov_sip_pointer_dup(c.response);
    testrun(cnonce);
    testrun(response);

    testrun(ref_response(EVP_sha256(), false, "auth-int", "bob", "biloxi.com",
                         "zanzibar", "dcd98b7102dd2f0e8b11d0f600bfb0c093",
                         "00000001", cnonce, "INVITE", "sip:bob@biloxi.com",
                         "v=0\r\n", expected));
    testrun(0 == strcmp(response, expected));

    free(cnonce);
    free(response);
    free(value);

    /* an empty body is no body */

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           P(""), 1);
    testrun(value);
    testrun(strstr(value, ", qop=auth,"));
    free(value);

    /* auth-int is all there is: used without body too */

    challenge.qop_auth = false;

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           (ov_memory_pointer){0}, 1);
    testrun(value);
    testrun(strstr(value, ", qop=auth-int,"));
    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(ov_sip_auth_credentials_verify(&c, "zanzibar", "INVITE",
                                           (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify(&c, "zanzibar", "INVITE", P("x")));
    free(value);

    /* realm, nonce and opaque are returned as received, with what is
     * escaped */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"a \\\"b\\\", c\", nonce=\"n\\\\1\", qop=\"auth\","
          " opaque=\"o,\\\"p\\\"\""),
        &challenge));

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           (ov_memory_pointer){0}, 1);
    testrun(value);
    testrun(strstr(value, ", realm=\"a \\\"b\\\", c\","));
    testrun(strstr(value, ", nonce=\"n\\\\1\","));
    testrun(strstr(value, ", opaque=\"o,\\\"p\\\"\","));

    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(ov_sip_pointer_match(c.realm, challenge.realm));
    testrun(ov_sip_pointer_match(c.nonce, challenge.nonce));
    testrun(ov_sip_pointer_match(c.opaque, challenge.opaque));
    testrun(ov_sip_auth_credentials_verify(&c, "zanzibar", "INVITE",
                                           (ov_memory_pointer){0}));
    free(value);

    /* errors */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"biloxi.com\", qop=\"auth\", nonce=\"abc\""),
        &challenge));

    ov_memory_pointer none = {0};

    value = ov_sip_auth_credentials_create(&challenge, "u", "p", "BYE",
                                           "sip:a@b", none, 1);
    testrun(value);
    free(value);

    testrun(!ov_sip_auth_credentials_create(NULL, "u", "p", "BYE", "sip:a@b",
                                            none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, NULL, "p", "BYE",
                                            "sip:a@b", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", NULL, "BYE",
                                            "sip:a@b", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", NULL,
                                            "sip:a@b", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", "BYE", NULL,
                                            none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "", "p", "BYE",
                                            "sip:a@b", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", "",
                                            "sip:a@b", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", "BYE", "",
                                            none, 1));

    /* the first use of a nonce is 1 */

    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", "BYE",
                                            "sip:a@b", none, 0));

    /* nothing which breaks the quotes */

    // (the name of a user may have a quote or a backslash, it is escaped)
    const char *names[] = {"u\"", "u\\", "\"\\\"", "DOMAIN\\user"};

    for (size_t i = 0; i < 4; i++) {

        ov_sip_auth_credentials parsed = {0};
        value = ov_sip_auth_credentials_create(&challenge, names[i], "p", "BYE",
                                               "sip:a@b", none, 1);
        testrun(value);
        testrun(ov_sip_auth_credentials_parse(ov_sip_pointer_from_string(value),
                                              &parsed));
        testrun(username_matches(&parsed, names[i]));
        testrun(ov_sip_auth_credentials_verify(&parsed, "p", "BYE", none));
        testrun(!ov_sip_auth_credentials_verify(&parsed, "q", "BYE", none));
        free(value);
        value = NULL;
    }

    testrun(!ov_sip_auth_credentials_create(&challenge, "u\r\nVia: x", "p",
                                            "BYE", "sip:a@b", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", "BYE",
                                            "sip:a@b\"", none, 1));
    testrun(!ov_sip_auth_credentials_create(&challenge, "u", "p", "BYE",
                                            "sip:a@b\r\n", none, 1));

    /* any password is fine */

    value = ov_sip_auth_credentials_create(&challenge, "u", "\"\\\r\n", "BYE",
                                           "sip:a@b", none, 1);
    testrun(value);
    free(value);

    value = ov_sip_auth_credentials_create(&challenge, "u", "", "BYE",
                                           "sip:a@b", none, 1);
    testrun(value);
    free(value);

    /* challenges which are not answered */

    ov_sip_auth_challenge bad = challenge;
    bad.algorithm = OV_SIP_AUTH_ALGORITHM_UNKNOWN;
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    bad = challenge;
    bad.realm = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    bad = challenge;
    bad.nonce = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    bad = challenge;
    bad.nonce = P("");
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    bad = challenge;
    bad.realm = P("a\"b");
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    bad = challenge;
    bad.nonce = P("a\\");
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    bad = challenge;
    bad.opaque = P("a\r\nb");
    testrun(!ov_sip_auth_credentials_create(&bad, "u", "p", "BYE", "sip:a@b",
                                            none, 1));

    /* no qop with anything but MD5 */

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        bad = challenge;
        bad.qop_auth = false;
        bad.qop_auth_int = false;
        bad.algorithm = all_algorithms[i];

        value = ov_sip_auth_credentials_create(&bad, "u", "p", "BYE",
                                               "sip:a@b", none, 1);

        if (OV_SIP_AUTH_MD5 == all_algorithms[i]) {
            testrun(value);
            free(value);
        } else {
            testrun(!value);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_userhash(void) {

    ov_sip_auth_challenge challenge = {0};
    ov_sip_auth_credentials c = {0};
    char expected[65] = {0};

    /* RFC 7616 3.9.2: userhash = H( username ":" realm ) with the UTF-8
     * username "J<U+00E4>s<U+00F8>n Doe". The hash printed in the RFC
     * (488869...) is wrong, the one used here is SHA-512/256 of the bytes
     * as computed with "openssl dgst -sha512-256". */

    testrun(ov_sip_auth_challenge_parse(
        P("Digest realm=\"api@example.org\", qop=\"auth\","
          " algorithm=SHA-512-256,"
          " nonce=\"5TsQWLVdgBdmrQ0XsxbDODV+57QdFR34I9HAbC/RVvkK\","
          " opaque=\"HRPCssKJSGjCrkzDg8OhwpzCiGPChXYjwrI2QmXDnsOS\","
          " charset=UTF-8, userhash=true"),
        &challenge));

    testrun(challenge.userhash);
    testrun(OV_SIP_AUTH_SHA512_256 == challenge.algorithm);

    static const char *user = "J\xc3\xa4s\xc3\xb8n Doe";

    char *value = ov_sip_auth_credentials_create(
        &challenge, user, "Secret, or not?", "GET", "/doe.json",
        (ov_memory_pointer){0}, 1);

    testrun(value);
    testrun(ov_sip_auth_credentials_parse(P(value), &c));

    testrun(c.userhash);
    testrun(strstr(value, ", userhash=true"));
    testrun(NULL == strstr(value, "Doe"));

    testrun(ov_sip_pointer_equals(c.username,
                                  "793263caabb707a56211940d90411ea4"
                                  "a575adeccb7e360aeb624ed06ece9b0b"));

    testrun(ref_hash(EVP_sha512_256(),
                     "J\xc3\xa4s\xc3\xb8n Doe:api@example.org", expected));
    testrun(ov_sip_pointer_equals(c.username, expected));

    /* the response is computed with the username, not with its hash */

    char *cnonce = ov_sip_pointer_dup(c.cnonce);
    testrun(cnonce);

    testrun(ref_response(EVP_sha512_256(), false, "auth", user,
                         "api@example.org", "Secret, or not?",
                         "5TsQWLVdgBdmrQ0XsxbDODV+57QdFR34I9HAbC/RVvkK",
                         "00000001", cnonce, "GET", "/doe.json", NULL,
                         expected));
    testrun(ov_sip_pointer_equals(c.response, expected));

    /* ... which the server gets with the same input */

    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    ov_sip_auth_input input = {.algorithm = c.algorithm,
                               .qop = c.qop,
                               .username = P(user),
                               .realm = c.realm,
                               .password = P("Secret, or not?"),
                               .nonce = c.nonce,
                               .cnonce = c.cnonce,
                               .nonce_count = c.nonce_count,
                               .method = P("GET"),
                               .uri = c.uri};

    testrun(ov_sip_auth_response(&input, out, sizeof(out)));
    testrun(ov_sip_pointer_equals(c.response, out));

    /* The username of the credentials is not the one the response is
     * computed with: not verified by ov_sip_auth_credentials_verify */

    testrun(!ov_sip_auth_credentials_verify(&c, "Secret, or not?", "GET",
                                            (ov_memory_pointer){0}));

    /* ... but with the name of the user, whose hash it is */

    testrun(ov_sip_auth_credentials_verify_user(
        &c, user, "Secret, or not?", "GET", (ov_memory_pointer){0}));

    testrun(!ov_sip_auth_credentials_verify_user(
        &c, user, "Secret, or what?", "GET", (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify_user(
        &c, user, "Secret, or not?", "POST", (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify_user(
        &c, "Jason Doe", "Secret, or not?", "GET", (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify_user(
        &c, "", "Secret, or not?", "GET", (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify_user(
        &c, NULL, "Secret, or not?", "GET", (ov_memory_pointer){0}));
    testrun(!ov_sip_auth_credentials_verify_user(
        NULL, user, "Secret, or not?", "GET", (ov_memory_pointer){0}));

    // the hash itself is no name of a user
    char *hashed = ov_sip_pointer_dup(c.username);
    testrun(hashed);
    testrun(!ov_sip_auth_credentials_verify_user(
        &c, hashed, "Secret, or not?", "GET", (ov_memory_pointer){0}));

    /* The hash a server finds the user with, upper case digits of the
     * client are the same hash */

    char userhash[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    testrun(ov_sip_auth_userhash(c.algorithm, user, c.realm, userhash,
                                 sizeof(userhash)));
    testrun(0 == strcmp(userhash, hashed));

    testrun(!ov_sip_auth_userhash(c.algorithm, NULL, c.realm, userhash,
                                  sizeof(userhash)));
    testrun(!ov_sip_auth_userhash(c.algorithm, user, (ov_memory_pointer){0},
                                  userhash, sizeof(userhash)));
    testrun(!ov_sip_auth_userhash(c.algorithm, user, c.realm, NULL,
                                  sizeof(userhash)));
    testrun(!ov_sip_auth_userhash(c.algorithm, user, c.realm, userhash,
                                  sizeof(userhash) - 1));
    testrun(!ov_sip_auth_userhash(OV_SIP_AUTH_ALGORITHM_UNKNOWN, user, c.realm,
                                  userhash, sizeof(userhash)));

    for (char *x = hashed; *x; x++)
        *x = (char)toupper((unsigned char)*x);

    ov_sip_auth_credentials upper = c;
    upper.username = ov_sip_pointer_from_string(hashed);

    testrun(ov_sip_auth_credentials_verify_user(
        &upper, user, "Secret, or not?", "GET", (ov_memory_pointer){0}));

    free(hashed);

    /* Without userhash the name is to be the one of the credentials */

    ov_sip_auth_credentials plain = c;
    plain.userhash = false;

    testrun(!ov_sip_auth_credentials_verify_user(
        &plain, user, "Secret, or not?", "GET", (ov_memory_pointer){0}));

    free(cnonce);
    free(value);

    /* with userhash a username is hashed whatever it contains */

    value = ov_sip_auth_credentials_create(&challenge, "a\"b\\c",
                                           "Secret, or not?", "GET",
                                           "/doe.json", (ov_memory_pointer){0},
                                           1);
    testrun(value);
    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(64 == c.username.length);
    free(value);

    /* the hash is the one of the algorithm: MD5 and -sess */

    challenge.algorithm = OV_SIP_AUTH_MD5_SESS;

    value = ov_sip_auth_credentials_create(&challenge, "bob", "zanzibar",
                                           "INVITE", "sip:bob@biloxi.com",
                                           (ov_memory_pointer){0}, 1);
    testrun(value);
    testrun(ov_sip_auth_credentials_parse(P(value), &c));
    testrun(c.userhash);

    testrun(ref_hash(EVP_md5(), "bob:api@example.org", expected));
    testrun(ov_sip_pointer_equals(c.username, expected));
    free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*
 *      Challenge of a server -> credentials of a client -> verification by
 *      the server.
 *
 *      @return 1 if all is as expected, -1 otherwise
 */
static int check_round_trip(ov_sip_auth_algorithm algorithm, bool qop_auth,
                            bool qop_auth_int, const char *body_string) {

    ov_sip_auth_challenge challenge = {0};
    ov_sip_auth_credentials c = {0};

    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};

    ov_memory_pointer body = {0};

    if (body_string)
        body = P(body_string);

    ov_sip_auth_qop qop = OV_SIP_AUTH_QOP_NONE;

    if (qop_auth_int && (!qop_auth || (body_string && body_string[0]))) {
        qop = OV_SIP_AUTH_QOP_AUTH_INT;
    } else if (qop_auth) {
        qop = OV_SIP_AUTH_QOP_AUTH;
    }

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1000, nonce,
                                     sizeof(nonce)));

    char *www = ov_sip_auth_challenge_create("openvocs.org", nonce, "opaque",
                                             algorithm, qop_auth, qop_auth_int,
                                             false);
    testrun(www);
    testrun(ov_sip_auth_challenge_parse(P(www), &challenge));

    char *authorization = ov_sip_auth_credentials_create(
        &challenge, "alice", "pass:word \"1\"", "REGISTER",
        "sip:openvocs.org;transport=tcp", body, 3);

    testrun(authorization);
    testrun(ov_sip_auth_credentials_parse(P(authorization), &c));

    testrun(ov_sip_pointer_equals(c.username, "alice"));
    testrun(ov_sip_pointer_equals(c.realm, "openvocs.org"));
    testrun(ov_sip_pointer_equals(c.nonce, nonce));
    testrun(ov_sip_pointer_equals(c.opaque, "opaque"));
    testrun(ov_sip_pointer_equals(c.uri, "sip:openvocs.org;transport=tcp"));
    testrun(algorithm == c.algorithm);
    testrun(qop == c.qop);
    testrun(!c.userhash);

    if (OV_SIP_AUTH_QOP_NONE == qop) {
        testrun(NULL == c.cnonce.start);
        testrun(NULL == c.nc.start);
    } else {
        testrun(ov_sip_pointer_equals(c.nc, "00000003"));
        testrun(3 == c.nonce_count);
        testrun(c.cnonce.length >= 16);
    }

    size_t hex = ((OV_SIP_AUTH_MD5 == algorithm) ||
                  (OV_SIP_AUTH_MD5_SESS == algorithm))
                     ? 32
                     : 64;

    testrun(hex == c.response.length);
    testrun(is_lower_hex(c.response.start, c.response.length));

    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, c.nonce,
                                    1010, 60));

    /* the one and only password, method and body */

    testrun(ov_sip_auth_credentials_verify(&c, "pass:word \"1\"", "REGISTER",
                                           body));

    testrun(!ov_sip_auth_credentials_verify(&c, "pass:word \"2\"", "REGISTER",
                                            body));
    testrun(!ov_sip_auth_credentials_verify(&c, "pass:word \"1\" ", "REGISTER",
                                            body));
    testrun(!ov_sip_auth_credentials_verify(&c, "", "REGISTER", body));
    testrun(!ov_sip_auth_credentials_verify(&c, "pass:word \"1\"", "INVITE",
                                            body));
    testrun(!ov_sip_auth_credentials_verify(&c, "pass:word \"1\"", "register",
                                            body));
    testrun(!ov_sip_auth_credentials_verify(&c, "pass:word \"1\"", "", body));

    bool changed_body = ov_sip_auth_credentials_verify(
        &c, "pass:word \"1\"", "REGISTER", P("another body"));

    bool cut_body = true;

    if (body.length > 0) {

        cut_body = ov_sip_auth_credentials_verify(
            &c, "pass:word \"1\"", "REGISTER",
            (ov_memory_pointer){.start = body.start,
                                .length = body.length - 1});
    }

    if (OV_SIP_AUTH_QOP_AUTH_INT == qop) {

        testrun(!changed_body);

        if (body.length > 0) {
            testrun(!cut_body);
            testrun(!ov_sip_auth_credentials_verify(
                &c, "pass:word \"1\"", "REGISTER", (ov_memory_pointer){0}));
        }

    } else {

        testrun(changed_body);
        testrun(cut_body);
    }

    /* each item of the credentials is part of the response */

    ov_sip_auth_credentials other = c;
    other.username = P("alicf");
    testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                            "REGISTER", body));

    other = c;
    other.realm = P("openvocs.orh");
    testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                            "REGISTER", body));

    other = c;
    other.uri = P("sip:openvocs.org;transport=udp");
    testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                            "REGISTER", body));

    other = c;
    other.nonce = P("nonce");
    testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                            "REGISTER", body));

    if (OV_SIP_AUTH_QOP_NONE != qop) {

        other = c;
        other.nc = P("00000004");
        other.nonce_count = 4;
        testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                                "REGISTER", body));

        other = c;
        other.cnonce = P("0123456789abcdef0123456789abcdef");
        testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                                "REGISTER", body));

        other = c;
        other.qop = (OV_SIP_AUTH_QOP_AUTH == qop) ? OV_SIP_AUTH_QOP_AUTH_INT
                                                  : OV_SIP_AUTH_QOP_AUTH;
        testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                                "REGISTER", P("another")));
    }

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        if (all_algorithms[i] == algorithm)
            continue;

        other = c;
        other.algorithm = all_algorithms[i];
        testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                                "REGISTER", body));
    }

    /* a response in upper case is the same response */

    char upper[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    for (size_t i = 0; i < c.response.length; i++)
        upper[i] = (char)toupper(c.response.start[i]);

    other = c;
    other.response = P(upper);
    testrun(ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                           "REGISTER", body));

    /* each digit of the response counts, and its length */

    for (size_t i = 0; i < c.response.length; i++) {

        char changed[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
        memcpy(changed, c.response.start, c.response.length);

        changed[i] = ('0' == changed[i]) ? '1' : '0';

        other = c;
        other.response = P(changed);
        testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                                "REGISTER", body));
    }

    other = c;
    other.response.length -= 1;
    testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                            "REGISTER", body));

    other.response.length = 0;
    testrun(!ov_sip_auth_credentials_verify(&other, "pass:word \"1\"",
                                            "REGISTER", body));

    free(authorization);
    free(www);

    return 1;
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_credentials_verify(void) {

    static const char *const bodies[] = {NULL, "",
                                         "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\n"};

    for (size_t i = 0; i < ITEMS(all_algorithms); i++) {

        for (int offer = 0; offer < 4; offer++) {

            bool auth = offer & 1;
            bool auth_int = offer & 2;

            /* no qop is MD5 only, see
             * test_ov_sip_auth_challenge_create and
             * test_ov_sip_auth_credentials_create */

            if ((0 == offer) && (OV_SIP_AUTH_MD5 != all_algorithms[i]))
                continue;

            for (size_t b = 0; b < ITEMS(bodies); b++) {

                if (1 != check_round_trip(all_algorithms[i], auth, auth_int,
                                          bodies[b])) {

                    testrun_log_error("round trip %s auth %i auth-int %i "
                                      "body %zu",
                                      ov_sip_auth_algorithm_to_string(
                                          all_algorithms[i]),
                                      auth, auth_int, b);
                    return -1;
                }
            }
        }
    }

    /* credentials of RFC 2617 3.5 */

    ov_sip_auth_credentials c = {0};
    ov_memory_pointer none = {0};

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"Mufasa\", realm=\"testrealm@host.com\","
          " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
          " uri=\"/dir/index.html\", qop=auth, nc=00000001,"
          " cnonce=\"0a4f113b\","
          " response=\"6629fae49393a05397450978507c4ef1\","
          " opaque=\"5ccc069c403ebaf9f0171e9517f40e41\""),
        &c));

    testrun(ov_sip_auth_credentials_verify(&c, "Circle Of Life", "GET", none));
    testrun(ov_sip_auth_credentials_verify(&c, "Circle Of Life", "GET",
                                           P("body")));

    /* NULL */

    testrun(!ov_sip_auth_credentials_verify(NULL, "Circle Of Life", "GET",
                                            none));
    testrun(!ov_sip_auth_credentials_verify(&c, NULL, "GET", none));
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle Of Life", NULL, none));

    /* credentials which are not complete */

    ov_sip_auth_credentials empty = {0};
    testrun(!ov_sip_auth_credentials_verify(&empty, "Circle Of Life", "GET",
                                            none));

    ov_sip_auth_credentials other = c;
    other.username = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.realm = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.nonce = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.uri = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.response = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.cnonce = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.nc = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.algorithm = OV_SIP_AUTH_ALGORITHM_UNKNOWN;
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    other = c;
    other.userhash = true;
    testrun(!ov_sip_auth_credentials_verify(&other, "Circle Of Life", "GET",
                                            none));

    /* the nonce count is used as it was sent: a client which counts in
     * upper case digits computed its response with them */

    char expected[65] = {0};
    char header[512] = {0};

    testrun(ref_response(EVP_md5(), false, "auth", "Mufasa",
                         "testrealm@host.com", "Circle Of Life",
                         "dcd98b7102dd2f0e8b11d0f600bfb0c093", "0000000A",
                         "0a4f113b", "GET", "/dir/index.html", NULL,
                         expected));

    snprintf(header, sizeof(header),
             "Digest username=\"Mufasa\", realm=\"testrealm@host.com\","
             " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
             " uri=\"/dir/index.html\", qop=auth, nc=0000000A,"
             " cnonce=\"0a4f113b\", response=\"%s\"",
             expected);

    testrun(ov_sip_auth_credentials_parse(P(header), &c));
    testrun(10 == c.nonce_count);
    testrun(ov_sip_auth_credentials_verify(&c, "Circle Of Life", "GET", none));

    /* no qop with anything but MD5 is not verified, whatever the
     * response is */

    testrun(ref_response(EVP_sha256(), false, NULL, "u", "r", "p", "n", NULL,
                         NULL, "GET", "sip:r", NULL, expected));

    snprintf(header, sizeof(header),
             "Digest username=\"u\", realm=\"r\", nonce=\"n\", uri=\"sip:r\","
             " algorithm=SHA-256, response=\"%s\"",
             expected);

    testrun(ov_sip_auth_credentials_parse(P(header), &c));
    testrun(!ov_sip_auth_credentials_verify(&c, "p", "GET", none));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_nonce_create(void) {

    char nonce[OV_SIP_AUTH_NONCE_SIZE + 8] = {0};
    char other[OV_SIP_AUTH_NONCE_SIZE] = {0};

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 0x1234abcd,
                                     nonce, OV_SIP_AUTH_NONCE_SIZE));

    /* <time>.<random>.<mac> */

    size_t length = strlen(nonce);
    testrun(length > 0);
    testrun(length < OV_SIP_AUTH_NONCE_SIZE);

    testrun(nonce == strstr(nonce, "000000001234abcd."));

    char *dot = strchr(nonce, '.');
    testrun(dot);
    dot = strchr(dot + 1, '.');
    testrun(dot);
    testrun(NULL == strchr(dot + 1, '.'));
    testrun(strlen(dot + 1) >= 32);

    /* what may be sent as it is within quotes, and returned */

    testrun(is_plain((const uint8_t *)nonce, length));

    char *www = ov_sip_auth_challenge_create("r", nonce, NULL, OV_SIP_AUTH_MD5,
                                             true, false, false);
    testrun(www);

    ov_sip_auth_challenge challenge = {0};
    testrun(ov_sip_auth_challenge_parse(P(www), &challenge));
    testrun(ov_sip_pointer_equals(challenge.nonce, nonce));
    free(www);

    /* unique */

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 0x1234abcd,
                                     other, sizeof(other)));
    testrun(strlen(other) == length);
    testrun(0 != strcmp(nonce, other));

    /* any time */

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 0, other,
                                     sizeof(other)));
    testrun(strlen(other) == length);
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(other), 0,
                                    0));

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, UINT64_MAX,
                                     other, sizeof(other)));
    testrun(strlen(other) == length);
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(other),
                                    UINT64_MAX, 0));

    /* secret of 16 bytes at least */

    testrun(ov_sip_auth_nonce_create(test_secret, 16, 1, other, sizeof(other)));
    testrun(!ov_sip_auth_nonce_create(test_secret, 15, 1, other,
                                      sizeof(other)));
    testrun(0 == other[0]);
    testrun(!ov_sip_auth_nonce_create(test_secret, 0, 1, other, sizeof(other)));
    testrun(!ov_sip_auth_nonce_create(NULL, 16, 1, other, sizeof(other)));
    testrun(!ov_sip_auth_nonce_create(NULL, 0, 1, other, sizeof(other)));

    /* buffer */

    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1, NULL,
                                      OV_SIP_AUTH_NONCE_SIZE));
    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1, NULL,
                                      0));

    memset(nonce, 'x', sizeof(nonce));

    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1, nonce,
                                      0));
    testrun('x' == nonce[0]);

    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1, nonce,
                                      OV_SIP_AUTH_NONCE_SIZE - 1));
    testrun(0 == nonce[0]);

    for (size_t i = 1; i < sizeof(nonce); i++)
        testrun('x' == nonce[i]);

    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1, nonce,
                                      1));
    testrun(0 == nonce[0]);

    /* nothing is written behind the size */

    memset(nonce, 'x', sizeof(nonce));

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1, nonce,
                                     OV_SIP_AUTH_NONCE_SIZE));
    testrun(strlen(nonce) == length);

    for (size_t i = OV_SIP_AUTH_NONCE_SIZE; i < sizeof(nonce); i++)
        testrun('x' == nonce[i]);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_auth_nonce_check(void) {

    static const uint8_t wrong_secret[] = "0123456789abcdef0123456789abcdeF";

    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char changed[OV_SIP_AUTH_NONCE_SIZE] = {0};

    const uint64_t created = 100000;

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, created,
                                     nonce, sizeof(nonce)));

    size_t length = strlen(nonce);

    /* valid for max_age_sec */

    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created, 300));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created, 0));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created + 1, 300));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created + 300, 300));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    UINT64_MAX, UINT64_MAX));

    /* stale */

    testrun(OV_SIP_AUTH_NONCE_STALE ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created + 301, 300));
    testrun(OV_SIP_AUTH_NONCE_STALE ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created + 1, 0));
    testrun(OV_SIP_AUTH_NONCE_STALE ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    UINT64_MAX, 300));

    /* of the future: within the clock skew only */

    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created - 1, 300));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created - IMPL_NONCE_CLOCK_SKEW_SEC, 0));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created - IMPL_NONCE_CLOCK_SKEW_SEC - 1,
                                    300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created - 3600, UINT64_MAX));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce), 0,
                                    UINT64_MAX));

    /* another secret, even if stale or of the future otherwise */

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(wrong_secret, sizeof(wrong_secret) - 1,
                                    P(nonce), created, 300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(wrong_secret, sizeof(wrong_secret) - 1,
                                    P(nonce), created + 301, 300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN - 1, P(nonce),
                                    created, 300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, 16, P(nonce), created, 300));

    /* secret missing or too short */

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(NULL, TEST_SECRET_LEN, P(nonce), created,
                                    300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, 0, P(nonce), created, 300));

    char weak[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(test_secret, 16, created, weak,
                                     sizeof(weak)));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, 16, P(weak), created, 300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, 15, P(weak), created, 300));

    /* tampered: each single character of each of the three parts, be the
     * result stale or valid otherwise */

    char *dot1 = strchr(nonce, '.');
    testrun(dot1);
    char *dot2 = strchr(dot1 + 1, '.');
    testrun(dot2);

    size_t part_time = 0;
    size_t part_random = 0;
    size_t part_mac = 0;

    for (size_t i = 0; i < length; i++) {

        memcpy(changed, nonce, length + 1);

        if ('.' == changed[i]) {
            changed[i] = '0';
        } else {
            changed[i] = ('0' == changed[i]) ? '1' : '0';
        }

        if (nonce + i < dot1) {
            part_time++;
        } else if ((nonce + i > dot1) && (nonce + i < dot2)) {
            part_random++;
        } else if (nonce + i > dot2) {
            part_mac++;
        }

        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                        P(changed), created, 300));
        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                        P(changed), created + 301, 300));
        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                        P(changed), 0, UINT64_MAX));
        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                        P(changed), UINT64_MAX, UINT64_MAX));
    }

    testrun(part_time > 0);
    testrun(part_random > 0);
    testrun(part_mac > 0);

    /* a time which is moved to keep the nonce alive */

    memcpy(changed, nonce, length + 1);
    testrun(0 == memcmp(changed, "00000000000186a0", 16));
    memcpy(changed, "00000000000186ff", 16);

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(changed),
                                    created + 301, 300));

    /* the time in another spelling */

    memcpy(changed, nonce, length + 1);
    memcpy(changed, "00000000000186A0", 16);

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(changed),
                                    created, 300));

    /* parts of another nonce of the same server */

    char second[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, created + 5,
                                     second, sizeof(second)));
    testrun(strlen(second) == length);

    size_t mac_offset = (size_t)(dot2 - nonce) + 1;
    size_t random_offset = (size_t)(dot1 - nonce) + 1;

    memcpy(changed, nonce, length + 1);
    memcpy(changed + mac_offset, second + mac_offset, length - mac_offset);
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(changed),
                                    created, 300));

    memcpy(changed, nonce, length + 1);
    memcpy(changed, second, random_offset);
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(changed),
                                    created, 300));

    memcpy(changed, nonce, length + 1);
    memcpy(changed + random_offset, second + random_offset,
           mac_offset - random_offset);
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(changed),
                                    created, 300));

    /* cut or extended */

    for (size_t i = 0; i < length; i++) {

        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(
                    test_secret, TEST_SECRET_LEN,
                    (ov_memory_pointer){.start = (const uint8_t *)nonce,
                                        .length = i},
                    created, 300));

        /* the same in a buffer which ends with the nonce */

        uint8_t *copy = malloc(i ? i : 1);
        testrun(copy);
        memcpy(copy, nonce, i);

        ov_sip_auth_nonce_state state = ov_sip_auth_nonce_check(
            test_secret, TEST_SECRET_LEN,
            (ov_memory_pointer){.start = copy, .length = i}, created, 300);

        free(copy);
        testrun(OV_SIP_AUTH_NONCE_INVALID == state);
    }

    char longer[OV_SIP_AUTH_NONCE_SIZE + 8] = {0};
    snprintf(longer, sizeof(longer), "%s=", nonce);
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(longer),
                                    created, 300));

    snprintf(longer, sizeof(longer), "0%s", nonce);
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(longer),
                                    created, 300));

    /* garbage and empty */

    static const char *const garbage[] = {
        "",
        ".",
        "..",
        "...",
        "a.b.c",
        "dcd98b7102dd2f0e8b11d0f600bfb0c093",
        "7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v",
        "00000000000186a0",
        "00000000000186a0.",
        "00000000000186a0..",
        "00000000000186a0.00000000000000000000000000000000.",
        "00000000000186a0.00000000000000000000000000000000."
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
        "00000000000186a0.00000000000000000000000000000000."
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
        "00000000000186a0.00000000000000000000000000000000."
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
        "................................................................"
        ".............................",
        "xxxxxxxxxxxxxxxx.xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx."
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx",
        "\x01\x02\x03\xff\xfe"};

    for (size_t i = 0; i < ITEMS(garbage); i++) {

        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                        P(garbage[i]), created, 300));
        testrun(OV_SIP_AUTH_NONCE_INVALID ==
                ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                        P(garbage[i]), created, UINT64_MAX));
    }

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                    (ov_memory_pointer){0}, created, 300));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(
                test_secret, TEST_SECRET_LEN,
                (ov_memory_pointer){.start = NULL, .length = length}, created,
                300));

    uint8_t zeros[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(
                test_secret, TEST_SECRET_LEN,
                (ov_memory_pointer){.start = zeros, .length = length}, created,
                300));

    /* the nonce is the same after all of that */

    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    created, 300));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      INTERNALS AND EDGES
 *
 *      ------------------------------------------------------------------------
 */

int test_auth_text_helpers(void) {

    /* is_plain */

    testrun(!is_plain(NULL, 0));
    testrun(!is_plain(NULL, 3));
    testrun(is_plain((const uint8_t *)"", 0));
    testrun(is_plain((const uint8_t *)"a b,c=d", 7));
    testrun(!is_plain((const uint8_t *)"a\"b", 3));
    testrun(!is_plain((const uint8_t *)"a\\b", 3));
    testrun(!is_plain((const uint8_t *)"a\rb", 3));
    testrun(!is_plain((const uint8_t *)"a\tb", 3));
    testrun(!is_plain((const uint8_t *)"a\x7f", 2));

    /* is_quotable: content of a quoted string with its quoted pairs */

    testrun(!is_quotable((ov_memory_pointer){0}));
    testrun(is_quotable(P("")));
    testrun(is_quotable(P("plain text")));
    testrun(is_quotable(P("a\\\"b")));
    testrun(is_quotable(P("a\\\\b")));
    testrun(is_quotable(P("a\tb")));
    testrun(!is_quotable(P("a\"b")));
    testrun(!is_quotable(P("ab\\")));
    testrun(!is_quotable(P("a\\\x01")));
    testrun(!is_quotable(P("a\\\rb")));
    testrun(!is_quotable(P("a\\\x80")));
    testrun(!is_quotable(P("a\\\xff")));
    testrun(!is_quotable(P("a\x01")));
    testrun(!is_quotable(P("a\nb")));

    /* qop options */

    bool auth = false;
    bool auth_int = false;

    parse_qop_options(P("auth , auth-int"), &auth, &auth_int);
    testrun(auth && auth_int);

    auth = auth_int = false;
    parse_qop_options(P(" token \t,AUTH-INT  "), &auth, &auth_int);
    testrun(!auth && auth_int);

    auth = auth_int = false;
    parse_qop_options(P(",, Auth\t"), &auth, &auth_int);
    testrun(auth && !auth_int);

    auth = auth_int = false;
    parse_qop_options(P(""), &auth, &auth_int);
    testrun(!auth && !auth_int);

    parse_qop_options(P("authx,auth-in, ,auth int"), &auth, &auth_int);
    testrun(!auth && !auth_int);

    /* nonce count */

    uint32_t count = 17;

    testrun(!parse_nonce_count((ov_memory_pointer){0}, &count));
    testrun(!parse_nonce_count(
        (ov_memory_pointer){.start = NULL, .length = 8}, &count));
    testrun(!parse_nonce_count(P("0000001"), &count));
    testrun(!parse_nonce_count(P("000000001"), &count));
    testrun(!parse_nonce_count(P("0000000g"), &count));
    testrun(!parse_nonce_count(P("0000 001"), &count));
    testrun(!parse_nonce_count(P("00000000"), &count));
    testrun(17 == count);

    testrun(parse_nonce_count(P("0000000A"), &count));
    testrun(10 == count);
    testrun(parse_nonce_count(P("fFfFfFfF"), &count));
    testrun(UINT32_MAX == count);
    testrun(parse_nonce_count(P("00010000"), &count));
    testrun(0x10000 == count);

    testrun(!credentials_parse("Digest username=\"u\", realm=\"r\", "
                               "nonce=\"n\", uri=\"sip:x\", response=\"0\", "
                               "qop=auth, cnonce=\"c\", nc=00000000"));
    testrun(credentials_parse("Digest username=\"u\", realm=\"r\", "
                              "nonce=\"n\", uri=\"sip:x\", response=\"0\", "
                              "qop=auth, cnonce=\"c\", nc=0000000b"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_strbuf(void) {

    strbuf buf = {0};

    /* nothing added: nothing there */

    strbuf_add(&buf, "abc", 0);
    testrun(NULL == buf.data);
    testrun(!buf.error);
    testrun(NULL == strbuf_release(&buf));

    /* grows */

    char expect[1001] = {0};

    for (size_t i = 0; i < 100; i++) {

        strbuf_add(&buf, "0123456789", 10);
        memcpy(expect + 10 * i, "0123456789", 10);
    }

    testrun(!buf.error);
    testrun(1000 == buf.length);
    testrun(buf.capacity > 1000);

    char *string = strbuf_release(&buf);
    testrun(string);
    testrun(0 == strcmp(string, expect));
    free(string);

    testrun(NULL == buf.data);
    testrun(0 == buf.length);

    /* an error stays, and nothing is added behind it */

    strbuf_add_string(&buf, "abc");
    strbuf_add(&buf, NULL, 3);
    testrun(buf.error);
    testrun(3 == buf.length);

    strbuf_add_string(&buf, "def");
    testrun(buf.error);
    testrun(3 == buf.length);
    testrun(0 == strcmp(buf.data, "abc"));
    testrun(NULL == strbuf_release(&buf));
    testrun(!buf.error);

    /* a length which overflows */

    strbuf_add_string(&buf, "abc");
    strbuf_add(&buf, "x", SIZE_MAX - 3);
    testrun(buf.error);
    testrun(3 == buf.length);
    testrun(NULL == strbuf_release(&buf));

    strbuf_add_string(&buf, "abc");
    strbuf_add(&buf, "x", SIZE_MAX);
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    /* a capacity which cannot be doubled */

    buf = (strbuf){.length = SIZE_MAX / 2 + 1, .capacity = SIZE_MAX / 2 + 1};
    strbuf_add(&buf, "x", 1);
    testrun(buf.error);
    testrun(NULL == buf.data);
    testrun(SIZE_MAX / 2 + 1 == buf.length);
    buf = (strbuf){0};

    /* quoted: quote and backslash are escaped */

    strbuf_add_quoted(&buf, "name=", P("a\"b\\c d"));
    string = strbuf_release(&buf);
    testrun(string);
    testrun(0 == strcmp(string, "name=\"a\\\"b\\\\c d\""));
    free(string);

    strbuf_add_quoted(&buf, ", e=", P(""));
    string = strbuf_release(&buf);
    testrun(string);
    testrun(0 == strcmp(string, ", e=\"\""));
    free(string);

    /* nothing which ends the line or the string */

    strbuf_add_quoted(&buf, "name=", P("a\rb"));
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    strbuf_add_quoted(&buf, "name=", P("a\nb"));
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    strbuf_add_quoted(
        &buf, "name=",
        (ov_memory_pointer){.start = (const uint8_t *)"a\0b", .length = 3});
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    /* raw: as it is */

    strbuf_add_quoted_raw(&buf, "realm=", P("a\\\"b\\\\c"));
    string = strbuf_release(&buf);
    testrun(string);
    testrun(0 == strcmp(string, "realm=\"a\\\"b\\\\c\""));
    free(string);

    strbuf_add_quoted_raw(&buf, "realm=", P("a\rb"));
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    strbuf_add_quoted_raw(&buf, "realm=", P("ab\n"));
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    strbuf_add_quoted_raw(
        &buf, "realm=",
        (ov_memory_pointer){.start = (const uint8_t *)"\0ab", .length = 3});
    testrun(buf.error);
    testrun(NULL == strbuf_release(&buf));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_hash_parts(void) {

    char hex[IMPL_HEX_SIZE] = {0};
    char ref[IMPL_HEX_SIZE] = {0};

    ov_memory_pointer parts[3] = {P("a"), P("b"), P("c")};

    testrun(!hash_parts(NULL, parts, 3, hex));
    testrun(!hash_parts(EVP_md5(), NULL, 3, hex));
    testrun(!hash_parts(EVP_md5(), parts, 3, NULL));

    const EVP_MD *mds[] = {EVP_md5(), EVP_sha256(), EVP_sha512_256()};
    const size_t lengths[] = {32, 64, 64};

    for (size_t i = 0; i < ITEMS(mds); i++) {

        memset(hex, 0, sizeof(hex));
        memset(ref, 0, sizeof(ref));

        testrun(hash_parts(mds[i], parts, 3, hex));
        testrun(ref_hash(mds[i], "a:b:c", ref));
        testrun(lengths[i] == strlen(hex));
        testrun(0 == strcmp(hex, ref));

        testrun(hash_parts(mds[i], parts, 1, hex));
        testrun(ref_hash(mds[i], "a", ref));
        testrun(0 == strcmp(hex, ref));
    }

    /* a part without content is an empty one, whatever it points to */

    parts[1] = (ov_memory_pointer){0};
    testrun(hash_parts(EVP_sha256(), parts, 3, hex));
    testrun(ref_hash(EVP_sha256(), "a::c", ref));
    testrun(0 == strcmp(hex, ref));

    parts[1] = P("");
    testrun(hash_parts(EVP_sha256(), parts, 3, hex));
    testrun(0 == strcmp(hex, ref));

    /* content which is not there */

    parts[1] = (ov_memory_pointer){.start = NULL, .length = 2};
    testrun(!hash_parts(EVP_sha256(), parts, 3, hex));

    /* SHA-512 does not fit the buffer of a response */

    parts[1] = P("b");
    testrun(!hash_parts(EVP_sha512(), parts, 3, hex));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_unescape_quoted(void) {

    uint8_t buf[8] = {0};
    uint8_t *heap = (uint8_t *)buf;
    size_t heap_len = 17;
    ov_memory_pointer out = {0};

    testrun(!unescape_quoted(P("abc"), buf, sizeof(buf), &heap, &heap_len,
                             NULL));

    /* nothing escaped: the input itself */

    ov_memory_pointer in = P("abc");

    testrun(unescape_quoted(in, buf, sizeof(buf), &heap, &heap_len, &out));
    testrun(out.start == in.start);
    testrun(3 == out.length);
    testrun(NULL == heap);
    testrun(0 == heap_len);

    testrun(unescape_quoted(in, NULL, 0, NULL, NULL, &out));
    testrun(out.start == in.start);

    out = P("x");
    testrun(unescape_quoted((ov_memory_pointer){0}, buf, sizeof(buf), &heap,
                            &heap_len, &out));
    testrun(NULL == out.start);
    testrun(0 == out.length);

    in = (ov_memory_pointer){.start = (const uint8_t *)"\\a", .length = 0};
    testrun(unescape_quoted(in, buf, sizeof(buf), &heap, &heap_len, &out));
    testrun(out.start == in.start);
    testrun(0 == out.length);

    /* within the buffer */

    testrun(unescape_quoted(P("a\\\"b\\\\c"), buf, sizeof(buf), &heap,
                            &heap_len, &out));
    testrun(out.start == buf);
    testrun(5 == out.length);
    testrun(0 == memcmp(out.start, "a\"b\\c", 5));
    testrun(NULL == heap);

    testrun(unescape_quoted(P("\\a\\b\\c\\d"), buf, sizeof(buf), NULL, NULL,
                            &out));
    testrun(out.start == buf);
    testrun(4 == out.length);
    testrun(0 == memcmp(out.start, "abcd", 4));

    /* a backslash at the end escapes nothing */

    testrun(unescape_quoted(P("ab\\"), buf, sizeof(buf), &heap, &heap_len,
                            &out));
    testrun(3 == out.length);
    testrun(0 == memcmp(out.start, "ab\\", 3));

    /* too long for the buffer: somewhere else, if there is a place for
     * the pointer */

    in = P("012345\\6789");

    testrun(!unescape_quoted(in, buf, sizeof(buf), NULL, NULL, &out));
    testrun(!unescape_quoted(in, NULL, 0, NULL, &heap_len, &out));

    testrun(unescape_quoted(in, buf, sizeof(buf), &heap, &heap_len, &out));
    testrun(NULL != heap);
    testrun(out.start == heap);
    testrun(11 == heap_len);
    testrun(10 == out.length);
    testrun(0 == memcmp(out.start, "0123456789", 10));
    free(heap);
    heap = NULL;

    testrun(unescape_quoted(in, NULL, 0, &heap, NULL, &out));
    testrun(NULL != heap);
    testrun(out.start == heap);
    testrun(10 == out.length);
    testrun(0 == memcmp(out.start, "0123456789", 10));
    free(heap);
    heap = NULL;

    /* the limit */

    size_t size = IMPL_MAX_UNESCAPE_BYTES + 1;
    uint8_t *large = malloc(size);
    testrun(large);
    memset(large, 'a', size);
    large[1] = '\\';

    in = (ov_memory_pointer){.start = large, .length = size};
    testrun(!unescape_quoted(in, buf, sizeof(buf), &heap, &heap_len, &out));
    testrun(NULL == heap);

    in.length = IMPL_MAX_UNESCAPE_BYTES;
    testrun(unescape_quoted(in, buf, sizeof(buf), &heap, &heap_len, &out));
    testrun(NULL != heap);
    testrun(IMPL_MAX_UNESCAPE_BYTES == heap_len);
    testrun(IMPL_MAX_UNESCAPE_BYTES - 1 == out.length);
    testrun('a' == out.start[1]);
    free(heap);
    heap = NULL;

    /* without a backslash the length does not matter */

    large[1] = 'a';
    in.length = size;
    testrun(unescape_quoted(in, buf, sizeof(buf), &heap, &heap_len, &out));
    testrun(out.start == large);
    testrun(size == out.length);
    testrun(NULL == heap);

    free(large);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* string of length bytes: 'a' ... with one quoted pair at its start, which
 * is length - 1 times 'a' if unescaped */
static char *escaped_string(size_t length) {

    char *string = malloc(length + 1);

    if (!string)
        return NULL;

    memset(string, 'a', length);
    string[0] = '\\';
    string[length] = 0;

    return string;
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer *input_field(ov_sip_auth_input *input, size_t i) {

    switch (i) {
    case 0:
        return &input->username;
    case 1:
        return &input->realm;
    case 2:
        return &input->nonce;
    case 3:
        return &input->uri;
    default:
        return &input->cnonce;
    }
}

/*----------------------------------------------------------------------------*/

int test_auth_response_quoted_pairs(void) {

    /* What is parsed keeps its quoted pairs: the response is the one of
     * the unescaped content, whatever its length. */

    char plain[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char escaped[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char other[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    const size_t lengths[] = {5, 300, 513, 1025, 3000};

    for (size_t field = 0; field < 5; field++) {

        for (size_t l = 0; l < ITEMS(lengths); l++) {

            char *string = escaped_string(lengths[l]);
            testrun(string);

            ov_sip_auth_input input =
                input_rfc7616(OV_SIP_AUTH_SHA256_SESS, OV_SIP_AUTH_QOP_AUTH);

            *input_field(&input, field) = P(string);
            testrun(ov_sip_auth_response(&input, escaped, sizeof(escaped)));

            *input_field(&input, field) = P(string + 1);
            testrun(ov_sip_auth_response(&input, plain, sizeof(plain)));

            testrun(64 == strlen(plain));
            testrun(0 == strcmp(plain, escaped));

            /* and it is that content which is hashed */

            *input_field(&input, field) = P(string + 2);
            testrun(ov_sip_auth_response(&input, other, sizeof(other)));
            testrun(0 != strcmp(plain, other));

            free(string);
        }

        /* more than is unescaped at all */

        char *string = escaped_string(IMPL_MAX_UNESCAPE_BYTES + 1);
        testrun(string);

        ov_sip_auth_input input =
            input_rfc7616(OV_SIP_AUTH_SHA256_SESS, OV_SIP_AUTH_QOP_AUTH);

        *input_field(&input, field) = P(string);

        memset(escaped, 'x', sizeof(escaped) - 1);
        testrun(!ov_sip_auth_response(&input, escaped, sizeof(escaped)));
        testrun(0 == escaped[0]);

        /* fine without anything to unescape */

        *input_field(&input, field) = P(string + 1);
        testrun(ov_sip_auth_response(&input, escaped, sizeof(escaped)));
        testrun(64 == strlen(escaped));

        free(string);
    }

    /* the escaped character itself is content */

    ov_sip_auth_input input =
        input_rfc7616(OV_SIP_AUTH_MD5, OV_SIP_AUTH_QOP_NONE);

    char ref[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    testrun(ref_response(EVP_md5(), false, NULL, "Mu\"fa\\sa",
                         "http-auth@example.org", "Circle of Life",
                         "7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v", NULL,
                         NULL, "GET", "/dir/index.html", NULL, ref));

    input.username = P("Mu\\\"fa\\\\sa");
    testrun(ov_sip_auth_response(&input, plain, sizeof(plain)));
    testrun(0 == strcmp(plain, ref));

    /* internals: no input, no output, a qop which is none */

    testrun(!compute_response(NULL, (ov_memory_pointer){0}, false, plain));
    testrun(0 == plain[0]);
    testrun(!compute_response(&input, (ov_memory_pointer){0}, false, NULL));

    input = input_rfc7616(OV_SIP_AUTH_SHA256, OV_SIP_AUTH_QOP_AUTH);
    testrun(compute_response(&input, P("00000001"), false, plain));
    testrun(64 == strlen(plain));

    testrun(!compute_response(&input, (ov_memory_pointer){0}, false, other));
    testrun(0 == other[0]);
    testrun(!compute_response(&input, P(""), false, other));

    input.qop = (ov_sip_auth_qop)17;
    memset(other, 'x', sizeof(other) - 1);
    testrun(!compute_response(&input, P("00000001"), false, other));
    testrun(0 == other[0]);
    testrun(!ov_sip_auth_response(&input, other, sizeof(other)));

    /* the nonce count as sent is what is hashed */

    input.qop = OV_SIP_AUTH_QOP_AUTH;
    testrun(compute_response(&input, P("0000000A"), false, other));
    testrun(compute_response(&input, P("0000000a"), false, escaped));
    testrun(0 != strcmp(other, escaped));

    input.nonce_count = 10;
    testrun(ov_sip_auth_response(&input, plain, sizeof(plain)));
    testrun(0 == strcmp(plain, escaped));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_credentials_create_edges(void) {

    ov_sip_auth_challenge challenge = {.realm = P("re\\\"alm"),
                                       .nonce = P("no\\\\nce"),
                                       .opaque = P("op\\\"aque"),
                                       .algorithm = OV_SIP_AUTH_SHA256,
                                       .qop_auth_int = true};

    ov_memory_pointer none = {0};

    /* Quoted pairs of the challenge are sent back as they are, auth-int
     * is used without a body if it is all there is */

    char *value = ov_sip_auth_credentials_create(&challenge, "alice", "secret",
                                                 "REGISTER", "sip:example.com",
                                                 none, 0x1f);
    testrun(value);
    testrun(0 == strncmp(value, "Digest username=\"alice\", ", 25));
    testrun(NULL != strstr(value, ", realm=\"re\\\"alm\", "));
    testrun(NULL != strstr(value, ", nonce=\"no\\\\nce\", "));
    testrun(NULL != strstr(value, ", opaque=\"op\\\"aque\""));
    testrun(NULL != strstr(value, ", uri=\"sip:example.com\", "));
    testrun(NULL != strstr(value, ", algorithm=SHA-256, "));
    testrun(NULL != strstr(value, ", qop=auth-int, nc=0000001f"));
    testrun(NULL == strstr(value, "userhash"));

    /* ... and the server, which hashes the unescaped content, agrees */

    ov_sip_auth_credentials credentials = {0};

    testrun(ov_sip_auth_credentials_parse(P(value), &credentials));
    testrun(OV_SIP_AUTH_QOP_AUTH_INT == credentials.qop);
    testrun(0x1f == credentials.nonce_count);
    testrun(ov_sip_pointer_equals(credentials.realm, "re\\\"alm"));
    testrun(32 == credentials.cnonce.length);

    testrun(ov_sip_auth_credentials_verify(&credentials, "secret", "REGISTER",
                                           none));
    testrun(ov_sip_auth_credentials_verify_user(&credentials, "alice",
                                                "secret", "REGISTER", none));
    testrun(!ov_sip_auth_credentials_verify(&credentials, "secret",
                                            "REGISTER", P("body")));
    testrun(!ov_sip_auth_credentials_verify(&credentials, "Secret",
                                            "REGISTER", none));
    testrun(!ov_sip_auth_credentials_verify(&credentials, "secret", "INVITE",
                                            none));

    char ref[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char cnonce[64] = {0};

    snprintf(cnonce, sizeof(cnonce), "%.*s", (int)credentials.cnonce.length,
             (const char *)credentials.cnonce.start);

    testrun(ref_response(EVP_sha256(), false, "auth-int", "alice", "re\"alm",
                         "secret", "no\\nce", "0000001f", cnonce, "REGISTER",
                         "sip:example.com", "", ref));
    testrun(ov_sip_pointer_equals(credentials.response, ref));

    free(value);

    /* what could not be written between quotes again */

    ov_sip_auth_challenge broken = challenge;
    broken.realm = P("re\"alm");
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    broken = challenge;
    broken.realm = (ov_memory_pointer){0};
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    broken = challenge;
    broken.nonce = P("nonce\\");
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    broken = challenge;
    broken.nonce = P("");
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    broken = challenge;
    broken.opaque = P("o\\\x80");
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    broken = challenge;
    broken.opaque = P("o\x01");
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    broken = challenge;
    broken.algorithm = OV_SIP_AUTH_ALGORITHM_UNKNOWN;
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    /* SHA-256 without any qop is no RFC 2069 */

    broken = challenge;
    broken.qop_auth_int = false;
    testrun(NULL == ov_sip_auth_credentials_create(&broken, "alice", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));

    /* own input */

    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "alice",
                                                   "secret", "REGISTER",
                                                   "sip:\"a\"", none, 1));
    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "alice",
                                                   "secret", "REGISTER",
                                                   "sip:a\r\nX: y", none, 1));
    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "", "secret",
                                                   "REGISTER", "sip:a", none,
                                                   1));
    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "alice",
                                                   "secret", "", "sip:a", none,
                                                   1));
    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "alice",
                                                   "secret", "REGISTER", "",
                                                   none, 1));
    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "alice",
                                                   "secret", "REGISTER",
                                                   "sip:a", none, 0));
    testrun(NULL == ov_sip_auth_credentials_create(&challenge, "al\nice",
                                                   "secret", "REGISTER",
                                                   "sip:a", none, 1));

    /* An empty password is one */

    value = ov_sip_auth_credentials_create(&challenge, "alice", "", "REGISTER",
                                           "sip:a", none, 1);
    testrun(value);
    testrun(ov_sip_auth_credentials_parse(P(value), &credentials));
    testrun(ov_sip_auth_credentials_verify(&credentials, "", "REGISTER", none));
    testrun(!ov_sip_auth_credentials_verify(&credentials, "x", "REGISTER",
                                            none));
    free(value);

    /* With userhash the name is hashed, so any name may be sent */

    challenge.userhash = true;
    challenge.qop_auth = true;

    value = ov_sip_auth_credentials_create(&challenge, "al\"ice", "secret",
                                           "REGISTER", "sip:a", P("body"), 1);
    testrun(value);
    testrun(NULL != strstr(value, ", qop=auth-int, nc=00000001"));
    testrun(NULL != strstr(value, ", userhash=true"));

    testrun(ov_sip_auth_credentials_parse(P(value), &credentials));
    testrun(credentials.userhash);
    testrun(64 == credentials.username.length);

    /* (of the realm without escapes, RFC 7616 3.4.4) */

    testrun(ref_hash(EVP_sha256(), "al\"ice:re\"alm", ref));
    testrun(ov_sip_pointer_equals(credentials.username, ref));

    testrun(ov_sip_auth_credentials_verify_user(&credentials, "al\"ice",
                                                "secret", "REGISTER",
                                                P("body")));
    testrun(!ov_sip_auth_credentials_verify_user(&credentials, "alice",
                                                 "secret", "REGISTER",
                                                 P("body")));
    testrun(!ov_sip_auth_credentials_verify(&credentials, "secret", "REGISTER",
                                            P("body")));
    free(value);

    /* auth is used without a body if both are offered */

    value = ov_sip_auth_credentials_create(&challenge, "alice", "secret",
                                           "REGISTER", "sip:a", none, 1);
    testrun(value);
    testrun(NULL != strstr(value, ", qop=auth, nc=00000001"));
    free(value);

    value = ov_sip_auth_credentials_create(
        &challenge, "alice", "secret", "REGISTER", "sip:a",
        (ov_memory_pointer){.start = NULL, .length = 4}, 1);
    testrun(value);
    testrun(NULL != strstr(value, ", qop=auth, nc=00000001"));
    free(value);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_verify_edges(void) {

    ov_memory_pointer none = {0};

    char response[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char upper[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    ov_sip_auth_input input =
        input_rfc7616(OV_SIP_AUTH_SHA256, OV_SIP_AUTH_QOP_AUTH);

    testrun(ov_sip_auth_response(&input, response, sizeof(response)));

    ov_sip_auth_credentials valid = {.username = input.username,
                                     .realm = input.realm,
                                     .nonce = input.nonce,
                                     .uri = input.uri,
                                     .response = P(response),
                                     .cnonce = input.cnonce,
                                     .nc = P("00000001"),
                                     .nonce_count = 1,
                                     .algorithm = OV_SIP_AUTH_SHA256,
                                     .qop = OV_SIP_AUTH_QOP_AUTH};

    testrun(ov_sip_auth_credentials_verify(&valid, "Circle of Life", "GET",
                                           none));
    testrun(ov_sip_auth_credentials_verify_user(&valid, "Mufasa",
                                                "Circle of Life", "GET",
                                                none));

    /* no credentials, password, method, name */

    testrun(!ov_sip_auth_credentials_verify(NULL, "Circle of Life", "GET",
                                            none));
    testrun(!ov_sip_auth_credentials_verify(&valid, NULL, "GET", none));
    testrun(!ov_sip_auth_credentials_verify(&valid, "Circle of Life", NULL,
                                            none));
    testrun(!ov_sip_auth_credentials_verify_user(&valid, NULL,
                                                 "Circle of Life", "GET",
                                                 none));
    testrun(!ov_sip_auth_credentials_verify_user(NULL, "Mufasa",
                                                 "Circle of Life", "GET",
                                                 none));

    /* the digits of the response without case */

    bool letters = false;

    for (size_t i = 0; response[i]; i++) {

        upper[i] = (char)toupper((unsigned char)response[i]);

        if (upper[i] != response[i])
            letters = true;
    }

    ov_sip_auth_credentials c = valid;
    c.response = P(upper);

    testrun(letters);
    testrun(ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    /* but nothing which is no digit, and all of them */

    upper[10] = 'G';
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));
    upper[10] = 'g';
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));
    upper[10] = '@';
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.response.length--;
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.response = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.response = P("");
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    /* the nonce count */

    c = valid;
    c.nc = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.nc = P("0000001");
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.nonce_count = 0;
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.nc = P("00000002");
    c.nonce_count = 2;
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    /* the algorithm */

    c = valid;
    c.algorithm = OV_SIP_AUTH_ALGORITHM_UNKNOWN;
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    c = valid;
    c.algorithm = OV_SIP_AUTH_SHA512_256;
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    /* The name of the user: the one of the credentials */

    testrun(!ov_sip_auth_credentials_verify_user(&valid, "Mufas",
                                                 "Circle of Life", "GET",
                                                 none));
    testrun(!ov_sip_auth_credentials_verify_user(&valid, "Mufasa2",
                                                 "Circle of Life", "GET",
                                                 none));
    testrun(!ov_sip_auth_credentials_verify_user(&valid, "mufasa",
                                                 "Circle of Life", "GET",
                                                 none));
    testrun(!ov_sip_auth_credentials_verify_user(&valid, "",
                                                 "Circle of Life", "GET",
                                                 none));

    c = valid;
    c.username = (ov_memory_pointer){0};
    testrun(!ov_sip_auth_credentials_verify_user(&c, "Mufasa",
                                                 "Circle of Life", "GET",
                                                 none));
    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    /* ... with its quoted pairs */

    c = valid;
    c.username = P("M\\uf\\asa");
    testrun(ov_sip_auth_credentials_verify_user(&c, "Mufasa", "Circle of Life",
                                                "GET", none));
    testrun(ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));
    testrun(!ov_sip_auth_credentials_verify_user(&c, "M\\uf\\asa",
                                                 "Circle of Life", "GET",
                                                 none));

    /* ... of any length */

    char *name = escaped_string(700);
    testrun(name);

    input.username = P(name + 1);
    testrun(ov_sip_auth_response(&input, response, sizeof(response)));

    c = valid;
    c.username = P(name);
    c.response = P(response);

    testrun(ov_sip_auth_credentials_verify_user(&c, name + 1, "Circle of Life",
                                                "GET", none));
    testrun(!ov_sip_auth_credentials_verify_user(&c, name + 2,
                                                 "Circle of Life", "GET",
                                                 none));
    testrun(!ov_sip_auth_credentials_verify_user(&c, name, "Circle of Life",
                                                 "GET", none));
    free(name);

    name = escaped_string(IMPL_MAX_UNESCAPE_BYTES + 1);
    testrun(name);

    c.username = P(name);
    testrun(!ov_sip_auth_credentials_verify_user(&c, name + 1,
                                                 "Circle of Life", "GET",
                                                 none));
    free(name);

    /* userhash: the hash of the name, its digits without case */

    char hash[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    input = input_rfc7616(OV_SIP_AUTH_SHA256, OV_SIP_AUTH_QOP_AUTH);
    testrun(ov_sip_auth_response(&input, response, sizeof(response)));

    testrun(ov_sip_auth_userhash(OV_SIP_AUTH_SHA256, "Mufasa", input.realm,
                                 hash, sizeof(hash)));
    testrun(64 == strlen(hash));

    c = valid;
    c.response = P(response);
    c.userhash = true;
    c.username = P(hash);

    testrun(username_matches(&c, "Mufasa"));
    testrun(!username_matches(&c, "Simba"));
    testrun(ov_sip_auth_credentials_verify_user(&c, "Mufasa", "Circle of Life",
                                                "GET", none));
    testrun(!ov_sip_auth_credentials_verify_user(&c, "Simba", "Circle of Life",
                                                 "GET", none));
    testrun(!ov_sip_auth_credentials_verify_user(&c, "Mufasa", "circle of life",
                                                 "GET", none));

    /* not without the name */

    testrun(!ov_sip_auth_credentials_verify(&c, "Circle of Life", "GET", none));

    letters = false;

    for (size_t i = 0; hash[i]; i++) {

        upper[i] = (char)toupper((unsigned char)hash[i]);

        if (upper[i] != hash[i])
            letters = true;
    }

    upper[64] = 0;
    c.username = P(upper);

    testrun(letters);
    testrun(username_matches(&c, "Mufasa"));
    testrun(ov_sip_auth_credentials_verify_user(&c, "Mufasa", "Circle of Life",
                                                "GET", none));

    upper[5] = 'G';
    testrun(!username_matches(&c, "Mufasa"));
    upper[5] = '`';
    testrun(!username_matches(&c, "Mufasa"));

    c.username = P(hash);
    c.username.length--;
    testrun(!username_matches(&c, "Mufasa"));

    c.username = (ov_memory_pointer){0};
    testrun(!username_matches(&c, "Mufasa"));

    /* the hash of another algorithm, of no algorithm, of no realm */

    c.username = P(hash);
    c.algorithm = OV_SIP_AUTH_MD5;
    testrun(!username_matches(&c, "Mufasa"));

    c.algorithm = OV_SIP_AUTH_ALGORITHM_UNKNOWN;
    testrun(!username_matches(&c, "Mufasa"));

    c.algorithm = OV_SIP_AUTH_SHA256;
    c.realm = (ov_memory_pointer){0};
    testrun(!username_matches(&c, "Mufasa"));

    /* a -sess algorithm hashes the name as the one without */

    c.realm = input.realm;
    c.algorithm = OV_SIP_AUTH_SHA256_SESS;
    testrun(username_matches(&c, "Mufasa"));

    /* ov_sip_auth_userhash */

    char ref[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    char out[OV_SIP_AUTH_RESPONSE_SIZE] = {0};

    testrun(ref_hash(EVP_sha256(), "Mufasa:http-auth@example.org", ref));
    testrun(0 == strcmp(ref, hash));

    testrun(!ov_sip_auth_userhash(OV_SIP_AUTH_SHA256, NULL, input.realm, out,
                                  sizeof(out)));
    testrun(!ov_sip_auth_userhash(OV_SIP_AUTH_SHA256, "Mufasa",
                                  (ov_memory_pointer){0}, out, sizeof(out)));
    testrun(!ov_sip_auth_userhash(OV_SIP_AUTH_SHA256, "Mufasa", input.realm,
                                  NULL, sizeof(out)));
    testrun(!ov_sip_auth_userhash(OV_SIP_AUTH_SHA256, "Mufasa", input.realm,
                                  out, sizeof(out) - 1));
    testrun(!ov_sip_auth_userhash(OV_SIP_AUTH_ALGORITHM_UNKNOWN, "Mufasa",
                                  input.realm, out, sizeof(out)));
    testrun(0 == out[0]);

    testrun(ov_sip_auth_userhash(OV_SIP_AUTH_MD5_SESS, "Mufasa", input.realm,
                                 out, sizeof(out)));
    testrun(ref_hash(EVP_md5(), "Mufasa:http-auth@example.org", ref));
    testrun(32 == strlen(out));
    testrun(0 == strcmp(ref, out));

    /* an empty name and an empty realm are hashed too */

    testrun(ov_sip_auth_userhash(OV_SIP_AUTH_SHA512_256, "", P(""), out,
                                 sizeof(out)));
    testrun(ref_hash(EVP_sha512_256(), ":", ref));
    testrun(0 == strcmp(ref, out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_nonce_edges(void) {

    char mac[IMPL_NONCE_MAC_LEN + 1] = {0};
    char mac2[IMPL_NONCE_MAC_LEN + 1] = {0};

    const uint8_t *data = (const uint8_t *)"some data";

    /* the MAC */

    testrun(!nonce_mac(NULL, TEST_SECRET_LEN, data, 9, mac));
    testrun(!nonce_mac(test_secret, IMPL_NONCE_SECRET_MIN - 1, data, 9, mac));
    testrun(!nonce_mac(test_secret, (size_t)INT_MAX + 1, data, 9, mac));
    testrun(0 == mac[0]);

    testrun(nonce_mac(test_secret, IMPL_NONCE_SECRET_MIN, data, 9, mac));
    testrun(IMPL_NONCE_MAC_LEN == strlen(mac));
    testrun(NULL == strchr(mac, '='));

    testrun(nonce_mac(test_secret, IMPL_NONCE_SECRET_MIN, data, 9, mac2));
    testrun(0 == strcmp(mac, mac2));

    testrun(nonce_mac(test_secret, IMPL_NONCE_SECRET_MIN, data, 8, mac2));
    testrun(0 != strcmp(mac, mac2));

    testrun(nonce_mac(test_secret, TEST_SECRET_LEN, data, 9, mac2));
    testrun(0 != strcmp(mac, mac2));

    /* the same as HMAC-SHA-256 of OpenSSL, base64 without padding */

    unsigned char raw[EVP_MAX_MD_SIZE] = {0};
    unsigned int raw_len = 0;
    char encoded[64] = {0};

    testrun(HMAC(EVP_sha256(), test_secret, (int)TEST_SECRET_LEN, data, 9, raw,
                 &raw_len));
    testrun(32 == raw_len);
    testrun(44 == EVP_EncodeBlock((unsigned char *)encoded, raw, 32));
    testrun(0 == strncmp(encoded, mac2, IMPL_NONCE_MAC_LEN));

    /* create */

    char nonce[OV_SIP_AUTH_NONCE_SIZE + 8] = {0};

    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1000, NULL,
                                      sizeof(nonce)));
    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1000,
                                      nonce, 0));

    nonce[0] = 'x';
    testrun(!ov_sip_auth_nonce_create(NULL, TEST_SECRET_LEN, 1000, nonce,
                                      sizeof(nonce)));
    testrun(0 == nonce[0]);

    nonce[0] = 'x';
    testrun(!ov_sip_auth_nonce_create(test_secret, IMPL_NONCE_SECRET_MIN - 1,
                                      1000, nonce, sizeof(nonce)));
    testrun(0 == nonce[0]);

    nonce[0] = 'x';
    testrun(!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1000,
                                      nonce, OV_SIP_AUTH_NONCE_SIZE - 1));
    testrun(0 == nonce[0]);

    testrun(ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, 1000, nonce,
                                     OV_SIP_AUTH_NONCE_SIZE));
    testrun(IMPL_NONCE_LEN == strlen(nonce));
    testrun(0 == strncmp(nonce, "00000000000003e8.", 17));
    testrun('.' == nonce[IMPL_NONCE_SIGNED_LEN]);

    testrun(nonce_mac(test_secret, TEST_SECRET_LEN, (const uint8_t *)nonce,
                      IMPL_NONCE_SIGNED_LEN, mac));
    testrun(0 == strcmp(mac, nonce + IMPL_NONCE_SIGNED_LEN + 1));

    /* check: the age and the clock of some other server */

    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    1000, 0));
    testrun(OV_SIP_AUTH_NONCE_STALE ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    1001, 0));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    1060, 60));
    testrun(OV_SIP_AUTH_NONCE_STALE ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    1061, 60));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    UINT64_MAX, UINT64_MAX));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    1000 - IMPL_NONCE_CLOCK_SKEW_SEC, 60));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce),
                                    999 - IMPL_NONCE_CLOCK_SKEW_SEC, 60));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(nonce), 0,
                                    UINT64_MAX));

    /* check: the secret */

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(NULL, TEST_SECRET_LEN, P(nonce), 1000,
                                    60));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, IMPL_NONCE_SECRET_MIN - 1,
                                    P(nonce), 1000, 60));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN - 1, P(nonce),
                                    1000, 60));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, (size_t)INT_MAX + 1, P(nonce),
                                    1000, 60));

    /* check: the form */

    ov_memory_pointer ptr = P(nonce);

    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN,
                                    (ov_memory_pointer){0}, 1000, 60));

    ptr.length--;
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, ptr, 1000,
                                    60));

    nonce[IMPL_NONCE_LEN] = 'A';
    ptr.length += 2;
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, ptr, 1000,
                                    60));
    nonce[IMPL_NONCE_LEN] = 0;
    ptr.length--;

    const size_t positions[] = {0,
                                IMPL_NONCE_TIME_LEN - 1,
                                IMPL_NONCE_TIME_LEN,
                                IMPL_NONCE_TIME_LEN + 1,
                                IMPL_NONCE_SIGNED_LEN - 1,
                                IMPL_NONCE_SIGNED_LEN,
                                IMPL_NONCE_SIGNED_LEN + 1,
                                IMPL_NONCE_LEN - 1};

    const char replacements[] = {'1', 'g', 'F', '.', ':', '/', ' '};

    for (size_t i = 0; i < ITEMS(positions); i++) {

        char original = nonce[positions[i]];

        for (size_t k = 0; k < ITEMS(replacements); k++) {

            if (replacements[k] == original)
                continue;

            nonce[positions[i]] = replacements[k];

            testrun(OV_SIP_AUTH_NONCE_INVALID ==
                    ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, ptr,
                                            1000, 60));
        }

        nonce[positions[i]] = original;
    }

    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, ptr, 1000,
                                    60));

    /* A time with upper case digits is not one written by this
     * implementation, even with its MAC */

    char forged[OV_SIP_AUTH_NONCE_SIZE] = {0};

    snprintf(forged, sizeof(forged), "00000000000003E8.%.32s.", nonce + 17);
    testrun(nonce_mac(test_secret, TEST_SECRET_LEN, (const uint8_t *)forged,
                      IMPL_NONCE_SIGNED_LEN, forged + IMPL_NONCE_SIGNED_LEN + 1));
    testrun(IMPL_NONCE_LEN == strlen(forged));
    testrun(OV_SIP_AUTH_NONCE_INVALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(forged),
                                    1000, 60));

    /* ... the same with lower case ones is */

    snprintf(forged, sizeof(forged), "00000000000003e9.%.32s.", nonce + 17);
    testrun(nonce_mac(test_secret, TEST_SECRET_LEN, (const uint8_t *)forged,
                      IMPL_NONCE_SIGNED_LEN, forged + IMPL_NONCE_SIGNED_LEN + 1));
    testrun(OV_SIP_AUTH_NONCE_VALID ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(forged),
                                    1001, 60));
    testrun(OV_SIP_AUTH_NONCE_STALE ==
            ov_sip_auth_nonce_check(test_secret, TEST_SECRET_LEN, P(forged),
                                    1062, 60));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_auth_replay(void) {

    testrun(NULL == ov_sip_auth_replay_free(NULL));

    ov_sip_auth_replay *r = ov_sip_auth_replay_create(
        (ov_sip_auth_replay_config){.capacity = 2, .max_age_sec = 60});
    testrun(r);

    ov_memory_pointer n1 = P("nonce-one");
    ov_memory_pointer n2 = P("nonce-two");
    ov_memory_pointer n3 = P("nonce-three");

    /* Invalid inputs rejected */
    testrun(!ov_sip_auth_replay_check(NULL, n1, 1, 1000));
    testrun(!ov_sip_auth_replay_check(r, (ov_memory_pointer){0}, 1, 1000));
    testrun(!ov_sip_auth_replay_check(r, n1, 0, 1000));

    /* Monotonic nc accepted, same or lower nc rejected */
    testrun(ov_sip_auth_replay_check(r, n1, 1, 1000));
    testrun(!ov_sip_auth_replay_check(r, n1, 1, 1005));
    testrun(ov_sip_auth_replay_check(r, n1, 2, 1010));
    testrun(!ov_sip_auth_replay_check(r, n1, 1, 1015));
    testrun(!ov_sip_auth_replay_check(r, n1, 2, 1020));
    testrun(ov_sip_auth_replay_check(r, n1, 5, 1025));

    /* Second nonce tracked independently */
    testrun(ov_sip_auth_replay_check(r, n2, 1, 1030));
    testrun(!ov_sip_auth_replay_check(r, n2, 1, 1031));

    /* Touch n1 so n2 becomes LRU; inserting n3 evicts n2 */
    testrun(ov_sip_auth_replay_check(r, n1, 6, 1035));
    testrun(ov_sip_auth_replay_check(r, n3, 1, 1040));
    testrun(!ov_sip_auth_replay_check(r, n1, 6, 1041));
    testrun(!ov_sip_auth_replay_check(r, n3, 1, 1042));

    /* After max_age_sec the nonce is stale: no fresh count, which made
     * each request recorded with it one to send again */
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, n1, 1, 1100));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, n1, 7, 1105));

    r = ov_sip_auth_replay_free(r);
    testrun(NULL == r);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A nonce of the form of ov_sip_auth_nonce_create with a chosen time of
 * creation and a chosen last digit of the random part (the tracker does
 * not check the mac, the caller did). */
static ov_memory_pointer replay_test_nonce(char *out, size_t size,
                                           uint64_t created, unsigned id) {

    snprintf(out, size,
             "%016" PRIx64 ".0000000000000000000000000000000%x."
             "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA",
             created, id & 0xfu);

    return (ov_memory_pointer){.start = (uint8_t *)out,
                               .length = strlen(out)};
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_auth_replay_evicted(void) {

    /* nonces of any form: an evicted nonce does not start a new count */

    ov_sip_auth_replay *r = ov_sip_auth_replay_create(
        (ov_sip_auth_replay_config){.capacity = 2, .max_age_sec = 60});
    testrun(r);

    ov_memory_pointer n1 = P("nonce-one");
    ov_memory_pointer n2 = P("nonce-two");
    ov_memory_pointer n3 = P("nonce-three");
    ov_memory_pointer n4 = P("nonce-four");

    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(NULL, n1, 1, 1000));
    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(r, n1, 0, 1000));

    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, n1, 7, 1000));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, n2, 1, 1001));
    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(r, n1, 7, 1002));

    /* n3 evicts n1 (count 7, seen at 1000) */

    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, n3, 1, 1003));

    /* the replay of a request with n1 is not a first use */

    testrun(!ov_sip_auth_replay_check(r, n1, 7, 1004));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, n1, 7, 1004));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, n1, 8, 1004));

    /* refusing it evicted nobody */

    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(r, n2, 1, 1005));
    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(r, n3, 1, 1005));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, n2, 2, 1005));

    /* a nonce of unknown form cannot be told from an evicted one until
     * the window of the evicted one (seen at 1000, 60 s) is over */

    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, n4, 1, 1059));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, n4, 1, 1060));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, n4, 1, 1061));

    r = ov_sip_auth_replay_free(r);

    /* nonces of ov_sip_auth_nonce_create: only nonces created no later
     * than an evicted one are in doubt */

    r = ov_sip_auth_replay_create(
        (ov_sip_auth_replay_config){.capacity = 2, .max_age_sec = 60});
    testrun(r);

    char b1[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b2[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b3[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b4[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b5[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b6[OV_SIP_AUTH_NONCE_SIZE] = {0};

    ov_memory_pointer c1 = replay_test_nonce(b1, sizeof(b1), 2000, 1);
    ov_memory_pointer c2 = replay_test_nonce(b2, sizeof(b2), 2001, 2);
    ov_memory_pointer c3 = replay_test_nonce(b3, sizeof(b3), 2002, 3);

    /* created one second before, in the same second as and one second
     * after the evicted nonce c1 */

    ov_memory_pointer before = replay_test_nonce(b4, sizeof(b4), 1999, 4);
    ov_memory_pointer same = replay_test_nonce(b5, sizeof(b5), 2000, 5);
    ov_memory_pointer after = replay_test_nonce(b6, sizeof(b6), 2001, 6);

    testrun(ov_sip_auth_replay_check(r, c1, 3, 2005));
    testrun(ov_sip_auth_replay_check(r, c2, 1, 2006));
    testrun(ov_sip_auth_replay_check(r, c3, 1, 2007));

    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, c1, 3, 2008));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, c1, 1, 2008));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, before, 1, 2008));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, same, 1, 2008));

    /* a new nonce is used as before (it evicts c2, created 2001) */

    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, after, 1, 2008));
    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(r, after, 1, 2009));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, c2, 2, 2009));

    /* the window of every evicted nonce is over (c2 seen at 2006): c1,
     * created before the window, is stale; a nonce created within it
     * starts a count */

    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, c1, 1, 2066));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, c1, 1, 2067));

    char b7[OV_SIP_AUTH_NONCE_SIZE] = {0};
    ov_memory_pointer fresh = replay_test_nonce(b7, sizeof(b7), 2060, 7);
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, fresh, 1, 2067));

    r = ov_sip_auth_replay_free(r);

    /* the eviction of an entry whose window is over leaves no doubt */

    r = ov_sip_auth_replay_create(
        (ov_sip_auth_replay_config){.capacity = 1, .max_age_sec = 60});
    testrun(r);

    testrun(ov_sip_auth_replay_check(r, n1, 1, 3000));
    testrun(ov_sip_auth_replay_check(r, n2, 1, 3061));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, n3, 1, 3062));

    r = ov_sip_auth_replay_free(r);
    testrun(NULL == r);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static ov_memory_pointer issued_nonce(char *out, size_t size, uint64_t now) {

    if (!ov_sip_auth_nonce_create(test_secret, TEST_SECRET_LEN, now, out, size))
        return (ov_memory_pointer){0};

    return (ov_memory_pointer){.start = (uint8_t *)out, .length = strlen(out)};
}

/*----------------------------------------------------------------------------*/

static int check_replay_clock_set_back(void) {

    const uint64_t start = 1000000;
    const uint64_t back = 3600;

    ov_sip_auth_replay *r = ov_sip_auth_replay_create(
        (ov_sip_auth_replay_config){.capacity = 4, .max_age_sec = 60});
    testrun(r);

    char bytes[OV_SIP_AUTH_NONCE_SIZE] = {0};

    /* one which left its window long ago, and ones which are within */

    char b1[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b2[OV_SIP_AUTH_NONCE_SIZE] = {0};
    char b3[OV_SIP_AUTH_NONCE_SIZE] = {0};

    ov_memory_pointer old = issued_nonce(b1, sizeof(b1), start - 1000);
    testrun(old.start);
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, old, 1, start - 1000));

    for (uint64_t t = start - 900; t < start; t += 10) {
        testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
                ov_sip_auth_replay_check_nonce(
                    r, issued_nonce(bytes, sizeof(bytes), t), 1, t));
    }

    ov_memory_pointer used = issued_nonce(b2, sizeof(b2), start);
    ov_memory_pointer unused = issued_nonce(b3, sizeof(b3), start);
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, used, 1, start));

    /* a few seconds are none: the caller got its time before another one */

    testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
            ov_sip_auth_replay_check_nonce(r, used, 1, start - 5));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, used, 2, start - 5));

    /* The first request after it notices that the clock was set back: its nonce
     * was created before that, so there is one more challenge */

    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(
                r, issued_nonce(bytes, sizeof(bytes), start - back), 1,
                start - back));

    /* Until the clock is where it was, and for a while after it: each new nonce
     * is accepted once, none of the former ones ever */

    for (uint64_t t = start - back; t < start + 200; t += 10) {

        ov_memory_pointer nonce = issued_nonce(bytes, sizeof(bytes), t);

        testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
                ov_sip_auth_replay_check_nonce(r, nonce, 1, t));
        testrun(OV_SIP_AUTH_REPLAY_REFUSED ==
                ov_sip_auth_replay_check_nonce(r, nonce, 1, t));

        testrun(OV_SIP_AUTH_REPLAY_STALE ==
                ov_sip_auth_replay_check_nonce(r, old, 1, t));
        testrun(OV_SIP_AUTH_REPLAY_STALE ==
                ov_sip_auth_replay_check_nonce(r, used, 3, t));
        testrun(OV_SIP_AUTH_REPLAY_STALE ==
                ov_sip_auth_replay_check_nonce(r, unused, 1, t));
    }

    r = ov_sip_auth_replay_free(r);

    /* Nonces of another process, and of another form: there is their time, or
     * nothing at all */

    r = ov_sip_auth_replay_create(
        (ov_sip_auth_replay_config){.capacity = 4, .max_age_sec = 60});
    testrun(r);

    ov_memory_pointer foreign = replay_test_nonce(b1, sizeof(b1), start, 1);

    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, foreign, 1, start));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, P("any"), 1, start));

    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, foreign, 1, start - back));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, foreign, 1, start));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(
                r, replay_test_nonce(b2, sizeof(b2), start + 31, 2), 1,
                start + 31));

    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, P("any"), 1, start - back));
    testrun(OV_SIP_AUTH_REPLAY_STALE ==
            ov_sip_auth_replay_check_nonce(r, P("any"), 1, start - back + 60));
    testrun(OV_SIP_AUTH_REPLAY_ACCEPTED ==
            ov_sip_auth_replay_check_nonce(r, P("any"), 1, start - back + 61));

    testrun(NULL == ov_sip_auth_replay_free(r));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_sip_auth_credentials_verify_offered(void) {

    ov_sip_auth_credentials c = {0};
    ov_memory_pointer none = {0};

    /* credentials of RFC 2617 3.5: MD5, no algorithm parameter */

    testrun(ov_sip_auth_credentials_parse(
        P("Digest username=\"Mufasa\", realm=\"testrealm@host.com\","
          " nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\","
          " uri=\"/dir/index.html\", qop=auth, nc=00000001,"
          " cnonce=\"0a4f113b\","
          " response=\"6629fae49393a05397450978507c4ef1\","
          " opaque=\"5ccc069c403ebaf9f0171e9517f40e41\""),
        &c));

    testrun(OV_SIP_AUTH_MD5 == c.algorithm);

    /* the response is right, so the plain function accepts it whatever
     * the server offered */

    testrun(ov_sip_auth_credentials_verify(&c, "Circle Of Life", "GET", none));

    /* offered MD5: fine, with and without username */

    testrun(ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_MD5, NULL, "Circle Of Life", "GET", none));
    testrun(ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_MD5_SESS, "Mufasa", "Circle Of Life", "GET", none));
    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_MD5, "Scar", "Circle Of Life", "GET", none));
    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_MD5, NULL, "wrong", "GET", none));

    /* offered only stronger ones: the right MD5 response is a downgrade */

    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_SHA256, NULL, "Circle Of Life", "GET", none));
    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_SHA256_SESS, NULL, "Circle Of Life", "GET", none));
    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_SHA512_256, NULL, "Circle Of Life", "GET", none));
    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_SHA512_256_SESS, "Mufasa", "Circle Of Life", "GET",
        none));

    /* nothing known offered, no credentials */

    testrun(!ov_sip_auth_credentials_verify_offered(
        &c, OV_SIP_AUTH_ALGORITHM_UNKNOWN, NULL, "Circle Of Life", "GET",
        none));
    testrun(!ov_sip_auth_credentials_verify_offered(
        NULL, OV_SIP_AUTH_MD5, NULL, "Circle Of Life", "GET", none));

    /* credentials with a stronger algorithm than offered are accepted,
     * SHA-256 and SHA-512-256 answer each other */

    static const ov_sip_auth_algorithm strong[] = {
        OV_SIP_AUTH_SHA256, OV_SIP_AUTH_SHA256_SESS, OV_SIP_AUTH_SHA512_256,
        OV_SIP_AUTH_SHA512_256_SESS};

    for (size_t i = 0; i < ITEMS(strong); i++) {

        ov_sip_auth_challenge challenge = {.realm = P("realm"),
                                           .nonce = P("abcdef"),
                                           .algorithm = strong[i],
                                           .qop_auth = true};

        char *value = ov_sip_auth_credentials_create(
            &challenge, "alice", "secret", "INVITE", "sip:bob@example.org",
            none, 1);
        testrun(value);

        ov_sip_auth_credentials s = {0};
        testrun(ov_sip_auth_credentials_parse(
            (ov_memory_pointer){.start = (uint8_t *)value,
                                .length = strlen(value)},
            &s));
        testrun(strong[i] == s.algorithm);

        testrun(ov_sip_auth_credentials_verify_offered(
            &s, OV_SIP_AUTH_MD5, "alice", "secret", "INVITE", none));

        for (size_t k = 0; k < ITEMS(strong); k++) {
            testrun(ov_sip_auth_credentials_verify_offered(
                &s, strong[k], "alice", "secret", "INVITE", none));
            testrun(!ov_sip_auth_credentials_verify_offered(
                &s, strong[k], "alice", "other", "INVITE", none));
        }

        free(value);
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A username (or realm) with characters which are escaped within a
 * quoted-string: the name of the user is the name itself, the one within
 * the header is unescaped. The response and the userhash are those of the
 * names without escapes (RFC 7616 3.4.1, 3.4.4). */
/* Credentials of alice for a challenge with that nonce, parsed (they point
 * into *value, to be freed) */
static bool verify_credentials(const char *nonce, ov_sip_auth_algorithm alg,
                               bool qop, const char *password,
                               const char *uri, uint32_t nc, char **value,
                               ov_sip_auth_credentials *out) {

    ov_sip_auth_challenge challenge = {.realm = P("example.test"),
                                       .nonce = P(nonce),
                                       .algorithm = alg,
                                       .qop_auth = qop};

    *value = ov_sip_auth_credentials_create(&challenge, "alice", password,
                                            "INVITE", uri,
                                            (ov_memory_pointer){0}, nc);
    if (!*value)
        return false;

    *out = (ov_sip_auth_credentials){0};
    return ov_sip_auth_credentials_parse(P(*value), out);
}

static int test_ov_sip_auth_verify_request(void) {

    const uint8_t secret[] = "0123456789abcdef0123456789abcdef";
    const uint64_t now = 1700000000;

    char nonce[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(secret, 32, now, nonce, sizeof(nonce)));

    ov_sip_auth_replay *replay =
        ov_sip_auth_replay_create((ov_sip_auth_replay_config){0});
    testrun(replay);

    const char *uri = "sip:bob@example.test";

    ov_sip_auth_verify_config config = {
        .realm = "example.test",
        .secret = secret,
        .secret_len = 32,
        .max_age_sec = 300,
        .now_sec = now,
        .weakest_offered = OV_SIP_AUTH_SHA256,
        .require_qop = true,
        .replay = replay,
        .method = "INVITE",
        .request_uri = P(uri),
        .username = "alice",
        .password = "secret"};

    char *value = NULL;
    ov_sip_auth_credentials c = {0};

    testrun(OV_SIP_AUTH_VERIFY_REFUSED == ov_sip_auth_verify_request(NULL, &c));
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, NULL));

    /* right, once */

    testrun(verify_credentials(nonce, OV_SIP_AUTH_SHA256, true, "secret", uri,
                               1, &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_ACCEPTED ==
            ov_sip_auth_verify_request(&config, &c));
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    /* wrong credentials do not take the count: the right ones with it are
     * accepted afterwards (the replay table was written before the
     * response was checked) */

    testrun(verify_credentials(nonce, OV_SIP_AUTH_SHA256, true, "wrong", uri,
                               2, &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    testrun(verify_credentials(nonce, OV_SIP_AUTH_SHA256, true, "secret", uri,
                               2, &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_ACCEPTED ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    /* credentials of another request: its uri is not the Request-URI */

    testrun(verify_credentials(nonce, OV_SIP_AUTH_SHA256, true, "secret",
                               "sip:carol@example.test", 3, &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));

    // nor of another realm
    config.request_uri = P("sip:carol@example.test");
    testrun(OV_SIP_AUTH_VERIFY_ACCEPTED ==
            ov_sip_auth_verify_request(&config, &c));
    config.realm = "other.test";
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    config.realm = "example.test";
    config.request_uri = P(uri);
    free(value);

    /* a nonce of somebody else, an old one of this server */

    testrun(verify_credentials("1700000000.abcdefgh.ijklmnop",
                               OV_SIP_AUTH_SHA256, true, "secret", uri, 1,
                               &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    char old[OV_SIP_AUTH_NONCE_SIZE] = {0};
    testrun(ov_sip_auth_nonce_create(secret, 32, now - 1000, old,
                                     sizeof(old)));
    testrun(verify_credentials(old, OV_SIP_AUTH_SHA256, true, "secret", uri, 1,
                               &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_STALE ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    /* a downgrade to MD5 */

    testrun(verify_credentials(nonce, OV_SIP_AUTH_MD5, true, "secret", uri, 9,
                               &value, &c));
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    config.weakest_offered = OV_SIP_AUTH_MD5;
    testrun(OV_SIP_AUTH_VERIFY_ACCEPTED ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    /* without qop (RFC 2069): refused with require_qop */

    testrun(verify_credentials(nonce, OV_SIP_AUTH_MD5, false, "secret", uri, 1,
                               &value, &c));
    testrun(OV_SIP_AUTH_QOP_NONE == c.qop);
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    config.require_qop = false;
    testrun(OV_SIP_AUTH_VERIFY_ACCEPTED ==
            ov_sip_auth_verify_request(&config, &c));

    // nothing to check without a replay table
    config.replay = NULL;
    testrun(OV_SIP_AUTH_VERIFY_REFUSED ==
            ov_sip_auth_verify_request(&config, &c));
    free(value);

    ov_sip_auth_replay_free(replay);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_auth_user_with_backslash(void) {

    const ov_memory_pointer none = {0};
    const char *user = "DLR\\ali\"ce";

    char expected[65] = {0};
    char value[1024] = {0};
    ov_sip_auth_credentials c = {0};

    /* 1. The name within the header */

    testrun(ref_response(EVP_sha256(), false, "auth", user, "re\\alm", "pw",
                         "abc", "00000001", "cn", "REGISTER", "sip:r", NULL,
                         expected));

    snprintf(value, sizeof(value),
             "Digest username=\"DLR\\\\ali\\\"ce\", realm=\"re\\\\alm\","
             " nonce=\"abc\", uri=\"sip:r\", response=\"%s\","
             " algorithm=SHA-256, cnonce=\"cn\", qop=auth, nc=00000001",
             expected);

    testrun(ov_sip_auth_credentials_parse(P(value), &c));

    testrun(ov_sip_auth_credentials_verify(&c, "pw", "REGISTER", none));
    testrun(
        ov_sip_auth_credentials_verify_user(&c, user, "pw", "REGISTER", none));
    testrun(ov_sip_auth_credentials_verify_offered(&c, OV_SIP_AUTH_SHA256, user,
                                                   "pw", "REGISTER", none));
    testrun(ov_sip_auth_credentials_verify_offered(&c, OV_SIP_AUTH_SHA256, NULL,
                                                   "pw", "REGISTER", none));

    testrun(
        !ov_sip_auth_credentials_verify_user(&c, user, "px", "REGISTER", none));

    /* (neither the escaped name nor the one without backslash is the user) */

    testrun(!ov_sip_auth_credentials_verify_user(&c, "DLR\\\\ali\\\"ce", "pw",
                                                 "REGISTER", none));
    testrun(!ov_sip_auth_credentials_verify_user(&c, "DLRali\"ce", "pw",
                                                 "REGISTER", none));

    /* 2. The hash of the name within the header: both sides */

    ov_sip_auth_challenge challenge = {.realm = P("re\\\\alm"),
                                       .nonce = P("abc"),
                                       .algorithm = OV_SIP_AUTH_SHA256,
                                       .qop_auth = true,
                                       .userhash = true};

    char *created = ov_sip_auth_credentials_create(
        &challenge, user, "pw", "REGISTER", "sip:r", none, 1);
    testrun(created);
    testrun(ov_sip_auth_credentials_parse(P(created), &c));

    testrun(ref_hash(EVP_sha256(), "DLR\\ali\"ce:re\\alm", expected));
    testrun(ov_sip_pointer_equals(c.username, expected));

    char userhash[OV_SIP_AUTH_RESPONSE_SIZE] = {0};
    testrun(ov_sip_auth_userhash(c.algorithm, user, c.realm, userhash,
                                 sizeof(userhash)));
    testrun(0 == strcmp(userhash, expected));

    char *cnonce = ov_sip_pointer_dup(c.cnonce);
    testrun(cnonce);
    testrun(ref_response(EVP_sha256(), false, "auth", user, "re\\alm", "pw",
                         "abc", "00000001", cnonce, "REGISTER", "sip:r", NULL,
                         expected));
    testrun(ov_sip_pointer_equals(c.response, expected));
    testrun(
        ov_sip_auth_credentials_verify_user(&c, user, "pw", "REGISTER", none));

    free(cnonce);
    free(created);

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

    testrun_init();

    testrun_test(test_ov_sip_auth_algorithm_to_string);
    testrun_test(test_ov_sip_auth_algorithm_from_string);
    testrun_test(test_ov_sip_auth_challenge_parse);
    testrun_test(test_ov_sip_auth_challenge_parse_reject);
    testrun_test(test_ov_sip_auth_challenge_create);
    testrun_test(test_ov_sip_auth_credentials_parse);
    testrun_test(test_ov_sip_auth_credentials_parse_reject);
    testrun_test(test_ov_sip_auth_response_rfc7616);
    testrun_test(test_ov_sip_auth_response_rfc2617);
    testrun_test(test_ov_sip_auth_response_rfc2069);
    testrun_test(test_ov_sip_auth_response_sess);
    testrun_test(test_ov_sip_auth_response_auth_int);
    testrun_test(test_ov_sip_auth_response_errors);
    testrun_test(test_ov_sip_auth_credentials_create);
    testrun_test(test_ov_sip_auth_userhash);
    testrun_test(test_ov_sip_auth_credentials_verify);
    testrun_test(test_ov_sip_auth_nonce_create);
    testrun_test(test_ov_sip_auth_nonce_check);
    testrun_test(test_auth_text_helpers);
    testrun_test(test_auth_strbuf);
    testrun_test(test_auth_hash_parts);
    testrun_test(test_auth_unescape_quoted);
    testrun_test(test_auth_response_quoted_pairs);
    testrun_test(test_auth_credentials_create_edges);
    testrun_test(test_auth_verify_edges);
    testrun_test(test_auth_nonce_edges);
    testrun_test(test_ov_sip_auth_replay);
    testrun_test(test_ov_sip_auth_replay_evicted);
    testrun_test(check_replay_clock_set_back);
    testrun_test(test_ov_sip_auth_credentials_verify_offered);
    testrun_test(test_ov_sip_auth_verify_request);
    testrun_test(test_auth_user_with_backslash);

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
