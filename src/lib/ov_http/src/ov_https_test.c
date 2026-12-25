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
        @file           ov_https_test.c
        @author         Markus Töpfer

        @date           2026-11-12

        Unit tests for ov_https.

        ------------------------------------------------------------------------
*/
#include "ov_https.c"
#include <ov_test/testrun.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      Minimal single shot HTTPS server on 127.0.0.1 (one connection),
 *      using the test certificate one.crt (SAN 127.0.0.1, localhost).
 *
 *      ------------------------------------------------------------------------
 */

typedef struct {

    int listener;
    int wake[2];
    uint16_t port;
    const char *response;
    char request[2048];
    bool handshake_ok;
    bool cut; // closed without the close_notify of TLS
    pthread_t thread;

} test_server;

/*----------------------------------------------------------------------------*/

static void *server_run(void *arg) {

    test_server *srv = arg;

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (!ctx)
        goto done;

    if (1 != SSL_CTX_use_certificate_file(ctx, OV_TEST_CERT_ONE,
                                          SSL_FILETYPE_PEM) ||
        1 != SSL_CTX_use_PrivateKey_file(ctx, OV_TEST_CERT_ONE_KEY,
                                         SSL_FILETYPE_PEM))
        goto done;

    /* bounded wait for the client or stop signal, never block the test */
    struct pollfd pfds[2] = {{.fd = srv->listener, .events = POLLIN},
                             {.fd = srv->wake[0], .events = POLLIN}};
    if (poll(pfds, 2, 10000) <= 0 || !(pfds[0].revents & POLLIN))
        goto done;

    int conn = accept(srv->listener, NULL, NULL);
    if (conn < 0)
        goto done;

    struct timeval tv = {.tv_sec = 10};
    setsockopt(conn, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    SSL *ssl = SSL_new(ctx);
    SSL_set_fd(ssl, conn);

    if (1 == SSL_accept(ssl)) {

        srv->handshake_ok = true;

        size_t len = 0;
        while (len < sizeof(srv->request) - 1) {

            int r = SSL_read(ssl, srv->request + len,
                             (int)(sizeof(srv->request) - 1 - len));
            if (r <= 0)
                break;
            len += (size_t)r;
            srv->request[len] = 0;
            if (strstr(srv->request, "\r\n\r\n"))
                break;
        }

        (void)SSL_write(ssl, srv->response, (int)strlen(srv->response));
        if (!srv->cut)
            (void)SSL_shutdown(ssl);
    }

    SSL_free(ssl);
    close(conn);

done:
    SSL_CTX_free(ctx);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool server_start(test_server *srv, const char *response) {

    /* the client may close before the server finished writing */
    signal(SIGPIPE, SIG_IGN);

    memset(srv, 0, sizeof(*srv));
    srv->wake[0] = -1;
    srv->wake[1] = -1;
    srv->response = response;

    if (0 != pipe(srv->wake))
        return false;

    srv->listener = socket(AF_INET, SOCK_STREAM, 0);
    if (srv->listener < 0) {
        close(srv->wake[0]);
        close(srv->wake[1]);
        return false;
    }

    struct sockaddr_in addr = {.sin_family = AF_INET,
                               .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
                               .sin_port = 0};

    socklen_t len = sizeof(addr);

    if (0 != bind(srv->listener, (struct sockaddr *)&addr, sizeof(addr)) ||
        0 != listen(srv->listener, 1) ||
        0 != getsockname(srv->listener, (struct sockaddr *)&addr, &len)) {
        close(srv->listener);
        close(srv->wake[0]);
        close(srv->wake[1]);
        return false;
    }

    srv->port = ntohs(addr.sin_port);

    if (0 != pthread_create(&srv->thread, NULL, server_run, srv)) {
        close(srv->listener);
        close(srv->wake[0]);
        close(srv->wake[1]);
        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void server_stop(test_server *srv) {

    char b = 1;
    if (1 != write(srv->wake[1], &b, 1))
        fprintf(stderr, "failed to wake the server\n");
    pthread_join(srv->thread, NULL);
    close(srv->listener);
    close(srv->wake[0]);
    close(srv->wake[1]);
}

/*----------------------------------------------------------------------------*/

static bool file_content_is(const char *path, const char *expected) {

    char buf[1024] = {0};
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    return (n == strlen(expected)) && (0 == memcmp(buf, expected, n));
}

/*----------------------------------------------------------------------------*/

/* path = dir/name, false if it does not fit */
static bool path_of(char *path, size_t size, const char *dir,
                    const char *name) {

    int n = snprintf(path, size, "%s/%s", dir, name);
    return (0 < n) && ((size_t)n < size);
}

/*----------------------------------------------------------------------------*/

static bool make_tmp_dir(char *dir, size_t size) {

    snprintf(dir, size, "%s", "/tmp/ov_https_test_XXXXXX");
    return NULL != mkdtemp(dir);
}

/*----------------------------------------------------------------------------*/

#define RESPONSE_OK                                                            \
    "HTTP/1.1 200 OK\r\n"                                                      \
    "Content-Type: application/octet-stream\r\n"                               \
    "Content-Length: 12\r\n"                                                   \
    "Connection: close\r\n"                                                    \
    "\r\n"                                                                     \
    "package-data"

#define RESPONSE_CHUNKED_OK                                                    \
    "HTTP/1.1 200 OK\r\n"                                                      \
    "Transfer-Encoding: chunked\r\n"                                           \
    "Connection: close\r\n"                                                    \
    "\r\n"                                                                     \
    "7\r\npackage\r\n"                                                         \
    "5;ext=1\r\n-data\r\n"                                                     \
    "0\r\n\r\n"

#define RESPONSE_TRUNCATED                                                     \
    "HTTP/1.1 200 OK\r\n"                                                      \
    "Content-Length: 100\r\n"                                                  \
    "Connection: close\r\n"                                                    \
    "\r\n"                                                                     \
    "short"

#define RESPONSE_NOT_FOUND                                                     \
    "HTTP/1.1 404 Not Found\r\n"                                               \
    "Content-Length: 9\r\n"                                                    \
    "Connection: close\r\n"                                                    \
    "\r\n"                                                                     \
    "not found"

#define RESPONSE_SERVER_ERROR                                                  \
    "HTTP/1.1 500 Internal Server Error\r\n"                                   \
    "Content-Length: 5\r\n"                                                    \
    "Connection: close\r\n"                                                    \
    "\r\n"                                                                     \
    "error"

#define RESPONSE_REDIRECT_HTTP                                                 \
    "HTTP/1.1 302 Found\r\n"                                                   \
    "Location: http://127.0.0.1:1/dist/pkg.deb\r\n"                            \
    "Content-Length: 0\r\n"                                                    \
    "Connection: close\r\n"                                                    \
    "\r\n"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_write_data(void) {

    char buf[32] = {0};
    FILE *f = fmemopen(buf, sizeof(buf), "w");
    testrun(f);

    ov_https_write_ctx ctx = {
        .fp = f, .written = 0, .max_bytes = 12, .overflow = false};

    testrun(5 == write_data("hello", 1, 5, &ctx));
    testrun(2 == write_data("abcdef", 3, 2, &ctx));
    testrun(0 == write_data("x", 1, 0, &ctx));
    testrun(!ctx.overflow);
    /* Exceeding max_bytes (11 + 4 > 12) must abort streaming download */
    testrun(0 == write_data("1234", 1, 4, &ctx));
    testrun(ctx.overflow);
    fclose(f);

    testrun(0 == strcmp(buf, "helloabcdef"));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_failure(void) {

    char dir[] = "/tmp/ov_https_test_XXXXXX";
    testrun(mkdtemp(dir));

    char file[PATH_MAX] = {0};
    testrun(path_of(file, sizeof(file), dir, "pkg.deb"));

    /* nothing listens on port 1: the download must fail and must not
     * leave a (partial) file behind which could be installed */
    testrun(!ov_https_get(OV_TEST_CERT_ONE,
                          "https://127.0.0.1:1/dist/pkg.deb", dir));
    testrun(0 != access(file, F_OK));

    /* plain http is not allowed at all */
    testrun(!ov_https_get(OV_TEST_CERT_ONE,
                          "http://127.0.0.1:1/dist/pkg.deb", dir));
    testrun(0 != access(file, F_OK));

    /* other protocols are not allowed either */
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "file:///etc/hostname", dir));

    char hostname[PATH_MAX] = {0};
    testrun(path_of(hostname, sizeof(hostname), dir, "hostname"));
    testrun(0 != access(hostname, F_OK));

    /* malformed URL, CRLF injection, userinfo smuggling */
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "not a url", dir));
    testrun(!ov_https_get(OV_TEST_CERT_ONE,
                          "https://127.0.0.1:1/dist/pkg.deb\r\nX-Evil: 1",
                          dir));
    testrun(!ov_https_get(OV_TEST_CERT_ONE,
                          "https://good@127.0.0.1:1/dist/pkg.deb", dir));

    rmdir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_invalid_input(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));

    /* missing or empty arguments */
    testrun(!ov_https_get(OV_TEST_CERT_ONE, NULL, dir));
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "", dir));
    testrun(!ov_https_get(NULL, "https://127.0.0.1:1/x", dir));
    testrun(!ov_https_get("", "https://127.0.0.1:1/x", dir));
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "https://127.0.0.1:1/x", NULL));
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "https://127.0.0.1:1/x", ""));

    /* unsafe filenames rejected */
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "https://127.0.0.1:1/.hidden",
                          dir));
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "https://127.0.0.1:1/-rf", dir));

    /* URL ending in '/' resolves to a directory name, which exists */
    char sub[PATH_MAX] = {0};
    testrun(path_of(sub, sizeof(sub), dir, "dist"));
    testrun(0 == mkdir(sub, 0700));
    testrun(!ov_https_get(OV_TEST_CERT_ONE, "https://127.0.0.1:1/dist/", dir));
    /* directory is not removed by the failure cleanup */
    testrun(0 == access(sub, F_OK));
    rmdir(sub);

    /* destination below a regular file can not be created */
    char blocker[PATH_MAX] = {0};
    testrun(path_of(blocker, sizeof(blocker), dir, "blocker"));
    FILE *f = fopen(blocker, "w");
    testrun(f);
    fclose(f);

    char below[PATH_MAX] = {0};
    testrun(path_of(below, sizeof(below), blocker, "sub"));
    testrun(!ov_https_get(OV_TEST_CERT_ONE,
                          "https://127.0.0.1:1/dist/pkg.deb", below));

    unlink(blocker);
    rmdir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_success(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));

    test_server srv;
    testrun(server_start(&srv, RESPONSE_OK));

    char url[256] = {0};
    snprintf(url, sizeof(url), "https://127.0.0.1:%u/dist/pkg.deb?v=1#frag",
             srv.port);

    bool ok = ov_https_get(OV_TEST_CERT_ONE, url, dir);
    server_stop(&srv);

    testrun(ok);
    testrun(srv.handshake_ok);
    testrun(0 == strncmp(srv.request, "GET /dist/pkg.deb?v=1 ", 22));

    char file[PATH_MAX] = {0};
    testrun(path_of(file, sizeof(file), dir, "pkg.deb"));
    testrun(file_content_is(file, "package-data"));

    /* a second download overwrites the existing file (via localhost DNS SAN) */
    testrun(server_start(&srv, RESPONSE_OK));
    snprintf(url, sizeof(url), "https://localhost:%u/dist/pkg.deb", srv.port);
    FILE *f = fopen(file, "w");
    testrun(f);
    fputs("old content which is longer than the new one", f);
    fclose(f);

    ok = ov_https_get(OV_TEST_CERT_ONE, url, dir);
    server_stop(&srv);
    testrun(ok);
    testrun(file_content_is(file, "package-data"));

    /* chunked transfer-encoding works too */
    testrun(server_start(&srv, RESPONSE_CHUNKED_OK));
    snprintf(url, sizeof(url), "https://127.0.0.1:%u/dist/pkg.deb", srv.port);
    ok = ov_https_get(OV_TEST_CERT_ONE, url, dir);
    server_stop(&srv);
    testrun(ok);
    testrun(file_content_is(file, "package-data"));

    unlink(file);
    rmdir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* A response without a length ends with the connection: closed by TLS, not by
 * anybody on the way */
