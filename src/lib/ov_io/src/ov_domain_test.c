/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_domain_test.c
        @author         Markus Töpfer

        @date           2020-12-18


        ------------------------------------------------------------------------
*/
#include "ov_domain.c"
#include <ov_test/testrun.h>

#ifndef OV_TEST_RESOURCE_DIR
#error "Must provide -D OV_TEST_RESOURCE_DIR=value while compiling this file."
#endif

#ifndef OV_TEST_CERT
#error "Must provide -D OV_TEST_CERT=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_KEY
#error "Must provide -D OV_TEST_CERT_KEY=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_ONE
#error "Must provide -D OV_TEST_CERT_ONE=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_ONE_KEY
#error "Must provide -D OV_TEST_CERT_ONE_KEY=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_TWO
#error "Must provide -D OV_TEST_CERT_TWO=value while compiling this file."
#endif

#ifndef OV_TEST_CERT_TWO_KEY
#error "Must provide -D OV_TEST_CERT_TWO_KEY=value while compiling this file."
#endif

#include <ov_base/ov_file.h>
#include <sys/stat.h>
#include <sys/types.h>

/* The certificates and keys of the checkout, copied to a directory of the
 * user who runs the test, which is the working directory of it: root (sudo
 * make) uses no key of the user the checkout belongs to */
static const char *const checkout_files[] = {
    OV_TEST_CERT,
    OV_TEST_CERT_KEY,
    OV_TEST_CERT_ONE,
    OV_TEST_CERT_ONE_KEY,
    OV_TEST_CERT_TWO,
    OV_TEST_CERT_TWO_KEY,
};

#undef OV_TEST_CERT
#define OV_TEST_CERT "openvocs.test.crt"
#undef OV_TEST_CERT_KEY
#define OV_TEST_CERT_KEY "openvocs.test.key"
#undef OV_TEST_CERT_ONE
#define OV_TEST_CERT_ONE "one.crt"
#undef OV_TEST_CERT_ONE_KEY
#define OV_TEST_CERT_ONE_KEY "one.key"
#undef OV_TEST_CERT_TWO
#define OV_TEST_CERT_TWO "two.crt"
#undef OV_TEST_CERT_TWO_KEY
#define OV_TEST_CERT_TWO_KEY "two.key"

static const char *const copied_files[] = {
    OV_TEST_CERT,
    OV_TEST_CERT_KEY,
    OV_TEST_CERT_ONE,
    OV_TEST_CERT_ONE_KEY,
    OV_TEST_CERT_TWO,
    OV_TEST_CERT_TWO_KEY,
};

#define COPIED_FILES (sizeof(copied_files) / sizeof(copied_files[0]))

static char copied_dir[] = "/tmp/ov_domain_test_cert_XXXXXX";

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
 *      TEST DIRECTORY
 *
 *      A directory of this test alone, created and removed by the test.
 *      OV_TEST_RESOURCE_DIR is shared with other tests, which leave domain
 *      configs there: the number of domains loaded was not the number of
 *      domains written by this test.
 *
 *      ------------------------------------------------------------------------
 */

static char test_dir[PATH_MAX] = {0};
static char test_file[PATH_MAX] = {0};

/*----------------------------------------------------------------------------*/

static bool test_path(char *out, const char *name) {

    int bytes = snprintf(out, PATH_MAX, "%s/%s", test_dir, name);
    return (bytes > 0) && (bytes < PATH_MAX);
}

/*----------------------------------------------------------------------------*/

