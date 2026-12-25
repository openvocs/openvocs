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
        @file           ov_io_certificate_test.c

        ------------------------------------------------------------------------
*/
#include "ov_io_certificate.c"
#include <ov_test/ov_test.h>

/*----------------------------------------------------------------------------*/

static char g_dir[PATH_MAX] = {0};
static char g_cert[PATH_MAX] = {0};
static char g_key[PATH_MAX] = {0};
static char g_other_key[PATH_MAX] = {0};
static char g_garbage[PATH_MAX] = {0};
static char g_missing[PATH_MAX] = {0};

/*----------------------------------------------------------------------------*/

static EVP_PKEY *create_key(void) {

    EVP_PKEY *pkey = NULL;
    EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);

    bool ok = ctx && (1 == EVP_PKEY_keygen_init(ctx)) &&
              (1 == EVP_PKEY_CTX_set_ec_paramgen_curve_nid(
                        ctx, NID_X9_62_prime256v1)) &&
              (1 == EVP_PKEY_keygen(ctx, &pkey));

    EVP_PKEY_CTX_free(ctx);
    return ok ? pkey : NULL;
}

/*----------------------------------------------------------------------------*/

static FILE *create_file(const char *path) {

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    return (0 > fd) ? NULL : fdopen(fd, "w");
}

/*----------------------------------------------------------------------------*/

static bool write_key(const char *path, EVP_PKEY *pkey) {

    FILE *fp = create_file(path);
    bool ok = fp && pkey &&
              (1 == PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL));
    if (fp)
        fclose(fp);
    return ok;
}

/*----------------------------------------------------------------------------*/

static bool write_certificate(const char *path, EVP_PKEY *pkey) {

    X509 *x509 = X509_new();
    if (!x509 || !pkey)
        return false;

    ASN1_INTEGER_set(X509_get_serialNumber(x509), 1);
    X509_gmtime_adj(X509_getm_notBefore(x509), -24 * 3600);
    X509_gmtime_adj(X509_getm_notAfter(x509), 24 * 3600);
    X509_set_pubkey(x509, pkey);

    X509_NAME *name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                               (const unsigned char *)"a.test", -1, -1, 0);
    X509_set_subject_name(x509, name);
    X509_set_issuer_name(x509, name);
    X509_NAME_free(name);

    bool ok = (0 != X509_sign(x509, pkey, EVP_sha256()));

    FILE *fp = create_file(path);
    ok = ok && fp && (1 == PEM_write_X509(fp, x509));
    if (fp)
        fclose(fp);
    X509_free(x509);
    return ok;
}

/*----------------------------------------------------------------------------*/

