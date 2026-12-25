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
        @file           ov_io_http_test.c

        @date           2026-12-10

        Tests of the functions of ov_io_http.c, in addition to what
        ov_io_test.c tests of them.

        The requests are given to a connection of the io at one end of a
        socketpair, which is one without TLS: the answers are read as they
        are from the other end. Nothing waits for time to pass.

        ------------------------------------------------------------------------
*/
#include "ov_io_http.c"
#include <ov_test/testrun.h>

#include <ov_test/ov_test.h>

#include <signal.h>
#include <sys/socket.h>

#define TEST_DOMAIN "openvocs.test"

#define SECRET "TOP_SECRET"

#define LARGE_SIZE 200000

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST DIRECTORY
 *
 *      Created by the test and removed by it:
 *
 *      <dir>/secret.txt                outside of the document root
 *      <dir>/www-evil/secret.txt       outside, the name starts like the root
 *      <dir>/www/                      the document root
 *
 *      ------------------------------------------------------------------------
 */

static char test_dir[PATH_MAX] = {0};
static char test_root[PATH_MAX] = {0};

static char created[64][PATH_MAX] = {0};
static size_t created_count = 0;

/*----------------------------------------------------------------------------*/

/* The path of something of the test, which is removed at the end */
static bool test_path(char *out, const char *name) {

    int bytes = snprintf(out, PATH_MAX, "%s/%s", test_dir, name);

    if ((bytes < 1) || (bytes >= PATH_MAX) || (created_count >= 64))
        return false;

    memcpy(created[created_count++], out, (size_t)bytes + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool test_mkdir(const char *name) {

    char path[PATH_MAX] = {0};
    return test_path(path, name) && (0 == mkdir(path, 0700));
}

/*----------------------------------------------------------------------------*/

static bool test_write(const char *name, const void *content, size_t size) {

    char path[PATH_MAX] = {0};

    if (!test_path(path, name))
        return false;

    FILE *fp = fopen(path, "wb");
    if (!fp)
        return false;

    bool result = (0 == size) || (1 == fwrite(content, size, 1, fp));

    if (0 != fclose(fp))
        result = false;

    return result;
}

/*----------------------------------------------------------------------------*/

static bool test_write_string(const char *name, const char *content) {

    return test_write(name, content, strlen(content));
}

/*----------------------------------------------------------------------------*/

static bool test_symlink(const char *name, const char *target) {

    char path[PATH_MAX] = {0};
    return test_path(path, name) && (0 == symlink(target, path));
}

/*----------------------------------------------------------------------------*/

static uint8_t large_byte(size_t i) { return (uint8_t)('a' + (i % 23)); }

/*----------------------------------------------------------------------------*/

int http_init(void) {

    /* The test peers write to connections which the io closed */
    signal(SIGPIPE, SIG_IGN);

    const char *tmp = getenv("TMPDIR");
    if (!tmp || (0 == tmp[0]))
        tmp = "/tmp";

    int bytes = snprintf(test_dir, PATH_MAX, "%s/ov_io_http_test_XXXXXX", tmp);
    testrun((bytes > 0) && (bytes < PATH_MAX));
    testrun(NULL != mkdtemp(test_dir));

    bytes = snprintf(test_root, PATH_MAX, "%s/www", test_dir);
    testrun((bytes > 0) && (bytes < PATH_MAX));

    testrun(test_write_string("secret.txt", SECRET));
    testrun(test_mkdir("www-evil"));
    testrun(test_write_string("www-evil/secret.txt", SECRET));

    testrun(test_mkdir("www"));
    testrun(test_write_string("www/index.html", "INDEX"));
    testrun(test_write_string("www/file.txt", "0123456789"));
    testrun(test_write_string("www/empty.txt", ""));
    testrun(test_write_string("www/noext", "NOEXT"));
    testrun(test_write_string("www/style.css", "body{}"));
    testrun(test_write_string("www/app.js", "var a;"));
    testrun(test_write_string("www/data.json", "{}"));
    testrun(test_write_string("www/page.HTML", "UPPER"));
    testrun(test_write_string("www/archive.zzz", "ZZZ"));
    testrun(test_write_string("www/.hidden", "HIDDEN"));
    testrun(test_write_string("www/plainfile", "PLAINFILE"));
    testrun(test_write_string("www/two.dots.txt", "DOTS"));

    testrun(test_mkdir("www/.git"));
    testrun(test_write_string("www/.git/config", "GITCONFIG"));
    testrun(test_mkdir("www/.well-known"));
    testrun(test_write_string("www/.well-known/test.txt", "WELLKNOWN"));
    testrun(test_write_string("www/.well-known/.secret", "WKSECRET"));

    testrun(test_mkdir("www/sub"));
    testrun(test_write_string("www/sub/index.html", "SUBINDEX"));
    testrun(test_write_string("www/sub/deep.txt", "DEEP"));
    testrun(test_write_string("www/sub/.env", "SECRET_ENV"));
    testrun(test_mkdir("www/dir.d"));
    testrun(test_write_string("www/dir.d/plain", "PLAIN"));
    testrun(test_mkdir("www/noindex"));

    // links: within the document root, and out of it
    testrun(test_symlink("www/link_inside", "file.txt"));
    testrun(test_symlink("www/link_sub", "sub"));
    testrun(test_symlink("www/link_outside", "../secret.txt"));
    testrun(test_symlink("www/link_prefix", "../www-evil/secret.txt"));
    testrun(test_symlink("www/link_dir", "../www-evil"));
    testrun(test_symlink("www/link_nowhere", "nothing"));

    uint8_t *large = calloc(1, LARGE_SIZE);
    testrun(large);

    for (size_t i = 0; i < LARGE_SIZE; i++)
        large[i] = large_byte(i);

    testrun(test_write("www/large.bin", large, LARGE_SIZE));
    large = ov_data_pointer_free(large);

    // one byte more than is served at once, a file without blocks
    char path[PATH_MAX] = {0};
    testrun(test_path(path, "www/huge.bin"));

    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    testrun(-1 != fd);
    testrun(0 == ftruncate(fd, (off_t)OV_IO_HTTP_MAX_FILE_SIZE + 1));
    testrun(0 == close(fd));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int http_deinit(void) {

    testrun(0 != test_dir[0]);

    // in the order they were created reversed: files before their directory
    while (created_count > 0) {

        const char *path = created[--created_count];

        struct stat st = {0};
        testrun(0 == lstat(path, &st));

        if (S_ISDIR(st.st_mode))
            testrun(0 == rmdir(path));
        else
            testrun(0 == unlink(path));
    }

    testrun(0 == rmdir(test_dir));
    test_dir[0] = 0;

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER
 *
 *      ------------------------------------------------------------------------
 */

/* A domain of the io without certificate: no TLS is done in this test, and
 * the functions tested use the name and the document root of it only. */
static bool add_domain(ov_io *io, const char *name, const char *path) {

    const size_t size = io->domain.size;

    ov_domain *array = calloc(size + 1, sizeof(ov_domain));
    if (!array)
        return false;

    if (0 != size)
        memcpy(array, io->domain.array, size * sizeof(ov_domain));

    ov_domain *domain = &array[size];

    if (!ov_domain_init(domain)) {
        free(array);
        return false;
    }

    domain->config.name.length = strlen(name);
    memcpy(domain->config.name.start, name, strlen(name));
    strncpy(domain->config.path, path, PATH_MAX - 1);

    free(io->domain.array);
    io->domain.array = array;
    io->domain.size = size + 1;
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_io *io_open(ov_event_loop **loop) {

    *loop = ov_event_loop_default(
        (ov_event_loop_config){.max.sockets = 100, .max.timers = 100});

    if (!*loop)
        return NULL;

    ov_io *io = ov_io_create((ov_io_config){.loop = *loop, .name = "testserver"});

    if (io && !add_domain(io, TEST_DOMAIN, test_root))
        io = ov_io_free(io);

    return io;
}

/*----------------------------------------------------------------------------*/

/* A connection as accept_https creates it, but without TLS */
static Connection *web_connection(ov_io *io, int *peer) {

    int sp[2] = {-1, -1};

    if (0 != socketpair(AF_UNIX, SOCK_STREAM, 0, sp))
        return NULL;

    Connection *conn = NULL;

    if (ov_socket_ensure_nonblocking(sp[0]) &&
        ov_socket_ensure_nonblocking(sp[1]))
        conn = connection_create(io, sp[0], io_stream);

    if (!conn) {
        close(sp[0]);
        close(sp[1]);
        return NULL;
    }

    conn->type = OV_IO_WEB_CONNECTION;
    conn->listener = 999;
    snprintf(conn->domain, sizeof(conn->domain), "%s", TEST_DOMAIN);
    // (a client without Origin, as the tests send most upgrades)
    conn->https.allow_missing_origin = true;

    *peer = sp[1];
    return conn;
}

/*----------------------------------------------------------------------------*/

static bool has_connection(ov_io *io, int socket) {

    return NULL != ov_dict_get(io->connections, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

/* Input of a connection, as process_https_io gives it to the HTTP part */
static bool http_input(ov_io *io, int socket, const char *text) {

    Connection *conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    if (!conn)
        return false;

    if (!conn->io_data.in.buffer)
        conn->io_data.in.buffer = ov_buffer_create(strlen(text) + 1);

    if (!conn->io_data.in.buffer ||
        !ov_buffer_push(conn->io_data.in.buffer, (void *)text, strlen(text)))
        return false;

    return process_https_input(io, socket, conn->id);
}

/*----------------------------------------------------------------------------*/

/* What the io sent to the peer of a connection */

#define ANSWER_MAX (LARGE_SIZE + 8192)

static char answer[ANSWER_MAX + 1] = {0};
static size_t answer_size = 0;

/*----------------------------------------------------------------------------*/

/* Read all the io sent (and has to send) to peer */
static size_t read_answer(ov_io *io, int socket, int peer) {

    memset(answer, 0, sizeof(answer));
    answer_size = 0;

    for (size_t i = 0; i < 100000; i++) {

        ssize_t bytes = recv(peer, answer + answer_size,
                             ANSWER_MAX - answer_size, MSG_DONTWAIT);

        if (bytes > 0) {
            answer_size += (size_t)bytes;
            continue;
        }

        // nothing more, unless the io has something left to send
        Connection *conn =
            ov_dict_get(io->connections, (void *)(intptr_t)socket);

        if (!conn || conn->closing || !out_pending(conn))
            break;

        if (!io_stream(socket, OV_EVENT_IO_OUT, io))
            break;
    }

    return answer_size;
}

/*----------------------------------------------------------------------------*/

/* The status of the (first) answer, 0 if there is none */
static int answer_status(void) {

    int major = 0, minor = 0, status = 0;

    if (3 != sscanf(answer, "HTTP/%d.%d %d ", &major, &minor, &status))
        return 0;

    return status;
}

/*----------------------------------------------------------------------------*/

static const char *answer_body(void) {

    const char *end = strstr(answer, "\r\n\r\n");
    return end ? end + 4 : NULL;
}

/*----------------------------------------------------------------------------*/

static size_t answer_body_size(void) {

    const char *body = answer_body();
    return body ? answer_size - (size_t)(body - answer) : 0;
}

/*----------------------------------------------------------------------------*/

/* The value of a header of the (first) answer, NULL if it has none */
static const char *answer_header(const char *name) {

    static char value[1024];

    const char *end = strstr(answer, "\r\n\r\n");
    const char *line = strstr(answer, "\r\n");

    size_t len = strlen(name);

    while (line && end && (line < end)) {

        line += 2;

        if ((0 == strncasecmp(line, name, len)) && (':' == line[len])) {

            const char *start = line + len + 1;
            while (' ' == *start)
                start++;

            const char *stop = strstr(start, "\r\n");
            if (!stop || ((size_t)(stop - start) >= sizeof(value)))
                return NULL;

            memset(value, 0, sizeof(value));
            memcpy(value, start, (size_t)(stop - start));
            return value;
        }

        line = strstr(line, "\r\n");
    }

    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool answer_header_is(const char *name, const char *value) {

    const char *is = answer_header(name);
    return is && (0 == strcmp(is, value));
}

/*----------------------------------------------------------------------------*/

/* An answer without body which does not close the connection, with the
 * headers each answer of the file server has */
static bool answer_is_empty(int status) {

    return (status == answer_status()) &&
           answer_header_is("Content-Length", "0") &&
           answer_header_is("server", "testserver") &&
           answer_header("Date") &&
           answer_header_is("X-Content-Type-Options", "nosniff") &&
           answer_header_is("X-Frame-Options", "DENY") &&
           answer_header("Strict-Transport-Security") &&
           answer_header("Content-Security-Policy") &&
           answer_header("Referrer-Policy") && answer_body() &&
           (0 == answer_body_size());
}

/*----------------------------------------------------------------------------*/

/* What became of the request of fetch() */
static struct {

    bool result;    // of the processing of the input
    bool open;      // the connection is neither closed nor closing
    bool connected; // the connection is there

} fetched = {0};

/*----------------------------------------------------------------------------*/

/* One request of a new connection, which is closed afterwards.
 *
 * @returns the status of the answer, 0 without answer, -1 on error. The
 * answer is in answer, what became of the connection in fetched. */
static int fetch(ov_io *io, const char *method, const char *target,
                 const char *headers) {

    char request[2048] = {0};
    int peer = -1;

    fetched.result = false;
    fetched.open = false;
    fetched.connected = false;

    int bytes = snprintf(request, sizeof(request),
                         "%s %s HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n%s\r\n",
                         method, target, headers ? headers : "");

    if ((bytes < 1) || ((size_t)bytes >= sizeof(request)))
        return -1;

    Connection *conn = web_connection(io, &peer);
    if (!conn)
        return -1;

    int socket = conn->socket;

    fetched.result = http_input(io, socket, request);

    read_answer(io, socket, peer);

    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    fetched.connected = (NULL != conn);
    fetched.open = conn && !conn->closing;

    if (conn)
        ov_io_close(io, socket);

    close(peer);

    return answer_status();
}

/*----------------------------------------------------------------------------*/

static ov_http_message *parse_request(ov_io *io, const char *request,
                                      ov_buffer **buffer) {

    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    *buffer = ov_buffer_from_string(request);
    if (!*buffer)
        return NULL;

    ov_http_message *msg =
        ov_http_message_pop(buffer, &io->config.http_message, &state);

    if (msg && (OV_HTTP_PARSER_SUCCESS == state))
        return msg;

    ov_http_message_free(msg);
    *buffer = ov_buffer_free(*buffer);
    return NULL;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_extract_file_extension(void) {

    /* (ov_io_test.c: no path, no extension, a dot at the end, a dot in a
     * directory above, upper case) */

    struct {

        const char *path;
        const char *extension;

    } cases[] = {
        {"", NULL},
        {"/", NULL},
        {"file", NULL},
        {"file.x", "x"},
        {"/srv/www/archive.tar.gz", "gz"},
        {"/srv/www/.hidden", "hidden"},
        {"/srv/www/dir.d/file", NULL},
        {"/srv/www/dir.d/file.txt", "txt"},
        {"/srv/www/dir.d/", NULL},
        {"relative/dir.d/file", NULL},
        {"/srv/www/file..", NULL},
        {"/srv/www/file..x", "x"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        const char *extension = extract_file_extension(cases[i].path);

        if (cases[i].extension) {
            testrun(extension);
            testrun(0 == strcmp(cases[i].extension, extension));
        } else {
            testrun(NULL == extension);
        }
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_parse_range(void) {

    /* (ov_io_test.c: the ranges, ranges which are not to be satisfied,
     * and invalid ones) */

    size_t from = 123;
    size_t last = 456;

    ov_http_header header = {
        .value = {.start = (uint8_t *)"bytes=0-1", .length = 9}};

    // arguments

    testrun(RANGE_IGNORE == parse_range(NULL, 100, &from, &last));
    testrun(RANGE_IGNORE == parse_range(&header, 100, NULL, &last));
    testrun(RANGE_IGNORE == parse_range(&header, 100, &from, NULL));

    ov_http_header none = {0};
    testrun(RANGE_IGNORE == parse_range(&none, 100, &from, &last));

    testrun(123 == from);
    testrun(456 == last);

    testrun(RANGE_VALID == parse_range(&header, 100, &from, &last));
    testrun(0 == from);
    testrun(1 == last);

    char max[64] = {0};
    char max_range[64] = {0};
    char over_max[64] = {0};
    snprintf(max, sizeof(max), "bytes=%zu-", SIZE_MAX);
    snprintf(max_range, sizeof(max_range), "bytes=5-%zu", SIZE_MAX);
    snprintf(over_max, sizeof(over_max), "bytes=5-%zu0", SIZE_MAX);

    struct {

        const char *input;
        size_t size;
        RangeState state;
        size_t from;
        size_t last;

    } cases[] = {

        // a file of one byte
        {"bytes=0-0", 1, RANGE_VALID, 0, 0},
        {"bytes=0-", 1, RANGE_VALID, 0, 0},
        {"bytes=-1", 1, RANGE_VALID, 0, 0},
        {"bytes=-5", 1, RANGE_VALID, 0, 0},
        {"bytes=1-", 1, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=1-1", 1, RANGE_UNSATISFIABLE, 0, 0},

        // the last byte, and the first one behind the file
        {"bytes=9-", 10, RANGE_VALID, 9, 9},
        {"bytes=9-9", 10, RANGE_VALID, 9, 9},
        {"bytes=9-10", 10, RANGE_VALID, 9, 9},
        {"bytes=10-10", 10, RANGE_UNSATISFIABLE, 0, 0},
        {"bytes=-10", 10, RANGE_VALID, 0, 9},
        {"bytes=-11", 10, RANGE_VALID, 0, 9},
        {"bytes=-9", 10, RANGE_VALID, 1, 9},

        // leading zeros
        {"bytes=007-0008", 10, RANGE_VALID, 7, 8},
        {"bytes=-000", 10, RANGE_UNSATISFIABLE, 0, 0},

        // the biggest number, and more than it
        {max, 10, RANGE_UNSATISFIABLE, 0, 0},
        {max_range, 10, RANGE_VALID, 5, 9},
        {over_max, 10, RANGE_VALID, 5, 9},

        // an invalid range before one which is not to be satisfied
        {"bytes=20-10", 10, RANGE_IGNORE, 0, 0},

        // the unit, as it is written
        {"bytes", 10, RANGE_IGNORE, 0, 0},
        {"byte=0-1", 10, RANGE_IGNORE, 0, 0},
        {"Bytes=0-1", 10, RANGE_IGNORE, 0, 0},
        {"BYTES=0-1", 10, RANGE_IGNORE, 0, 0},
        {" bytes=0-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes =0-1", 10, RANGE_IGNORE, 0, 0},
        {"", 10, RANGE_IGNORE, 0, 0},

        // nothing but digits and one dash
        {"bytes= 0-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0 -1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0- 1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0-1 ", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0--1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=--1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=+0-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0-+1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0x0-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=a-b", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0-1;", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0.5-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=1", 10, RANGE_IGNORE, 0, 0},

        // more than one range
        {"bytes=0-1,", 10, RANGE_IGNORE, 0, 0},
        {"bytes=,0-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0-1, 2-3", 10, RANGE_IGNORE, 0, 0},
        {"bytes=0-1,-1", 10, RANGE_IGNORE, 0, 0},
        {"bytes=20-,0-1", 10, RANGE_IGNORE, 0, 0},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        // (not terminated, as within a HTTP message)
        size_t len = strlen(cases[i].input);
        uint8_t *value = malloc(len + 1);
        testrun(value);
        memcpy(value, cases[i].input, len);
        value[len] = '9';

        header = (ov_http_header){.value = {.start = value, .length = len}};

        from = 123;
        last = 456;

        testrun(cases[i].state ==
                parse_range(&header, cases[i].size, &from, &last));

        if (RANGE_VALID == cases[i].state) {

            testrun(cases[i].from == from);
            testrun(cases[i].last == last);

        } else {

            // nothing is set
            testrun(123 == from);
            testrun(456 == last);
        }

        free(value);
    }

    // the numbers of a range

    const uint8_t *digits = (const uint8_t *)"0123x";
    const uint8_t *ptr = digits;
    size_t number = 99;

    testrun(parse_range_number(&ptr, digits + 5, &number));
    testrun(123 == number);
    testrun(ptr == digits + 4);

    // no digit
    testrun(!parse_range_number(&ptr, digits + 5, &number));
    testrun(0 == number);
    testrun(ptr == digits + 4);

    // nothing at all
    ptr = digits;
    number = 99;
    testrun(!parse_range_number(&ptr, digits, &number));
    testrun(0 == number);
    testrun(ptr == digits);

    // up to the end only
    testrun(parse_range_number(&ptr, digits + 2, &number));
    testrun(1 == number);
    testrun(ptr == digits + 2);

    // a number too big is the biggest
    const uint8_t *big = (const uint8_t *)"99999999999999999999999999999999";
    ptr = big;
    testrun(parse_range_number(&ptr, big + 32, &number));
    testrun(SIZE_MAX == number);
    testrun(ptr == big + 32);

    snprintf(max, sizeof(max), "%zu", SIZE_MAX);
    ptr = (const uint8_t *)max;
    testrun(parse_range_number(&ptr, (const uint8_t *)max + strlen(max),
                               &number));
    testrun(SIZE_MAX == number);

    snprintf(max, sizeof(max), "%zu", SIZE_MAX - 1);
    ptr = (const uint8_t *)max;
    testrun(parse_range_number(&ptr, (const uint8_t *)max + strlen(max),
                               &number));
    testrun(SIZE_MAX - 1 == number);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_extract_authority_host(void) {

    char out[64] = {0};
    uint16_t port = 0;
    bool is_ip = true;

    const uint8_t *name = (const uint8_t *)"example.org";

    testrun(!extract_authority_host(NULL, 11, out, sizeof(out), &port, &is_ip));
    testrun(!extract_authority_host(name, 0, out, sizeof(out), &port, &is_ip));
    testrun(!extract_authority_host(name, 11, NULL, sizeof(out), &port, &is_ip));
    testrun(!extract_authority_host(name, 11, out, 1, &port, &is_ip));

    // without the optional outputs
    testrun(extract_authority_host(name, 11, out, sizeof(out), NULL, NULL));
    testrun(0 == strcmp("example.org", out));

    // the name has to fit with its end
    memset(out, 'x', sizeof(out));
    testrun(!extract_authority_host(name, 11, out, 11, &port, &is_ip));
    testrun(extract_authority_host(name, 11, out, 12, &port, &is_ip));
    testrun(0 == strcmp("example.org", out));
    testrun(443 == port);
    testrun(!is_ip);

    // not more than the length given
    testrun(extract_authority_host(name, 7, out, sizeof(out), &port, &is_ip));
    testrun(0 == strcmp("example", out));
    testrun(443 == port);

    struct {

        const char *input;
        const char *host; // NULL: invalid
        uint16_t port;
        bool is_ip;

    } cases[] = {
        {"example.org", "example.org", 443, false},
        {"EXAMPLE.org", "EXAMPLE.org", 443, false},
        {"example.org:1", "example.org", 1, false},
        {"example.org:443", "example.org", 443, false},
        {"example.org:65535", "example.org", 65535, false},
        {"example.org:00080", "example.org", 80, false},
        {"localhost", "localhost", 443, false},
        {"a", "a", 443, false},
        {"127.0.0.1", "127.0.0.1", 443, true},
        {"127.0.0.1:8443", "127.0.0.1", 8443, true},
        {"[::1]", "::1", 443, true},
        {"[::1]:8443", "::1", 8443, true},
        {"[2001:db8::7]:65535", "2001:db8::7", 65535, true},

        // looks like an address, but is none
        {"127.0.0.256", "127.0.0.256", 443, false},
        // bracketed non-IPv6 literals MUST be rejected
        {"[example.org]", NULL, 0, false},
        {"[example.org]:80", NULL, 0, false},
        {"[example.com]", NULL, 0, false},
        {"[127.0.0.1]", NULL, 0, false},

        // no host
        {":80", NULL, 0, false},
        {"[]", NULL, 0, false},
        {"[]:80", NULL, 0, false},
        {"[", NULL, 0, false},

        // no port, or none which is one
        {"example.org:", NULL, 0, false},
        {"example.org:0", NULL, 0, false},
        {"example.org:65536", NULL, 0, false},
        {"example.org:123456", NULL, 0, false},
        {"example.org:000080", NULL, 0, false},
        {"example.org:8x", NULL, 0, false},
        {"example.org:-1", NULL, 0, false},
        {"example.org: 80", NULL, 0, false},
        {"example.org:80:80", NULL, 0, false},
        {"[::1]:", NULL, 0, false},
        {"[::1]:0", NULL, 0, false},
        {"[::1]:99999", NULL, 0, false},

        // an IPv6 address without brackets
        {"::1", NULL, 0, false},
        {"2001:db8::7", NULL, 0, false},

        // brackets which do not close, and something behind them
        {"[::1", NULL, 0, false},
        {"[::1]8443", NULL, 0, false},
        {"[::1]x:80", NULL, 0, false},

        // more than a host
        {"example.org/path", NULL, 0, false},
        {"user@example.org", NULL, 0, false},
        {"example.org?query", NULL, 0, false},
        {"example.org#fragment", NULL, 0, false},
        {"example.org\\path", NULL, 0, false},
        {"exam ple.org", NULL, 0, false},
        {" example.org", NULL, 0, false},
        {"example.org ", NULL, 0, false},
        {"example\t.org", NULL, 0, false},
        {"example\x7f.org", NULL, 0, false},
        {"ex\xc3\xa4mple.org", NULL, 0, false},
        {"[::1/64]", NULL, 0, false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        snprintf(out, sizeof(out), "unset");
        port = 1234;
        is_ip = !cases[i].is_ip;

        bool result = extract_authority_host((const uint8_t *)cases[i].input,
                                             strlen(cases[i].input), out,
                                             sizeof(out), &port, &is_ip);

        if (cases[i].host) {

            testrun(result);
            testrun(0 == strcmp(cases[i].host, out));
            testrun(cases[i].port == port);
            testrun(cases[i].is_ip == is_ip);

        } else {

            testrun(!result);
            testrun(0 == port);
            testrun(!is_ip);
        }
    }

    // a control character within the name, also a zero
    const uint8_t zero[] = {'a', 0, 'b'};
    testrun(!extract_authority_host(zero, sizeof(zero), out, sizeof(out),
                                    &port, &is_ip));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool host_matches(const Connection *conn, const char *host) {

    ov_http_header header = {
        .value = {.start = (const uint8_t *)host, .length = strlen(host)}};

    return host_header_matches_domain(conn, &header);
}

/*----------------------------------------------------------------------------*/

int test_host_header_matches_domain(void) {

    /* The Host of a request is the domain of the connection (the name
     * TLS was done for). (ov_io_test.c: another host is refused) */

    static Connection conn = {0};
    snprintf(conn.domain, sizeof(conn.domain), "%s", TEST_DOMAIN);

    ov_http_header header = {
        .value = {.start = (const uint8_t *)TEST_DOMAIN,
                  .length = strlen(TEST_DOMAIN)}};

    testrun(!host_header_matches_domain(NULL, &header));
    testrun(!host_header_matches_domain(&conn, NULL));
    testrun(host_header_matches_domain(&conn, &header));

    header.value.length = 0;
    testrun(!host_header_matches_domain(&conn, &header));

    header.value.start = NULL;
    header.value.length = 5;
    testrun(!host_header_matches_domain(&conn, &header));

    testrun(host_matches(&conn, TEST_DOMAIN));
    testrun(host_matches(&conn, "OpenVocs.TEST"));
    testrun(host_matches(&conn, TEST_DOMAIN ":443"));
    testrun(host_matches(&conn, TEST_DOMAIN ":8443"));

    testrun(!host_matches(&conn, "evil.test"));
    testrun(!host_matches(&conn, TEST_DOMAIN ".evil.test"));
    testrun(!host_matches(&conn, "evil." TEST_DOMAIN));
    testrun(!host_matches(&conn, "openvocs.tes"));
    testrun(!host_matches(&conn, TEST_DOMAIN "."));
    testrun(!host_matches(&conn, TEST_DOMAIN ":"));
    testrun(!host_matches(&conn, TEST_DOMAIN ":0"));
    testrun(!host_matches(&conn, TEST_DOMAIN ":port"));
    testrun(!host_matches(&conn, TEST_DOMAIN "/"));
    testrun(!host_matches(&conn, "user@" TEST_DOMAIN));
    testrun(!host_matches(&conn, "[" TEST_DOMAIN));
    testrun(!host_matches(&conn, " "));

    // no TLS: an IP address is no host of the domain
    testrun(!host_matches(&conn, "127.0.0.1"));
    testrun(!host_matches(&conn, "[::1]:8443"));

    /* TLS without a name of the client (the default domain): fail closed
     * when the connection socket is invalid or not a bound INET/INET6 socket */

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    conn.tls.ssl = SSL_new(ctx);
    testrun(conn.tls.ssl);

    conn.socket = -1;
    testrun(!ip_matches_local_socket(-1, "127.0.0.1", 443));
    testrun(!host_matches(&conn, "127.0.0.1"));
    testrun(!host_matches(&conn, "[::1]"));
    testrun(host_matches(&conn, TEST_DOMAIN));

    conn.socket = 0; // non-socket fd: getsockname fails -> fail closed
    testrun(!host_matches(&conn, "127.0.0.1"));
    testrun(!host_matches(&conn, "127.0.0.1:8443"));
    testrun(!host_matches(&conn, "[::1]"));
    testrun(!host_matches(&conn, "[2001:db8::7]:8443"));
    testrun(host_matches(&conn, TEST_DOMAIN));
    testrun(!host_matches(&conn, "evil.test"));
    testrun(!host_matches(&conn, "127.0.0.256"));
    testrun(!host_matches(&conn, "::1"));
    testrun(!host_matches(&conn, "[::1"));
    testrun(!host_matches(&conn, "127.0.0.1:0"));

    /* With a real bound local socket, non-SNI TLS allows matching local
     * IP/port and rejects foreign IP literals and mismatched ports so
     * arbitrary IPs cannot be reflected into CSP connect-src. */
    int bound = socket(AF_INET, SOCK_STREAM, 0);
    testrun(bound >= 0);
    struct sockaddr_in sin = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        .sin_port = 0,
    };
    socklen_t sin_len = sizeof(sin);
    testrun(0 == bind(bound, (struct sockaddr *)&sin, sizeof(sin)));
    testrun(0 == getsockname(bound, (struct sockaddr *)&sin, &sin_len));
    uint16_t local_port = ntohs(sin.sin_port);
    testrun(local_port != 0);

    conn.socket = bound;
    snprintf(conn.domain, sizeof(conn.domain), "%s", TEST_DOMAIN);
    conn.tls.sni_present = false;

    char host_buf[128] = {0};
    snprintf(host_buf, sizeof(host_buf), "127.0.0.1:%u", local_port);
    testrun(host_matches(&conn, host_buf));
    snprintf(host_buf, sizeof(host_buf), "[::ffff:127.0.0.1]:%u", local_port);
    testrun(host_matches(&conn, host_buf));

    // TLS with a name of the client: that one only
    conn.tls.sni_present = true;
    snprintf(host_buf, sizeof(host_buf), "127.0.0.1:%u", local_port);
    testrun(!host_matches(&conn, host_buf));
    testrun(!host_matches(&conn, "[::1]"));
    testrun(host_matches(&conn, TEST_DOMAIN ":8443"));

    // a connection without domain has no host except matching local IP w/o SNI
    conn.domain[0] = 0;
    testrun(!host_matches(&conn, TEST_DOMAIN));
    conn.tls.sni_present = false;
    testrun(!host_matches(&conn, TEST_DOMAIN));
    snprintf(host_buf, sizeof(host_buf), "127.0.0.1:%u", local_port);
    testrun(host_matches(&conn, host_buf));

    snprintf(conn.domain, sizeof(conn.domain), "%s", TEST_DOMAIN);

    /* Wrong IP or wrong port must be refused */
    snprintf(host_buf, sizeof(host_buf), "192.0.2.1:%u", local_port);
    testrun(!host_matches(&conn, host_buf));
    snprintf(host_buf, sizeof(host_buf), "[::1]:%u", local_port);
    testrun(!host_matches(&conn, host_buf));
    uint16_t other_port = (local_port == 65535) ? 65534 : (uint16_t)(local_port + 1);
    snprintf(host_buf, sizeof(host_buf), "127.0.0.1:%u", other_port);
    testrun(!host_matches(&conn, host_buf));
    if (local_port != 443)
        testrun(!host_matches(&conn, "127.0.0.1"));

    close(bound);
    conn.socket = -1;

    /* IPv6 loopback bound socket check (if IPv6 is enabled on host) */
    int bound6 = socket(AF_INET6, SOCK_STREAM, 0);
    if (bound6 >= 0) {
        struct sockaddr_in6 sin6 = {
            .sin6_family = AF_INET6,
            .sin6_addr = in6addr_loopback,
            .sin6_port = 0,
        };
        socklen_t sin6_len = sizeof(sin6);
        if (0 == bind(bound6, (struct sockaddr *)&sin6, sizeof(sin6)) &&
            0 == getsockname(bound6, (struct sockaddr *)&sin6, &sin6_len)) {
            uint16_t port6 = ntohs(sin6.sin6_port);
            conn.socket = bound6;
            conn.tls.sni_present = false;
            snprintf(host_buf, sizeof(host_buf), "[::1]:%u", port6);
            testrun(host_matches(&conn, host_buf));
            snprintf(host_buf, sizeof(host_buf), "[2001:db8::7]:%u", port6);
            testrun(!host_matches(&conn, host_buf));
        }
        close(bound6);
    }
    conn.socket = 0;

    SSL_free(conn.tls.ssl);
    conn.tls.ssl = NULL;
    SSL_CTX_free(ctx);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_websocket_origin_allowed(void) {

    /* (ov_io_test.c: the answers to an upgrade with the origin of
     * another site, without TLS, "null", two origins, none which is
     * required, and the one of the domain with a port) */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    static Connection conn = {0};
    conn.io = io;
    snprintf(conn.domain, sizeof(conn.domain), "%s", TEST_DOMAIN);

    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    testrun(ctx);
    SSL *ssl = SSL_new(ctx);
    testrun(ssl);

    struct {

        const char *host;
        const char *origin; // header lines
        bool tls;
        bool sni;
        bool require;
        bool allowed;

    } cases[] = {

        // no origin: a client which is no browser
        {TEST_DOMAIN, "", false, false, false, true},
        {TEST_DOMAIN, "", false, false, true, false},
        {TEST_DOMAIN, "X-Origin: https://" TEST_DOMAIN "\r\n", false, false,
         true, false},

        // the domain of the connection, with TLS (same host AND same port)
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN "\r\n", false, false, true,
         true},
        {TEST_DOMAIN ":443", "Origin: https://" TEST_DOMAIN "\r\n", false,
         false, true, true},
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN ":443\r\n", false, false,
         true, true},
        {TEST_DOMAIN ":8443", "Origin: https://" TEST_DOMAIN ":8443\r\n", false,
         false, true, true},
        {TEST_DOMAIN, "origin: HTTPS://OPENVOCS.test\r\n", false, false, false,
         true},
        // cross-port Origin mismatch MUST be rejected (RFC 6454 CSWSH)
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN ":8443\r\n", false, false,
         false, false},
        {TEST_DOMAIN ":8443", "Origin: https://" TEST_DOMAIN "\r\n", false,
         false, false, false},

        // bracketed non-IPv6 in Origin MUST be rejected
        {TEST_DOMAIN, "Origin: https://[" TEST_DOMAIN "]\r\n", false, false,
         false, false},
        {TEST_DOMAIN, "Origin: https://[example.com]\r\n", false, false, false,
         false},

        // not the domain
        {TEST_DOMAIN, "Origin: https://sub." TEST_DOMAIN "\r\n", false, false,
         false, false},
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN ".evil.test\r\n", false,
         false, false, false},
        {TEST_DOMAIN, "Origin: https://openvocs.tes\r\n", false, false, false,
         false},
        {TEST_DOMAIN, "Origin: https://evil.test@" TEST_DOMAIN "\r\n", false,
         false, false, false},

        // no origin of a site
        {TEST_DOMAIN, "Origin: https://\r\n", false, false, false, false},
        {TEST_DOMAIN, "Origin: https:/\r\n", false, false, false, false},
        {TEST_DOMAIN, "Origin: " TEST_DOMAIN "\r\n", false, false, false,
         false},
        {TEST_DOMAIN, "Origin: wss://" TEST_DOMAIN "\r\n", false, false, false,
         false},
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN "/\r\n", false, false,
         false, false},
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN ":0\r\n", false, false,
         false, false},
        {TEST_DOMAIN, "Origin: https://" TEST_DOMAIN ":x\r\n", false, false,
         false, false},

        // twice, also when both are the domain
        {TEST_DOMAIN,
         "Origin: https://" TEST_DOMAIN "\r\nOrigin: https://" TEST_DOMAIN
         "\r\n",
         false, false, false, false},

        /* Without a valid bound local socket (conn.socket == 0), non-SNI
         * IP-literal origins fail closed; bound socket cases are tested below */
        {"127.0.0.1:8443", "Origin: https://127.0.0.1:8443\r\n", true, false,
         true, false},
        {"127.0.0.1:8443", "Origin: https://127.0.0.1\r\n", true, false, false,
         false},
        {"[::1]:8443", "Origin: https://[::1]:8443\r\n", true, false, false,
         false},
        {"127.0.0.1", "Origin: https://127.0.0.2\r\n", true, false, false,
         false},
        {"127.0.0.1", "Origin: https://[::1]\r\n", true, false, false, false},
        {TEST_DOMAIN, "Origin: https://127.0.0.1\r\n", true, false, false,
         false},
        {"127.0.0.1", "Origin: https://evil.test\r\n", true, false, false,
         false},
        {"127.0.0.1", "Origin: https://" TEST_DOMAIN "\r\n", true, false, false,
         true},

        // not with a name of the client, and not without TLS
        {"127.0.0.1", "Origin: https://127.0.0.1\r\n", true, true, false,
         false},
        {"127.0.0.1", "Origin: https://127.0.0.1\r\n", false, false, false,
         false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        char request[1024] = {0};
        snprintf(request, sizeof(request),
                 "GET /events HTTP/1.1\r\nHost: %s\r\n%s\r\n", cases[i].host,
                 cases[i].origin);

        ov_buffer *buffer = NULL;
        ov_http_message *msg = parse_request(io, request, &buffer);
        testrun(msg);

        const ov_http_header *host = ov_http_header_get_unique(
            msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);
        testrun(host);

        conn.tls.ssl = cases[i].tls ? ssl : NULL;
        conn.tls.sni_present = cases[i].sni;
        conn.https.allow_missing_origin = !cases[i].require;

        testrun(cases[i].allowed == websocket_origin_allowed(&conn, msg, host));

        if (0 == i) {

            testrun(!websocket_origin_allowed(NULL, msg, host));
            testrun(!websocket_origin_allowed(&conn, NULL, host));
            testrun(!websocket_origin_allowed(&conn, msg, NULL));
        }

        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);
    }

    // a page of another server of the domain: https:// of csp.origins only
    {
        ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN);
        testrun(domain);
        snprintf(domain->config.csp.origin[0], OV_DOMAIN_CSP_ORIGIN_MAX,
                 "https://backup.test");
        snprintf(domain->config.csp.origin[1], OV_DOMAIN_CSP_ORIGIN_MAX,
                 "wss://other.test");

        struct {
            const char *origin;
            bool allowed;
        } other[] = {{"https://backup.test", true},
                     {"HTTPS://BACKUP.test", true},
                     {"https://backup.test:8443", false},
                     {"https://backup.tes", false},
                     {"https://other.test", false},
                     {"wss://other.test", false}};

        conn.tls.ssl = ssl;
        conn.tls.sni_present = true;
        conn.https.allow_missing_origin = false;

        for (size_t i = 0; i < sizeof(other) / sizeof(other[0]); i++) {

            char request[512] = {0};
            snprintf(request, sizeof(request),
                     "GET /ws HTTP/1.1\r\nHost: " TEST_DOMAIN
                     "\r\nOrigin: %s\r\n\r\n",
                     other[i].origin);

            ov_buffer *buffer = NULL;
            ov_http_message *msg = parse_request(io, request, &buffer);
            testrun(msg);
            const ov_http_header *host = ov_http_header_get_unique(
                msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);
            testrun(other[i].allowed ==
                    websocket_origin_allowed(&conn, msg, host));
            msg = ov_http_message_free(msg);
            buffer = ov_buffer_free(buffer);
        }

        memset(&domain->config.csp, 0, sizeof(domain->config.csp));
    }

    // a connection without domain has no origin
    conn.domain[0] = 0;
    conn.tls.ssl = NULL;
    conn.tls.sni_present = false;
    conn.https.allow_missing_origin = true;

    ov_buffer *buffer = NULL;
    ov_http_message *msg = parse_request(
        io,
        "GET / HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\nOrigin: https://"
        TEST_DOMAIN "\r\n\r\n",
        &buffer);
    testrun(msg);

    const ov_http_header *host = ov_http_header_get_unique(
        msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);
    testrun(host);
    testrun(!websocket_origin_allowed(&conn, msg, host));

    msg = ov_http_message_free(msg);
    buffer = ov_buffer_free(buffer);

    // local socket IP/port binding for no-SNI IP-literal origins
    {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        testrun(sock >= 0);
        struct sockaddr_in sa = {0};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = 0;
        testrun(0 == bind(sock, (struct sockaddr *)&sa, sizeof(sa)));
        socklen_t salen = sizeof(sa);
        testrun(0 == getsockname(sock, (struct sockaddr *)&sa, &salen));
        uint16_t bound_port = ntohs(sa.sin_port);
        testrun(bound_port > 0);

        conn.socket = sock;
        conn.tls.ssl = ssl;
        conn.tls.sni_present = false;
        conn.https.allow_missing_origin = false;
        snprintf(conn.domain, sizeof(conn.domain), "%s", TEST_DOMAIN);

        char req_ok[256] = {0};
        snprintf(req_ok, sizeof(req_ok),
                 "GET /events HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
                 "Origin: https://127.0.0.1:%u\r\n\r\n",
                 bound_port, bound_port);
        msg = parse_request(io, req_ok, &buffer);
        testrun(msg);
        host = ov_http_header_get_unique(msg->header, msg->config.header.capacity,
                                         OV_HTTP_KEY_HOST);
        testrun(host);
        testrun(websocket_origin_allowed(&conn, msg, host));
        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);

        // wrong IP (127.0.0.2 != 127.0.0.1) rejected
        char req_bad_ip[256] = {0};
        snprintf(req_bad_ip, sizeof(req_bad_ip),
                 "GET /events HTTP/1.1\r\nHost: 127.0.0.2:%u\r\n"
                 "Origin: https://127.0.0.2:%u\r\n\r\n",
                 bound_port, bound_port);
        msg = parse_request(io, req_bad_ip, &buffer);
        testrun(msg);
        host = ov_http_header_get_unique(msg->header, msg->config.header.capacity,
                                         OV_HTTP_KEY_HOST);
        testrun(host);
        testrun(!websocket_origin_allowed(&conn, msg, host));
        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);

        // wrong port rejected
        uint16_t other_port = (bound_port == 8443) ? 8444 : 8443;
        char req_bad_port[256] = {0};
        snprintf(req_bad_port, sizeof(req_bad_port),
                 "GET /events HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n"
                 "Origin: https://127.0.0.1:%u\r\n\r\n",
                 other_port, other_port);
        msg = parse_request(io, req_bad_port, &buffer);
        testrun(msg);
        host = ov_http_header_get_unique(msg->header, msg->config.header.capacity,
                                         OV_HTTP_KEY_HOST);
        testrun(host);
        testrun(!websocket_origin_allowed(&conn, msg, host));
        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);

        // invalid socket (-1) fails closed even with matching IP/port
        conn.socket = -1;
        msg = parse_request(io, req_ok, &buffer);
        testrun(msg);
        host = ov_http_header_get_unique(msg->header, msg->config.header.capacity,
                                         OV_HTTP_KEY_HOST);
        testrun(host);
        testrun(!websocket_origin_allowed(&conn, msg, host));
        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);

        conn.socket = 0;
        close(sock);

        // IPv6 loopback bound socket check (if IPv6 is enabled on host)
        int sock6 = socket(AF_INET6, SOCK_STREAM, 0);
        if (sock6 >= 0) {
            struct sockaddr_in6 sa6 = {0};
            sa6.sin6_family = AF_INET6;
            sa6.sin6_addr = in6addr_loopback;
            sa6.sin6_port = 0;
            socklen_t salen6 = sizeof(sa6);
            if (0 == bind(sock6, (struct sockaddr *)&sa6, sizeof(sa6)) &&
                0 == getsockname(sock6, (struct sockaddr *)&sa6, &salen6)) {
                uint16_t port6 = ntohs(sa6.sin6_port);
                conn.socket = sock6;
                char req6[256] = {0};
                snprintf(req6, sizeof(req6),
                         "GET /events HTTP/1.1\r\nHost: [::1]:%u\r\n"
                         "Origin: https://[::1]:%u\r\n\r\n",
                         port6, port6);
                msg = parse_request(io, req6, &buffer);
                testrun(msg);
                host = ov_http_header_get_unique(
                    msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);
                testrun(host);
                testrun(websocket_origin_allowed(&conn, msg, host));
                msg = ov_http_message_free(msg);
                buffer = ov_buffer_free(buffer);
            }
            conn.socket = 0;
            close(sock6);
        }
    }

    SSL_free(ssl);
    SSL_CTX_free(ctx);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_path_resolution(void) {

    /* Which file a request is for, and that none is one outside of the
     * document root. (ov_io_test.c: a link out of the document root, a
     * FIFO, a path too long for "index.html") */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    struct {

        const char *target;
        int status;
        const char *body;

    } cases[] = {

        {"/file.txt", 200, "0123456789"},
        {"/sub/deep.txt", 200, "DEEP"},
        {"/dir.d/plain", 200, "PLAIN"},
        {"/.hidden", 404, NULL},
        {"/.git/config", 404, NULL},
        {"/sub/.env", 404, NULL},
        {"/.well-known/test.txt", 200, "WELLKNOWN"},
        {"/.well-known/.secret", 404, NULL},
        {"/.well-known", 404, NULL},
        {"/two.dots.txt", 200, "DOTS"},
        // proxy-style absolute-form / authority URIs rejected
        {"http://" TEST_DOMAIN "/file.txt", 404, NULL},
        {"//evil.test/file.txt", 404, NULL},

        // a directory is its index.html, if asked for as directory
        {"/", 200, "INDEX"},
        {"/index.html", 200, "INDEX"},
        {"/sub/", 200, "SUBINDEX"},
        {"/sub", 404, NULL},
        {"/noindex/", 404, NULL},
        {"/noindex", 404, NULL},
        {"/dir.d", 404, NULL},

        // a file is no directory
        {"/file.txt/", 404, NULL},
        {"/file.txt/index.html", 404, NULL},
        {"/file.txt/..", 200, "INDEX"},

        // not there
        {"/missing.txt", 404, NULL},
        {"/missing/", 404, NULL},
        {"/missing/file.txt", 404, NULL},
        {"/sub/missing.txt", 404, NULL},
        {"/FILE.TXT/x", 404, NULL},
        {"/file.tx", 404, NULL},
        {"/file.txtx", 404, NULL},
        {"/index.htm", 404, NULL},

        // dot segments are removed, within the document root
        {"/./file.txt", 200, "0123456789"},
        {"/sub/../file.txt", 200, "0123456789"},
        {"/sub/./deep.txt", 200, "DEEP"},
        {"/sub/../sub/deep.txt", 200, "DEEP"},
        {"/sub/..", 200, "INDEX"},
        {"/sub/../", 200, "INDEX"},
        {"/sub/.", 200, "SUBINDEX"},
        {"/missing/../file.txt", 200, "0123456789"},

        // and do not lead out of it
        {"/../secret.txt", 404, NULL},
        {"/../../secret.txt", 404, NULL},
        {"/sub/../../secret.txt", 404, NULL},
        {"/../www-evil/secret.txt", 404, NULL},
        {"/../www/file.txt", 404, NULL},
        {"/sub/../../www/file.txt", 404, NULL},
        {"/../../../../../../../../../../etc/passwd", 404, NULL},

        // more of them than the path has segments: no path at all
        {"/..", 404, NULL},
        {"/../", 404, NULL},
        {"/../file.txt", 404, NULL},

        // neither do encoded ones, which are names of files
        {"/%2e%2e/secret.txt", 404, NULL},
        {"/..%2fsecret.txt", 404, NULL},
        {"/%2e%2e%2f%2e%2e%2fetc/passwd", 404, NULL},

        // internal symlinks are rejected (O_NOFOLLOW prevents TOCTOU/symlink abuse)
        {"/link_inside", 404, NULL},
        {"/link_sub/deep.txt", 404, NULL},
        {"/link_sub/", 404, NULL},
        {"/link_nowhere", 404, NULL},

        /* A link out of it is not followed, also not to a directory whose
         * name starts with the name of the document root */
        {"/link_outside", 404, NULL},
        {"/link_prefix", 404, NULL},
        {"/link_dir/secret.txt", 404, NULL},
        {"/link_dir/", 404, NULL},
        {"/link_dir/../www/file.txt", 404, NULL},
    };

    const char *methods[] = {"GET", "HEAD"};

    for (size_t m = 0; m < 2; m++) {

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

            int status = fetch(io, methods[m], cases[i].target, NULL);

            testrun(cases[i].status == status);
            testrun(NULL == strstr(answer, SECRET));

            // answered, the connection is open for the next request
            testrun(fetched.result);
            testrun(fetched.open);

            if (200 == status) {

                char length[32] = {0};
                snprintf(length, sizeof(length), "%zu", strlen(cases[i].body));
                testrun(answer_header_is("Content-Length", length));

                if (0 == m) {
                    testrun(strlen(cases[i].body) == answer_body_size());
                    testrun(0 == strcmp(cases[i].body, answer_body()));
                } else {
                    testrun(0 == answer_body_size());
                }

            } else {

                testrun(answer_is_empty(404));
                testrun(0 == strncmp(answer, "HTTP/1.1 404 Not Found\r\n", 24));
            }
        }
    }

    // a document root with a slash at its end

    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN);
    testrun(domain);

    snprintf(domain->config.path, PATH_MAX, "%s/", test_root);
    testrun(200 == fetch(io, "GET", "/file.txt", NULL));
    testrun(0 == strcmp("0123456789", answer_body()));
    testrun(200 == fetch(io, "GET", "/", NULL));
    testrun(0 == strcmp("INDEX", answer_body()));
    testrun(404 == fetch(io, "GET", "/../secret.txt", NULL));

    // one which is a link
    snprintf(domain->config.path, PATH_MAX, "%s/link_sub", test_root);
    testrun(200 == fetch(io, "GET", "/deep.txt", NULL));
    testrun(0 == strcmp("DEEP", answer_body()));
    testrun(404 == fetch(io, "GET", "/../file.txt", NULL));
    testrun(404 == fetch(io, "GET", "/file.txt", NULL));

    // one within the other: the files of the one above are not served
    snprintf(domain->config.path, PATH_MAX, "%s/sub", test_root);
    testrun(200 == fetch(io, "GET", "/", NULL));
    testrun(0 == strcmp("SUBINDEX", answer_body()));
    testrun(404 == fetch(io, "GET", "/../file.txt", NULL));
    testrun(404 == fetch(io, "GET", "/../index.html", NULL));

    // one which is not there, a file, and none at all
    snprintf(domain->config.path, PATH_MAX, "%s/missing", test_root);
    testrun(404 == fetch(io, "GET", "/", NULL));
    testrun(404 == fetch(io, "HEAD", "/file.txt", NULL));
    testrun(fetched.result);
    testrun(fetched.open);

    snprintf(domain->config.path, PATH_MAX, "%s/file.txt", test_root);
    testrun(404 == fetch(io, "GET", "/", NULL));
    testrun(404 == fetch(io, "GET", "/..", NULL));

    domain->config.path[0] = 0;
    testrun(404 == fetch(io, "GET", test_root, NULL));
    testrun(404 == fetch(io, "GET", "/", NULL));
    testrun(404 == fetch(io, "HEAD", "/etc/passwd", NULL));

    snprintf(domain->config.path, PATH_MAX, "%s", test_root);

    // the functions of GET and HEAD, for a connection without domain

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    snprintf(conn->domain, sizeof(conn->domain), "unknown.test");

    ov_buffer *buffer = NULL;
    ov_http_message *msg = parse_request(
        io, "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n", &buffer);
    testrun(msg);

    testrun(process_get(conn, msg));
    testrun(read_answer(io, conn->socket, peer));
    testrun(answer_is_empty(404));

    testrun(process_head(conn, msg));
    testrun(read_answer(io, conn->socket, peer));
    testrun(answer_is_empty(404));
    testrun(!conn->closing);

    // nobody to answer to
    close(peer);
    testrun(!process_get(conn, msg));
    testrun(conn->closing);

    msg = ov_http_message_free(msg);
    buffer = ov_buffer_free(buffer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_not_found(void) {

    /* A file which is not there is answered with 404, and the connection
     * stays open: the requests behind it are answered as well */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    // (1) one by one

    testrun(http_input(io, socket,
                       "GET /missing.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(has_connection(io, socket));
    testrun(!conn->closing);
    testrun(conn->established);
    testrun(1 == conn->messages);
    testrun(OV_IO_WEB_CONNECTION == conn->type);
    testrun(NULL == conn->io_data.in.buffer);

    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    testrun(0 == strncmp(answer, "HTTP/1.1 404 Not Found\r\n", 24));
    testrun(NULL == answer_header("Content-Type"));
    testrun(NULL == answer_header("Connection"));

    testrun(http_input(io, socket,
                       "HEAD /missing.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    testrun(2 == conn->messages);

    testrun(http_input(io, socket,
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(200 == answer_status());
    testrun(0 == strcmp("0123456789", answer_body()));
    testrun(3 == conn->messages);

    // (2) the version of the request is the one of the answer (keep-alive for HTTP/1.0)

    testrun(http_input(io, socket,
                       "GET /missing.txt HTTP/1.0\r\nHost: " TEST_DOMAIN
                       "\r\nConnection: keep-alive\r\n\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(0 == strncmp(answer, "HTTP/1.0 404 Not Found\r\n", 24));
    testrun(answer_is_empty(404));
    testrun(!conn->closing);

    // (3) a range of a file which is not there is no range

    testrun(http_input(io, socket,
                       "GET /missing.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\nRange: bytes=0-1\r\n\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    testrun(NULL == answer_header("Content-Range"));

    // (4) all at once: answered in the order of the requests

    testrun(http_input(io, socket,
                       "GET /missing.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"
                       "GET /sub/deep.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"
                       "HEAD /sub HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n"
                       "GET /link_outside HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));

    testrun(has_connection(io, socket));
    testrun(!conn->closing);
    testrun(10 == conn->messages);
    testrun(NULL == conn->io_data.in.buffer);
    testrun(0 == conn->io_data.in.offset);

    testrun(read_answer(io, socket, peer));

    const int expected[] = {404, 200, 404, 404, 200};
    const char *bodies[] = {"", "DEEP", "", "", "0123456789"};

    const char *next = answer;

    for (size_t i = 0; i < 5; i++) {

        int major = 0, minor = 0, status = 0;

        testrun(next);
        testrun(3 == sscanf(next, "HTTP/%d.%d %d ", &major, &minor, &status));
        testrun(expected[i] == status);

        const char *body = strstr(next, "\r\n\r\n");
        testrun(body);
        body += 4;

        testrun(0 == strncmp(body, bodies[i], strlen(bodies[i])));
        next = body + strlen(bodies[i]);
    }

    // nothing behind the last answer
    testrun(next == answer + answer_size);
    testrun(NULL == strstr(answer, SECRET));

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_and_head(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    // (1) the answers are the same, but for the body

    static char head[8192] = {0};

    testrun(200 == fetch(io, "HEAD", "/file.txt", NULL));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(0 == strncmp(answer, "HTTP/1.1 200 OK\r\n", 17));
    testrun(answer_body());
    testrun(0 == answer_body_size());
    testrun(answer_header_is("Content-Length", "10"));
    testrun(answer_header_is("Accept-Ranges", "bytes"));
    testrun(answer_header_is("server", "testserver"));
    testrun(answer_header_is("X-Content-Type-Options", "nosniff"));
    testrun(answer_header_is("X-Frame-Options", "DENY"));
    testrun(answer_header_is("Referrer-Policy", "no-referrer"));
    testrun(answer_header("Strict-Transport-Security"));
    testrun(answer_header("Content-Security-Policy"));
    testrun(answer_header("Content-Type"));
    testrun(NULL == answer_header("Content-Range"));

    const char *date = answer_header("Date");
    testrun(date);
    testrun(NULL != strstr(date, "GMT"));

    testrun(answer_size < sizeof(head));
    memcpy(head, answer, answer_size + 1);
    size_t head_size = answer_size;

    testrun(200 == fetch(io, "GET", "/file.txt", NULL));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(10 == answer_body_size());
    testrun(0 == strcmp("0123456789", answer_body()));
    testrun(answer_size == head_size + 10);

    // (the date is the only header which MAY differ)
    const char *head_date = strstr(head, "\r\nDate:");
    const char *get_date = strstr(answer, "\r\nDate:");
    testrun(head_date && get_date);
    testrun((head_date - head) == (get_date - answer));
    testrun(0 == memcmp(head, answer, (size_t)(head_date - head)));

    const char *head_rest = strstr(head_date + 2, "\r\n");
    const char *get_rest = strstr(get_date + 2, "\r\n");
    testrun(head_rest && get_rest);
    testrun(0 == strncmp(head_rest, get_rest, strlen(head_rest)));

    // (2) HTTP/1.0 is answered as well

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(http_input(io, socket,
                       "GET /file.txt HTTP/1.0\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(200 == answer_status());
    testrun(0 == strcmp("0123456789", answer_body()));
    testrun(has_connection(io, socket));
    testrun(conn->closing);
    testrun(ov_io_close(io, socket));
    close(peer);

    // other methods are not
    /* ... answered (they were closed without an answer): 405 for a method
     * which is known, with the ones allowed, 501 for any other one. Then
     * the connection is closed. */

    const char *methods[] = {"POST",  "PUT",   "DELETE", "OPTIONS",
                             "TRACE", "PATCH", "FOO",    "GETS"};

    for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {

        const bool known = (i < 6);

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        char request[200] = {0};
        snprintf(request, sizeof(request),
                 "%s /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                 "\r\nContent-Length: 0\r\n\r\n"
                 "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n",
                 methods[i]);

        testrun(http_input(io, socket, request));
        testrun(read_answer(io, socket, peer));
        testrun((known ? 405 : 501) == answer_status());
        testrun(answer_header_is("Connection", "close"));
        testrun(answer_header_is("Content-Length", "0"));
        testrun(0 == answer_body_size());

        if (known)
            testrun(answer_header_is("Allow", "GET, HEAD"));
        else
            testrun(NULL == answer_header("Allow"));

        // the request behind it is not answered
        testrun(NULL == strstr(answer, "0123456789"));
        testrun(1 == conn->messages);
        testrun(conn->closing);

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // (3) a file without content

    testrun(200 == fetch(io, "GET", "/empty.txt", NULL));
    testrun(fetched.result);
    testrun(answer_header_is("Content-Length", "0"));
    testrun(answer_body());
    testrun(0 == answer_body_size());

    testrun(200 == fetch(io, "HEAD", "/empty.txt", NULL));
    testrun(answer_header_is("Content-Length", "0"));
    testrun(0 == answer_body_size());

    // (4) a file of more than the socket takes at once: each byte, in order

    testrun(200 == fetch(io, "GET", "/large.bin", NULL));
    testrun(fetched.result);
    testrun(fetched.open);

    char length[32] = {0};
    snprintf(length, sizeof(length), "%i", LARGE_SIZE);
    testrun(answer_header_is("Content-Length", length));
    testrun(LARGE_SIZE == answer_body_size());

    const char *body = answer_body();
    bool same = true;

    for (size_t i = 0; i < LARGE_SIZE; i++) {

        if ((uint8_t)body[i] != large_byte(i)) {
            same = false;
            break;
        }
    }

    testrun(same);

    testrun(200 == fetch(io, "HEAD", "/large.bin", NULL));
    testrun(answer_header_is("Content-Length", length));
    testrun(0 == answer_body_size());

    // (5) a query is not a part of the name of the file

    testrun(200 == fetch(io, "GET", "/file.txt?version=2", NULL));
    testrun(0 == strcmp("0123456789", answer_body()));
    testrun(200 == fetch(io, "GET", "/?a=/../secret.txt", NULL));
    testrun(0 == strcmp("INDEX", answer_body()));
    testrun(200 == fetch(io, "HEAD", "/sub/?x", NULL));
    testrun(answer_header_is("Content-Length", "8"));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_mime_types(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    struct {

        const char *target;
        const char *type;       // of the file
        const char *range_type; // of a part of it

    } cases[] = {
        {"/index.html", "text/html", "text/html"},
        {"/", "text/html", "text/html"},
        {"/sub/", "text/html", "text/html"},
        {"/page.HTML", "text/html", "text/html"},
        {"/style.css", "text/css", "text/css"},
        {"/app.js", "text/javascript", "text/javascript"},
        {"/data.json", "application/json", "application/json"},
        {"/file.txt", "text/plain", "text/plain"},
        {"/two.dots.txt", "text/plain", "text/plain"},

        // unknown, and none: no text, whole or a part of it
        {"/archive.zzz", "application/octet-stream", "application/octet-stream"},
        {"/noext", "application/octet-stream", "application/octet-stream"},
        {"/dir.d/plain", "application/octet-stream", "application/octet-stream"},
        {"/plainfile", "application/octet-stream", "application/octet-stream"},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        testrun(200 == fetch(io, "GET", cases[i].target, NULL));
        const char *type = answer_header("Content-Type");
        testrun(type);
        testrun(0 == strncmp(type, cases[i].type, strlen(cases[i].type)));

        testrun(200 == fetch(io, "HEAD", cases[i].target, NULL));
        type = answer_header("Content-Type");
        testrun(type);
        testrun(0 == strncmp(type, cases[i].type, strlen(cases[i].type)));

        testrun(206 ==
                fetch(io, "GET", cases[i].target, "Range: bytes=0-0\r\n"));
        type = answer_header("Content-Type");
        testrun(type);
        testrun(0 == strncmp(type, cases[i].range_type,
                             strlen(cases[i].range_type)));
        testrun(answer_header_is("X-Content-Type-Options", "nosniff"));
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_range_requests(void) {

    /* (ov_io_test.c: parts of a file of 10 bytes, a range behind it, two
     * ranges, a range for HEAD) */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    // (1) the answer to a range

    testrun(206 == fetch(io, "GET", "/file.txt", "Range: bytes=3-5\r\n"));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(0 == strncmp(answer, "HTTP/1.1 206 Partial Content\r\n", 30));
    testrun(answer_header_is("Content-Length", "3"));
    testrun(answer_header_is("Content-Range", "bytes 3-5/10"));
    testrun(answer_header_is("server", "testserver"));
    testrun(answer_header_is("X-Frame-Options", "DENY"));
    testrun(answer_header("Date"));
    testrun(3 == answer_body_size());
    testrun(0 == strcmp("345", answer_body()));

    // the name of the header in any case
    testrun(206 == fetch(io, "GET", "/file.txt", "range: bytes=-1\r\n"));
    testrun(answer_header_is("Content-Range", "bytes 9-9/10"));
    testrun(0 == strcmp("9", answer_body()));

    // the whole file as a range
    testrun(206 == fetch(io, "GET", "/file.txt", "Range: bytes=0-\r\n"));
    testrun(answer_header_is("Content-Range", "bytes 0-9/10"));
    testrun(0 == strcmp("0123456789", answer_body()));

    // (2) a range which is not to be satisfied

    testrun(416 == fetch(io, "GET", "/file.txt", "Range: bytes=10-20\r\n"));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(0 ==
            strncmp(answer, "HTTP/1.1 416 Range Not Satisfiable\r\n", 36));
    testrun(answer_is_empty(416));
    testrun(answer_header_is("Content-Range", "bytes */10"));

    testrun(416 == fetch(io, "GET", "/file.txt", "Range: bytes=-0\r\n"));
    testrun(answer_header_is("Content-Range", "bytes */10"));

    // each range of a file without content
    testrun(416 == fetch(io, "GET", "/empty.txt", "Range: bytes=0-\r\n"));
    testrun(answer_is_empty(416));
    testrun(answer_header_is("Content-Range", "bytes */0"));
    testrun(416 == fetch(io, "GET", "/empty.txt", "Range: bytes=-1\r\n"));
    testrun(answer_header_is("Content-Range", "bytes */0"));
    testrun(416 == fetch(io, "GET", "/empty.txt", "Range: bytes=0-0\r\n"));

    // (3) a range which is none: the whole file

    const char *ignored[] = {
        "Range: bytes=5-3\r\n",     "Range: bytes=\r\n",
        "Range: bytes=-\r\n",       "Range: bytes=a-b\r\n",
        "Range: bytes=0-1,\r\n",    "Range: bytes=0-1,3-4\r\n",
        "Range: bytes=20-,0-1\r\n", "Range: items=0-1\r\n",
        "Range: BYTES=0-1\r\n",     "Range: 0-1\r\n",
        "Range: bytes=0-1x\r\n",    "Range: bytes=0 - 1\r\n",
        "X-Range: bytes=0-1\r\n",   "If-Range: bytes=0-1\r\n",
    };

    for (size_t i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {

        testrun(200 == fetch(io, "GET", "/file.txt", ignored[i]));
        testrun(fetched.result);
        testrun(answer_header_is("Content-Length", "10"));
        testrun(answer_header_is("Accept-Ranges", "bytes"));
        testrun(NULL == answer_header("Content-Range"));
        testrun(0 == strcmp("0123456789", answer_body()));
    }

    // (4) a part from within a file which is read in parts

    testrun(206 ==
            fetch(io, "GET", "/large.bin", "Range: bytes=65530-65545\r\n"));
    testrun(answer_header_is("Content-Length", "16"));
    testrun(answer_header_is("Content-Range", "bytes 65530-65545/200000"));
    testrun(16 == answer_body_size());

    for (size_t i = 0; i < 16; i++)
        testrun((uint8_t)answer_body()[i] == large_byte(65530 + i));

    testrun(206 == fetch(io, "GET", "/large.bin", "Range: bytes=-150000\r\n"));
    testrun(answer_header_is("Content-Range", "bytes 50000-199999/200000"));
    testrun(150000 == answer_body_size());
    testrun((uint8_t)answer_body()[0] == large_byte(50000));
    testrun((uint8_t)answer_body()[149999] == large_byte(199999));

    // (5) a range is one of a file which is served

    testrun(404 == fetch(io, "GET", "/link_outside", "Range: bytes=0-3\r\n"));
    testrun(NULL == strstr(answer, "TOP"));
    testrun(404 == fetch(io, "GET", "/sub", "Range: bytes=0-3\r\n"));

    // (6) the functions which read and send the part

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);

    ov_buffer *buffer = NULL;
    ov_http_message *msg = parse_request(
        io, "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n", &buffer);
    testrun(msg);

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/file.txt", test_root);

    int fd = open(path, O_RDONLY);
    testrun(-1 != fd);

    testrun(!answer_range(conn, -1, path, msg, 10, 0, 1));
    testrun(!answer_range(conn, fd, path, msg, 10, 2, 1));
    testrun(!answer_range(conn, fd, path, msg, 10, 0, 10));
    testrun(!answer_range(conn, fd, path, msg, 10, 10, 10));

    // more than the file has
    testrun(!answer_range(conn, fd, path, msg, 20, 5, 15));
    testrun(0 == read_answer(io, conn->socket, peer));
    testrun(!conn->closing);

    testrun(answer_range(conn, fd, path, msg, 10, 9, 9));
    testrun(read_answer(io, conn->socket, peer));
    testrun(206 == answer_status());
    testrun(answer_header_is("Content-Range", "bytes 9-9/10"));
    testrun(0 == strcmp("9", answer_body()));

    uint8_t *slice = (uint8_t *)path;

    testrun(!read_fd_slice(-1, 0, 1, &slice));
    testrun(!read_fd_slice(fd, 0, 1, NULL));
    testrun(!read_fd_slice(fd, 0, (size_t)OV_IO_HTTP_MAX_FILE_SIZE + 1, &slice));

    // nothing to read is no slice
    testrun(read_fd_slice(fd, 0, 0, &slice));
    testrun(NULL == slice);
    testrun(read_fd_slice(fd, 100, 0, &slice));
    testrun(NULL == slice);

    testrun(read_fd_slice(fd, 4, 3, &slice));
    testrun(slice);
    testrun(0 == memcmp("456", slice, 3));
    slice = ov_data_pointer_free(slice);

    testrun(read_fd_slice(fd, 0, 10, &slice));
    testrun(slice);
    testrun(0 == memcmp("0123456789", slice, 10));
    slice = ov_data_pointer_free(slice);

    // the file is shorter than expected
    slice = (uint8_t *)path;
    testrun(!read_fd_slice(fd, 5, 6, &slice));
    testrun(NULL == slice);
    testrun(!read_fd_slice(fd, 10, 1, &slice));
    testrun(NULL == slice);

    close(fd);

    msg = ov_http_message_free(msg);
    buffer = ov_buffer_free(buffer);
    testrun(ov_io_close(io, conn->socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_oversized_file(void) {

    /* A file of more than OV_IO_HTTP_MAX_FILE_SIZE is not read into
     * memory: 413, and the connection stays open */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    char size[32] = {0};
    snprintf(size, sizeof(size), "%u", OV_IO_HTTP_MAX_FILE_SIZE + 1);

    testrun(413 == fetch(io, "GET", "/huge.bin", NULL));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(0 == strncmp(answer, "HTTP/1.1 413 Payload Too Large\r\n", 32));
    testrun(answer_is_empty(413));
    testrun(NULL == answer_header("Content-Range"));

    // HEAD enforces OV_IO_HTTP_MAX_FILE_SIZE consistently with GET
    testrun(413 == fetch(io, "HEAD", "/huge.bin", NULL));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(answer_is_empty(413));
    (void)size;

    // and a part of it is served, if that is not too large itself
    testrun(206 == fetch(io, "GET", "/huge.bin", "Range: bytes=16777210-\r\n"));
    testrun(fetched.result);
    testrun(answer_header_is("Content-Length", "7"));
    testrun(answer_header_is("Content-Range", "bytes 16777210-16777216/16777217"));
    testrun(7 == answer_body_size());
    testrun(0 == memcmp("\0\0\0\0\0\0\0", answer_body(), 7));

    testrun(206 == fetch(io, "GET", "/huge.bin", "Range: bytes=100-199\r\n"));
    testrun(answer_header_is("Content-Length", "100"));
    testrun(100 == answer_body_size());

    testrun(413 == fetch(io, "GET", "/huge.bin", "Range: bytes=0-\r\n"));
    testrun(fetched.result);
    testrun(fetched.open);
    testrun(answer_is_empty(413));

    testrun(413 == fetch(io, "GET", "/huge.bin", "Range: bytes=-16777217\r\n"));
    testrun(answer_is_empty(413));

    // a range which is none is the whole file
    testrun(413 == fetch(io, "GET", "/huge.bin", "Range: bytes=5-1\r\n"));
    testrun(answer_is_empty(413));

    testrun(416 == fetch(io, "GET", "/huge.bin", "Range: bytes=16777217-\r\n"));
    testrun(answer_header_is("Content-Range", "bytes */16777217"));

    // the requests behind it are answered

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(http_input(io, socket,
                       "GET /huge.bin HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(413 == answer_status());

    const char *second = strstr(answer_body(), "HTTP/1.1 200 OK\r\n");
    testrun(second == answer_body());
    testrun(NULL != strstr(second, "\r\n\r\n0123456789"));

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct https_record {

    ov_io *io;

    int calls;
    int closed;

    int socket;
    char domain[64];
    char path[PATH_MAX];
    char method[16];
    char uri[64];

    bool result;
    bool close_connection;

} https_record;

/*----------------------------------------------------------------------------*/

static bool record_https(void *userdata, int socket, const char *domain,
                         const char *path, const ov_http_message *msg) {

    https_record *r = (https_record *)userdata;

    r->calls++;
    r->socket = socket;

    snprintf(r->domain, sizeof(r->domain), "%s", domain ? domain : "(null)");
    snprintf(r->path, sizeof(r->path), "%s", path ? path : "(null)");
    snprintf(r->method, sizeof(r->method), "%.*s",
             (int)msg->request.method.length, msg->request.method.start);
    snprintf(r->uri, sizeof(r->uri), "%.*s", (int)msg->request.uri.length,
             msg->request.uri.start);

    if (r->close_connection)
        ov_io_close(r->io, socket);

    return r->result;
}

/*----------------------------------------------------------------------------*/

static void record_https_close(void *userdata, int socket) {

    UNUSED(socket);

    https_record *r = (https_record *)userdata;
    r->closed++;
}

/*----------------------------------------------------------------------------*/

int test_process_https_input(void) {

    static https_record data = {0};

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);
    data.io = io;

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;
    uint64_t id = conn->id;

    // (1) nothing to process

    testrun(process_https_input(io, socket, id));
    testrun(process_https_input(io, socket, id + 1));
    testrun(process_https_input(io, socket + 1000, id));
    testrun(0 == read_answer(io, socket, peer));
    testrun(!conn->established);

    // (2) a request in parts: answered when it is complete

    testrun(http_input(io, socket, "GET /fi"));
    testrun(http_input(io, socket, "le.txt HTTP/1.1\r\nHo"));
    testrun(http_input(io, socket, "st: " TEST_DOMAIN "\r\n"));
    testrun(0 == read_answer(io, socket, peer));
    testrun(!conn->established);
    testrun(0 == conn->messages);
    testrun(conn->io_data.in.buffer);

    // with the start of the next one
    testrun(http_input(io, socket, "\r\nHEAD /sub/"));
    testrun(conn->established);
    testrun(1 == conn->messages);
    testrun(read_answer(io, socket, peer));
    testrun(200 == answer_status());
    testrun(0 == strcmp("0123456789", answer_body()));

    // the rest of the input is kept, at the start of the buffer
    testrun(conn->io_data.in.buffer);
    testrun(0 == conn->io_data.in.offset);
    testrun(10 == conn->io_data.in.buffer->length);
    testrun(0 == memcmp("HEAD /sub/", conn->io_data.in.buffer->start, 10));

    testrun(http_input(io, socket,
                       " HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n"));
    testrun(2 == conn->messages);
    testrun(NULL == conn->io_data.in.buffer);
    testrun(read_answer(io, socket, peer));
    testrun(200 == answer_status());
    testrun(answer_header_is("Content-Length", "8"));
    testrun(0 == answer_body_size());

    // (3) a connection which is closing: the input is dropped

    conn->closing = true;
    testrun(http_input(io, socket,
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(2 == conn->messages);
    testrun(0 == read_answer(io, socket, peer));
    testrun(has_connection(io, socket));
    conn->closing = false;

    testrun(ov_io_close(io, socket));
    close(peer);

    /* (4) requests of another host: answered with 400, then the connection
     * is closed (it was closed without an answer) */

    const char *bad_host[] = {

        // no host, two of them, and not the one of the domain
        "GET /file.txt HTTP/1.1\r\n\r\n",
        "GET /file.txt HTTP/1.0\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\nHost: " TEST_DOMAIN
        "\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHost: evil.test\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN ".evil.test\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN ":0\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "/\r\n\r\n",
        "HEAD /file.txt HTTP/1.1\r\nHost: evil.test\r\n\r\n",
        "GET /missing.txt HTTP/1.1\r\nHost: evil.test\r\n\r\n",

        // the host of the URI is not the host of the request
        "GET /file.txt HTTP/1.1\r\nX-Host: " TEST_DOMAIN "\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(bad_host) / sizeof(bad_host[0]); i++) {

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(http_input(io, socket, bad_host[i]));
        testrun(read_answer(io, socket, peer));
        testrun(400 == answer_status());
        testrun(answer_header_is("Connection", "close"));
        testrun(answer_header_is("Content-Length", "0"));
        testrun(0 == answer_body_size());

        // closed once the answer is sent
        testrun(has_connection(io, socket));
        testrun(conn->closing);

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // a header line of some size (cookies), and one which is too long

    for (size_t size = 4000; size <= 9000; size += 5000) {

        char *request = calloc(1, size + 200);
        testrun(request);
        int n = sprintf(request, "GET /none HTTP/1.1\r\nHost: " TEST_DOMAIN
                                 "\r\nCookie: ");
        memset(request + n, 'a', size);
        strcpy(request + n + size, "\r\n\r\n");

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(http_input(io, socket, request));
        free(request);

        testrun(0 < read_answer(io, socket, peer));
        testrun(strstr(answer, (4000 == size) ? "HTTP/1.1 404 "
                                              : "HTTP/1.1 431 "));
        testrun((4000 != size) == conn->closing);
        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // a line of the limit, its end in parts; and too many lines

    for (size_t i = 0; i < 2; i++) {

        char request[9000] = "GET /none HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n";
        size_t n = strlen(request);

        if (0 == i) {

            memcpy(request + n, "Cookie: ", 8);
            memset(request + n + 8, 'a', 8192 - 8);
            request[n + 8192] = '\r';

        } else {

            for (size_t k = 0; k < 120; k++)
                n += (size_t)sprintf(request + n, "X%zu: a\r\n", k);
            strcpy(request + n, "\r\n");
        }

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(http_input(io, socket, request));

        if (0 == i) {
            testrun(!conn->closing);
            testrun(http_input(io, socket, "\n\r\n"));
        }

        testrun(0 < read_answer(io, socket, peer));
        testrun(strstr(answer, (0 == i) ? "HTTP/1.1 404 " : "HTTP/1.1 431 "));
        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // as many lines as there may be, then its end or one more

    for (size_t i = 0; i < 3; i++) {

        char request[9000] = "GET /none HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n";
        size_t n = strlen(request);
        const size_t capacity =
            ov_http_message_config_init(io->config.http_message).header.capacity;

        for (size_t k = 1; k < capacity; k++)
            n += (size_t)sprintf(request + n, "X%zu: a\r\n", k);

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(http_input(io, socket, request));
        testrun(!conn->closing);

        // the end, one line more with the end, or without
        const char *rest[] = {"\r\n", "Y: a\r\n\r\n", "Y: a\r\n"};
        testrun(http_input(io, socket, rest[i]));

        testrun(0 < read_answer(io, socket, peer));
        testrun(strstr(answer, (0 == i) ? "HTTP/1.1 404 " : "HTTP/1.1 431 "));
        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // a URI which is too long, and bodies which are announced as too large

    for (size_t i = 0; i < 5; i++) {

        const size_t length = OV_HTTP_MAX_URI_BYTES + 10;
        char *request = calloc(1, length + 500);
        testrun(request);

        if (i < 2) {
            strcpy(request, "GET /");
            memset(request + 5, 'a', length);
            if (1 == i)
                strcat(request, " HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n");
        } else {
            sprintf(request,
                    "%sPOST /none HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n%s",
                    (4 == i) ? "GET /none HTTP/1.1\r\nHost: " TEST_DOMAIN
                               "\r\n\r\n"
                             : "",
                    (3 == i) ? "Transfer-Encoding: chunked\r\n\r\n7000000\r\n"
                             : "Content-Length: 99000000\r\n\r\n");
        }

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(http_input(io, socket, request));
        free(request);

        testrun(0 < read_answer(io, socket, peer));

        // (the second one, once the answer of the first one is sent)
        if (4 == i) {
            testrun(404 == answer_status());
            if (!strstr(answer + 1, "HTTP/1.1 413 "))
                testrun(0 < read_answer(io, socket, peer));
            testrun(strstr(answer, "HTTP/1.1 413 "));
        } else {
            testrun(((i < 2) ? 414 : 413) == answer_status());
        }

        testrun(conn->closing);
        testrun(ov_io_close(io, socket));
        close(peer);
    }

    /* The peer sends the rest of a refused request: it is taken, not a reset
     * of the connection, and the peer closes */

    for (size_t i = 0; i < 2; i++) {

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;
        testrun(http_input(io, socket, "GET / HTTP/1.1\r\n\r\n"));
        testrun(conn->closing && conn->lingering);

        char rest[1000] = {0};

        for (size_t k = 0; k < 100; k++) {
            testrun((ssize_t)sizeof(rest) ==
                    send(peer, rest, sizeof(rest), 0));
            testrun(io_stream(socket, OV_EVENT_IO_IN, io));
            testrun(has_connection(io, socket));
        }

        testrun(0 < read_answer(io, socket, peer));
        testrun(400 == answer_status());
        // the end of the output
        testrun(0 == recv(peer, rest, sizeof(rest), 0));

        if (0 == i) {
            close(peer);
            testrun(io_stream(socket, OV_EVENT_IO_IN, io));
        } else {
            // it never does: not for long
            testrun(conn->flush_deadline_usec <=
                    ov_time_get_current_time_usecs() + OV_IO_CLOSE_LINGER_USEC);
            conn->flush_deadline_usec = 1;
            testrun(io_stream(socket, OV_EVENT_IO_IN, io));
            close(peer);
        }

        testrun(!has_connection(io, socket));
    }

    // ... requests which are no HTTP this server speaks: closed, unanswered

    const char *refused[] = {

        // a version which is not spoken
        "GET /file.txt HTTP/1.2\r\nHost: " TEST_DOMAIN "\r\n\r\n",
        "GET /file.txt HTTP/3.0\r\nHost: " TEST_DOMAIN "\r\n\r\n",
        "GET /file.txt HTTP/0.9\r\nHost: " TEST_DOMAIN "\r\n\r\n",

        // no HTTP
        "\x16\x03\x01\x02\x00\x01\x00\x01\xfc\x03\x03\r\n\r\n",
        "GET\r\n\r\n",
        "GET /file.txt\r\n\r\n",
        "/file.txt HTTP/1.1\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(!http_input(io, socket, refused[i]));
        testrun(0 == read_answer(io, socket, peer));

        // closed by the caller
        testrun(has_connection(io, socket));
        testrun(OV_IO_WEB_CONNECTION == conn->type);

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // the name of the host in any case, and with a port

    const char *accepted[] = {
        "GET /file.txt HTTP/1.1\r\nHost: OPENVOCS.Test\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nhost: " TEST_DOMAIN ":8443\r\n\r\n",
        "GET /file.txt HTTP/1.1\r\nHOST:" TEST_DOMAIN "\r\n\r\n",
        "GET /file.txt HTTP/1.0\r\nHost: " TEST_DOMAIN ":65535\r\n\r\n",
    };

    for (size_t i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(http_input(io, socket, accepted[i]));
        testrun(read_answer(io, socket, peer));
        testrun(200 == answer_status());
        testrun(0 == strcmp("0123456789", answer_body()));

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // (5) a refused request ends the input: the ones behind are not answered

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(http_input(io, socket,
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"
                       "GET /file.txt HTTP/1.1\r\nHost: evil.test\r\n\r\n"
                       "GET /sub/deep.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(2 == conn->messages);
    testrun(conn->closing);
    testrun(read_answer(io, socket, peer));
    testrun(200 == answer_status());
    testrun(strstr(answer, "0123456789HTTP/1.1 400 Bad Request\r\n"));
    testrun(NULL == strstr(answer, "DEEP"));

    testrun(ov_io_close(io, socket));
    close(peer);

    // (6) a connection of a domain which is not there

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    snprintf(conn->domain, sizeof(conn->domain), "unknown.test");

    testrun(!http_input(io, socket,
                        "GET /file.txt HTTP/1.1\r\nHost: unknown.test\r\n\r\n"));
    testrun(0 == read_answer(io, socket, peer));
    testrun(ov_io_close(io, socket));
    close(peer);

    /* (7) with a callback for the requests nothing is served, the callback
     * gets each request of the host */

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->https.callbacks.userdata = &data;
    conn->https.callbacks.callback = record_https;
    conn->https.callbacks.close = record_https_close;

    data.result = true;

    testrun(http_input(io, socket,
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(1 == data.calls);
    testrun(socket == data.socket);
    testrun(0 == strcmp(TEST_DOMAIN, data.domain));
    testrun(0 == strcmp(test_root, data.path));
    testrun(0 == strcmp("GET", data.method));
    testrun(0 == strcmp("/file.txt", data.uri));
    testrun(0 == read_answer(io, socket, peer));
    testrun(conn->established);

    // methods the file server does not serve
    testrun(http_input(io, socket,
                       "POST /api?x=1 HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\nContent-Length: 4\r\n\r\nbody"
                       "DELETE /missing HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));
    testrun(3 == data.calls);
    testrun(0 == strcmp("DELETE", data.method));
    testrun(0 == strcmp("/missing", data.uri));
    testrun(0 == read_answer(io, socket, peer));

    // but not the ones of another host: answered, then closed
    testrun(http_input(io, socket,
                       "GET /file.txt HTTP/1.1\r\nHost: evil.test\r\n\r\n"));
    testrun(3 == data.calls);
    testrun(read_answer(io, socket, peer));
    testrun(400 == answer_status());
    testrun(conn->closing);

    testrun(ov_io_close(io, socket));
    close(peer);

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->https.callbacks.userdata = &data;
    conn->https.callbacks.callback = record_https;
    conn->https.callbacks.close = record_https_close;

    // the callback refuses the request: the connection is to be closed
    const int closed_before = data.closed;
    data.result = false;
    testrun(!http_input(io, socket,
                        "GET /a HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n"
                        "GET /b HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n"));
    testrun(4 == data.calls);
    testrun(0 == strcmp("/a", data.uri));
    testrun(has_connection(io, socket));
    testrun(closed_before == data.closed);

    /* The callback closes the connection: nothing is to be closed, and the
     * requests behind are for nobody */

    // (the request behind the refused one is left within its input)
    testrun(ov_io_close(io, socket));
    close(peer);

    int closed = data.closed;

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;
    conn->https.callbacks.userdata = &data;
    conn->https.callbacks.callback = record_https;
    conn->https.callbacks.close = record_https_close;

    data.result = true;
    data.close_connection = true;

    testrun(http_input(io, socket,
                       "GET /c HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n"
                       "GET /d HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n"));
    testrun(5 == data.calls);
    testrun(0 == strcmp("/c", data.uri));
    testrun(!has_connection(io, socket));
    testrun(closed + 1 == data.closed);
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(closed + 1 == data.closed);
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static void ignore_event(void *userdata, int socket, ov_value *msg) {

    UNUSED(userdata);
    UNUSED(socket);
    ov_value_free(msg);
}

/*----------------------------------------------------------------------------*/

#define UPGRADE                                                                \
    "Upgrade: websocket\r\n"                                                   \
    "Connection: Upgrade\r\n"                                                  \
    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"                          \
    "Sec-WebSocket-Version: 13\r\n"

int test_websocket_upgrade_checks(void) {

    /* What an upgrade to websocket is checked for by the HTTP part, and
     * its answers. (ov_io_test.c: an URI nobody registered for, origins,
     * an invalid key and version; ov_io_websocket_test.c: the upgrade
     * itself) */

    int userdata = 0;

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    testrun(ov_io_enable_websocket_events(io, TEST_DOMAIN, "/events", &userdata,
                                          ignore_event));

    struct {

        const char *request;
        int status;

    } cases[] = {

        // the host of the upgrade is the domain of the connection
        {"GET /events HTTP/1.1\r\nHost: evil.test\r\n" UPGRADE "\r\n", 400},
        {"GET /events HTTP/1.1\r\nHost: 127.0.0.1\r\n" UPGRADE "\r\n", 400},
        {"GET /events HTTP/1.1\r\nHost: " TEST_DOMAIN ":0\r\n" UPGRADE "\r\n",
         400},

        // checked before the origin, and the origin before the URI
        {"GET /events HTTP/1.1\r\nHost: evil.test\r\nOrigin: https://evil.test"
         "\r\n" UPGRADE "\r\n",
         400},
        {"GET /nobody HTTP/1.1\r\nHost: " TEST_DOMAIN
         "\r\nOrigin: https://evil.test\r\n" UPGRADE "\r\n",
         403},

        // the URI as it is registered
        {"GET /events/ HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n" UPGRADE "\r\n",
         404},
        {"GET /Events HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n" UPGRADE "\r\n",
         404},
        {"GET /events?x=1 HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n" UPGRADE
         "\r\n",
         404},
        {"GET / HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n" UPGRADE "\r\n", 404},

        // a file is not served for an upgrade
        {"GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n" UPGRADE "\r\n",
         404},

        // WebSocket upgrade with Content-Length or Transfer-Encoding -> 400
        {"GET /events HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\nContent-Length: 0\r\n"
         UPGRADE "\r\n",
         400},
        {"GET /events HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\nContent-Length: 4\r\n"
         UPGRADE "\r\nbody",
         400},
        {"GET /events HTTP/1.1\r\nHost: " TEST_DOMAIN
         "\r\nTransfer-Encoding: chunked\r\n" UPGRADE "\r\n0\r\n\r\n",
         400},

        // malformed WS upgrade (missing Connection: Upgrade or key) -> 400, not static GET
        {"GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
         "\r\nUpgrade: websocket\r\nSec-WebSocket-Key: "
         "dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n",
         400},
        {"GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
         "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
         "Sec-WebSocket-Version: 13\r\n\r\n",
         400},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        bool expect_close = (404 != cases[i].status);

        testrun(http_input(io, socket, cases[i].request));
        testrun(has_connection(io, socket));
        testrun(OV_IO_WEB_CONNECTION == conn->type);
        testrun(expect_close == conn->closing);
        testrun(0 == conn->uri[0]);

        testrun(read_answer(io, socket, peer));
        testrun(answer_is_empty(cases[i].status));
        testrun(NULL == answer_header("Sec-WebSocket-Accept"));
        testrun(NULL == strstr(answer, "0123456789"));

        if (expect_close) {
            testrun(answer_header_is("Connection", "close"));
        } else {
            // 404 keeps the connection open for the next request
            testrun(http_input(io, socket,
                               "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                               "\r\n\r\n"));
            testrun(read_answer(io, socket, peer));
            testrun(200 == answer_status());
        }

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    /* Two hosts are no upgrade, but a request which is refused: answered
     * with 400, the connection is closed, and not upgraded */

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(http_input(io, socket,
                       "GET /events HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\nHost: " TEST_DOMAIN "\r\n" UPGRADE "\r\n"));
    testrun(OV_IO_WEB_CONNECTION == conn->type);
    testrun(0 == conn->uri[0]);
    testrun(conn->closing);
    testrun(read_answer(io, socket, peer));
    testrun(400 == answer_status());
    testrun(NULL == answer_header("Sec-WebSocket-Accept"));

    testrun(ov_io_close(io, socket));
    close(peer);

    // no events registered at the domain at all

    testrun(ov_io_disable_websocket_events(io, &userdata));

    conn = web_connection(io, &peer);
    testrun(conn);
    socket = conn->socket;

    testrun(http_input(io, socket,
                       "GET /events HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n"
                       UPGRADE "\r\n"));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    testrun(OV_IO_WEB_CONNECTION == conn->type);

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_answer_status_empty(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    ov_buffer *buffer = NULL;
    ov_http_message *msg = parse_request(
        io, "GET / HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n", &buffer);
    testrun(msg);

    testrun(answer_status_empty(conn, msg, 418, "I'm a teapot"));
    testrun(read_answer(io, socket, peer));
    testrun(0 == strncmp(answer, "HTTP/1.1 418 I'm a teapot\r\n", 27));
    testrun(answer_is_empty(418));
    testrun(!conn->closing);

    testrun(answer_not_found(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));

    testrun(answer_payload_too_large(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(413));

    testrun(answer_range_unsatisfiable(conn, msg, 1234));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(416));
    testrun(answer_header_is("Content-Range", "bytes */1234"));

    // the headers of each answer of the file server
    ov_http_message *response =
        ov_http_create_status_string(msg->config, msg->version, 200, "OK");
    testrun(response);
    testrun(add_security_headers(response, NULL, NULL));
    testrun(ov_http_message_close_header(response));

    const char *text = (const char *)response->buffer->start;
    testrun(strstr(text, "Strict-Transport-Security"));
    testrun(strstr(text, "max-age=63072000; includeSubDomains"));
    testrun(strstr(text, "style-src 'self';"));
    testrun(NULL == strstr(text, "unsafe-inline"));
    testrun(strstr(text, "X-Content-Type-Options"));
    testrun(strstr(text, "X-Frame-Options"));
    testrun(strstr(text, "Referrer-Policy"));
    testrun(strstr(text, "Permissions-Policy"));
    testrun(strstr(text, "geolocation=(), payment=(), usb=()"));
    testrun(NULL == strstr(text, "microphone"));
    testrun(strstr(text, "Content-Security-Policy"));
    testrun(strstr(text, "default-src 'self'"));
    testrun(strstr(text, "connect-src 'self';"));
    testrun(NULL == strstr(text, "wss:"));
    testrun(strstr(text, "form-action 'self'"));
    testrun(strstr(text, "frame-ancestors 'none'"));
    testrun(strstr(text, "object-src 'none'"));

    response = ov_http_message_free(response);
    testrun(!add_security_headers(NULL, NULL, NULL));

    // a connection which is closing gets no answer
    conn->closing = true;
    testrun(!answer_status_empty(conn, msg, 404, "Not Found"));
    testrun(!answer_range_unsatisfiable(conn, msg, 10));
    testrun(0 == read_answer(io, socket, peer));

    msg = ov_http_message_free(msg);
    buffer = ov_buffer_free(buffer);

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_answers_which_cannot_be_built(void) {

    /* An answer which does not fit the limits of the HTTP config (or with
     * a name of the server which is no header value) is not sent at all,
     * never in parts: the request fails, which closes the connection. */

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    const ov_http_message_config config = io->config.http_message;

    struct {

        const char *method;
        const char *target;
        const char *headers;
        int status;

    } requests[] = {
        {"GET", "/large.bin", NULL, 200},
        {"HEAD", "/large.bin", NULL, 200},
        {"GET", "/file.txt", NULL, 200},
        {"HEAD", "/file.txt", NULL, 200},
        {"GET", "/large.bin", "Range: bytes=100000-199999\r\n", 206},
        {"GET", "/large.bin", "Range: bytes=0-9\r\n", 206},
        {"GET", "/file.txt", "Range: bytes=0-9\r\n", 206},
        {"GET", "/file.txt", "Range: bytes=10-\r\n", 416},
        {"GET", "/missing", NULL, 404},
        {"HEAD", "/missing", NULL, 404},
        {"GET", "/huge.bin", NULL, 413},
    };

    const size_t count = sizeof(requests) / sizeof(requests[0]);

    /* Max bytes of a header line:
     *
     * 30  the date does not fit (36 bytes)
     * 36  the date fits, a content type of application/octet-stream
     *     (large.bin) and the content range of 100000-199999/200000 do not
     * 40  these fit, Strict-Transport-Security does not
     * 70  the content security policy does not
     * 0   (default) all of them fit */

    size_t limits[] = {0, 30, 36, 40, 70};

    for (size_t l = 0; l < sizeof(limits) / sizeof(limits[0]); l++) {

        io->config.http_message = config;

        if (0 != limits[l])
            io->config.http_message.header.max_bytes_line = limits[l];

        for (size_t i = 0; i < count; i++) {

            int status = fetch(io, requests[i].method, requests[i].target,
                               requests[i].headers);

            if (0 == limits[l]) {

                testrun(requests[i].status == status);
                testrun(fetched.result);
                testrun(fetched.open);
                continue;
            }

            // nothing was sent, not even some part of an answer
            testrun(0 == status);
            testrun(0 == answer_size);
            testrun(!fetched.result);
        }
    }

    // the status line does not fit the buffer of a message
    io->config.http_message = config;
    io->config.http_message.buffer.default_size = 16;

    for (size_t i = 0; i < count; i++) {

        testrun(0 == fetch(io, requests[i].method, requests[i].target,
                           requests[i].headers));
        testrun(0 == answer_size);
        testrun(!fetched.result);
    }

    io->config.http_message = config;

    // a name of the server which would add a header of its own
    char name[sizeof(io->config.name)] = {0};
    memcpy(name, io->config.name, sizeof(name));
    snprintf(io->config.name, sizeof(io->config.name), "%s",
             "test\r\nSet-Cookie: a=b");

    for (size_t i = 0; i < count; i++) {

        testrun(0 == fetch(io, requests[i].method, requests[i].target,
                           requests[i].headers));
        testrun(0 == answer_size);
        testrun(!fetched.result);
    }

    memcpy(io->config.name, name, sizeof(name));

    testrun(200 == fetch(io, "GET", "/file.txt", NULL));
    testrun(answer_header_is("server", "testserver"));

    /* the functions themselves, with the limit in the config of the
     * request */

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    ov_buffer *buffer = NULL;
    ov_http_message *msg = parse_request(
        io, "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN "\r\n\r\n", &buffer);
    testrun(msg);

    char path[PATH_MAX] = {0};
    snprintf(path, sizeof(path), "%s/file.txt", test_root);
    int fd = open(path, O_RDONLY);
    testrun(-1 != fd);

    // "Content-Range:bytes */1234" are 28 bytes with the line end,
    // "Content-Range:bytes 2-4/10" too
    size_t line[] = {18, 27, 30, 40, 70};

    for (size_t i = 0; i < sizeof(line) / sizeof(line[0]); i++) {

        msg->config.header.max_bytes_line = line[i];

        testrun(!answer_status_empty(conn, msg, 404, "Not Found"));
        testrun(!answer_not_found(conn, msg));
        testrun(!answer_payload_too_large(conn, msg));
        testrun(!answer_range_unsatisfiable(conn, msg, 1234));
        testrun(!answer_range(conn, fd, path, msg, 10, 2, 4));
        testrun(0 == read_answer(io, socket, peer));
        testrun(has_connection(io, socket));
        testrun(!conn->closing);
    }

    msg->config.header.max_bytes_line = 0;
    msg->config.header.max_bytes_line =
        ov_http_message_config_init(msg->config).header.max_bytes_line;

    /* ranges which are none of the file */

    testrun(!answer_range(conn, -1, path, msg, 10, 2, 4));
    testrun(!answer_range(conn, fd, path, msg, 10, 4, 2));
    testrun(!answer_range(conn, fd, path, msg, 10, 2, 10));
    testrun(!answer_range(conn, fd, path, msg, 10, 10, 10));
    // the file is shorter than it is said to be
    testrun(!answer_range(conn, fd, path, msg, 20, 12, 15));
    testrun(!answer_range(conn, fd, path, msg, 20, 8, 15));
    testrun(0 == read_answer(io, socket, peer));

    // more than is served at once: refused, not read
    testrun(answer_range(conn, fd, path, msg, (size_t)OV_IO_HTTP_MAX_FILE_SIZE + 10,
                         0, OV_IO_HTTP_MAX_FILE_SIZE));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(413));

    testrun(answer_range(conn, fd, path, msg, 10, 2, 4));
    testrun(read_answer(io, socket, peer));
    testrun(206 == answer_status());
    testrun(answer_header_is("Content-Range", "bytes 2-4/10"));
    testrun(answer_header_is("Content-Type", "text/plain"));
    testrun(0 == strcmp("234", answer_body()));

    // a file without extension is of no known type
    testrun(answer_range(conn, fd, "/somewhere/noext", msg, 10, 9, 9));
    testrun(read_answer(io, socket, peer));
    testrun(206 == answer_status());
    testrun(answer_header_is("Content-Type", "application/octet-stream"));
    testrun(0 == strcmp("9", answer_body()));

    /* read a part of a file */

    uint8_t *out = NULL;

    testrun(!read_fd_slice(-1, 0, 5, &out));
    testrun(!read_fd_slice(fd, 0, 5, NULL));
    testrun(!read_fd_slice(fd, 0, (size_t)OV_IO_HTTP_MAX_FILE_SIZE + 1, &out));
    testrun(NULL == out);

    // nothing to read is nothing read
    out = (uint8_t *)path;
    testrun(read_fd_slice(fd, 0, 0, &out));
    testrun(NULL == out);

    testrun(read_fd_slice(fd, 7, 3, &out));
    testrun(out);
    testrun(0 == memcmp("789", out, 3));
    out = ov_data_pointer_free(out);

    // behind the end of the file, in parts or completely
    testrun(!read_fd_slice(fd, 7, 4, &out));
    testrun(NULL == out);
    testrun(!read_fd_slice(fd, 10, 1, &out));
    testrun(NULL == out);

    // something which is not to be read
    int dir = open(test_root, O_RDONLY);
    testrun(-1 != dir);
    testrun(!read_fd_slice(dir, 0, 5, &out));
    testrun(NULL == out);
    close(dir);

    close(fd);

    /* paths */

    const struct { const char *in; const char *out; } encoded[] = {
        {"/a%20b%c3%A4.txt", "/a b\xc3\xa4.txt"}, {"/%2e%2e/a", "/../a"},
        {"", ""}, {"/100%25", "/100%"}, {"/a%252e", "/a%2e"},
        {"/a%2fb", NULL}, {"/a%00", NULL}, {"/a%", NULL}, {"/a%2", NULL},
        {"/a%zz", NULL}, {"/a%2g", NULL}};

    for (size_t i = 0; i < sizeof(encoded) / sizeof(encoded[0]); i++) {
        char path[50] = {0};
        strcpy(path, encoded[i].in);
        testrun(decode_path(path) == (NULL != encoded[i].out));
        if (encoded[i].out) testrun(0 == strcmp(path, encoded[i].out));
    }

    char cleaned[PATH_MAX] = {0};

    // the buffer for the path MUST be able to hold any path
    testrun(!clean_rel_path(msg, PATH_MAX - 1, cleaned));
    testrun(0 == cleaned[0]);
    testrun(clean_rel_path(msg, PATH_MAX, cleaned));
    testrun(0 == strcmp("file.txt", cleaned));

    // open_docroot_file checks name buffer capacity and returns valid fd + stat
    char resolved[PATH_MAX] = {0};
    int opened_fd = -1;
    struct stat opened_st = {0};
    testrun(!open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved, 5));
    testrun(-1 == opened_fd);
    testrun(0 == resolved[0]);
    testrun(open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved,
                              PATH_MAX));
    testrun(opened_fd >= 0);
    testrun(0 == strcmp("file.txt", resolved));
    testrun(10 == opened_st.st_size);
    close(opened_fd);
    opened_fd = -1;
    size_t exact = strlen(resolved);
    memset(resolved, 0, sizeof(resolved));
    testrun(
        !open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved, exact));
    testrun(-1 == opened_fd);
    testrun(open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved,
                              exact + 1));
    testrun(opened_fd >= 0);
    testrun(exact == strlen(resolved));
    close(opened_fd);
    opened_fd = -1;

    // a connection of a domain which is not known (any more)
    snprintf(conn->domain, sizeof(conn->domain), "%s", "unknown.test");
    testrun(!open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved,
                               PATH_MAX));
    testrun(process_get(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    testrun(process_head(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    snprintf(conn->domain, sizeof(conn->domain), "%s", TEST_DOMAIN);

    // (the host of the request is not the one of it: 400, then closed)
    int other_peer = -1;
    Connection *other = web_connection(io, &other_peer);
    testrun(other);
    int other_socket = other->socket;
    snprintf(other->domain, sizeof(other->domain), "%s", "unknown.test");
    testrun(process_https_message(other, msg));
    testrun(other->closing);
    testrun(read_answer(io, other_socket, other_peer));
    testrun(400 == answer_status());
    testrun(ov_io_close(io, other_socket));
    close(other_peer);

    // a document root which is not there (any more)
    ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN);
    testrun(domain);
    char root[PATH_MAX] = {0};
    memcpy(root, domain->config.path, PATH_MAX);
    // (one above the working directory is one as well)
    char real[PATH_MAX] = {0};
    char cwd[PATH_MAX] = {0};
    testrun(realpath(root, real));
    testrun(getcwd(cwd, sizeof(cwd)));
    testrun(0 == chdir(real));
    snprintf(domain->config.path, PATH_MAX, "../%s//", strrchr(real, '/') + 1);
    testrun(open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved,
                              PATH_MAX));
    testrun(opened_fd >= 0);
    testrun(0 == strcmp("file.txt", resolved));
    close(opened_fd);
    opened_fd = -1;
    testrun(0 == chdir(cwd));

    snprintf(domain->config.path, PATH_MAX, "%s/nothing", test_dir);
    testrun(!open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved,
                               PATH_MAX));
    testrun(process_get(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));

    // one which is too long for a path with the file
    memset(domain->config.path, 'a', PATH_MAX - 5);
    domain->config.path[0] = '/';
    domain->config.path[PATH_MAX - 5] = 0;
    testrun(!open_docroot_file(conn, msg, &opened_fd, &opened_st, resolved,
                               PATH_MAX));
    testrun(process_head(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(answer_is_empty(404));
    memcpy(domain->config.path, root, PATH_MAX);

    testrun(process_get(conn, msg));
    testrun(read_answer(io, socket, peer));
    testrun(200 == answer_status());

    msg = ov_http_message_free(msg);
    buffer = ov_buffer_free(buffer);

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_connection_header_and_versions(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    testrun(http_should_close(NULL));

    struct {

        const char *version;
        const char *headers;
        bool close;

    } cases[] = {
        {"1.1", "", false},
        {"1.1", "Connection: keep-alive\r\n", false},
        {"1.1", "Connection: close\r\n", true},
        {"1.1", "Connection: CLOSE\r\n", true},
        {"1.1", "Connection: keep-alive, close\r\n", true},
        {"1.1", "Connection: keep-alive ,\tclose ,\r\n", true},
        {"1.1", "Connection: ,, close\r\n", true},
        {"1.1", "Connection: keep-alive\r\nConnection: close\r\n", true},
        {"1.1", "Connection: closed\r\n", false},
        {"1.1", "Connection: clos\r\n", false},
        {"1.1", "Connection: x-close, upgrade\r\n", false},
        {"1.1", "Connection: closeclose\r\n", false},
        {"1.0", "", true},
        {"1.0", "Connection: keep-alive\r\n", false},
        {"1.0", "Connection: Keep-Alive\r\n", false},
        {"1.0", "Connection: x, keep-alive\r\n", false},
        {"1.0", "Connection: keep-alive, close\r\n", true},
        {"1.0", "Connection: keep-alives\r\n", true},
        {"1.0", "Connection: keepalive\r\n", true},
        {"1.0", "Connection: upgrade\r\n", true},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {

        char request[500] = {0};
        snprintf(request, sizeof(request),
                 "GET /file.txt HTTP/%s\r\nHost: " TEST_DOMAIN "\r\n%s\r\n",
                 cases[i].version, cases[i].headers);

        ov_buffer *buffer = NULL;
        ov_http_message *msg = parse_request(io, request, &buffer);
        testrun(msg);
        testrun(cases[i].close == http_should_close(msg));
        msg = ov_http_message_free(msg);
        buffer = ov_buffer_free(buffer);

        /* the request itself: answered, and the connection is closed once
         * the answer is sent, or kept */

        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        testrun(http_input(io, socket, request));
        testrun(has_connection(io, socket));
        testrun(cases[i].close == conn->closing);
        testrun(1 == conn->messages);

        testrun(read_answer(io, socket, peer));
        testrun(200 == answer_status());
        testrun(0 == strcmp("0123456789", answer_body()));

        if (cases[i].close) {

            // (the answer went out at once: closed by the event loop)
            testrun(!conn->close_after_flush);

            // nothing is answered any more
            testrun(http_input(io, socket, request));
            testrun(1 == conn->messages);
            testrun(0 == read_answer(io, socket, peer));

        } else {

            testrun(http_input(io, socket, request));
            testrun(2 == conn->messages);
            testrun(read_answer(io, socket, peer));
            testrun(200 == answer_status());
        }

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    /* a large answer to a request which closes: closed when all of it is
     * sent */

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    /* The answer must not fit into the buffer of the socket, to have some of
     * it pending: a socket pair of Linux takes about 208 kB at once
     * (net.core.wmem_default), which is all of the answer. The buffer is
     * made small (Linux doubles the value and has a minimum of some kB,
     * both far below the answer). */

    int sndbuf = 8192;
    testrun(0 == setsockopt(socket, SOL_SOCKET, SO_SNDBUF, &sndbuf,
                            sizeof(sndbuf)));

    sndbuf = 0;
    socklen_t sndbuf_len = sizeof(sndbuf);
    testrun(0 == getsockopt(socket, SOL_SOCKET, SO_SNDBUF, &sndbuf,
                            &sndbuf_len));
    testrun((0 < sndbuf) && (sndbuf < LARGE_SIZE / 2));

    testrun(http_input(io, socket,
                       "GET /large.bin HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\nConnection: close\r\n\r\n"));
    testrun(has_connection(io, socket));
    testrun(conn->closing);
    testrun(conn->close_after_flush);
    testrun(out_pending(conn));

    // read_answer() does not flush a connection which is closing
    memset(answer, 0, sizeof(answer));
    answer_size = 0;

    for (size_t i = 0; i < 100000; i++) {

        ssize_t bytes = recv(peer, answer + answer_size,
                             ANSWER_MAX - answer_size, MSG_DONTWAIT);

        if (bytes > 0) {
            answer_size += (size_t)bytes;
            continue;
        }

        if (!has_connection(io, socket))
            break;

        testrun(io_stream(socket, OV_EVENT_IO_OUT, io));
    }

    testrun(!has_connection(io, socket));
    testrun(200 == answer_status());
    testrun(LARGE_SIZE == answer_body_size());

    for (size_t i = 0; i < LARGE_SIZE; i++)
        testrun(large_byte(i) == (uint8_t)answer_body()[i]);

    // closed behind the answer
    char byte = 0;
    testrun(0 == recv(peer, &byte, 1, MSG_DONTWAIT));
    close(peer);

    /* versions of HTTP which are not spoken: no answer, to be closed */

    const char *versions[] = {"2.0", "1.2", "0.9", "3.0", "1.9"};

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {

        char request[500] = {0};
        snprintf(request, sizeof(request),
                 "GET /file.txt HTTP/%s\r\nHost: " TEST_DOMAIN "\r\n\r\n",
                 versions[i]);

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(!http_input(io, socket, request));
        testrun(0 == read_answer(io, socket, peer));

        if (has_connection(io, socket))
            testrun(ov_io_close(io, socket));
        close(peer);
    }

    /* an upgrade to websockets which is malformed is no GET of a file:
     * 400, and the connection is closed */


    struct {

        const char *http;
        const char *key;
        const char *version;
        int status;

    } upgrades[] = {
        {"1.1", "tooshort", "13", 400},
        {"1.1", "dGhlIHNhbXBsZSBub25jZQAA", "13", 400},
        {"1.0", "dGhlIHNhbXBsZSBub25jZQ==", "13", 400},
        {"1.1", "dGhlIHNhbXBsZSBub25jZQ==", "12", 426},
        // no event handler at this uri
        {"1.1", "dGhlIHNhbXBsZSBub25jZQ==", "13", 404},
    };

    for (size_t i = 0; i < sizeof(upgrades) / sizeof(upgrades[0]); i++) {

        char request[500] = {0};
        snprintf(request, sizeof(request),
                 "GET /file.txt HTTP/%s\r\nHost: " TEST_DOMAIN "\r\n"
                 "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: %s\r\n\r\n",
                 upgrades[i].http,
                 upgrades[i].key, upgrades[i].version);

        conn = web_connection(io, &peer);
        testrun(conn);
        socket = conn->socket;

        testrun(http_input(io, socket, request));
        testrun(has_connection(io, socket));
        testrun(OV_IO_WEB_CONNECTION == conn->type);
        testrun(read_answer(io, socket, peer));
        testrun(upgrades[i].status == answer_status());
        testrun(0 == answer_body_size());
        testrun(NULL == strstr(answer, "0123456789"));

        if (404 == upgrades[i].status) {

            testrun(!conn->closing);
            testrun(answer_is_empty(404));

        } else {

            testrun(conn->closing);
        }

        if (426 == upgrades[i].status) {
            testrun(answer_header_is("Sec-WebSocket-Version", "13"));
            testrun(answer_header_is("Connection", "close"));
        }

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    testrun(!websocket_origin_allowed(NULL, NULL, NULL));

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_pipelined_request_during_file_stream(void) {

    /* A request which arrives while the file of the request before is
     * streamed: its answer is sent behind the file, not within the body of
     * the first answer. */

    // more than is pumped at once, so that the stream is open after the
    // first send whatever the socket takes
    const size_t size = OV_IO_HTTP_STREAM_BURST + OV_IO_HTTP_STREAM_CHUNK + 1000;
    const size_t max = size + 16384;

    uint8_t *content = calloc(1, size);
    char *got = calloc(1, max + 1);
    testrun(content);
    testrun(got);

    for (size_t i = 0; i < size; i++)
        content[i] = large_byte(i);

    testrun(test_write("www/stream.bin", content, size));

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    int peer = -1;
    Connection *conn = web_connection(io, &peer);
    testrun(conn);
    int socket = conn->socket;

    testrun(http_input(io, socket,
                       "GET /stream.bin HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"
                       "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN
                       "\r\n\r\n"));

    size_t len = 0;

    for (size_t i = 0; i < 100000; i++) {

        ssize_t bytes = recv(peer, got + len, max - len, MSG_DONTWAIT);

        if (bytes > 0) {
            len += (size_t)bytes;
            continue;
        }

        conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);

        if (!conn || conn->closing || !out_pending(conn))
            break;

        if (!io_stream(socket, OV_EVENT_IO_OUT, io))
            break;
    }

    testrun(has_connection(io, socket));

    /* The second request waits until the first answer is sent. It is
     * answered by the next event (see tls_event, this connection is none
     * of TLS). */
    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn->io_data.in_paused);
    testrun(1 == conn->messages);
    testrun(!out_pending(conn));
    testrun(input_resume(io, conn));
    testrun(process_https_held(io, socket, conn->id));
    testrun(!conn->io_data.in_paused);

    ssize_t rest = recv(peer, got + len, max - len, MSG_DONTWAIT);
    testrun(0 < rest);
    len += (size_t)rest;

    // the first answer: complete and unchanged
    testrun(0 == strncmp(got, "HTTP/1.1 200 ", 13));
    char *body = strstr(got, "\r\n\r\n");
    testrun(body);
    body += 4;
    testrun(len >= (size_t)(body - got) + size);
    testrun(0 == memcmp(body, content, size));

    // behind it the second one
    char *second = body + size;
    size_t second_len = len - (size_t)(second - got);
    testrun(second_len > 13 + 10);
    testrun(0 == strncmp(second, "HTTP/1.1 200 ", 13));
    testrun(0 == strcmp(second + second_len - 14, "\r\n\r\n0123456789"));
    testrun(NULL == strstr(second + 13, "HTTP/1.1 "));

    // nothing is left for the stream
    conn = ov_dict_get(io->connections, (void *)(intptr_t)socket);
    testrun(conn);
    testrun(!conn->io_data.file_stream.active);
    testrun(!out_pending(conn));
    testrun(0 == conn->io_data.out.bytes);

    testrun(ov_io_close(io, socket));
    close(peer);

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    // (the file is removed with the test directory)
    free(content);
    free(got);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_http_security_hardening(void) {

    ov_event_loop *loop = NULL;
    ov_io *io = io_open(&loop);
    testrun(io);

    // (1) Incoming HTTP response status line rejected with 400 + Connection: close
    {
        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        testrun(http_input(io, socket,
                           "HTTP/1.1 200 OK\r\nHost: " TEST_DOMAIN
                           "\r\nContent-Length: 0\r\n\r\n"));
        testrun(conn->closing);
        testrun(read_answer(io, socket, peer));
        testrun(400 == answer_status());
        testrun(answer_header_is("Connection", "close"));

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // (2) HTTP/1.0 + Transfer-Encoding: chunked rejected
    {
        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        testrun(!http_input(io, socket,
                            "POST /file.txt HTTP/1.0\r\nHost: " TEST_DOMAIN
                            "\r\nTransfer-Encoding: chunked\r\n\r\n"
                            "0\r\n\r\n"));
        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // (3) Defense-in-depth: crafted HTTP/1.0 msg with Transfer-Encoding -> 400
    {
        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        ov_http_message *msg = ov_http_create_request_string(
            io->config.http_message, (ov_http_version){.major = 1, .minor = 1},
            "POST", "/file.txt");
        testrun(msg);
        testrun(ov_http_message_add_header_string(msg, OV_HTTP_KEY_HOST,
                                                  TEST_DOMAIN));
        testrun(ov_http_message_add_header_string(
            msg, OV_HTTP_KEY_TRANSFER_ENCODING, "chunked"));
        testrun(ov_http_message_close_header(msg));
        testrun(ov_http_message_add_body(
            msg,
            (ov_memory_pointer){.start = (const uint8_t *)"0\r\n\r\n",
                                .length = 5}));
        testrun(OV_HTTP_PARSER_SUCCESS ==
                ov_http_pointer_parse_message(msg, NULL));
        msg->version.minor = 0;

        // process_https frees msg
        testrun(process_https(io, conn, msg));
        testrun(conn->closing);
        testrun(read_answer(io, socket, peer));
        testrun(400 == answer_status());
        testrun(answer_header_is("Connection", "close"));

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    // (4) Security headers on static responses include Permissions-Policy,
    // form-action, and host-scoped connect-src (never wildcard wss:)
    {
        testrun(200 == fetch(io, "GET", "/file.txt", NULL));
        testrun(answer_header_is("Permissions-Policy",
                                 "geolocation=(), payment=(), usb=()"));
        const char *csp = answer_header("Content-Security-Policy");
        testrun(csp && (NULL != strstr(csp, "form-action 'self'")));
        testrun(NULL != strstr(csp, "connect-src 'self' wss://" TEST_DOMAIN ";"));
        testrun(NULL != strstr(csp, "media-src 'self';"));
        testrun(NULL == strstr(csp, "wss:;"));
    }

    // (4b) the other servers of csp.origins
    {
        ov_domain *domain = ov_io_get_domain(io, TEST_DOMAIN);
        testrun(domain);
        snprintf(domain->config.csp.origin[0], OV_DOMAIN_CSP_ORIGIN_MAX,
                 "wss://backup.test:8443");
        snprintf(domain->config.csp.origin[1], OV_DOMAIN_CSP_ORIGIN_MAX,
                 "https://backup.test");

        testrun(200 == fetch(io, "GET", "/file.txt", NULL));
        const char *csp = answer_header("Content-Security-Policy");
        testrun(csp);
        // (https:// with its wss://: CSP3 does not match one by the other)
        testrun(NULL != strstr(csp, "connect-src 'self' wss://" TEST_DOMAIN
                                    " wss://backup.test:8443 "
                                    "https://backup.test wss://backup.test;"));
        testrun(NULL != strstr(csp, "media-src 'self' wss://backup.test:8443 "
                                    "https://backup.test wss://backup.test;"));

        memset(&domain->config.csp, 0, sizeof(domain->config.csp));
    }

    // (5) Non-default port in validated Host header is preserved in CSP wss origin
    {
        int peer = -1;
        Connection *conn = web_connection(io, &peer);
        testrun(conn);
        int socket = conn->socket;

        const char *req =
            "GET /file.txt HTTP/1.1\r\nHost: " TEST_DOMAIN ":8443\r\n\r\n";
        testrun(http_input(io, socket, req));
        testrun(read_answer(io, socket, peer));
        testrun(200 == answer_status());

        const char *csp = answer_header("Content-Security-Policy");
        testrun(csp &&
                (NULL !=
                 strstr(csp, "connect-src 'self' wss://" TEST_DOMAIN ":8443;")));

        testrun(ov_io_close(io, socket));
        close(peer);
    }

    testrun(NULL == ov_io_free(io));
    testrun(NULL == ov_event_loop_free(loop));

    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

OV_TEST_RUN("ov_io_http", http_init, test_extract_file_extension,
            test_parse_range, test_extract_authority_host,
            test_host_header_matches_domain, test_websocket_origin_allowed,
            test_path_resolution, test_not_found, test_get_and_head,
            test_mime_types, test_range_requests, test_oversized_file,
            test_process_https_input, test_websocket_upgrade_checks,
            test_answer_status_empty,
            check_answers_which_cannot_be_built,
            check_connection_header_and_versions,
            check_pipelined_request_during_file_stream,
            test_http_security_hardening, http_deinit);