int test_dir_create(void) {

    const char *tmp = getenv("TMPDIR");
    if (!tmp || (0 == tmp[0]))
        tmp = "/tmp";

    int bytes = snprintf(test_dir, PATH_MAX, "%s/ov_domain_test_XXXXXX", tmp);
    testrun((bytes > 0) && (bytes < PATH_MAX));
    testrun(NULL != mkdtemp(test_dir));

    // some file which is no domain config
    test_path(test_file, "test_file");

    FILE *fp = fopen(test_file, "w");
    testrun(fp);
    testrun(0 < fprintf(fp, "test_file"));
    testrun(0 == fclose(fp));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_dir_remove(void) {

    testrun(0 != test_dir[0]);

    const char *names[] = {"test_file", "domain1", "domain2", "domain3",
                           "domain_config_invalid", "domain_bad_cert"};

    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {

        char path[PATH_MAX] = {0};
        test_path(path, names[i]);
        unlink(path);
    }

    testrun(0 == rmdir(test_dir));
    test_dir[0] = 0;

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_domain_csp_origin_valid(void) {

    const char *valid[] = {"wss://backup.example.org",
                           "https://backup.example.org:8443",
                           "WSS://a",
                           "wss://192.0.2.1:443",
                           "https://[2001:db8::1]:8443"};

    const char *invalid[] = {NULL,
                             "",
                             "backup.example.org",
                             "http://backup.example.org",
                             "ws://backup.example.org",
                             "wss://",
                             "wss://backup.example.org/",
                             "wss://backup.example.org/path",
                             "wss://*.example.org",
                             "wss://a b",
                             "wss://a;script-src *",
                             "wss://a'",
                             "wss://user@a",
                             "wss://a:",
                             "wss://a:0",
                             "wss://a:65536",
                             "wss://a:1x",
                             "wss://a.",
                             "wss://[2001:db8::1",
                             "wss://[]",
                             "wss://a?b"};

    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); i++)
        testrun(ov_domain_csp_origin_valid(valid[i]));

    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++)
        testrun(!ov_domain_csp_origin_valid(invalid[i]));

    char long_origin[OV_DOMAIN_CSP_ORIGIN_MAX + 8] = "wss://";
    memset(long_origin + 6, 'a', OV_DOMAIN_CSP_ORIGIN_MAX);
    testrun(!ov_domain_csp_origin_valid(long_origin));

    // as read from and written to a config: :443 is dropped
    ov_value *cfg = ov_value_json_decode(
        "{\"csp\":{\"origins\":[\"wss://b.test:443\",\"https://b.test\"]}}");
    testrun(cfg);
    ov_domain_config out = ov_domain_config_from_value(cfg);
    testrun(0 == strcmp("wss://b.test", out.csp.origin[0]));
    testrun(0 == strcmp("https://b.test", out.csp.origin[1]));
    testrun(0 == out.csp.origin[2][0]);
    cfg = ov_value_free(cfg);

    // (a config read back has a certificate)
    snprintf(out.certificate.cert, PATH_MAX, "/cert.pem");
    snprintf(out.certificate.key, PATH_MAX, "/key.pem");
    cfg = ov_domain_config_to_value(out);
    testrun(cfg);
    ov_domain_config again = ov_domain_config_from_value(cfg);
    testrun(0 == strcmp("wss://b.test", again.csp.origin[0]));
    testrun(0 == strcmp("https://b.test", again.csp.origin[1]));
    testrun(!again.hsts.no_subdomains);
    testrun(!ov_value_object_get(cfg, "hsts"));
    cfg = ov_value_free(cfg);

    // HSTS of the subdomains: unless false
    cfg = ov_value_json_decode("{\"hsts\":{\"subdomains\":false}}");
    testrun(cfg);
    out = ov_domain_config_from_value(cfg);
    testrun(out.hsts.no_subdomains);
    cfg = ov_value_free(cfg);
    snprintf(out.certificate.cert, PATH_MAX, "/cert.pem");
    snprintf(out.certificate.key, PATH_MAX, "/key.pem");
    cfg = ov_domain_config_to_value(out);
    testrun(cfg);
    again = ov_domain_config_from_value(cfg);
    testrun(again.hsts.no_subdomains);
    cfg = ov_value_free(cfg);
    cfg = ov_value_json_decode("{\"hsts\":{\"subdomains\":true}}");
    out = ov_domain_config_from_value(cfg);
    testrun(!out.hsts.no_subdomains);
    cfg = ov_value_free(cfg);

    // an invalid one makes the config invalid
    cfg = ov_value_json_decode(
        "{\"name\":\"x\",\"csp\":{\"origins\":[\"wss://b.test/x\"]}}");
    testrun(cfg);
    out = ov_domain_config_from_value(cfg);
    testrun(0 == out.name.start[0]);
    cfg = ov_value_free(cfg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_config_from_value(void) {

    ov_domain_config config = {0};
    ov_domain_config out = {0};
    ov_value *cfg = ov_domain_config_to_value(config);

    out = ov_domain_config_from_value(NULL);
    testrun(0 == out.name.start[0]);
    testrun(0 == out.path[0]);
    testrun(0 == out.certificate.cert[0]);
    testrun(0 == out.certificate.key[0]);
    testrun(0 == out.certificate.ca.file[0]);
    testrun(0 == out.certificate.ca.path[0]);

    out = ov_domain_config_from_value(cfg);
    testrun(0 == out.name.start[0]);
    testrun(0 == out.path[0]);
    testrun(0 == out.certificate.cert[0]);
    testrun(0 == out.certificate.key[0]);
    testrun(0 == out.certificate.ca.file[0]);
    testrun(0 == out.certificate.ca.path[0]);
    cfg = ov_value_free(cfg);

    config = (ov_domain_config){

        .name = "1",
        .path = "2",
        .certificate.cert = "3",
        .certificate.key = "4",
        .certificate.ca.file = "5",
        .certificate.ca.path = "6"};

    cfg = ov_domain_config_to_value(config);

    out = ov_domain_config_from_value(cfg);
    testrun(0 == strcmp("1", (char *)out.name.start));
    testrun(0 == strcmp("2", out.path));
    testrun(0 == strcmp("3", out.certificate.cert));
    testrun(0 == strcmp("4", out.certificate.key));
    testrun(0 == strcmp("5", out.certificate.ca.file));
    testrun(0 == strcmp("6", out.certificate.ca.path));
    cfg = ov_value_free(cfg);

    config = (ov_domain_config){

        .name = "1",
        .path = "2",
        .certificate.cert = "3",
        .certificate.key = "4",
    };

    cfg = ov_domain_config_to_value(config);

    out = ov_domain_config_from_value(cfg);
    testrun(0 == strcmp("1", (char *)out.name.start));
    testrun(0 == strcmp("2", out.path));
    testrun(0 == strcmp("3", out.certificate.cert));
    testrun(0 == strcmp("4", out.certificate.key));
    testrun(0 == out.certificate.ca.file[0]);
    testrun(0 == out.certificate.ca.path[0]);
    cfg = ov_value_free(cfg);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_config_to_value(void) {

    ov_domain_config config = {0};
    ov_value *out = ov_domain_config_to_value(config);
    testrun(out);
    testrun(ov_value_pointer_get(out, "/" OV_KEY_PATH));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_NAME));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_KEY));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_FILE));
    testrun(
        ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY
                                      "/" OV_KEY_FILE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY
                                      "/" OV_KEY_PATH));

    testrun(ov_value_is_null(ov_value_pointer_get(out, "/" OV_KEY_PATH)));
    testrun(ov_value_is_null(ov_value_pointer_get(out, "/" OV_KEY_NAME)));
    testrun(ov_value_is_null(
        ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_KEY)));
    testrun(ov_value_is_null(
        ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_FILE)));
    testrun(ov_value_is_null(ov_value_pointer_get(
        out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY "/" OV_KEY_FILE)));
    testrun(ov_value_is_null(ov_value_pointer_get(
        out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY "/" OV_KEY_PATH)));

    out = ov_value_free(out);

    config = (ov_domain_config){

        .name.start = "1",
        .path = "2",
        .certificate.cert = "3",
        .certificate.key = "4",
        .certificate.ca.file = "5",
        .certificate.ca.path = "6"};

    out = ov_domain_config_to_value(config);
    testrun(out);
    testrun(ov_value_pointer_get(out, "/" OV_KEY_PATH));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_NAME));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_KEY));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_FILE));
    testrun(
        ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY
                                      "/" OV_KEY_FILE));
    testrun(ov_value_pointer_get(out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY
                                      "/" OV_KEY_PATH));

    testrun(0 == strcmp("1", ov_value_get_string(
                                 ov_value_pointer_get(out, "/" OV_KEY_NAME))));
    testrun(0 == strcmp("2", ov_value_get_string(
                                 ov_value_pointer_get(out, "/" OV_KEY_PATH))));
    testrun(0 == strcmp("3", ov_value_get_string(ov_value_pointer_get(
                                 out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_FILE))));
    testrun(0 == strcmp("4", ov_value_get_string(ov_value_pointer_get(
                                 out, "/" OV_KEY_CERTIFICATE "/" OV_KEY_KEY))));
    testrun(0 ==
            strcmp("5", ov_value_get_string(ov_value_pointer_get(
                            out, "/" OV_KEY_CERTIFICATE
                                 "/" OV_KEY_AUTHORITY "/" OV_KEY_FILE))));
    testrun(0 ==
            strcmp("6", ov_value_get_string(ov_value_pointer_get(
                            out, "/" OV_KEY_CERTIFICATE
                                 "/" OV_KEY_AUTHORITY "/" OV_KEY_PATH))));
    out = ov_value_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_init(void) {

    ov_domain check = (ov_domain){.magic_byte = OV_DOMAIN_MAGIC_BYTE};

    ov_domain domain = {0};
    ov_domain_config config = (ov_domain_config){0};

    testrun(!ov_domain_init(NULL));

    testrun(ov_domain_init(&domain));
    testrun(NULL == domain.websocket.uri);

    testrun(0 == memcmp(&domain.config, &config, sizeof(ov_domain_config)));

    testrun(strcat((char *)domain.config.name.start, "test"));
    testrun(strcat(domain.config.path, "sadadadad"));
    testrun(strcat(domain.config.certificate.cert, "certificate"));
    testrun(strcat(domain.config.certificate.key, "sadadafadasfasfsaf"));
    testrun(strcat(domain.config.certificate.ca.file, "sdsdsdsdsdds"));
    testrun(strcat(domain.config.certificate.ca.path, "fonafnafpnpanfpasnfpn"));

    domain.websocket.uri = ov_dict_free(domain.websocket.uri);

    testrun(0 != memcmp(&check, &domain, sizeof(ov_domain)));
    testrun(0 != memcmp(&domain.config, &config, sizeof(ov_domain_config)));

    testrun(ov_domain_init(&domain));
    testrun(NULL == domain.websocket.uri);

    testrun(0 == memcmp(&domain.config, &config, sizeof(ov_domain_config)));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_config_verify(void) {

    testrun(ov_dir_access_to_path(test_dir));
    testrun(0 != ov_file_read_check("/filedoesnotexist"));

    ov_domain_config config = {0};
    testrun(!ov_domain_config_verify(NULL));
    testrun(!ov_domain_config_verify(&config));

    // minimal config
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(ov_domain_config_verify(&config));

    // zero length with non-empty start
    config.name.length = 0;
    testrun(!ov_domain_config_verify(&config));

    // overlong domain name (> 253)
    memset(config.name.start, 'a', 254);
    config.name.start[254] = 0;
    config.name.length = 254;
    testrun(!ov_domain_config_verify(&config));

    // 253 bytes is allowed
    config.name.start[253] = 0;
    config.name.length = 253;
    testrun(ov_domain_config_verify(&config));

    // missing NUL terminator at name.length
    config.name.start[4] = 'x';
    config.name.length = 4;
    testrun(!ov_domain_config_verify(&config));

    // invalid characters in domain name
    const char *bad_names[] = {"bad name", "bad\tname", "bad/name",
                               "bad\\name", "a..b",     "bad\x7fname",
                               "bad\x80name"};
    for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); i++) {
        memset(config.name.start, 0, sizeof(config.name.start));
        strncpy((char *)config.name.start, bad_names[i],
                sizeof(config.name.start) - 1);
        config.name.length = strlen(bad_names[i]);
        testrun(!ov_domain_config_verify(&config));
    }

    // root filesystem as document root rejected
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .path = "/",
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY};
    testrun(!ov_domain_config_verify(&config));

    // FIFO rejected on cert, key, and ca.file without blocking
    char fifo[PATH_MAX] = {0};
    testrun(test_path(fifo, "verify_fifo"));
    unlink(fifo);
    testrun(0 == mkfifo(fifo, 0600));

    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.key = OV_TEST_CERT_KEY};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    strncpy(config.certificate.cert, fifo, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    strncpy(config.certificate.cert, OV_TEST_CERT, PATH_MAX - 1);
    strncpy(config.certificate.key, fifo, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    strncpy(config.certificate.key, OV_TEST_CERT_KEY, PATH_MAX - 1);
    strncpy(config.certificate.ca.file, fifo, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));
    unlink(fifo);

    // no name
    config = (ov_domain_config){.certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    // invalid path
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .path = "/filedoesnotexist",
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY};
    testrun(!ov_domain_config_verify(&config));

    // invalid cert
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = "/filedoesnotexist",
                                .certificate.key = OV_TEST_CERT_KEY};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    // invalid key
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = "/filedoesnotexist"};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    // invalid ca file
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY,
                                .certificate.ca.file = "/filedoesnotexist"};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    // valid ca file
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY,
                                .certificate.ca.file = OV_TEST_CERT};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(ov_domain_config_verify(&config));

    // invalid ca path
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY,
                                .certificate.ca.file = OV_TEST_CERT,
                                .certificate.ca.path = "/filedoesnotexist"};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    testrun(!ov_domain_config_verify(&config));

    // valid ca path
    config = (ov_domain_config){.name.start = "test",
                                .name.length = 4,
                                .certificate.cert = OV_TEST_CERT,
                                .certificate.key = OV_TEST_CERT_KEY,
                                .certificate.ca.file = OV_TEST_CERT};
    strncpy(config.path, test_dir, PATH_MAX - 1);
    strncpy(config.certificate.ca.path, test_dir, PATH_MAX - 1);
    testrun(ov_domain_config_verify(&config));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_load(void) {

    char file1[PATH_MAX] = {0};
    char file2[PATH_MAX] = {0};
    char file3[PATH_MAX] = {0};
    char file4[PATH_MAX] = {0};

    test_path(file1, "domain1");
    test_path(file2, "domain2");
    test_path(file3, "domain3");
    test_path(file4, "domain_config_invalid");

    unlink(file1);
    unlink(file2);
    unlink(file3);
    unlink(file4);

    ov_value *conf = ov_value_object();
    ov_value *cert = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE, cert));

    ov_value *val = NULL;
    val = ov_value_string("domain1");
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string(test_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    val = ov_value_string(OV_TEST_CERT);
    testrun(ov_value_object_set(cert, OV_KEY_FILE, val));
    val = ov_value_string(OV_TEST_CERT_KEY);
    testrun(ov_value_object_set(cert, OV_KEY_KEY, val));
    char *str = ov_value_json_encode(conf);
    fprintf(stdout, "%s\n", str);
    str = ov_data_pointer_free(str);

    testrun(ov_value_json_write_file(file1, conf, false));

    val = ov_value_string("domain2");
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    testrun(ov_value_json_write_file(file2, conf, false));

    val = ov_value_string("domain3");
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    testrun(ov_value_json_write_file(file3, conf, false));

    testrun(ov_dir_access_to_path(test_dir));
    testrun(0 == ov_file_read_check(file1));
    testrun(0 == ov_file_read_check(file2));
    testrun(0 == ov_file_read_check(file3));
    testrun(0 == ov_file_read_check(test_file));
    // file 4 not written yet
    testrun(0 != ov_file_read_check(file4));

    size_t size = 0;
    ov_domain *array = NULL;

    testrun(!ov_domain_load(NULL, NULL, NULL));
    testrun(!ov_domain_load(NULL, &size, &array));
    testrun(!ov_domain_load(test_dir, NULL, &array));
    testrun(!ov_domain_load(test_dir, &size, NULL));

    testrun(0 == size);
    testrun(NULL == array);
    testrun(ov_domain_load(test_dir, &size, &array));

    testrun(3 == size);
    testrun(NULL != array);

    // check domain configs
    for (size_t i = 0; i < size; i++) {

        // order may be different due to keying mechanism of JSON
        if (0 != strcmp((char *)array[i].config.name.start, "domain1"))
            if (0 != strcmp((char *)array[i].config.name.start, "domain2"))
                testrun(0 ==
                        strcmp((char *)array[i].config.name.start, "domain3"));

        testrun(0 == strcmp(array[i].config.path, test_dir));
        testrun(0 == strcmp(array[i].config.certificate.cert, OV_TEST_CERT));
        testrun(0 == strcmp(array[i].config.certificate.key, OV_TEST_CERT_KEY));
        testrun(0 == array[i].config.certificate.ca.file[0]);
        testrun(0 == array[i].config.certificate.ca.path[0]);
    }

    // check with array pointer
    testrun(!ov_domain_load(test_dir, &size, &array));
    array = ov_domain_array_free(size, array);
    size = 0;

    // check with authority
    ov_value *auth = ov_value_object();
    testrun(ov_value_object_set(cert, OV_KEY_AUTHORITY, auth));
    val = ov_value_string(OV_TEST_CERT);
    testrun(ov_value_object_set(auth, OV_KEY_FILE, val));
    testrun(ov_value_json_write_file(file3, conf, false));

    testrun(ov_domain_load(test_dir, &size, &array));

    testrun(3 == size);
    testrun(NULL != array);

    // check domain configs
    for (size_t i = 0; i < size; i++) {

        // order may be different due to keying mechanism of JSON
        if (0 != strcmp((char *)array[i].config.name.start, "domain1"))
            if (0 != strcmp((char *)array[i].config.name.start, "domain2"))
                testrun(0 ==
                        strcmp((char *)array[i].config.name.start, "domain3"));

        testrun(0 == strcmp(array[i].config.path, test_dir));
        testrun(0 == strcmp(array[i].config.certificate.cert, OV_TEST_CERT));
        testrun(0 == strcmp(array[i].config.certificate.key, OV_TEST_CERT_KEY));

        if (0 != strcmp((char *)array[i].config.name.start, "domain3")) {
            testrun(0 == array[i].config.certificate.ca.file[0]);
            testrun(0 == array[i].config.certificate.ca.path[0]);
        } else {
            testrun(0 ==
                    strcmp(array[i].config.certificate.ca.file, OV_TEST_CERT));
            testrun(0 == array[i].config.certificate.ca.path[0]);
        }
    }

    array = ov_domain_array_free(size, array);
    size = 0;

    // check with invalid config
    val = ov_value_string("domain4");
    testrun(ov_value_object_set(conf, OV_KEY_NAME, val));
    val = ov_value_string("/filedoesnotexist");
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    testrun(ov_value_json_write_file(file4, conf, false));

    testrun(ov_dir_access_to_path(test_dir));
    testrun(0 == ov_file_read_check(file1));
    testrun(0 == ov_file_read_check(file2));
    testrun(0 == ov_file_read_check(file3));
    testrun(0 == ov_file_read_check(test_file));
    testrun(0 == ov_file_read_check(file4));
    testrun(!ov_domain_load(test_dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    // reverify with valid path in file4
    val = ov_value_string(test_dir);
    testrun(ov_value_object_set(conf, OV_KEY_PATH, val));
    testrun(ov_value_json_write_file(file4, conf, false));
    testrun(ov_domain_load(test_dir, &size, &array));
    testrun(4 == size);
    testrun(NULL != array);
    array = ov_domain_array_free(size, array);

    // test without any JSON config
    unlink(file1);
    unlink(file2);
    unlink(file3);
    unlink(file4);

    testrun(ov_dir_access_to_path(test_dir));
    testrun(0 != ov_file_read_check(file1));
    testrun(0 != ov_file_read_check(file2));
    testrun(0 != ov_file_read_check(file3));
    testrun(0 == ov_file_read_check(test_file));
    testrun(0 != ov_file_read_check(file4));

    size = 150;
    testrun(!ov_domain_load(test_dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    size = 0;
    testrun(!ov_domain_load(test_dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    conf = ov_value_free(conf);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_load_invalid_certificate(void) {

    /* A certificate file which can be read, but is no certificate: the
     * error message was written with the name struct of the config given
     * for a "%s", the process crashed instead of a failing load. */

    char file[PATH_MAX] = {0};
    test_path(file, "domain_bad_cert");

    ov_value *conf = ov_value_object();
    ov_value *cert = ov_value_object();
    testrun(ov_value_object_set(conf, OV_KEY_CERTIFICATE, cert));

    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("bad.test")));
    testrun(ov_value_object_set(conf, OV_KEY_PATH, ov_value_string(test_dir)));
    // readable, but no PEM
    testrun(ov_value_object_set(cert, OV_KEY_FILE, ov_value_string(test_file)));
    testrun(ov_value_object_set(cert, OV_KEY_KEY,
                                ov_value_string(OV_TEST_CERT_KEY)));
    testrun(ov_value_json_write_file(file, conf, false));

    size_t size = 0;
    ov_domain *array = NULL;

    testrun(!ov_domain_load(test_dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    // certificate and key which do not belong together
    testrun(
        ov_value_object_set(cert, OV_KEY_FILE, ov_value_string(OV_TEST_CERT)));
    testrun(ov_value_object_set(cert, OV_KEY_KEY,
                                ov_value_string(OV_TEST_CERT_ONE_KEY)));
    testrun(ov_value_json_write_file(file, conf, false));

    testrun(!ov_domain_load(test_dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    // a name of PATH_MAX is not terminated within the config
    char name[PATH_MAX + 1] = {0};
    memset(name, 'a', PATH_MAX);
    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string(name)));

    ov_domain_config config = ov_domain_config_from_value(conf);
    testrun(0 == config.name.start[0]);
    testrun(0 == config.name.length);

    name[PATH_MAX - 1] = 0;
    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string(name)));
    config = ov_domain_config_from_value(conf);
    testrun(PATH_MAX - 1 == config.name.length);

    unlink(file);
    conf = ov_value_free(conf);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A domain config, items which are NULL are not set */
static ov_value *domain_value(const char *name, const char *path,
                              const char *cert, const char *key,
                              const char *ca_file, const char *ca_path,
                              bool with_cert, bool with_authority) {

    ov_value *conf = ov_value_object();

    if (name)
        ov_value_object_set(conf, OV_KEY_NAME, ov_value_string(name));
    if (path)
        ov_value_object_set(conf, OV_KEY_PATH, ov_value_string(path));

    if (!with_cert)
        return conf;

    ov_value *c = ov_value_object();
    ov_value_object_set(conf, OV_KEY_CERTIFICATE, c);

    if (cert)
        ov_value_object_set(c, OV_KEY_FILE, ov_value_string(cert));
    if (key)
        ov_value_object_set(c, OV_KEY_KEY, ov_value_string(key));

    if (!with_authority)
        return conf;

    ov_value *a = ov_value_object();
    ov_value_object_set(c, OV_KEY_AUTHORITY, a);

    if (ca_file)
        ov_value_object_set(a, OV_KEY_FILE, ov_value_string(ca_file));
    if (ca_path)
        ov_value_object_set(a, OV_KEY_PATH, ov_value_string(ca_path));

    return conf;
}

/*----------------------------------------------------------------------------*/

static bool config_is_empty(const ov_domain_config *config) {

    static const ov_domain_config empty = {0};
    return 0 == memcmp(config, &empty, sizeof(empty));
}

/*----------------------------------------------------------------------------*/

int check_domain_config_items(void) {

    char too_long[PATH_MAX + 1] = {0};
    memset(too_long, 'p', PATH_MAX);

    ov_domain_config out = {0};

    /* (1) each item of a config */

    // name and path only
    ov_value *conf =
        domain_value("a.test", "/root", NULL, NULL, NULL, NULL, false, false);
    out = ov_domain_config_from_value(conf);
    testrun(6 == out.name.length);
    testrun(0 == strcmp("a.test", (char *)out.name.start));
    testrun(0 == strcmp("/root", out.path));
    testrun(!out.is_default);
    testrun(OV_PQC_POLICY_HYBRID == out.pqc);
    testrun(0 == out.certificate.cert[0]);

    // default: true only
    testrun(ov_value_object_set(conf, OV_KEY_DEFAULT, ov_value_false()));
    out = ov_domain_config_from_value(conf);
    testrun(!out.is_default);
    testrun(ov_value_object_set(conf, OV_KEY_DEFAULT, ov_value_string("true")));
    out = ov_domain_config_from_value(conf);
    testrun(!out.is_default);
    testrun(ov_value_object_set(conf, OV_KEY_DEFAULT, ov_value_true()));
    out = ov_domain_config_from_value(conf);
    testrun(out.is_default);

    // as written again
    ov_value *written = ov_domain_config_to_value(out);
    testrun(written);
    testrun(ov_value_is_true(ov_value_object_get(written, OV_KEY_DEFAULT)));
    testrun(0 == strcmp("a.test", ov_value_get_string(ov_value_object_get(
                                      written, OV_KEY_NAME))));
    testrun(ov_value_is_null(ov_value_pointer_get(
        written, "/" OV_KEY_CERTIFICATE "/" OV_KEY_FILE)));
    testrun(ov_value_is_null(ov_value_pointer_get(
        written, "/" OV_KEY_CERTIFICATE "/" OV_KEY_KEY)));
    testrun(ov_value_is_null(ov_value_pointer_get(
        written, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY "/" OV_KEY_FILE)));
    testrun(ov_value_is_null(ov_value_pointer_get(
        written, "/" OV_KEY_CERTIFICATE "/" OV_KEY_AUTHORITY "/" OV_KEY_PATH)));

    // a certificate of null values is none which is configured
    ov_domain_config again = ov_domain_config_from_value(written);
    testrun(config_is_empty(&again));
    written = ov_value_free(written);

    out.is_default = false;
    written = ov_domain_config_to_value(out);
    testrun(written);
    testrun(NULL == ov_value_object_get(written, OV_KEY_DEFAULT));
    written = ov_value_free(written);

    // within "domain"
    ov_value *outer = ov_value_object();
    testrun(ov_value_object_set(outer, OV_KEY_DOMAIN, conf));
    testrun(ov_value_object_set(outer, OV_KEY_NAME, ov_value_string("outer")));
    out = ov_domain_config_from_value(outer);
    testrun(0 == strcmp("a.test", (char *)out.name.start));
    testrun(out.is_default);

    // pqc policy
    struct {

        const char *name;
        bool valid;
        ov_pqc_policy policy;

    } policies[] = {
        {"hybrid", true, OV_PQC_POLICY_HYBRID},
        {"strict", true, OV_PQC_POLICY_STRICT},
        {"STRICT", true, OV_PQC_POLICY_STRICT},
        {"classical", true, OV_PQC_POLICY_CLASSICAL},
        {"", true, OV_PQC_POLICY_HYBRID},
        {"none", false, OV_PQC_POLICY_HYBRID},
        {"strictly", false, OV_PQC_POLICY_HYBRID},
    };

    for (size_t i = 0; i < sizeof(policies) / sizeof(policies[0]); i++) {

        testrun(ov_value_object_set(conf, "pqc",
                                    ov_value_string(policies[i].name)));
        out = ov_domain_config_from_value(outer);

        if (policies[i].valid) {
            testrun(0 == strcmp("a.test", (char *)out.name.start));
            testrun(policies[i].policy == out.pqc);

            // written and read again: the same one (strict became hybrid)
            strcpy(out.certificate.cert, "/a.crt");
            strcpy(out.certificate.key, "/a.key");
            written = ov_domain_config_to_value(out);
            testrun(written);
            out = ov_domain_config_from_value(written);
            testrun(0 == strcmp("a.test", (char *)out.name.start));
            testrun(policies[i].policy == out.pqc);
            written = ov_value_free(written);
        } else {
            testrun(config_is_empty(&out));
        }
    }

    // no string: not valid, and not the default without a word
    testrun(ov_value_object_set(conf, "pqc", ov_value_number(1)));
    out = ov_domain_config_from_value(outer);
    testrun(config_is_empty(&out));
    testrun(ov_value_object_set(conf, "pqc", ov_value_true()));
    out = ov_domain_config_from_value(outer);
    testrun(config_is_empty(&out));

    // null: not set
    testrun(ov_value_object_set(conf, "pqc", ov_value_null()));
    out = ov_domain_config_from_value(outer);
    testrun(0 == strcmp("a.test", (char *)out.name.start));
    testrun(OV_PQC_POLICY_HYBRID == out.pqc);

    outer = ov_value_free(outer);

    /* (2) configs which are none: nothing of them is used */

    struct {

        const char *path;
        const char *cert;
        const char *key;
        const char *ca_file;
        const char *ca_path;
        bool with_cert;
        bool with_authority;
        bool valid;

    } cases[] = {
        // path
        {"", NULL, NULL, NULL, NULL, false, false, false},
        {too_long, NULL, NULL, NULL, NULL, false, false, false},
        {NULL, NULL, NULL, NULL, NULL, false, false, true},
        // certificate without file or key
        {"/r", NULL, NULL, NULL, NULL, true, false, false},
        {"/r", "/c", NULL, NULL, NULL, true, false, false},
        {"/r", NULL, "/k", NULL, NULL, true, false, false},
        {"/r", "", "/k", NULL, NULL, true, false, false},
        {"/r", "/c", "", NULL, NULL, true, false, false},
        {"/r", too_long, "/k", NULL, NULL, true, false, false},
        {"/r", "/c", too_long, NULL, NULL, true, false, false},
        {"/r", "/c", "/k", NULL, NULL, true, false, true},
        // authority
        {"/r", "/c", "/k", NULL, NULL, true, true, true},
        {"/r", "/c", "/k", "/f", NULL, true, true, true},
        {"/r", "/c", "/k", NULL, "/p", true, true, true},
        {"/r", "/c", "/k", "/f", "/p", true, true, true},
        {"/r", "/c", "/k", "", "/p", true, true, false},
        {"/r", "/c", "/k", "/f", "", true, true, false},
        {"/r", "/c", "/k", too_long, "/p", true, true, false},
        {"/r", "/c", "/k", "/f", too_long, true, true, false},
        // the authority belongs to a certificate
        {"/r", NULL, NULL, "/f", "/p", true, true, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        conf = domain_value("b.test", cases[i].path, cases[i].cert,
                            cases[i].key, cases[i].ca_file, cases[i].ca_path,
                            cases[i].with_cert, cases[i].with_authority);
        testrun(conf);

        out = ov_domain_config_from_value(conf);

        if (!cases[i].valid) {

            testrun(config_is_empty(&out));

        } else {

            testrun(0 == strcmp("b.test", (char *)out.name.start));
            testrun(0 == strcmp(cases[i].path ? cases[i].path : "", out.path));
            testrun(0 == strcmp(cases[i].cert ? cases[i].cert : "",
                                out.certificate.cert));
            testrun(0 == strcmp(cases[i].key ? cases[i].key : "",
                                out.certificate.key));
            testrun(0 == strcmp(cases[i].ca_file ? cases[i].ca_file : "",
                                out.certificate.ca.file));
            testrun(0 == strcmp(cases[i].ca_path ? cases[i].ca_path : "",
                                out.certificate.ca.path));
        }

        conf = ov_value_free(conf);
    }

    // a path of the max length is one
    too_long[PATH_MAX - 1] = 0;
    conf = domain_value("b.test", too_long, NULL, NULL, NULL, NULL, false,
                        false);
    out = ov_domain_config_from_value(conf);
    testrun(PATH_MAX - 1 == strlen(out.path));
    conf = ov_value_free(conf);

    // no object
    conf = ov_value_string("b.test");
    out = ov_domain_config_from_value(conf);
    testrun(config_is_empty(&out));
    conf = ov_value_free(conf);

    /* (3) verify */

    ov_domain_config config = {.name.start = "c.test", .name.length = 6};
    snprintf(config.path, PATH_MAX, "%s", test_dir);
    snprintf(config.certificate.cert, PATH_MAX, "%s", OV_TEST_CERT);
    snprintf(config.certificate.key, PATH_MAX, "%s", OV_TEST_CERT_KEY);

    testrun(!ov_domain_config_verify(NULL));
    testrun(ov_domain_config_verify(&config));

    config.name.length = PATH_MAX;
    testrun(!ov_domain_config_verify(&config));
    config.name.length = 6;

    snprintf(config.certificate.ca.file, PATH_MAX, "%s/nofile", test_dir);
    testrun(!ov_domain_config_verify(&config));
    snprintf(config.certificate.ca.file, PATH_MAX, "%s", OV_TEST_CERT);
    testrun(ov_domain_config_verify(&config));

    snprintf(config.certificate.ca.path, PATH_MAX, "%s/nodir", test_dir);
    testrun(!ov_domain_config_verify(&config));
    snprintf(config.certificate.ca.path, PATH_MAX, "%s", test_dir);
    testrun(ov_domain_config_verify(&config));

    /* (4) the TLS context of a domain */

    ov_domain domain = {0};
    testrun(ov_domain_init(&domain));
    testrun(!ov_domain_init_tls_context(NULL));
    testrun(!load_certificate(NULL, &config));

    domain.config = config;
    testrun(ov_domain_init_tls_context(&domain));
    testrun(domain.context.tls);
    testrun(TLS1_3_VERSION ==
            SSL_CTX_get_min_proto_version(domain.context.tls));
    testrun(TLS1_3_VERSION ==
            SSL_CTX_get_max_proto_version(domain.context.tls));
    testrun(1 == SSL_CTX_check_private_key(domain.context.tls));
    testrun(!load_certificate(domain.context.tls, NULL));

    // there is one already: kept as it is
    SSL_CTX *ctx = domain.context.tls;
    testrun(!ov_domain_init_tls_context(&domain));
    testrun(ctx == domain.context.tls);
    ov_domain_deinit_tls_context(&domain);
    testrun(NULL == domain.context.tls);

    // each policy - strict needs ML-KEM groups (OpenSSL 3.5+), without
    // them (e.g. OpenSSL 3.0) there is no context
    domain.config.pqc = OV_PQC_POLICY_STRICT;
    if (ov_pqc_is_supported()) {
        testrun(ov_domain_init_tls_context(&domain));
        testrun(domain.context.tls);
        ov_domain_deinit_tls_context(&domain);
    } else {
        testrun(!ov_domain_init_tls_context(&domain));
        testrun(NULL == domain.context.tls);
    }
    domain.config.pqc = OV_PQC_POLICY_CLASSICAL;
    testrun(ov_domain_init_tls_context(&domain));
    testrun(domain.context.tls);
    ov_domain_deinit_tls_context(&domain);
    domain.config.pqc = OV_PQC_POLICY_HYBRID;

    // an authority file which is no certificate: no context
    snprintf(domain.config.certificate.ca.file, PATH_MAX, "%s", test_file);
    domain.config.certificate.ca.path[0] = 0;
    testrun(!ov_domain_init_tls_context(&domain));
    testrun(NULL == domain.context.tls);

    // the authority path alone
    domain.config.certificate.ca.file[0] = 0;
    snprintf(domain.config.certificate.ca.path, PATH_MAX, "%s", test_dir);
    testrun(ov_domain_init_tls_context(&domain));
    testrun(domain.context.tls);
    ov_domain_deinit_tls_context(&domain);

    // no certificate, no key, a key of some other certificate
    domain.config = config;
    snprintf(domain.config.certificate.cert, PATH_MAX, "%s/nofile", test_dir);
    testrun(!ov_domain_init_tls_context(&domain));
    testrun(NULL == domain.context.tls);

    domain.config = config;
    snprintf(domain.config.certificate.key, PATH_MAX, "%s", test_file);
    testrun(!ov_domain_init_tls_context(&domain));
    testrun(NULL == domain.context.tls);

    domain.config = config;
    snprintf(domain.config.certificate.key, PATH_MAX, "%s",
             OV_TEST_CERT_ONE_KEY);
    testrun(!ov_domain_init_tls_context(&domain));
    testrun(NULL == domain.context.tls);
    ERR_clear_error();

    /* (5) the configs of a directory */

    testrun(NULL == domain_read_dir(NULL));

    char dir[PATH_MAX] = {0};
    char dir_slash[PATH_MAX] = {0};
    char file_a[PATH_MAX] = {0};
    char file_b[PATH_MAX] = {0};
    char file_c[PATH_MAX] = {0};

    testrun(test_path(dir, "sub"));
    testrun(test_path(dir_slash, "sub/"));
    testrun(test_path(file_a, "sub/a"));
    testrun(test_path(file_b, "sub/b"));
    testrun(test_path(file_c, "sub/c"));

    // no directory
    testrun(NULL == domain_read_dir(dir));
    testrun(NULL == domain_read_dir(test_file));

    size_t size = 5;
    ov_domain *array = NULL;

    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    testrun(0 == mkdir(dir, 0700));

    // an empty one: no domains
    ov_value *read = domain_read_dir(dir);
    testrun(read);
    testrun(0 == ov_value_object_count(read));
    read = ov_value_free(read);

    size = 5;
    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    testrun(!ov_domain_load(NULL, &size, &array));
    testrun(!ov_domain_load(dir, NULL, &array));
    testrun(!ov_domain_load(dir, &size, NULL));

    // files which are no JSON are none of a domain
    FILE *fp = fopen(file_c, "w");
    testrun(fp);
    testrun(0 < fprintf(fp, "no json {"));
    testrun(0 == fclose(fp));

    read = domain_read_dir(dir);
    testrun(read);
    testrun(0 == ov_value_object_count(read));
    read = ov_value_free(read);

    conf = domain_value("a.test", test_dir, OV_TEST_CERT, OV_TEST_CERT_KEY,
                        NULL, NULL, true, false);
    testrun(ov_value_object_set(conf, OV_KEY_DEFAULT, ov_value_true()));
    testrun(ov_value_json_write_file(file_a, conf, false));

    // with and without / at the end of the path, by the name of the file
    const char *dirs[] = {dir, dir_slash};

    for (size_t i = 0; i < 2; i++) {

        read = domain_read_dir(dirs[i]);
        testrun(read);
        testrun(1 == ov_value_object_count(read));
        testrun(0 == strcmp("a.test",
                            ov_value_get_string(ov_value_pointer_get(
                                read, "/a/" OV_KEY_NAME))));
        read = ov_value_free(read);

        size = 0;
        testrun(ov_domain_load(dirs[i], &size, &array));
        testrun(1 == size);
        testrun(array);
        testrun(0 == strcmp("a.test", (char *)array[0].config.name.start));
        testrun(array[0].config.is_default);
        testrun(array[0].context.tls);
        testrun(OV_DOMAIN_MAGIC_BYTE == array[0].magic_byte);

        // an array which is set is not replaced
        size_t other = 7;
        testrun(!ov_domain_load(dirs[i], &other, &array));
        testrun(7 == other);
        testrun(array);

        array = ov_domain_array_free(size, array);
        testrun(NULL == array);
    }

    // two domains which are the default: none is loaded
    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("b.test")));
    testrun(ov_value_json_write_file(file_b, conf, false));

    size = 5;
    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    // one of them
    testrun(ov_value_object_set(conf, OV_KEY_DEFAULT, ov_value_false()));
    testrun(ov_value_json_write_file(file_b, conf, false));

    testrun(ov_domain_load(dir, &size, &array));
    testrun(2 == size);
    testrun(array);
    testrun(array[0].context.tls);
    testrun(array[1].context.tls);
    testrun(array[0].config.is_default != array[1].config.is_default);
    array = ov_domain_array_free(size, array);

    // one of them with a pqc policy which is none: not loaded at all
    testrun(ov_value_object_set(conf, "pqc", ov_value_string("unknown")));
    testrun(ov_value_json_write_file(file_b, conf, false));

    size = 5;
    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    conf = ov_value_free(conf);

    /* (6) the configs of the directory to the array */

    ov_domain items[2] = {0};
    struct domain_container container = {.next = 0, .max = 2, .array = items};

    conf = domain_value("d.test", "/d", NULL, NULL, NULL, NULL, false, false);

    // the end of the items
    testrun(add_config_to_array(NULL, NULL, &container));
    testrun(0 == container.next);

    testrun(!add_config_to_array("x", NULL, &container));
    testrun(!add_config_to_array("x", (ov_value *)test_dir, &container));
    testrun(0 == container.next);

    testrun(add_config_to_array("x", conf, &container));
    testrun(1 == container.next);
    testrun(OV_DOMAIN_MAGIC_BYTE == items[0].magic_byte);
    testrun(0 == strcmp("d.test", (char *)items[0].config.name.start));
    testrun(0 == strcmp("/d", items[0].config.path));
    testrun(0 == items[1].magic_byte);

    conf = ov_value_free(conf);

    testrun(0 == unlink(file_a));
    testrun(0 == unlink(file_b));
    testrun(0 == unlink(file_c));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_load_hardening(void) {

    char dir[PATH_MAX] = {0};
    char sub[PATH_MAX] = {0};
    char pipe_file[PATH_MAX] = {0};
    char dot_file[PATH_MAX] = {0};
    char f_z[PATH_MAX] = {0};
    char f_a[PATH_MAX] = {0};
    char f_m[PATH_MAX] = {0};
    char f_dup[PATH_MAX] = {0};

    testrun(test_path(dir, "harden"));
    testrun(test_path(sub, "harden/nested_dir"));
    testrun(test_path(pipe_file, "harden/pipe.json"));
    testrun(test_path(dot_file, "harden/.hidden.json"));
    testrun(test_path(f_z, "harden/01_z"));
    testrun(test_path(f_a, "harden/02_a"));
    testrun(test_path(f_m, "harden/03_m"));
    testrun(test_path(f_dup, "harden/04_dup"));

    testrun(0 == mkdir(dir, 0700));
    testrun(0 == mkdir(sub, 0700));
    testrun(0 == mkfifo(pipe_file, 0600));

    // hidden dotfile (even with valid domain JSON) must be skipped
    ov_value *conf = domain_value("hidden.test", test_dir, OV_TEST_CERT,
                                  OV_TEST_CERT_KEY, NULL, NULL, true, false);
    testrun(ov_value_json_write_file(dot_file, conf, false));

    // write out-of-order domain names to verify deterministic sorting
    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("z.test")));
    testrun(ov_value_json_write_file(f_z, conf, false));

    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("A.test")));
    testrun(ov_value_json_write_file(f_a, conf, false));

    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("m.test")));
    testrun(ov_value_json_write_file(f_m, conf, false));

    size_t size = 0;
    ov_domain *array = NULL;
    testrun(ov_domain_load(dir, &size, &array));
    testrun(3 == size);
    testrun(NULL != array);
    testrun(0 == strcmp("A.test", (char *)array[0].config.name.start));
    testrun(0 == strcmp("m.test", (char *)array[1].config.name.start));
    testrun(0 == strcmp("z.test", (char *)array[2].config.name.start));
    array = ov_domain_array_free(size, array);
    size = 0;

    // case-insensitive duplicate domain name fails closed
    testrun(ov_value_object_set(conf, OV_KEY_NAME, ov_value_string("a.TEST")));
    testrun(ov_value_json_write_file(f_dup, conf, false));

    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    conf = ov_value_free(conf);

    testrun(0 == unlink(f_dup));
    testrun(0 == unlink(f_m));
    testrun(0 == unlink(f_a));
    testrun(0 == unlink(f_z));
    testrun(0 == unlink(dot_file));
    testrun(0 == unlink(pipe_file));
    testrun(0 == rmdir(sub));
    testrun(0 == rmdir(dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Who may write to the directory or a file of it may add a domain (a
 * certificate and key of their choice): refused as a config would be.
 * Backups of editors (the same domain twice) are skipped. */
static bool logged(FILE *file, const char *text) {

    char log[16384] = {0};
    rewind(file);
    size_t got = fread(log, 1, sizeof(log) - 1, file);
    return (0 < got) && (NULL != strstr(log, text));
}

/* A domain file which could not be read (or is too large) was told to be
 * no JSON as well */
int check_domain_read_file_reason(void) {

    char file[PATH_MAX] = {0};
    testrun(test_path(file, "large"));

    FILE *log = tmpfile();
    testrun(log);
    ov_log_output output = {.filehandle = fileno(log)};
    ov_log_set_output("ov_domain.c", 0, OV_LOG_ERR, output);

    int dfd = open(test_dir, O_RDONLY | O_DIRECTORY);
    testrun(0 <= dfd);

    // larger than a config may be: a hole
    int fd = open(file, O_WRONLY | O_CREAT | O_EXCL, 0600);
    testrun(0 <= fd);
    testrun(0 == ftruncate(fd, (off_t)ov_value_config_default()
                                       .limits.max_input_size + 1));
    testrun(NULL == domain_read_file(dfd, "large", file));
    testrun(logged(log, "exceeds"));
    testrun(logged(log, "could not be read"));
    testrun(!logged(log, "no JSON"));

    // no JSON
    testrun(0 == ftruncate(fd, 0));
    testrun(4 == write(fd, "{\"a\"", 4));
    testrun(NULL == domain_read_file(dfd, "large", file));
    testrun(logged(log, "no JSON"));

    close(fd);
    close(dfd);
    testrun(0 == unlink(file));

    output.filehandle = STDERR_FILENO;
    ov_log_set_output("ov_domain.c", 0, OV_LOG_ERR, output);
    fclose(log);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_load_trust(void) {

    char dir[PATH_MAX] = {0};
    char file[PATH_MAX] = {0};
    char link[PATH_MAX] = {0};
    char backups[6][PATH_MAX] = {0};
    const char *backup_names[6] = {"trust/a.json~",   "trust/#a.json#",
                                   "trust/a.json.bak", "trust/a.dpkg-old",
                                   "trust/a.rpmsave",  "trust/a.json.orig"};

    testrun(test_path(dir, "trust"));
    testrun(test_path(file, "trust/a.json"));
    testrun(test_path(link, "trust/b.json"));
    for (size_t i = 0; i < 6; ++i)
        testrun(test_path(backups[i], backup_names[i]));

    testrun(0 == mkdir(dir, 0700));

    ov_value *conf = domain_value("a.test", test_dir, OV_TEST_CERT,
                                  OV_TEST_CERT_KEY, NULL, NULL, true, false);
    testrun(ov_value_json_write_file(file, conf, false));
    testrun(0 == chmod(file, 0644));

    // the same domain again in backups: skipped (was a duplicate, failed)
    for (size_t i = 0; i < 6; ++i)
        testrun(ov_value_json_write_file(backups[i], conf, false));

    size_t size = 0;
    ov_domain *array = NULL;
    testrun(ov_domain_load(dir, &size, &array));
    testrun(1 == size);
    testrun(0 == strcmp("a.test", (char *)array[0].config.name.start));
    array = ov_domain_array_free(size, array);
    size = 0;

    // a file anybody may write to is ignored (no domain left: false)
    testrun(0 == chmod(file, 0666));
    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);

    /* writable by a group which is no user private group of ours (as
     * "staff" on macOS): ignored; of ours alone: used (warned) */
    testrun(0 == chown(file, (uid_t)-1, getegid()));
    testrun(0 == chmod(file, 0664));
    bool loaded = ov_domain_load(dir, &size, &array);
    testrun(loaded == (0 < size));
    testrun_log("group writable domain of egid %u: %s", (unsigned)getegid(),
                loaded ? "used (user private group)" : "refused");
    array = ov_domain_array_free(size, array);
    size = 0;

    // a link to a file anybody may write to: what it points to is checked
    testrun(0 == chmod(file, 0644));
    testrun(0 == symlink("a.json", link));
    testrun(0 == chmod(file, 0646));
    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(0 == unlink(link));
    testrun(0 == chmod(file, 0644));

    // a directory anybody may write to (add a domain to) is refused
    testrun(0 == chmod(dir, 0703));
    testrun(!ov_domain_load(dir, &size, &array));
    testrun(0 == size);
    testrun(NULL == array);
    testrun(0 == chmod(dir, 0755));

    testrun(ov_domain_load(dir, &size, &array));
    testrun(1 == size);
    array = ov_domain_array_free(size, array);
    size = 0;

    // as root: of another user, the file is ignored, the directory refused
    if (0 == geteuid()) {
        testrun(0 == chown(file, 1, (gid_t)-1));
        testrun(!ov_domain_load(dir, &size, &array));
        testrun(0 == chown(file, 0, (gid_t)-1));
        testrun(0 == chown(dir, 1, (gid_t)-1));
        testrun(!ov_domain_load(dir, &size, &array));
        testrun(0 == chown(dir, 0, (gid_t)-1));
    } else {
        testrun_log("not root: domains of another user not tested");
    }

    conf = ov_value_free(conf);

    for (size_t i = 0; i < 6; ++i)
        testrun(0 == unlink(backups[i]));
    testrun(0 == unlink(file));
    testrun(0 == rmdir(dir));

    testrun(is_backup_name("x~"));
    testrun(is_backup_name("#x#"));
    testrun(is_backup_name("x.BAK"));
    testrun(is_backup_name("x.json.dpkg-dist"));
    testrun(!is_backup_name("x"));
    testrun(!is_backup_name("x.json"));
    testrun(!is_backup_name("#"));
    testrun(!is_backup_name(".bak.json"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A private key others may access, or its group may write, is refused; the
 * group may read it (root:openvocs 0640) */
static int check_private_key_mode(void) {

    char path[] = "/tmp/ov_io_key_mode_XXXXXX";
    int fd = mkstemp(path);
    testrun(0 <= fd);
    testrun(1 == write(fd, "k", 1));
    close(fd);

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
        testrun(modes[i].accepted ==
                io_check_regular_readable_file(path, true));
        // no private key: no check of its mode
        testrun(io_check_regular_readable_file(path, false));
    }

    testrun(0 == unlink(path));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_array_clean(void) {

    ov_domain domain = {.magic_byte = OV_DOMAIN_MAGIC_BYTE};
    ov_domain array[10] = {0};

    for (size_t i = 0; i < 10; i++) {
        testrun(ov_domain_init(&array[i]));
        testrun(strcat((char *)&array[i].config.name.start, "test"));
        testrun(strcat(array[i].config.path, "sadadadad"));
        testrun(strcat(array[i].config.certificate.cert, "certificate"));
        testrun(strcat(array[i].config.certificate.key, "sadadafadasfasfsaf"));
        testrun(strcat(array[i].config.certificate.ca.file, "sdsdsdsdsdds"));
        testrun(strcat(array[i].config.certificate.ca.path,
                       "fonafnafpnpanfpasnfpn"));
    }

    ov_domain *arr = array;

    testrun(!ov_domain_array_clean(0, NULL));
    testrun(ov_domain_array_clean(0, arr));
    testrun(ov_domain_array_clean(5, arr));

    for (size_t i = 0; i < 10; i++) {

        if (i < 5) {
            testrun(0 == memcmp(&array[i], &domain, sizeof(ov_domain)));
        } else {
            testrun(0 != memcmp(&array[i], &domain, sizeof(ov_domain)));
        }
    }

    testrun(ov_domain_array_clean(10, arr));

    for (size_t i = 0; i < 10; i++) {

        testrun(0 == memcmp(&array[i], &domain, sizeof(ov_domain)));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_array_free(void) {

    ov_domain *array = calloc(10, sizeof(ov_domain));

    for (size_t i = 0; i < 10; i++) {
        testrun(ov_domain_init(&array[i]));
        testrun(strcat((char *)array[i].config.name.start, "test"));
        testrun(strcat(array[i].config.path, "sadadadad"));
        testrun(strcat(array[i].config.certificate.cert, "certificate"));
        testrun(strcat(array[i].config.certificate.key, "sadadafadasfasfsaf"));
        testrun(strcat(array[i].config.certificate.ca.file, "sdsdsdsdsdds"));
        testrun(strcat(array[i].config.certificate.ca.path,
                       "fonafnafpnpanfpasnfpn"));
    }

    array = ov_domain_array_free(10, array);

    testrun_log("... check valgrind clean run");

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_domain_deinit_tls_context(void) {

    ov_domain domain = {0};

    domain.context.tls = SSL_CTX_new(TLS_server_method());
    testrun(domain.context.tls);
    ov_domain_deinit_tls_context(NULL);

    testrun(domain.context.tls);
    ov_domain_deinit_tls_context(&domain);
    testrun(NULL == domain.context.tls);

    ov_domain_deinit_tls_context(&domain);
    testrun(NULL == domain.context.tls);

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

    testrun_test(test_copy_certificates);
    testrun_test(test_dir_create);

    testrun_test(test_ov_domain_init);
    testrun_test(test_ov_domain_config_verify);

    testrun_test(test_ov_domain_load);
    testrun_test(test_ov_domain_load_invalid_certificate);
    testrun_test(check_domain_config_items);
    testrun_test(test_ov_domain_load_hardening);
    testrun_test(test_ov_domain_load_trust);
    testrun_test(check_domain_read_file_reason);
    testrun_test(check_private_key_mode);

    testrun_test(test_dir_remove);

    testrun_test(test_ov_domain_array_clean);
    testrun_test(test_ov_domain_array_free);

    testrun_test(test_ov_domain_deinit_tls_context);

    testrun_test(test_ov_domain_csp_origin_valid);
    testrun_test(test_ov_domain_config_from_value);
    testrun_test(test_ov_domain_config_to_value);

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