int check_init(void) {

    snprintf(g_dir, sizeof(g_dir), "/tmp/ov_io_certificate_test_XXXXXX");
    testrun(mkdtemp(g_dir));

    snprintf(g_cert, PATH_MAX, "%s", g_dir);
    strcat(g_cert, "/cert");
    snprintf(g_key, PATH_MAX, "%s", g_dir);
    strcat(g_key, "/key");
    snprintf(g_other_key, PATH_MAX, "%s", g_dir);
    strcat(g_other_key, "/other");
    snprintf(g_garbage, PATH_MAX, "%s", g_dir);
    strcat(g_garbage, "/garbage");
    snprintf(g_missing, PATH_MAX, "%s", g_dir);
    strcat(g_missing, "/missing");

    EVP_PKEY *pkey = create_key();
    EVP_PKEY *other = create_key();
    testrun(write_key(g_key, pkey));
    testrun(write_key(g_other_key, other));
    testrun(write_certificate(g_cert, pkey));
    EVP_PKEY_free(pkey);
    EVP_PKEY_free(other);

    FILE *fp = create_file(g_garbage);
    testrun(fp);
    testrun(0 < fprintf(fp, "no certificate, no key"));
    fclose(fp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_cleanup(void) {

    testrun(0 == unlink(g_cert));
    testrun(0 == unlink(g_key));
    testrun(0 == unlink(g_other_key));
    testrun(0 == unlink(g_garbage));
    testrun(0 == rmdir(g_dir));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_io_tls_reason(void) {

    char out[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
    char expect[128] = {0};

    // nothing queued: errno
    ERR_clear_error();
    testrun(0 == strcmp(ov_arch_strerror(EPERM, expect, sizeof(expect)),
                        io_tls_reason(EPERM, out, sizeof(out))));
    testrun(0 == strcmp("unknown reason", io_tls_reason(0, out, sizeof(out))));
    testrun(0 == strcmp("", io_tls_reason(EPERM, NULL, 10)));
    testrun(0 == strcmp("", io_tls_reason(EPERM, out, 0)));

    // the first error queued, whatever errno is, and none is left
    ERR_put_error(ERR_LIB_PEM, 0, PEM_R_NO_START_LINE, __FILE__, __LINE__);
    ERR_put_error(ERR_LIB_SSL, 0, ERR_R_PEM_LIB, __FILE__, __LINE__);
    const char *reason = io_tls_reason(ENOENT, out, sizeof(out));
    testrun(strstr(reason, "no start line"));
    testrun(0 == ERR_peek_error());

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_io_check_files(void) {

    errno = 0;
    testrun(io_check_regular_readable_file(g_cert, false));
    testrun(io_check_regular_readable_file(g_key, true));
    testrun(io_check_readable_dir(g_dir));

    const char *none[] = {NULL, "", g_missing};
    for (size_t i = 0; i < sizeof(none) / sizeof(none[0]); i++) {
        errno = 0;
        testrun(!io_check_regular_readable_file(none[i], false));
        testrun(ENOENT == errno);
        errno = 0;
        testrun(!io_check_readable_dir(none[i]));
        testrun(ENOENT == errno);
    }

    errno = 0;
    testrun(!io_check_regular_readable_file(g_dir, false));
    testrun(EISDIR == errno);
    errno = 0;
    testrun(!io_check_readable_dir(g_cert));
    testrun(ENOTDIR == errno);

    // a key others may read, not as certificate
    testrun(0 == chmod(g_key, 0644));
    errno = 0;
    testrun(!io_check_regular_readable_file(g_key, true));
    testrun(EPERM == errno);
    testrun(io_check_regular_readable_file(g_key, false));
    testrun(0 == chmod(g_key, 0600));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* What io_load_certificate logs for cert and key, false if it loads them */
static bool load_logs(const char *cert, const char *key, char *out,
                      size_t size) {

    FILE *file = tmpfile();
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!file || !ctx)
        return false;

    ov_log_output log = {.filehandle = fileno(file)};
    ov_log_set_output("ov_io_certificate.c", 0, OV_LOG_ERR, log);

    // (what is left of something else before is not the reason)
    ERR_put_error(ERR_LIB_SSL, 0, ERR_R_PASSED_NULL_PARAMETER, __FILE__,
                  __LINE__);
    errno = ENOENT;
    bool loaded = io_load_certificate(ctx, "a.test", cert, key);

    log.filehandle = STDERR_FILENO;
    ov_log_set_output("ov_io_certificate.c", 0, OV_LOG_ERR, log);

    memset(out, 0, size);
    rewind(file);
    size_t got = fread(out, 1, size - 1, file);
    fclose(file);
    SSL_CTX_free(ctx);

    return !loaded && (0 < got) && (0 == ERR_peek_error());
}

/*----------------------------------------------------------------------------*/

/* The reason of OpenSSL: errno was logged, "No such file or directory" for
 * a file which is there but no certificate */
int check_io_load_certificate(void) {

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    testrun(!io_load_certificate(NULL, "a.test", g_cert, g_key));
    testrun(!io_load_certificate(ctx, "a.test", NULL, g_key));
    testrun(!io_load_certificate(ctx, "a.test", g_cert, NULL));
    testrun(io_load_certificate(ctx, "a.test", g_cert, g_key));
    testrun(NULL != SSL_CTX_get0_certificate(ctx));
    testrun(io_load_certificate(ctx, NULL, g_cert, g_key));
    SSL_CTX_free(ctx);

    char log[8192] = {0};
    char expect[128] = {0};
    const char *none = ov_arch_strerror(ENOENT, expect, sizeof(expect));

    testrun(load_logs(g_garbage, g_key, log, sizeof(log)));
    testrun(strstr(log, "failed to load certificate"));
    testrun(strstr(log, "no start line"));
    testrun(!strstr(log, none));

    // (its text is another one with each version of OpenSSL)
    testrun(load_logs(g_cert, g_garbage, log, sizeof(log)));
    testrun(strstr(log, "failed to load key"));
    testrun(strstr(log, "| error:"));
    testrun(!strstr(log, none));

    testrun(load_logs(g_cert, g_other_key, log, sizeof(log)));
    // (refused as it is loaded, or by the check of the pair)
    testrun(strstr(log, "a.test "));
    testrun(strstr(log, "key values mismatch"));

    testrun(load_logs(g_missing, g_key, log, sizeof(log)));
    testrun(strstr(log, none));
    testrun(load_logs(g_cert, g_missing, log, sizeof(log)));
    testrun(strstr(log, none));

    // refused, nothing of it is of OpenSSL
    testrun(0 == chmod(g_key, 0644));
    testrun(load_logs(g_cert, g_key, log, sizeof(log)));
    testrun(strstr(log, ov_arch_strerror(EPERM, expect, sizeof(expect))));
    testrun(0 == chmod(g_key, 0600));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

OV_TEST_RUN("ov_io_certificate", check_init, check_io_tls_reason,
            check_io_check_files, check_io_load_certificate, check_cleanup);