int test_ov_https_get_cut(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));
    char file[PATH_MAX] = {0};
    testrun(path_of(file, sizeof(file), dir, "pkg.deb"));

    for (int cut = 0; cut < 2; cut++) {

        test_server srv;
        testrun(server_start(&srv, "HTTP/1.1 103 Early Hints\r\n"
                                   "Link: </style.css>; rel=preload\r\n\r\n"
                                   "HTTP/1.1 100 Continue\r\n\r\n"
                                   "HTTP/1.1 200 OK\r\n\r\npackage-data"));
        srv.cut = (0 != cut); // (read once somebody connected)

        char url[256] = {0};
        snprintf(url, sizeof(url), "https://127.0.0.1:%u/pkg.deb", srv.port);
        bool ok = ov_https_get(OV_TEST_CERT_ONE, url, dir);
        server_stop(&srv);

        testrun(srv.handshake_ok);
        testrun(ok == (0 == cut));
        testrun(ok == file_content_is(file, "package-data"));
        unlink(file);
    }

    rmdir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* More than one buffer of the reader came together with the headers */
int test_chunked_behind_headers(void) {

    enum { SIZE = 3 * OV_HTTPS_IO_BUF_SIZE };
    static char body[SIZE + 100];
    int n = snprintf(body, sizeof(body), "%x\r\n", SIZE);
    memset(body + n, 'a', SIZE);
    snprintf(body + n + SIZE, 20, "\r\n0\r\n\r\n");

    FILE *fp = tmpfile();
    testrun(fp);
    ov_https_write_ctx ctx = {.fp = fp, .max_bytes = 10 * SIZE};
    ov_https_reader reader = {.data = (uint8_t *)body,
                              .len = strlen(body),
                              .eof = true};

    testrun(read_chunked_body(&reader, &ctx));
    testrun(SIZE == ctx.written);

    // without the last chunk
    reader.pos = 0;
    reader.len -= 5;
    testrun(!read_chunked_body(&reader, &ctx));
    fclose(fp);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_creates_dest_path(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));

    char dest[PATH_MAX] = {0};
    testrun(path_of(dest, sizeof(dest), dir, "a/b/c"));
    testrun(0 != access(dest, F_OK));

    test_server srv;
    testrun(server_start(&srv, RESPONSE_OK));

    char url[256] = {0};
    snprintf(url, sizeof(url), "https://127.0.0.1:%u/file.bin", srv.port);

    bool ok = ov_https_get(OV_TEST_CERT_ONE, url, dest);
    server_stop(&srv);
    testrun(ok);

    char file[PATH_MAX] = {0};
    testrun(path_of(file, sizeof(file), dest, "file.bin"));
    testrun(file_content_is(file, "package-data"));

    unlink(file);
    char path[PATH_MAX] = {0};
    testrun(path_of(path, sizeof(path), dir, "a/b/c"));
    rmdir(path);
    testrun(path_of(path, sizeof(path), dir, "a/b"));
    rmdir(path);
    testrun(path_of(path, sizeof(path), dir, "a"));
    rmdir(path);
    rmdir(dir);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_http_error(void) {

    const char *responses[] = {RESPONSE_NOT_FOUND, RESPONSE_SERVER_ERROR,
                               RESPONSE_TRUNCATED};

    for (size_t i = 0; i < sizeof(responses) / sizeof(responses[0]); ++i) {

        char dir[PATH_MAX] = {0};
        testrun(make_tmp_dir(dir, sizeof(dir)));

        test_server srv;
        testrun(server_start(&srv, responses[i]));

        char url[256] = {0};
        snprintf(url, sizeof(url), "https://127.0.0.1:%u/dist/pkg.deb",
                 srv.port);

        bool ok = ov_https_get(OV_TEST_CERT_ONE, url, dir);
        server_stop(&srv);

        testrun(!ok);
        testrun(srv.handshake_ok);

        /* error or truncated body must not be left behind */
        char file[PATH_MAX] = {0};
        testrun(path_of(file, sizeof(file), dir, "pkg.deb"));
        testrun(0 != access(file, F_OK));

        testrun(0 == rmdir(dir));
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_redirect_to_http(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));

    test_server srv;
    testrun(server_start(&srv, RESPONSE_REDIRECT_HTTP));

    char url[256] = {0};
    snprintf(url, sizeof(url), "https://127.0.0.1:%u/dist/pkg.deb", srv.port);

    /* downgrade to http on redirect is refused */
    bool ok = ov_https_get(OV_TEST_CERT_ONE, url, dir);
    server_stop(&srv);
    testrun(!ok);

    char file[PATH_MAX] = {0};
    testrun(path_of(file, sizeof(file), dir, "pkg.deb"));
    testrun(0 != access(file, F_OK));

    testrun(0 == rmdir(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_https_get_untrusted_certificate(void) {

    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));

    char file[PATH_MAX] = {0};
    testrun(path_of(file, sizeof(file), dir, "pkg.deb"));

    /* server uses one.crt, client trusts only two.crt */
    test_server srv;
    testrun(server_start(&srv, RESPONSE_OK));

    char url[256] = {0};
    snprintf(url, sizeof(url), "https://127.0.0.1:%u/dist/pkg.deb", srv.port);

    bool ok = ov_https_get(OV_TEST_CERT_TWO, url, dir);
    server_stop(&srv);

    testrun(!ok);
    testrun(!srv.handshake_ok);
    testrun(0 != access(file, F_OK));

    /* not existing CA file */
    testrun(server_start(&srv, RESPONSE_OK));
    snprintf(url, sizeof(url), "https://127.0.0.1:%u/dist/pkg.deb", srv.port);

    ok = ov_https_get("/not/existing/ca.crt", url, dir);
    server_stop(&srv);

    testrun(!ok);
    testrun(0 != access(file, F_OK));

    testrun(0 == rmdir(dir));
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_url_for_log(void) {

    /* The query of a URL MAY hold a token: host and path are logged */

    ov_https_url url;
    char out[sizeof(url.host_header) + sizeof(url.target)] = {0};

    testrun(parse_https_url(
        "https://example.com:8443/dir/file.bin?token=secret#x", &url));
    url_for_log(&url, out, sizeof(out));
    testrun(0 == strcmp("example.com:8443/dir/file.bin", out));
    testrun(NULL == strstr(out, "secret"));

    testrun(parse_https_url("https://[::1]/file.bin", &url));
    url_for_log(&url, out, sizeof(out));
    testrun(0 == strcmp("[::1]/file.bin", out));

    // cut to the size of out
    char small[8] = {0};
    url_for_log(&url, small, sizeof(small));
    testrun(0 == strcmp("[::1]/f", small));

    url_for_log(NULL, out, sizeof(out));
    url_for_log(&url, NULL, sizeof(out));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_duplicate_content_length_rejected(void) {

    ov_https_response_meta meta = {0};

    const char *single = "HTTP/1.1 200 OK\r\n"
                         "Content-Length: 12\r\n"
                         "\r\n";
    testrun(parse_response_headers(single, strlen(single), &meta));
    testrun(meta.has_content_length);
    testrun(12 == meta.content_length);

    /* RFC 9112: duplicate Content-Length rejected even with identical values */
    const char *dup_same = "HTTP/1.1 200 OK\r\n"
                           "Content-Length: 12\r\n"
                           "Content-Length: 12\r\n"
                           "\r\n";
    testrun(!parse_response_headers(dup_same, strlen(dup_same), &meta));

    const char *dup_diff = "HTTP/1.1 200 OK\r\n"
                           "Content-Length: 12\r\n"
                           "Content-Length: 13\r\n"
                           "\r\n";
    testrun(!parse_response_headers(dup_diff, strlen(dup_diff), &meta));

    /* Embedded NUL byte in response headers rejected */
    const char nul_hdr[] = "HTTP/1.1 200 OK\r\nX-Test: a\0b\r\n\r\n";
    testrun(!parse_response_headers(nul_hdr, sizeof(nul_hdr) - 1, &meta));

    /* HTTP/1.0 Transfer-Encoding: chunked rejected */
    const char *http10_chunked = "HTTP/1.0 200 OK\r\n"
                                 "Transfer-Encoding: chunked\r\n"
                                 "\r\n";
    testrun(!parse_response_headers(http10_chunked, strlen(http10_chunked),
                                    &meta));

    /* Duplicate Transfer-Encoding: chunked rejected */
    const char *dup_chunked = "HTTP/1.1 200 OK\r\n"
                              "Transfer-Encoding: chunked\r\n"
                              "Transfer-Encoding: chunked\r\n"
                              "\r\n";
    testrun(!parse_response_headers(dup_chunked, strlen(dup_chunked), &meta));

    /* obs-fold (folded header line starting with SP or HTAB) rejected */
    const char *obs_fold_sp = "HTTP/1.1 200 OK\r\n"
                              "X-Test: a\r\n"
                              " continued\r\n"
                              "\r\n";
    testrun(!parse_response_headers(obs_fold_sp, strlen(obs_fold_sp), &meta));

    const char *obs_fold_tab = "HTTP/1.1 200 OK\r\n"
                               "X-Test: a\r\n"
                               "\tcontinued\r\n"
                               "\r\n";
    testrun(!parse_response_headers(obs_fold_tab, strlen(obs_fold_tab), &meta));

    /* Bare CR / bare LF rejected */
    const char *bare_lf = "HTTP/1.1 200 OK\nContent-Length: 0\n\n";
    testrun(!parse_response_headers(bare_lf, strlen(bare_lf), &meta));

    const char *bare_cr = "HTTP/1.1 200 OK\r\nX-Test: a\rb\r\n\r\n";
    testrun(!parse_response_headers(bare_cr, strlen(bare_cr), &meta));

    /* Whitespace before ':' or CTL in header field-name rejected */
    const char *ws_name = "HTTP/1.1 200 OK\r\nContent-Length : 0\r\n\r\n";
    testrun(!parse_response_headers(ws_name, strlen(ws_name), &meta));

    const char *ctl_name = "HTTP/1.1 200 OK\r\nX-\x01: 0\r\n\r\n";
    testrun(!parse_response_headers(ctl_name, strlen(ctl_name), &meta));

    /* FIFO ssl_authority rejected without blocking */
    char dir[PATH_MAX] = {0};
    testrun(make_tmp_dir(dir, sizeof(dir)));
    char fifo[PATH_MAX] = {0};
    testrun(path_of(fifo, sizeof(fifo), dir, "ca_fifo"));
    unlink(fifo);
    testrun(0 == mkfifo(fifo, 0600));
    testrun(!ov_https_get(fifo, "https://127.0.0.1:1/dist/pkg.deb", dir));
    unlink(fifo);
    rmdir(dir);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();
    testrun_test(test_write_data);
    testrun_test(test_url_for_log);
    testrun_test(test_duplicate_content_length_rejected);
    testrun_test(test_ov_https_get_failure);
    testrun_test(test_ov_https_get_invalid_input);
    testrun_test(test_ov_https_get_success);
    testrun_test(test_ov_https_get_cut);
    testrun_test(test_chunked_behind_headers);
    testrun_test(test_ov_https_get_creates_dest_path);
    testrun_test(test_ov_https_get_http_error);
    testrun_test(test_ov_https_get_redirect_to_http);
    testrun_test(test_ov_https_get_untrusted_certificate);

    return testrun_counter;
}

testrun_run(all_tests);
