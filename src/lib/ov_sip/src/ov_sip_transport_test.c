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
        @file           ov_sip_transport_test.c
        @author         Markus Töpfer

        @date           2026-12-10

        Unit tests for ov_sip_transport.c, with real sockets at 127.0.0.1.

        Nothing waits for some time to pass: the event loop is run in short
        slices until what is expected happened (or a bound is reached, which
        is a failure). What is expected NOT to arrive is checked with
        something which is sent afterwards and has to arrive first.

        ------------------------------------------------------------------------
*/
/* The resolver of the transport is replaced by fake_resolve, which hands
 * a name on to the real one, or keeps it (fake.hold) to be answered or
 * discarded by the test: no DNS, and what the resolver does in which
 * order is up to the test. */

#include <ov_base/ov_time.h>
#include <ov_net/ov_socket_async.h>
#include <pthread.h>
#include <time.h>

/* What only has to happen gets 10 s, counted by the clock: the turns of a loop
 * are no time, there are many of them while a thread waits for a processor */
#define WAIT_USEC (10ULL * 1000 * 1000)

static bool fake_resolve(ov_socket_async *self, const char *host,
                         uint16_t port, ov_socket_transport transport,
                         int preferred_family, void *userdata,
                         ov_socket_async_resolve_cb callback,
                         ov_socket_async_cancel_cb on_cancel);

static ov_socket_async *fake_free(ov_socket_async *self);

/* The clock of the negative cache of names, moved on by the test */
static uint64_t fake_clock_usec = 1000ULL * 1000 * 1000;
static uint64_t fake_now_usec(void) { return fake_clock_usec; }

#define IMPL_ASYNC_RESOLVE fake_resolve
#define IMPL_ASYNC_FREE fake_free
#define IMPL_NOW_USEC fake_now_usec

#include "ov_sip_transport.c"
#include <ov_test/testrun.h>

#define FAKE_MAX 128

/* A worker of a resolver which is stuck in each lookup for stall_usec, as
 * the one of ov_socket_async in getaddrinfo with a name server which does
 * not answer: it does one lookup after the other, freeing it waits for the
 * one it is doing, the others are discarded. */
typedef struct {
    ov_socket_async *resolver;
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    bool started;
    bool stopping;
    uint64_t stall_usec;
    size_t jobs;    // handed to the worker
    size_t started_jobs; // taken up by the worker
} FakeWorker;

static struct {

    bool hold;   // keep the lookups instead of handing them on
    bool refuse; // the resolver refuses each lookup (queue full)
    bool keep;   // a resolver cannot be freed (its worker does not stop)

    // hold, and each resolver has a worker which takes this long a lookup
    uint64_t stall_usec;
    FakeWorker worker[2];

    // the most lookups one worker was given, and started, before it stopped
    size_t worker_jobs_max;
    size_t worker_started_max;

    size_t count;

    struct {
        ov_socket_async *resolver;
        char host[OV_HOST_NAME_MAX];
        uint16_t port;
        void *userdata;
        ov_socket_async_resolve_cb callback;
        ov_socket_async_cancel_cb on_cancel;
        bool done;
    } lookup[FAKE_MAX];

} fake;

static void *fake_worker_run(void *arg) {

    FakeWorker *w = arg;

    pthread_mutex_lock(&w->lock);

    while (true) {

        while (!w->stopping && (w->started_jobs >= w->jobs))
            pthread_cond_wait(&w->cond, &w->lock);

        if (w->stopping)
            break;

        w->started_jobs++;
        pthread_mutex_unlock(&w->lock);

        struct timespec stall = {
            .tv_sec = (time_t)(w->stall_usec / 1000000),
            .tv_nsec = (long)((w->stall_usec % 1000000) * 1000)};
        nanosleep(&stall, NULL);

        pthread_mutex_lock(&w->lock);
    }

    pthread_mutex_unlock(&w->lock);
    return NULL;
}

static FakeWorker *fake_worker(ov_socket_async *resolver, bool create) {

    for (size_t i = 0; i < 2; i++) {
        if (fake.worker[i].started && (fake.worker[i].resolver == resolver))
            return &fake.worker[i];
    }

    if (!create)
        return NULL;

    for (size_t i = 0; i < 2; i++) {

        FakeWorker *w = &fake.worker[i];
        if (w->started)
            continue;

        w->resolver = resolver;
        w->stall_usec = fake.stall_usec;
        pthread_mutex_init(&w->lock, NULL);
        pthread_cond_init(&w->cond, NULL);
        if (0 != pthread_create(&w->thread, NULL, fake_worker_run, w))
            return NULL;
        w->started = true;
        return w;
    }

    return NULL;
}

/* Stops the worker of resolver: waits for the lookup it is doing */
static void fake_worker_stop(ov_socket_async *resolver) {

    FakeWorker *w = fake_worker(resolver, false);
    if (!w)
        return;

    pthread_mutex_lock(&w->lock);
    w->stopping = true;
    pthread_cond_signal(&w->cond);
    pthread_mutex_unlock(&w->lock);

    pthread_join(w->thread, NULL);

    if (w->jobs > fake.worker_jobs_max)
        fake.worker_jobs_max = w->jobs;
    if (w->started_jobs > fake.worker_started_max)
        fake.worker_started_max = w->started_jobs;

    pthread_cond_destroy(&w->cond);
    pthread_mutex_destroy(&w->lock);
    memset(w, 0, sizeof(*w));
}

static bool fake_resolve(ov_socket_async *self, const char *host,
                         uint16_t port, ov_socket_transport transport,
                         int preferred_family, void *userdata,
                         ov_socket_async_resolve_cb callback,
                         ov_socket_async_cancel_cb on_cancel) {

    if (fake.refuse)
        return false;

    if (!fake.hold)
        return ov_socket_async_resolve(self, host, port, transport,
                                       preferred_family, userdata, callback,
                                       on_cancel);

    if (!host || (fake.count >= FAKE_MAX))
        return false;

    size_t i = fake.count++;

    fake.lookup[i].resolver = self;
    snprintf(fake.lookup[i].host, sizeof(fake.lookup[i].host), "%s", host);
    fake.lookup[i].port = port;
    fake.lookup[i].userdata = userdata;
    fake.lookup[i].callback = callback;
    fake.lookup[i].on_cancel = on_cancel;
    fake.lookup[i].done = false;

    if (fake.stall_usec > 0) {

        FakeWorker *w = fake_worker(self, true);
        if (!w)
            return false;

        pthread_mutex_lock(&w->lock);
        w->jobs++;
        pthread_cond_signal(&w->cond);
        pthread_mutex_unlock(&w->lock);
    }

    return true;
}

static ov_socket_async *fake_free(ov_socket_async *self) {

    if (fake.keep)
        return self;

    /* As ov_socket_async_free: the worker is waited for, what the resolver
     * has is discarded */

    fake_worker_stop(self);

    if (fake.stall_usec > 0) {

        for (size_t i = 0; i < fake.count; i++) {

            if (fake.lookup[i].done || (fake.lookup[i].resolver != self))
                continue;

            fake.lookup[i].done = true;
            if (fake.lookup[i].on_cancel)
                fake.lookup[i].on_cancel(fake.lookup[i].userdata);
        }
    }

    return ov_socket_async_free(self);
}

/* The resolver comes back with a lookup it kept (ip NULL: failed) */
static bool fake_answer(size_t i, const char *ip) {

    if ((i >= fake.count) || fake.lookup[i].done)
        return false;

    fake.lookup[i].done = true;
    fake.lookup[i].callback(fake.lookup[i].userdata, NULL != ip, NULL, 0, ip,
                            fake.lookup[i].port, (ov_socket_error){0});
    return true;
}

/* The worker of a resolver is done with the oldest lookup it has: one
 * worker does one lookup after the other. ip NULL: failed.
 * @return index of the lookup, FAKE_MAX if the resolver has none */
static size_t fake_answer_next(ov_socket_async *resolver, const char *ip) {

    for (size_t i = 0; i < fake.count; i++) {

        if (fake.lookup[i].done || (fake.lookup[i].resolver != resolver))
            continue;

        fake_answer(i, ip);
        return i;
    }

    return FAKE_MAX;
}

/* The resolver discards a lookup it kept (as its worker does with a
 * result it cannot hand over to the loop) */
static bool fake_discard(size_t i) {

    if ((i >= fake.count) || fake.lookup[i].done)
        return false;

    fake.lookup[i].done = true;

    if (fake.lookup[i].on_cancel)
        fake.lookup[i].on_cancel(fake.lookup[i].userdata);

    return true;
}

/* MUST be called after the transport of kept lookups is freed: what it
 * kept is gone then */
static void fake_reset(void) { memset(&fake, 0, sizeof(fake)); }

#include <fcntl.h>
#include <openssl/ec.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>
#include <signal.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <time.h>

#define TEST_SLICE_USEC 3000

#define TEST_MESSAGES_MAX 16
#define TEST_DOMAIN "openvocs.test"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST HELPER                                                     #HELPER
 *
 *      ------------------------------------------------------------------------
 */

struct fixture {

    ov_event_loop *loop;
    ov_io *io;
    ov_sip_transport *transport;

    size_t count;
    ov_sip_message *msg[TEST_MESSAGES_MAX];
    ov_sip_peer source[TEST_MESSAGES_MAX];

    size_t closed_count;
    ov_sip_peer closed[TEST_MESSAGES_MAX];

    /* what the callback of a message does to the transport */
    bool free_on_message;
    bool close_on_message;

    /* ... and the one of a closed connection */
    bool free_on_closed;
};

/*----------------------------------------------------------------------------*/

static void cb_message(void *userdata, ov_sip_message *msg,
                       const ov_sip_peer *source) {

    struct fixture *f = userdata;

    if (f->count < TEST_MESSAGES_MAX) {
        f->msg[f->count] = msg;
        f->source[f->count] = *source;
    } else {
        ov_sip_message_free(msg);
    }

    f->count++;

    if (f->close_on_message)
        ov_io_close(f->io, source->socket);

    if (f->free_on_message)
        f->transport = ov_sip_transport_free(f->transport);
}

/*----------------------------------------------------------------------------*/

static void cb_closed(void *userdata, const ov_sip_peer *peer) {

    struct fixture *f = userdata;

    if (f->closed_count < TEST_MESSAGES_MAX)
        f->closed[f->closed_count] = *peer;

    f->closed_count++;

    if (f->free_on_closed)
        f->transport = ov_sip_transport_free(f->transport);
}

/*----------------------------------------------------------------------------*/

static void fixture_drop_messages(struct fixture *f) {

    for (size_t i = 0; i < TEST_MESSAGES_MAX; i++)
        f->msg[i] = ov_sip_message_free(f->msg[i]);

    f->count = 0;
    f->closed_count = 0;
}

/*----------------------------------------------------------------------------*/

static ov_sip_transport_config fixture_config(struct fixture *f, bool udp,
                                              bool tcp) {

    ov_sip_transport_config config = {
        .loop = f->loop,
        .io = f->io,
        .callbacks.userdata = f,
        .callbacks.message = cb_message,
        .callbacks.closed = cb_closed,
    };

    if (udp)
        config.udp = (ov_socket_configuration){.host = "127.0.0.1"};

    if (tcp)
        config.tcp = (ov_socket_configuration){.host = "127.0.0.1"};

    return config;
}

/*----------------------------------------------------------------------------*/

static bool fixture_init(struct fixture *f, bool udp, bool tcp) {

    signal(SIGPIPE, SIG_IGN);

    *f = (struct fixture){0};

    f->loop = ov_event_loop_default(ov_event_loop_config_default());
    if (!f->loop)
        return false;

    f->io = ov_io_create((ov_io_config){.loop = f->loop});
    if (!f->io)
        return false;

    if (udp || tcp) {

        f->transport = ov_sip_transport_create(fixture_config(f, udp, tcp));
        if (!f->transport)
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void fixture_clear(struct fixture *f) {

    f->transport = ov_sip_transport_free(f->transport);
    f->io = ov_io_free(f->io);
    f->loop = ov_event_loop_free(f->loop);
    fixture_drop_messages(f);
}

/*----------------------------------------------------------------------------*/

static void run_slices(ov_event_loop *loop, size_t slices) {

    for (size_t i = 0; i < slices; i++)
        ov_event_loop_run(loop, TEST_SLICE_USEC);
}

/*----------------------------------------------------------------------------*/

static bool wait_messages(struct fixture *f, size_t count) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (f->count < count) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f->loop, TEST_SLICE_USEC);

    return f->count >= count;
}

/*----------------------------------------------------------------------------*/

static bool wait_closed(struct fixture *f, size_t count) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (f->closed_count < count) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f->loop, TEST_SLICE_USEC);

    return f->closed_count >= count;
}

/*----------------------------------------------------------------------------*/

static uint16_t local_port(const struct fixture *f,
                           ov_sip_transport_type type) {

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    if (!ov_sip_transport_sent_by(f->transport, type, host, sizeof(host),
                                  &port))
        return 0;

    return port;
}

/*----------------------------------------------------------------------------*/

static struct sockaddr_in loopback(uint16_t port) {

    struct sockaddr_in sa = {0};

    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#ifdef __APPLE__
    sa.sin_len = sizeof(sa);
#endif
    return sa;
}

/*----------------------------------------------------------------------------*/

static bool raw_nonblocking(int fd) {

    int flags = fcntl(fd, F_GETFL, 0);

    return (flags >= 0) && (0 == fcntl(fd, F_SETFL, flags | O_NONBLOCK));
}

/*----------------------------------------------------------------------------*/

/* A socket of a peer, bound to some port of 127.0.0.1 */
static int raw_socket(int type, uint16_t *port) {

    int fd = socket(AF_INET, type, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_in sa = loopback(0);
    socklen_t len = sizeof(sa);

    if ((0 != bind(fd, (struct sockaddr *)&sa, sizeof(sa))) ||
        (0 != getsockname(fd, (struct sockaddr *)&sa, &len)) ||
        !raw_nonblocking(fd)) {
        close(fd);
        return -1;
    }

    if (port)
        *port = ntohs(sa.sin_port);

    return fd;
}

/*----------------------------------------------------------------------------*/

static int raw_udp(uint16_t *port) { return raw_socket(SOCK_DGRAM, port); }

/*----------------------------------------------------------------------------*/

static int raw_tcp_listen(uint16_t *port) {

    int fd = raw_socket(SOCK_STREAM, port);

    if ((fd >= 0) && (0 != listen(fd, 8))) {
        close(fd);
        return -1;
    }

    return fd;
}

/*----------------------------------------------------------------------------*/

static int raw_tcp_connect(uint16_t port, uint16_t *own_port) {

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;

    struct sockaddr_in sa = loopback(port);
    socklen_t len = sizeof(sa);

    if ((0 != connect(fd, (struct sockaddr *)&sa, sizeof(sa))) ||
        (0 != getsockname(fd, (struct sockaddr *)&sa, &len)) ||
        !raw_nonblocking(fd)) {
        close(fd);
        return -1;
    }

    if (own_port)
        *own_port = ntohs(sa.sin_port);

    return fd;
}

/*----------------------------------------------------------------------------*/

static int raw_tcp_accept(ov_event_loop *loop, int listener) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        int fd = accept(listener, NULL, NULL);

        if (fd >= 0) {

            if (!raw_nonblocking(fd)) {
                close(fd);
                return -1;
            }

            return fd;
        }

        ov_event_loop_run(loop, TEST_SLICE_USEC);
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

static bool raw_udp_send(int fd, uint16_t port, const char *data,
                         size_t length) {

    struct sockaddr_in sa = loopback(port);

    return (ssize_t)length == sendto(fd, data, length, 0,
                                     (struct sockaddr *)&sa, sizeof(sa));
}

/*----------------------------------------------------------------------------*/

static bool raw_write(int fd, const char *data, size_t length) {

    return (ssize_t)length == send(fd, data, length, 0);
}

/*----------------------------------------------------------------------------*/

/* Run the loop until something is received.
 * @returns bytes received, 0 if the peer closed, -1 if nothing arrived */
static ssize_t raw_recv(ov_event_loop *loop, int fd, char *buffer,
                        size_t size) {

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        ssize_t bytes = recv(fd, buffer, size, 0);

        if (bytes >= 0)
            return bytes;

        if ((EAGAIN != errno) && (EWOULDBLOCK != errno) && (EINTR != errno))
            return 0;

        ov_event_loop_run(loop, TEST_SLICE_USEC);
    }

    return -1;
}

/*----------------------------------------------------------------------------*/

/* Receive exactly length bytes of a stream, the buffer is terminated */
static bool raw_recv_exact(ov_event_loop *loop, int fd, char *buffer,
                           size_t size, size_t length) {

    size_t done = 0;

    if (length >= size)
        return false;

    while (done < length) {

        ssize_t bytes = raw_recv(loop, fd, buffer + done, length - done);

        if (bytes <= 0)
            return false;

        done += (size_t)bytes;
    }

    buffer[done] = 0;
    return true;
}

/*----------------------------------------------------------------------------*/

/* Nothing is waiting at a socket right now */
static bool raw_empty(int fd) {

    char buffer[16] = {0};

    return (recv(fd, buffer, sizeof(buffer), 0) < 0) &&
           ((EAGAIN == errno) || (EWOULDBLOCK == errno));
}

/*----------------------------------------------------------------------------*/

static size_t make_request(char *out, size_t size, const char *method,
                           const char *via_name, const char *via,
                           const char *call_id, const char *cseq_method) {

    int bytes = snprintf(out, size,
                         "%s sip:bob@127.0.0.1 SIP/2.0\r\n"
                         "%s: %s\r\n"
                         "Max-Forwards: 70\r\n"
                         "From: <sip:alice@example.com>;tag=1928301774\r\n"
                         "To: <sip:bob@example.com>\r\n"
                         "Call-ID: %s\r\n"
                         "CSeq: 1 %s\r\n"
                         "Content-Length: 0\r\n"
                         "\r\n",
                         method, via_name, via, call_id,
                         cseq_method ? cseq_method : method);

    if ((bytes < 1) || ((size_t)bytes >= size))
        return 0;

    return (size_t)bytes;
}

/*----------------------------------------------------------------------------*/

static size_t make_options(char *out, size_t size, const char *via,
                           const char *call_id) {

    return make_request(out, size, "OPTIONS", "Via", via, call_id, NULL);
}

/*----------------------------------------------------------------------------*/

static size_t make_response(char *out, size_t size, const char *via,
                            const char *call_id) {

    int bytes = snprintf(out, size,
                         "SIP/2.0 200 OK\r\n"
                         "Via: %s\r\n"
                         "From: <sip:alice@example.com>;tag=1928301774\r\n"
                         "To: <sip:bob@example.com>;tag=a6c85cf\r\n"
                         "Call-ID: %s\r\n"
                         "CSeq: 1 OPTIONS\r\n"
                         "Content-Length: 0\r\n"
                         "\r\n",
                         via, call_id);

    if ((bytes < 1) || ((size_t)bytes >= size))
        return 0;

    return (size_t)bytes;
}

/*----------------------------------------------------------------------------*/

static ov_sip_message *parse(const char *string) {

    return ov_sip_parse_datagram((const uint8_t *)string, strlen(string),
                                 (ov_sip_message_config){0});
}

/*----------------------------------------------------------------------------*/

static bool msg_is(const ov_sip_message *msg, const char *expected) {

    return msg && msg->buffer && expected &&
           (msg->buffer->length == strlen(expected)) &&
           (0 == memcmp(msg->buffer->start, expected, msg->buffer->length));
}

/*----------------------------------------------------------------------------*/

static bool msg_call_id_is(const ov_sip_message *msg, const char *call_id) {

    ov_memory_pointer id = {0};

    return ov_sip_message_get_call_id(msg, &id) &&
           ov_sip_pointer_equals(id, call_id);
}

/*----------------------------------------------------------------------------*/

static bool peer_is(const ov_sip_peer *peer, ov_sip_transport_type type,
                    const char *host, uint16_t port) {

    return (peer->transport == type) && (0 == strcmp(peer->host, host)) &&
           (peer->port == port);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CERTIFICATE
 *
 *      Created by the test as in ov_io_test.c: the certificates of the
 *      repository expire.
 *
 *      ------------------------------------------------------------------------
 */

static char test_dir[PATH_MAX] = {0};
static char test_cert[PATH_MAX] = {0};
static char test_key[PATH_MAX] = {0};
static char other_cert[PATH_MAX] = {0};
static char other_key[PATH_MAX] = {0};

/*----------------------------------------------------------------------------*/

static bool write_certificate(const char *name, const char *cert_path,
                              const char *key_path) {

    /* A self signed certificate for name, valid from yesterday for a year,
     * which is its own CA. */

    bool result = false;

    EVP_PKEY *pkey = NULL;
    X509 *x509 = NULL;
    FILE *fp = NULL;

    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_EC, NULL);
    if (!pctx)
        goto done;

    if (1 != EVP_PKEY_keygen_init(pctx))
        goto done;
    if (1 != EVP_PKEY_CTX_set_ec_paramgen_curve_nid(pctx, NID_X9_62_prime256v1))
        goto done;
    if (1 != EVP_PKEY_keygen(pctx, &pkey))
        goto done;

    x509 = X509_new();
    if (!x509)
        goto done;

    X509_set_version(x509, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(x509), (long)time(NULL));
    X509_gmtime_adj(X509_getm_notBefore(x509), -24 * 3600);
    X509_gmtime_adj(X509_getm_notAfter(x509), 365 * 24 * 3600);
    X509_set_pubkey(x509, pkey);

    X509_NAME *subject = X509_NAME_new();
    X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC,
                               (const unsigned char *)name, -1, -1, 0);
    X509_set_subject_name(x509, subject);
    X509_set_issuer_name(x509, subject);
    X509_NAME_free(subject);

    X509V3_CTX v3 = {0};
    X509V3_set_ctx_nodb(&v3);
    X509V3_set_ctx(&v3, x509, x509, NULL, NULL, 0);

    X509_EXTENSION *ext =
        X509V3_EXT_conf_nid(NULL, &v3, NID_basic_constraints, "CA:TRUE");
    if (!ext)
        goto done;
    X509_add_ext(x509, ext, -1);
    X509_EXTENSION_free(ext);

    char san[PATH_MAX] = {0};
    snprintf(san, sizeof(san), "DNS:%.200s", name);

    ext = X509V3_EXT_conf_nid(NULL, &v3, NID_subject_alt_name, san);
    if (!ext)
        goto done;
    X509_add_ext(x509, ext, -1);
    X509_EXTENSION_free(ext);

    if (0 == X509_sign(x509, pkey, EVP_sha256()))
        goto done;

    fp = fopen(cert_path, "w");
    if (!fp)
        goto done;
    if (1 != PEM_write_X509(fp, x509))
        goto done;
    fclose(fp);

    // a private key others may read is refused (ov_io)
    int key_fd = open(key_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    fp = (0 <= key_fd) ? fdopen(key_fd, "w") : NULL;
    if (!fp) {
        if (0 <= key_fd)
            close(key_fd);
        goto done;
    }
    if (1 != PEM_write_PrivateKey(fp, pkey, NULL, NULL, 0, NULL, NULL))
        goto done;

    result = true;

done:
    if (fp)
        fclose(fp);
    if (x509)
        X509_free(x509);
    if (pkey)
        EVP_PKEY_free(pkey);
    if (pctx)
        EVP_PKEY_CTX_free(pctx);
    return result;
}

/*----------------------------------------------------------------------------*/

int certificate_init(void) {

    const char *tmp = getenv("TMPDIR");
    if (!tmp || (0 == tmp[0]))
        tmp = "/tmp";

    int bytes =
        snprintf(test_dir, PATH_MAX, "%s/ov_sip_transport_test_XXXXXX", tmp);
    testrun((bytes > 0) && (bytes < PATH_MAX));
    testrun(NULL != mkdtemp(test_dir));

    bytes = snprintf(test_cert, PATH_MAX, "%s/test.crt", test_dir);
    testrun((bytes > 0) && (bytes < PATH_MAX));

    bytes = snprintf(test_key, PATH_MAX, "%s/test.key", test_dir);
    testrun((bytes > 0) && (bytes < PATH_MAX));

    testrun(write_certificate(TEST_DOMAIN, test_cert, test_key));

    // same name, but some other CA
    bytes = snprintf(other_cert, PATH_MAX, "%s/other.crt", test_dir);
    testrun((bytes > 0) && (bytes < PATH_MAX));

    bytes = snprintf(other_key, PATH_MAX, "%s/other.key", test_dir);
    testrun((bytes > 0) && (bytes < PATH_MAX));

    testrun(write_certificate(TEST_DOMAIN, other_cert, other_key));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int certificate_deinit(void) {

    testrun(0 != test_dir[0]);

    unlink(test_cert);
    unlink(test_key);
    unlink(other_cert);
    unlink(other_key);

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

int test_ov_sip_transport_cast(void) {

    for (uint16_t i = 0; i < 0xFFFF; i++) {

        if (i == OV_SIP_TRANSPORT_MAGIC_BYTE) {
            testrun(ov_sip_transport_cast(&i));
        } else {
            testrun(!ov_sip_transport_cast(&i));
        }
    }

    testrun(!ov_sip_transport_cast(NULL));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_transport_create(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, false, false));

    ov_sip_transport_config config = fixture_config(&f, true, true);

    // nothing configured
    testrun(!ov_sip_transport_create((ov_sip_transport_config){0}));

    // no loop
    config.loop = NULL;
    testrun(!ov_sip_transport_create(config));
    config.loop = f.loop;

    // no callback for the messages
    config.callbacks.message = NULL;
    testrun(!ov_sip_transport_create(config));
    config.callbacks.message = cb_message;

    // no socket
    config = fixture_config(&f, false, false);
    testrun(!ov_sip_transport_create(config));

    // TCP without io
    config = fixture_config(&f, false, true);
    config.io = NULL;
    testrun(!ov_sip_transport_create(config));

    // TLS without io, and without certificate
    config = fixture_config(&f, false, false);
    config.tls = (ov_socket_configuration){.host = "127.0.0.1"};
    testrun(!ov_sip_transport_create(config));
    config.io = NULL;
    testrun(!ov_sip_transport_create(config));

    // public host which is not terminated
    config = fixture_config(&f, true, false);
    memset(config.public_host, 'a', sizeof(config.public_host));
    testrun(!ov_sip_transport_create(config));

    // UDP only, without io
    config = fixture_config(&f, true, false);
    config.io = NULL;

    ov_sip_transport *transport = ov_sip_transport_create(config);
    testrun(transport);
    testrun(ov_sip_transport_cast(transport));
    testrun(ov_sip_transport_has(transport, OV_SIP_TRANSPORT_UDP));
    testrun(!ov_sip_transport_has(transport, OV_SIP_TRANSPORT_TCP));
    testrun(!ov_sip_transport_has(transport, OV_SIP_TRANSPORT_TLS));
    testrun(!ov_sip_transport_has(transport, OV_SIP_TRANSPORT_NONE));
    testrun(!ov_sip_transport_has(NULL, OV_SIP_TRANSPORT_UDP));
    testrun(NULL == ov_sip_transport_free(transport));

    // TCP only
    config = fixture_config(&f, false, true);

    transport = ov_sip_transport_create(config);
    testrun(transport);
    testrun(!ov_sip_transport_has(transport, OV_SIP_TRANSPORT_UDP));
    testrun(ov_sip_transport_has(transport, OV_SIP_TRANSPORT_TCP));
    testrun(NULL == ov_sip_transport_free(transport));

    // UDP and TCP, limits of the messages are the defaults
    config = fixture_config(&f, true, true);

    transport = ov_sip_transport_create(config);
    testrun(transport);
    testrun(ov_sip_transport_has(transport, OV_SIP_TRANSPORT_UDP));
    testrun(ov_sip_transport_has(transport, OV_SIP_TRANSPORT_TCP));
    testrun(0 != transport->message.buffer.max_size);
    testrun(0 != transport->message.header.capacity);
    testrun(NULL == ov_sip_transport_free(transport));

    // a port which is used already
    config = fixture_config(&f, true, false);

    transport = ov_sip_transport_create(config);
    testrun(transport);

    config.udp.port = transport->udp.port;
    testrun(!ov_sip_transport_create(config));

    testrun(NULL == ov_sip_transport_free(transport));

    // free of something else, and of nothing
    testrun(NULL == ov_sip_transport_free(NULL));
    testrun((void *)&f == (void *)ov_sip_transport_free((void *)&f));

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_transport_type(void) {

    testrun(0 == strcmp("UDP", ov_sip_transport_type_to_string(
                                   OV_SIP_TRANSPORT_UDP)));
    testrun(0 == strcmp("TCP", ov_sip_transport_type_to_string(
                                   OV_SIP_TRANSPORT_TCP)));
    testrun(0 == strcmp("TLS", ov_sip_transport_type_to_string(
                                   OV_SIP_TRANSPORT_TLS)));
    testrun(NULL != ov_sip_transport_type_to_string(OV_SIP_TRANSPORT_NONE));

    testrun(OV_SIP_TRANSPORT_UDP == ov_sip_transport_type_from_pointer(
                                        ov_sip_pointer_from_string("UDP")));
    testrun(OV_SIP_TRANSPORT_UDP == ov_sip_transport_type_from_pointer(
                                        ov_sip_pointer_from_string("udp")));
    testrun(OV_SIP_TRANSPORT_TCP == ov_sip_transport_type_from_pointer(
                                        ov_sip_pointer_from_string("tcp")));
    testrun(OV_SIP_TRANSPORT_TCP == ov_sip_transport_type_from_pointer(
                                        ov_sip_pointer_from_string("Tcp")));
    testrun(OV_SIP_TRANSPORT_TLS == ov_sip_transport_type_from_pointer(
                                        ov_sip_pointer_from_string("TLS")));
    testrun(OV_SIP_TRANSPORT_TLS == ov_sip_transport_type_from_pointer(
                                        ov_sip_pointer_from_string("tls")));
    testrun(OV_SIP_TRANSPORT_NONE == ov_sip_transport_type_from_pointer(
                                         ov_sip_pointer_from_string("SCTP")));
    testrun(OV_SIP_TRANSPORT_NONE == ov_sip_transport_type_from_pointer(
                                         ov_sip_pointer_from_string("TCPX")));
    testrun(OV_SIP_TRANSPORT_NONE == ov_sip_transport_type_from_pointer(
                                         ov_sip_pointer_from_string("")));
    testrun(OV_SIP_TRANSPORT_NONE ==
            ov_sip_transport_type_from_pointer((ov_memory_pointer){0}));

    testrun(!ov_sip_transport_type_is_reliable(OV_SIP_TRANSPORT_NONE));
    testrun(!ov_sip_transport_type_is_reliable(OV_SIP_TRANSPORT_UDP));
    testrun(ov_sip_transport_type_is_reliable(OV_SIP_TRANSPORT_TCP));
    testrun(ov_sip_transport_type_is_reliable(OV_SIP_TRANSPORT_TLS));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_transport_sent_by(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    // the address and port of the local sockets
    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                     sizeof(host), &port));
    testrun(0 == strcmp(host, "127.0.0.1"));
    testrun(0 != port);
    testrun(port == f.transport->udp.port);

    uint16_t tcp_port = 0;
    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_TCP, host,
                                     sizeof(host), &tcp_port));
    testrun(0 == strcmp(host, "127.0.0.1"));
    testrun(0 != tcp_port);
    testrun(tcp_port == f.transport->tcp.port);

    // the port is the one the socket is bound to
    struct sockaddr_in sa = {0};
    socklen_t len = sizeof(sa);
    testrun(0 == getsockname(f.transport->udp.socket, (struct sockaddr *)&sa,
                             &len));
    testrun(port == ntohs(sa.sin_port));

    // not configured, bad input
    testrun(!ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_TLS, host,
                                      sizeof(host), &port));
    testrun(!ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_NONE,
                                      host, sizeof(host), &port));
    testrun(!ov_sip_transport_sent_by(NULL, OV_SIP_TRANSPORT_UDP, host,
                                      sizeof(host), &port));
    testrun(!ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, NULL,
                                      sizeof(host), &port));
    // the port is optional
    host[0] = 0;
    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                     sizeof(host), NULL));
    testrun(0 == strcmp(host, "127.0.0.1"));

    // buffer too small
    testrun(!ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                      9, &port));
    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                     10, &port));

    f.transport = ov_sip_transport_free(f.transport);

    // public host: a name
    ov_sip_transport_config config = fixture_config(&f, true, true);
    strcpy(config.public_host, "sip.example.com");

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                     sizeof(host), &port));
    testrun(0 == strcmp(host, "sip.example.com"));
    testrun(port == f.transport->udp.port);

    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_TCP, host,
                                     sizeof(host), &port));
    testrun(0 == strcmp(host, "sip.example.com"));
    testrun(port == f.transport->tcp.port);

    f.transport = ov_sip_transport_free(f.transport);

    // public host: an IPv6 address, with and without brackets
    strcpy(config.public_host, "2001:db8::1");

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);
    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                     sizeof(host), &port));
    testrun(0 == strcmp(host, "[2001:db8::1]"));
    f.transport = ov_sip_transport_free(f.transport);

    strcpy(config.public_host, "[2001:db8::1]");

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);
    testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP, host,
                                     sizeof(host), &port));
    testrun(0 == strcmp(host, "[2001:db8::1]"));
    f.transport = ov_sip_transport_free(f.transport);

    // local socket of IPv6 (if the host has it)
    config = fixture_config(&f, false, false);
    config.io = NULL;
    config.udp = (ov_socket_configuration){.host = "::1"};

    f.transport = ov_sip_transport_create(config);

    if (f.transport) {

        testrun(ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_UDP,
                                         host, sizeof(host), &port));
        testrun(0 == strcmp(host, "[::1]"));
        testrun(0 != port);

    } else {

        testrun_log("IPv6 loopback not available - skipped");
    }

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_sip_transport_resolve(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_uri uri = {0};
    ov_sip_peer peer = {0};

    // UDP without a transport parameter, default port
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));
    testrun(0 == peer.socket);
    testrun(0 == peer.connection);

    // port of the URI
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1:5080", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5080));

    // transport parameter
    testrun(ov_sip_uri_parse_string("sip:192.0.2.1;transport=tcp", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5060));

    testrun(ov_sip_uri_parse_string("sip:192.0.2.1:7000;transport=TCP", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 7000));

    testrun(ov_sip_uri_parse_string("sip:192.0.2.1;transport=udp", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    // TLS is not configured: sips, transport=tls
    testrun(ov_sip_uri_parse_string("sips:alice@192.0.2.1", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    testrun(ov_sip_uri_parse_string("sip:192.0.2.1;transport=tls", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    // a transport which is none of this implementation
    testrun(ov_sip_uri_parse_string("sip:192.0.2.1;transport=sctp", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    // a multicast or unspecified maddr (of a Contact of anybody) refuses
    // the URI: no requests to a group
    testrun(ov_sip_uri_parse_string("sip:alice@example.invalid;maddr=224.2.0.1",
                                    &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1;maddr=224.0.0.1",
                                    &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(!ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1;maddr=[ff02::1]",
                                    &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1;maddr=0.0.0.0",
                                    &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    // nor is the host of the URI one
    // the same address, written as IPv6
    const char *mapped[] = {"sip:alice@[::ffff:224.0.0.1]",
                            "sip:alice@[::ffff:0.0.0.0]",
                            "sip:alice@192.0.2.1;maddr=[::ffff:224.0.0.1]"};
    for (size_t i = 0; i < sizeof(mapped) / sizeof(mapped[0]); i++) {
        testrun(ov_sip_uri_parse_string(mapped[i], &uri));
        testrun(!ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));
    }
    testrun(ov_sip_uri_parse_string("sip:alice@[::ffff:192.0.2.1]", &uri));
    testrun(ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));

    testrun(ov_sip_uri_parse_string("sip:alice@224.0.0.1", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(!ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));
    testrun(ov_sip_uri_parse_string("sip:alice@0.0.0.0", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(ov_sip_uri_parse_string("sip:alice@[::]", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    // non-multicast / hostname maddr is ignored (falls back to uri host, anti-SSRF)
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1;maddr=192.0.2.9",
                                    &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1;maddr=evil.invalid",
                                    &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    // IPv6: without brackets
    testrun(ov_sip_uri_parse_string("sip:alice@[2001:db8::7]:5070", &uri));
    testrun(uri.ipv6);
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "2001:db8::7", 5070));

    // an address written in another way is the same peer
    testrun(ov_sip_uri_parse_string("sip:alice@[2001:DB8:0:0::0007]:5070",
                                    &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "2001:db8::7", 5070));
    testrun(ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "2001:db8::7", 5070));

    testrun(ov_sip_uri_parse_string("sip:[::1];transport=tcp", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TCP, "::1", 5060));

    // a name is resolved to an address and preserves domain for TLS verification
    testrun(ov_sip_uri_parse_string("sip:alice@localhost", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(OV_SIP_TRANSPORT_UDP == peer.transport);
    testrun(0 == strcmp(peer.host, "127.0.0.1"));
    testrun(0 == strcmp(peer.domain, "localhost"));
    testrun(5060 == peer.port);

    testrun(ov_sip_uri_parse_string("sip:alice@localhost:5099;transport=tcp",
                                    &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(OV_SIP_TRANSPORT_TCP == peer.transport);
    testrun((0 == strcmp(peer.host, "127.0.0.1")) ||
            (0 == strcmp(peer.host, "::1")));
    testrun(0 == strcmp(peer.domain, "localhost"));
    testrun(5099 == peer.port);

    // numeric IP leaves peer.domain empty
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(0 == peer.domain[0]);

    // a name which cannot be resolved (RFC 2606)
    testrun(ov_sip_uri_parse_string("sip:alice@host.invalid", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(OV_SIP_TRANSPORT_NONE == peer.transport);

    // no SIP URI
    testrun(ov_sip_uri_parse_string("tel:+49123456", &uri));
    testrun(!uri.sip);
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    // bad input
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1", &uri));
    testrun(!ov_sip_transport_resolve(NULL, &uri, &peer));
    testrun(!ov_sip_transport_resolve(f.transport, NULL, &peer));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, NULL));

    f.transport = ov_sip_transport_free(f.transport);

    // without UDP: TCP without a transport parameter
    f.transport = ov_sip_transport_create(fixture_config(&f, false, true));
    testrun(f.transport);

    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5060));

    testrun(ov_sip_uri_parse_string("sip:192.0.2.1;transport=udp", &uri));
    testrun(!ov_sip_transport_resolve(f.transport, &uri, &peer));

    f.transport = ov_sip_transport_free(f.transport);

    // with TLS: sips and transport=tls, default port 5061
    ov_sip_transport_config config = fixture_config(&f, true, true);
    config.tls = (ov_socket_configuration){.host = "127.0.0.1"};
    strcpy(config.ssl.domain, TEST_DOMAIN);
    strcpy(config.ssl.certificate.cert, test_cert);
    strcpy(config.ssl.certificate.key, test_key);
    strcpy(config.ssl.ca.file, test_cert);

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);
    testrun(ov_sip_transport_has(f.transport, OV_SIP_TRANSPORT_TLS));

    testrun(ov_sip_uri_parse_string("sips:alice@192.0.2.1", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5061));

    testrun(ov_sip_uri_parse_string("sips:alice@192.0.2.1;transport=tcp",
                                    &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5061));

    testrun(ov_sip_uri_parse_string("sip:192.0.2.1;transport=tls", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5061));

    testrun(ov_sip_uri_parse_string("sips:192.0.2.1:6000", &uri));
    testrun(ov_sip_transport_resolve(f.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 6000));

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_udp_receive_request(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_UDP);
    testrun(0 != port);

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char expect_via[512] = {0};
    char sent[2048] = {0};
    char expect[2048] = {0};
    size_t len = 0;

    // (1) sent-by is the source: nothing is changed
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK1",
             raw_port);
    len = make_options(sent, sizeof(sent), via, "one");
    testrun(len > 0);
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 1));
    testrun(msg_is(f.msg[0], sent));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_UDP, "127.0.0.1", raw_port));
    testrun(0 == f.source[0].socket);
    testrun(0 == f.source[0].connection);
    testrun(!ov_sip_message_is_response(f.msg[0]));

    // (2) sent-by is some other address: received is added
    len = make_options(sent, sizeof(sent),
                       "SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK2", "two");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 2));
    make_options(
        expect, sizeof(expect),
        "SIP/2.0/UDP 10.0.0.1:5060;branch=z9hG4bK2;received=127.0.0.1", "two");
    testrun(msg_is(f.msg[1], expect));
    testrun(peer_is(&f.source[1], OV_SIP_TRANSPORT_UDP, "127.0.0.1", raw_port));

    ov_sip_via parsed = {0};
    testrun(ov_sip_message_get_via(f.msg[1], &parsed));
    const ov_sip_param *param = ov_sip_params_get(&parsed.params, "received");
    testrun(param);
    testrun(ov_sip_pointer_equals(param->value, "127.0.0.1"));
    testrun(ov_sip_message_validate(f.msg[1], NULL));

    // (3) sent-by is a name: received is added, even without parameters
    len = make_options(sent, sizeof(sent), "SIP/2.0/UDP client.example.com",
                       "three");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 3));
    make_options(expect, sizeof(expect),
                 "SIP/2.0/UDP client.example.com;received=127.0.0.1", "three");
    testrun(msg_is(f.msg[2], expect));

    // (4) rport: the port of the source, and received in each case
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 127.0.0.1:%u;rport;branch=z9hG4bK4", raw_port);
    len = make_options(sent, sizeof(sent), via, "four");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 4));
    snprintf(expect_via, sizeof(expect_via),
             "SIP/2.0/UDP 127.0.0.1:%u;rport=%u;branch=z9hG4bK4"
             ";received=127.0.0.1",
             raw_port, raw_port);
    make_options(expect, sizeof(expect), expect_via, "four");
    testrun(msg_is(f.msg[3], expect));

    testrun(ov_sip_message_get_via(f.msg[3], &parsed));
    param = ov_sip_params_get(&parsed.params, "rport");
    testrun(param);
    uint32_t number = 0;
    testrun(ov_sip_number_parse(param->value, &number));
    testrun(number == raw_port);
    testrun(ov_sip_params_get(&parsed.params, "received"));
    testrun(ov_sip_params_get(&parsed.params, "branch"));

    // rport as last parameter, with some other address
    len = make_options(sent, sizeof(sent),
                       "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK4b;rport", "four-b");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 5));
    snprintf(expect_via, sizeof(expect_via),
             "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK4b;rport=%u"
             ";received=127.0.0.1",
             raw_port);
    make_options(expect, sizeof(expect), expect_via, "four-b");
    testrun(msg_is(f.msg[4], expect));

    // (5) several values in one line: the first one only
    len = make_options(sent, sizeof(sent),
                       "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK5a, "
                       "SIP/2.0/UDP 10.0.0.2;branch=z9hG4bK5b ,"
                       "SIP/2.0/TCP 10.0.0.3;rport",
                       "five");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 6));
    make_options(expect, sizeof(expect),
                 "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK5a;received=127.0.0.1, "
                 "SIP/2.0/UDP 10.0.0.2;branch=z9hG4bK5b ,"
                 "SIP/2.0/TCP 10.0.0.3;rport",
                 "five");
    testrun(msg_is(f.msg[5], expect));

    // (6) compact form of the name
    len = make_request(sent, sizeof(sent), "OPTIONS", "v",
                       "SIP/2.0/UDP 10.0.0.1:5060;rport;branch=z9hG4bK6",
                       "six", NULL);
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 7));
    snprintf(expect_via, sizeof(expect_via),
             "SIP/2.0/UDP 10.0.0.1:5060;rport=%u;branch=z9hG4bK6"
             ";received=127.0.0.1",
             raw_port);
    make_request(expect, sizeof(expect), "OPTIONS", "v", expect_via, "six",
                 NULL);
    testrun(msg_is(f.msg[6], expect));

    // (7) received and a port of rport which came with the request are
    //     not kept
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 127.0.0.1:%u;received=192.0.2.66;branch=z9hG4bK7",
             raw_port);
    len = make_options(sent, sizeof(sent), via, "seven");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 8));
    snprintf(expect_via, sizeof(expect_via),
             "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK7", raw_port);
    make_options(expect, sizeof(expect), expect_via, "seven");
    testrun(msg_is(f.msg[7], expect));

    len = make_options(sent, sizeof(sent),
                       "SIP/2.0/UDP 10.0.0.1;rport=1;received=192.0.2.66",
                       "seven-b");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 9));
    snprintf(expect_via, sizeof(expect_via),
             "SIP/2.0/UDP 10.0.0.1;rport=%u;received=127.0.0.1", raw_port);
    make_options(expect, sizeof(expect), expect_via, "seven-b");
    testrun(msg_is(f.msg[8], expect));

    fixture_drop_messages(&f);

    // (8) further Via lines, other header and a body stay as they are,
    //     a body without Content-Length ends with the datagram
    const char *with_body = "INVITE sip:bob@127.0.0.1 SIP/2.0\r\n"
                            "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK8a\r\n"
                            "Via: SIP/2.0/UDP 10.0.0.2;branch=z9hG4bK8b\r\n"
                            "X-Custom:   spaces  kept \r\n"
                            "f: <sip:alice@example.com>;tag=1\r\n"
                            "t: <sip:bob@example.com>\r\n"
                            "i: eight\r\n"
                            "CSeq: 1 INVITE\r\n"
                            "c: application/sdp\r\n"
                            "\r\n"
                            "v=0\r\n";

    const char *with_body_expect =
        "INVITE sip:bob@127.0.0.1 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK8a;received=127.0.0.1\r\n"
        "Via: SIP/2.0/UDP 10.0.0.2;branch=z9hG4bK8b\r\n"
        "X-Custom:   spaces  kept \r\n"
        "f: <sip:alice@example.com>;tag=1\r\n"
        "t: <sip:bob@example.com>\r\n"
        "i: eight\r\n"
        "CSeq: 1 INVITE\r\n"
        "c: application/sdp\r\n"
        "\r\n"
        "v=0\r\n";

    testrun(raw_udp_send(raw, port, with_body, strlen(with_body)));
    testrun(wait_messages(&f, 1));
    testrun(msg_is(f.msg[0], with_body_expect));
    testrun(5 == f.msg[0]->body.length);
    testrun(0 == memcmp(f.msg[0]->body.start, "v=0\r\n", 5));

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_udp_receive_request_ipv6(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, false, false));

    ov_sip_transport_config config = fixture_config(&f, false, false);
    config.io = NULL;
    config.udp = (ov_socket_configuration){.host = "::1"};

    f.transport = ov_sip_transport_create(config);

    if (!f.transport) {

        testrun_log("IPv6 loopback not available - skipped");
        fixture_clear(&f);
        return testrun_log_success();
    }

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    int raw = socket(AF_INET6, SOCK_DGRAM, 0);
    testrun(raw >= 0);

    struct sockaddr_in6 sa = {0};
    socklen_t sa_len = sizeof(sa);

    sa.sin6_family = AF_INET6;
    sa.sin6_addr = in6addr_loopback;
    testrun(0 == bind(raw, (struct sockaddr *)&sa, sizeof(sa)));
    testrun(0 == getsockname(raw, (struct sockaddr *)&sa, &sa_len));
    testrun(raw_nonblocking(raw));

    uint16_t raw_port = ntohs(sa.sin6_port);

    struct sockaddr_in6 to = {0};
    to.sin6_family = AF_INET6;
    to.sin6_addr = in6addr_loopback;
    to.sin6_port = htons(port);

    char via[512] = {0};
    char sent[2048] = {0};
    char expect[2048] = {0};

    // sent-by is the source, written in some other way
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP [0:0:0:0:0:0:0:1]:%u;branch=z9hG4bK1", raw_port);
    size_t len = make_options(sent, sizeof(sent), via, "one");
    testrun((ssize_t)len == sendto(raw, sent, len, 0, (struct sockaddr *)&to,
                                   sizeof(to)));
    testrun(wait_messages(&f, 1));
    testrun(msg_is(f.msg[0], sent));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_UDP, "::1", raw_port));

    // some other address: received without brackets
    len = make_options(sent, sizeof(sent),
                       "SIP/2.0/UDP [2001:db8::1];branch=z9hG4bK2", "two");
    testrun((ssize_t)len == sendto(raw, sent, len, 0, (struct sockaddr *)&to,
                                   sizeof(to)));
    testrun(wait_messages(&f, 2));
    make_options(expect, sizeof(expect),
                 "SIP/2.0/UDP [2001:db8::1];branch=z9hG4bK2;received=::1",
                 "two");
    testrun(msg_is(f.msg[1], expect));

    // the response to it is sent to received
    ov_sip_message *response =
        ov_sip_message_create_response(f.msg[1], 200, NULL, "tag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    // (no rport: to the port of sent-by, which is the default one)
    testrun(ov_sip_transport_send_response(f.transport, response,
                                           &f.source[1]));
    response = ov_sip_message_free(response);

    // a request to the peer
    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP,
                        .host = "::1",
                        .port = raw_port};

    ov_sip_message *msg = parse(sent);
    testrun(msg);
    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    msg = ov_sip_message_free(msg);

    char buffer[2048] = {0};
    ssize_t bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes == (ssize_t)strlen(sent));
    testrun(0 == memcmp(buffer, sent, (size_t)bytes));

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_udp_receive_invalid(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, false, false));

    ov_sip_transport_config config = fixture_config(&f, true, false);
    config.message.buffer.max_size = 800;

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    char sent[4096] = {0};
    char buffer[4096] = {0};
    size_t len = 0;

    // an invalid request (method of CSeq is another one): 400, to the
    // source and not to what Via tells
    len = make_request(sent, sizeof(sent), "OPTIONS", "Via",
                       "SIP/2.0/UDP 10.0.0.1:9;branch=z9hG4bK1", "bad-one",
                       "INVITE");
    testrun(raw_udp_send(raw, port, sent, len));

    ssize_t bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 0);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 400 Bad Request\r\n", 25));
    testrun(0 == f.count);

    ov_sip_message *response = parse(buffer);
    testrun(response);
    testrun(400 == response->status.code);
    testrun(msg_call_id_is(response, "bad-one"));
    ov_sip_via via = {0};
    testrun(ov_sip_message_get_via(response, &via));
    testrun(ov_sip_pointer_equals(via.host, "10.0.0.1"));
    testrun(ov_sip_message_header(response, OV_SIP_CONTENT_LENGTH));
    response = ov_sip_message_free(response);

    // a tag without value in From: 400
    const char *no_tag = "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                         "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK2\r\n"
                         "From: <sip:alice@example.com>;tag\r\n"
                         "To: <sip:bob@example.com>\r\n"
                         "Call-ID: bad-two\r\n"
                         "CSeq: 1 OPTIONS\r\n"
                         "Content-Length: 0\r\n"
                         "\r\n";

    testrun(raw_udp_send(raw, port, no_tag, strlen(no_tag)));
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 0);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));
    testrun(NULL != strstr(buffer, "bad-two"));

    // a response of status 000 is no message at all: dropped, not taken for
    // a request which gets a 400. The next answer is the one to bad-two.
    const char *zero = "SIP/2.0 000 x\r\n"
                       "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK2\r\n"
                       "From: <sip:alice@example.com>;tag=1\r\n"
                       "To: <sip:bob@example.com>\r\n"
                       "Call-ID: bad-zero\r\n"
                       "CSeq: 1 OPTIONS\r\n"
                       "Content-Length: 0\r\n"
                       "\r\n";

    testrun(raw_udp_send(raw, port, zero, strlen(zero)));
    testrun(raw_udp_send(raw, port, no_tag, strlen(no_tag)));
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 0);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));
    testrun(NULL != strstr(buffer, "bad-two"));
    testrun(NULL == strstr(buffer, "bad-zero"));
    testrun(0 == f.count);

    // some other version of SIP: 505
    const char *version = "OPTIONS sip:bob@127.0.0.1 SIP/3.0\r\n"
                          "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK2\r\n"
                          "From: <sip:alice@example.com>;tag=1\r\n"
                          "To: <sip:bob@example.com>\r\n"
                          "Call-ID: bad-version\r\n"
                          "CSeq: 1 OPTIONS\r\n"
                          "Content-Length: 0\r\n"
                          "\r\n";

    testrun(raw_udp_send(raw, port, version, strlen(version)));
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 0);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 505 ", 12));
    testrun(NULL != strstr(buffer, "bad-version"));

    /* What is dropped without an answer, each followed by nothing: the
     * invalid request at the end is the first one which is answered. */

    // an invalid ACK is never answered
    len = make_request(sent, sizeof(sent), "ACK", "Via",
                       "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK3", "bad-ack",
                       "INVITE");
    testrun(raw_udp_send(raw, port, sent, len));

    // an invalid response is never answered
    const char *bad_response = "SIP/2.0 200 OK\r\n"
                               "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK4\r\n"
                               "To: <sip:bob@example.com>\r\n"
                               "Call-ID: bad-response\r\n"
                               "CSeq: 1 OPTIONS\r\n"
                               "Content-Length: 0\r\n"
                               "\r\n";
    testrun(raw_udp_send(raw, port, bad_response, strlen(bad_response)));

    // a request without anything to build a response from
    const char *no_header = "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                            "Call-ID: bad-no-header\r\n"
                            "\r\n";
    testrun(raw_udp_send(raw, port, no_header, strlen(no_header)));

    // garbage, a keep alive, a message which is cut
    testrun(raw_udp_send(raw, port, "garbage", 7));
    testrun(raw_udp_send(raw, port, "\r\n\r\n", 4));
    testrun(raw_udp_send(raw, port, "\0\0\0\0", 4));

    len = make_options(sent, sizeof(sent), "SIP/2.0/UDP 10.0.0.1", "cut");
    testrun(raw_udp_send(raw, port, sent, len - 30));

    const char *short_body = "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                             "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK5\r\n"
                             "From: <sip:alice@example.com>;tag=1\r\n"
                             "To: <sip:bob@example.com>\r\n"
                             "Call-ID: bad-short\r\n"
                             "CSeq: 1 OPTIONS\r\n"
                             "Content-Length: 100\r\n"
                             "\r\n"
                             "short";
    testrun(raw_udp_send(raw, port, short_body, strlen(short_body)));

    // more than the max size of a message (a valid one otherwise)
    int head = snprintf(sent, sizeof(sent),
                        "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                        "Via: SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK6\r\n"
                        "From: <sip:alice@example.com>;tag=1\r\n"
                        "To: <sip:bob@example.com>\r\n"
                        "Call-ID: too-big\r\n"
                        "CSeq: 1 OPTIONS\r\n"
                        "Content-Type: text/plain\r\n"
                        "Content-Length: 1000\r\n"
                        "\r\n",
                        raw_port);
    testrun(head > 0);
    memset(sent + head, 'x', 1000);
    testrun(raw_udp_send(raw, port, sent, (size_t)head + 1000));

    // the one which is answered
    len = make_request(sent, sizeof(sent), "OPTIONS", "Via",
                       "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK7", "bad-last",
                       "BYE");
    testrun(raw_udp_send(raw, port, sent, len));

    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 0);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));
    testrun(NULL != strstr(buffer, "bad-last"));
    testrun(NULL == strstr(buffer, "bad-ack"));
    testrun(raw_empty(raw));
    testrun(0 == f.count);

    // a valid one still arrives
    snprintf(buffer, sizeof(buffer), "SIP/2.0/UDP 127.0.0.1:%u", raw_port);
    len = make_options(sent, sizeof(sent), buffer, "good");
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(wait_messages(&f, 1));
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], sent));
    testrun(raw_empty(raw));

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_udp_receive_response(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char sent[2048] = {0};
    char own[2048] = {0};
    size_t len = 0;

    // Via of someone else: address, port, name
    snprintf(via, sizeof(via), "SIP/2.0/UDP 10.9.9.9:%u;branch=z9hG4bK1", port);
    len = make_response(sent, sizeof(sent), via, "foreign-address");
    testrun(raw_udp_send(raw, port, sent, len));

    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK2",
             (port == 5060) ? 5061 : 5060);
    len = make_response(sent, sizeof(sent), via, "foreign-port");
    testrun(raw_udp_send(raw, port, sent, len));

    // (no port is the default port, which is not the one of the socket)
    len = make_response(sent, sizeof(sent),
                        "SIP/2.0/UDP 127.0.0.1;branch=z9hG4bK3",
                        "foreign-default-port");
    testrun(raw_udp_send(raw, port, sent, len));

    snprintf(via, sizeof(via), "SIP/2.0/UDP sip.example.com:%u", port);
    len = make_response(sent, sizeof(sent), via, "foreign-name");
    testrun(raw_udp_send(raw, port, sent, len));

    // the own Via: delivered as received, received and rport of it stay
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK4;received=192.0.2.1"
             ";rport=7",
             port);
    len = make_response(own, sizeof(own), via, "own");
    testrun(raw_udp_send(raw, port, own, len));

    testrun(wait_messages(&f, 1));
    run_slices(f.loop, 3);
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], own));
    testrun(ov_sip_message_is_response(f.msg[0]));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_UDP, "127.0.0.1", raw_port));

    // responses are never answered
    testrun(raw_empty(raw));

    f.transport = ov_sip_transport_free(f.transport);
    fixture_drop_messages(&f);

    // with a public host: the name without case, and the local address
    ov_sip_transport_config config = fixture_config(&f, true, false);
    strcpy(config.public_host, "SIP.Example.com");

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    snprintf(via, sizeof(via), "SIP/2.0/UDP other.example.com:%u", port);
    len = make_response(sent, sizeof(sent), via, "foreign-name");
    testrun(raw_udp_send(raw, port, sent, len));

    snprintf(via, sizeof(via), "SIP/2.0/UDP sip.example.COM:%u;branch=z9hG4bK5",
             port);
    len = make_response(sent, sizeof(sent), via, "own-name");
    testrun(raw_udp_send(raw, port, sent, len));

    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK6", port);
    len = make_response(sent, sizeof(sent), via, "own-address");
    testrun(raw_udp_send(raw, port, sent, len));

    testrun(wait_messages(&f, 2));
    run_slices(f.loop, 3);
    testrun(2 == f.count);
    testrun(msg_call_id_is(f.msg[0], "own-name"));
    testrun(msg_call_id_is(f.msg[1], "own-address"));

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_udp_send(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    int raw1 = raw_udp(&port1);
    int raw2 = raw_udp(&port2);
    testrun(raw1 >= 0);
    testrun(raw2 >= 0);

    char via[512] = {0};
    char string[2048] = {0};
    char buffer[4096] = {0};
    ssize_t bytes = 0;

    // a request, as one datagram from the socket of the transport
    make_options(string, sizeof(string), "SIP/2.0/UDP 127.0.0.1:5060", "one");

    ov_sip_message *msg = parse(string);
    testrun(msg);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP,
                        .host = "127.0.0.1",
                        .port = port1,
                        .socket = 77,
                        .connection = 77};

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    testrun(0 == peer.socket);
    testrun(0 == peer.connection);

    struct sockaddr_in from = {0};
    socklen_t from_len = sizeof(from);

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        bytes = recvfrom(raw1, buffer, sizeof(buffer), 0,
                         (struct sockaddr *)&from, &from_len);
        if (bytes >= 0)
            break;

        ov_event_loop_run(f.loop, TEST_SLICE_USEC);
    }

    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(port == ntohs(from.sin_port));
    testrun(raw_empty(raw2));

    // not to be sent: no such transport, no address, no port, bad input
    peer.transport = OV_SIP_TRANSPORT_TCP;
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    peer.transport = OV_SIP_TRANSPORT_NONE;
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    peer.transport = OV_SIP_TRANSPORT_UDP;

    strcpy(peer.host, "localhost");
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    strcpy(peer.host, "");
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    strcpy(peer.host, "127.0.0.1");

    peer.port = 0;
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    peer.port = port1;

    testrun(!ov_sip_transport_send(NULL, msg, &peer));
    testrun(!ov_sip_transport_send(f.transport, NULL, &peer));
    testrun(!ov_sip_transport_send(f.transport, msg, NULL));
    testrun(raw_empty(raw1));

    msg = ov_sip_message_free(msg);

    // more than a datagram is able to carry
    {
        size_t size = 70000;
        char *big = calloc(1, size);
        testrun(big);

        int head = snprintf(big, size,
                            "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                            "Via: SIP/2.0/UDP 127.0.0.1\r\n"
                            "From: <sip:alice@example.com>;tag=1\r\n"
                            "To: <sip:bob@example.com>\r\n"
                            "Call-ID: big\r\n"
                            "CSeq: 1 OPTIONS\r\n"
                            "Content-Type: text/plain\r\n"
                            "Content-Length: %i\r\n"
                            "\r\n",
                            IMPL_UDP_MAX_SEND);
        testrun(head > 0);
        memset(big + head, 'x', IMPL_UDP_MAX_SEND);

        msg = ov_sip_parse_datagram((uint8_t *)big,
                                    (size_t)head + IMPL_UDP_MAX_SEND,
                                    (ov_sip_message_config){0});
        free(big);
        testrun(msg);
        testrun(msg->buffer->length > IMPL_UDP_MAX_SEND);
        testrun(!ov_sip_transport_send(f.transport, msg, &peer));
        testrun(raw_empty(raw1));
        msg = ov_sip_message_free(msg);
    }

    /* Responses (RFC 3261 18.2.2, RFC 3581 4). The source is some address
     * nothing is sent to: UDP is routed by the Via only. */

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP,
                          .host = "192.0.2.200",
                          .port = 9};

    // non-multicast / hostname maddr must NOT hijack received (anti-reflection)
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 10.0.0.1:%u;maddr=192.0.2.99;received=127.0.0.1"
             ";rport=%u",
             port2, port1);
    make_response(string, sizeof(string), via, "maddr-unicast-ignored");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw1, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(raw_empty(raw2));

    // hostname maddr must NOT trigger DNS or hijack received
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 10.0.0.1:%u;maddr=host.invalid;received=127.0.0.1"
             ";rport=%u",
             port2, port1);
    make_response(string, sizeof(string), via, "maddr-host-ignored");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw1, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(raw_empty(raw2));

    // received and rport: to received and the port of rport
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 10.0.0.1:%u;rport=%u;branch=z9hG4bK1"
             ";received=127.0.0.1",
             port2, port1);
    make_response(string, sizeof(string), via, "received-rport");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw1, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(raw_empty(raw2));

    // received only (rport without value too): the port of sent-by
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 10.0.0.1:%u;branch=z9hG4bK2;received=127.0.0.1",
             port2);
    make_response(string, sizeof(string), via, "received");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw2, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(raw_empty(raw1));

    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 10.0.0.1:%u;rport;received=127.0.0.1", port1);
    make_response(string, sizeof(string), via, "received-rport-empty");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw1, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(raw_empty(raw2));

    // sent-by only: an address
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK3",
             port1);
    make_response(string, sizeof(string), via, "sent-by");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw1, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(raw_empty(raw2));

    /* sent-by only: a name, the topmost Via of several. It is looked up
     * (by the fake resolver, no DNS) and the response is sent when the
     * answer is there: true only says it was handed on. */
    fake.hold = true;

    snprintf(via, sizeof(via),
             "SIP/2.0/UDP sent-by.test:%u;branch=z9hG4bK4, "
             "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK5",
             port2, port1);
    make_response(string, sizeof(string), via, "sent-by-name");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    testrun(1 == fake.count);
    testrun(0 == strcmp(fake.lookup[0].host, "sent-by.test"));
    testrun(port2 == fake.lookup[0].port);
    testrun(raw_empty(raw1));
    testrun(raw_empty(raw2));

    testrun(fake_answer(0, "127.0.0.1"));

    bytes = raw_recv(f.loop, raw2, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));
    testrun(0 == memcmp(buffer, string, (size_t)bytes));
    testrun(raw_empty(raw1));

    /* a name which cannot be resolved: handed on as any other name (a
     * special case for ".invalid" is gone), nothing is sent */
    make_response(string, sizeof(string), "SIP/2.0/UDP host.invalid:5060",
                  "sent-by-invalid");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    testrun(2 == fake.count);
    testrun(0 == strcmp(fake.lookup[1].host, "host.invalid"));
    testrun(fake_answer(1, NULL));

    // discarded by the resolver: nothing is sent, the payload is freed
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    testrun(3 == fake.count);
    testrun(fake_discard(2));

    // a resolver which refuses: false
    fake.refuse = true;
    testrun(!ov_sip_transport_send_response(f.transport, msg, &source));
    fake.refuse = false;
    testrun(3 == fake.count);

    run_slices(f.loop, 10);
    testrun(raw_empty(raw1));
    testrun(raw_empty(raw2));
    fake.hold = false;

    // bad input
    testrun(!ov_sip_transport_send_response(NULL, msg, &source));
    testrun(!ov_sip_transport_send_response(f.transport, NULL, &source));
    testrun(!ov_sip_transport_send_response(f.transport, msg, NULL));
    msg = ov_sip_message_free(msg);

    // a request is no response
    make_options(string, sizeof(string), "SIP/2.0/UDP 127.0.0.1:5060", "one");
    msg = parse(string);
    testrun(msg);
    testrun(!ov_sip_transport_send_response(f.transport, msg, &source));
    msg = ov_sip_message_free(msg);

    testrun(raw_empty(raw1));
    testrun(raw_empty(raw2));

    /* A request which was received and its response: back to the socket
     * the request came from, by received and rport. */

    snprintf(via, sizeof(via), "SIP/2.0/UDP 10.0.0.1:%u;rport;branch=z9hG4bK6",
             port2);
    size_t len = make_options(string, sizeof(string), via, "roundtrip");
    testrun(raw_udp_send(raw1, port, string, len));
    testrun(wait_messages(&f, 1));

    msg = ov_sip_message_create_response(f.msg[0], 200, NULL, "totag");
    msg = ov_sip_message_finish(msg, NULL, (ov_memory_pointer){0});
    testrun(msg);
    testrun(ov_sip_transport_send_response(f.transport, msg, &f.source[0]));
    msg = ov_sip_message_free(msg);

    bytes = raw_recv(f.loop, raw1, buffer, sizeof(buffer) - 1);
    testrun(bytes > 0);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 200 OK\r\n", 16));
    testrun(NULL != strstr(buffer, "roundtrip"));
    testrun(NULL != strstr(buffer, ";received=127.0.0.1"));
    testrun(raw_empty(raw2));

    close(raw1);
    close(raw2);
    fixture_clear(&f);
    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tcp_receive(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_TCP);
    testrun(0 != port);

    uint16_t raw_port = 0;
    int raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char one[2048] = {0};
    char two[2048] = {0};
    char three[2048] = {0};
    char expect[2048] = {0};
    char buffer[8192] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1",
             raw_port);

    size_t len1 = make_options(one, sizeof(one), via, "one");
    size_t len2 = make_options(two, sizeof(two), via, "two");
    size_t len3 = make_options(three, sizeof(three),
                               "SIP/2.0/TCP client.example.com;rport", "three");
    testrun(len1 && len2 && len3);

    // (1) a message over several segments
    testrun(raw_write(raw, one, 10));
    run_slices(f.loop, 5);
    testrun(0 == f.count);
    testrun(raw_write(raw, one + 10, len1 - 40));
    run_slices(f.loop, 5);
    testrun(0 == f.count);
    testrun(raw_write(raw, one + len1 - 30, 30));
    testrun(wait_messages(&f, 1));
    testrun(msg_is(f.msg[0], one));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1", raw_port));
    testrun(f.source[0].socket > 0);
    testrun(0 != f.source[0].connection);
    testrun(f.source[0].connection ==
            ov_io_get_connection_id(f.io, f.source[0].socket));

    // (2) several messages in one segment, with empty lines in between,
    //     and the start of the next one
    int bytes = snprintf(buffer, sizeof(buffer), "%s%s\r\n%s%.20s", one, two,
                         three, one);
    testrun(bytes > 0);
    testrun(raw_write(raw, buffer, (size_t)bytes));
    testrun(wait_messages(&f, 4));
    run_slices(f.loop, 3);
    testrun(4 == f.count);
    testrun(msg_is(f.msg[1], one));
    testrun(msg_is(f.msg[2], two));

    // received and rport as over UDP
    snprintf(via, sizeof(via),
             "SIP/2.0/TCP client.example.com;rport=%u;received=127.0.0.1",
             raw_port);
    make_options(expect, sizeof(expect), via, "three");
    testrun(msg_is(f.msg[3], expect));

    for (size_t i = 1; i < 4; i++) {
        testrun(f.source[i].socket == f.source[0].socket);
        testrun(f.source[i].connection == f.source[0].connection);
    }

    // ... the rest of the one which was started
    testrun(raw_write(raw, one + 20, len1 - 20));
    testrun(wait_messages(&f, 5));
    testrun(msg_is(f.msg[4], one));

    // nothing was sent to the peer so far
    testrun(raw_empty(raw));

    // (3) keep alive: CRLF CRLF is answered with CRLF
    testrun(raw_write(raw, "\r\n\r\n", 4));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 2));
    testrun(0 == strcmp(buffer, "\r\n"));

    // in pieces
    testrun(raw_write(raw, "\r", 1));
    run_slices(f.loop, 3);
    testrun(raw_write(raw, "\n\r", 2));
    run_slices(f.loop, 3);
    testrun(raw_empty(raw));
    testrun(raw_write(raw, "\n", 1));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 2));
    testrun(0 == strcmp(buffer, "\r\n"));

    // behind a message, within the segment of it, and in front of one
    bytes = snprintf(buffer, sizeof(buffer), "%s\r\n\r\n%s", one, two);
    testrun(raw_write(raw, buffer, (size_t)bytes));
    testrun(wait_messages(&f, 7));
    testrun(msg_is(f.msg[5], one));
    testrun(msg_is(f.msg[6], two));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 2));
    testrun(0 == strcmp(buffer, "\r\n"));
    testrun(raw_empty(raw));

    fixture_drop_messages(&f);

    // (4) CRLF CRLF within a message is no keep alive: a body of it, which
    //     arrives while the message is not complete
    const char *with_body = "MESSAGE sip:bob@127.0.0.1 SIP/2.0\r\n"
                            "Via: SIP/2.0/TCP 127.0.0.1;branch=z9hG4bK2\r\n"
                            "From: <sip:alice@example.com>;tag=1\r\n"
                            "To: <sip:bob@example.com>\r\n"
                            "Call-ID: body\r\n"
                            "CSeq: 1 MESSAGE\r\n"
                            "Content-Type: text/plain\r\n"
                            "Content-Length: 8\r\n"
                            "\r\n";

    testrun(raw_write(raw, with_body, strlen(with_body)));
    run_slices(f.loop, 5);
    testrun(0 == f.count);
    testrun(raw_write(raw, "\r\n\r\n", 4));
    run_slices(f.loop, 5);
    testrun(0 == f.count);
    testrun(raw_write(raw, "\r\n\r\n", 4));
    testrun(wait_messages(&f, 1));
    testrun(8 == f.msg[0]->body.length);
    testrun(0 == memcmp(f.msg[0]->body.start, "\r\n\r\n\r\n\r\n", 8));

    // (5) an invalid request: 400 over the connection. It is the first
    //     which is sent: no keep alive was answered within the body
    size_t len = make_request(buffer, sizeof(buffer), "OPTIONS", "Via",
                              "SIP/2.0/TCP 10.0.0.1;branch=z9hG4bK3",
                              "bad-one", "INVITE");
    testrun(raw_write(raw, buffer, len));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 12));
    testrun(0 == strcmp(buffer, "SIP/2.0 400 "));

    // (the rest of the response)
    ssize_t got = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(got > 0);
    buffer[got] = 0;
    testrun(NULL != strstr(buffer, "bad-one"));
    testrun(1 == f.count);
    testrun(0 == f.closed_count);

    // (6) the response of a request, over the connection of the request
    testrun(raw_write(raw, three, len3));
    testrun(wait_messages(&f, 2));

    ov_sip_message *response =
        ov_sip_message_create_response(f.msg[1], 200, NULL, "totag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);
    testrun(ov_sip_transport_send_response(f.transport, response,
                                           &f.source[1]));

    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer),
                           response->buffer->length));
    testrun(0 == memcmp(buffer, response->buffer->start,
                        response->buffer->length));
    response = ov_sip_message_free(response);

    // a request to the peer of an accepted connection: over it
    ov_sip_message *msg = parse(one);
    testrun(msg);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = raw_port};

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    testrun(peer.socket == f.source[1].socket);
    testrun(peer.connection == f.source[1].connection);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len1));
    testrun(0 == strcmp(buffer, one));
    msg = ov_sip_message_free(msg);

    // a response of the peer with the Via of the transport is delivered,
    // one of someone else is not
    snprintf(via, sizeof(via), "SIP/2.0/TCP 10.9.9.9:%u", port);
    len = make_response(buffer, sizeof(buffer), via, "foreign");
    testrun(raw_write(raw, buffer, len));

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK4",
             port);
    len = make_response(buffer, sizeof(buffer), via, "own");
    testrun(raw_write(raw, buffer, len));

    testrun(wait_messages(&f, 3));
    run_slices(f.loop, 3);
    testrun(3 == f.count);
    testrun(msg_is(f.msg[2], buffer));
    testrun(0 == f.closed_count);

    fixture_drop_messages(&f);

    // a response of status 7xx with its Content-Length: just that one is
    // dropped, the connection and the messages behind it stay
    len = make_response(buffer, sizeof(buffer), via, "seven");
    testrun(len > 12);
    memcpy(buffer + 8, "799", 3);
    char own[1024] = {0};
    size_t own_len = make_response(own, sizeof(own), via, "after-seven");
    testrun(own_len && (len + own_len < sizeof(buffer)));
    memcpy(buffer + len, own, own_len + 1);
    testrun(raw_write(raw, buffer, len + own_len));
    testrun(wait_messages(&f, 1));
    run_slices(f.loop, 3);
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], own));
    testrun(0 == f.closed_count);

    fixture_drop_messages(&f);

    // (7) the callback of a message closes the connection: the messages
    //     behind it are gone with the connection
    f.close_on_message = true;

    bytes = snprintf(buffer, sizeof(buffer), "%s%s%s", one, two, three);
    testrun(raw_write(raw, buffer, (size_t)bytes));
    testrun(wait_closed(&f, 1));
    run_slices(f.loop, 3);
    testrun(1 == f.count);
    testrun(1 == f.closed_count);
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1", raw_port));
    testrun(f.closed[0].connection == f.source[0].connection);
    testrun(0 == raw_recv(f.loop, raw, buffer, sizeof(buffer)));

    f.close_on_message = false;
    close(raw);
    fixture_drop_messages(&f);

    // (8) garbage closes the connection, what was valid before is
    //     delivered
    raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);

    bytes = snprintf(buffer, sizeof(buffer), "%sthis is no SIP\r\n\r\n", one);
    testrun(raw_write(raw, buffer, (size_t)bytes));
    testrun(wait_closed(&f, 1));
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], one));
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1", raw_port));
    testrun(0 != f.closed[0].connection);
    testrun(0 == raw_recv(f.loop, raw, buffer, sizeof(buffer)));
    close(raw);
    fixture_drop_messages(&f);

    // garbage between messages: a CR which is no line end
    raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);

    bytes = snprintf(buffer, sizeof(buffer), "%s\r\r\n%s", one, two);
    testrun(raw_write(raw, buffer, (size_t)bytes));
    testrun(wait_closed(&f, 1));
    testrun(1 == f.count);
    testrun(0 == raw_recv(f.loop, raw, buffer, sizeof(buffer)));
    close(raw);
    fixture_drop_messages(&f);

    // garbage as first input
    raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);
    testrun(raw_write(raw, "GET / HTTP/1.1\r\nHost: x\r\n\r\n", 27));
    testrun(wait_closed(&f, 1));
    testrun(0 == f.count);
    testrun(0 == raw_recv(f.loop, raw, buffer, sizeof(buffer)));
    close(raw);
    fixture_drop_messages(&f);

    // (9) the peer closes: told as closed, the response to its request
    //     has no connection any more (see test_tcp_send for the new one)
    raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);
    testrun(raw_write(raw, one, len1));
    testrun(wait_messages(&f, 1));
    close(raw);
    testrun(wait_closed(&f, 1));
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1", raw_port));
    testrun(f.closed[0].connection == f.source[0].connection);
    testrun(NULL == f.transport->streams);

    // the listener is still there
    raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);
    testrun(raw_write(raw, two, len2));
    testrun(wait_messages(&f, 2));
    testrun(msg_is(f.msg[1], two));
    close(raw);

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t make_options_with_body(char *out, size_t size, const char *via,
                                     const char *call_id, size_t body) {

    int bytes = snprintf(out, size,
                         "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                         "Via: %s\r\n"
                         "Max-Forwards: 70\r\n"
                         "From: <sip:alice@example.com>;tag=1928301774\r\n"
                         "To: <sip:bob@example.com>\r\n"
                         "Call-ID: %s\r\n"
                         "CSeq: 1 OPTIONS\r\n"
                         "Content-Type: text/plain\r\n"
                         "Content-Length: %zu\r\n"
                         "\r\n",
                         via, call_id, body);

    if ((bytes < 1) || ((size_t)bytes + body >= size))
        return 0;

    memset(out + bytes, 'x', body);
    return (size_t)bytes + body;
}

/*----------------------------------------------------------------------------*/

int test_tcp_default_stream_limit(void) {

    /* Without message.buffer.max_size, a message of a stream is at most
     * OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE, not the 1 MiB of the parser */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_TCP);
    testrun(0 != port);

    // UDP keeps the parser default (a datagram limits it anyway)
    testrun(OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE <
            f.transport->message.buffer.max_size);

    const size_t size = 2 * OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE;
    char *buffer = calloc(1, size);
    testrun(buffer);

    char via[512] = {0};
    uint16_t raw_port = 0;

    // below the limit: delivered
    int raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);
    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1",
             raw_port);

    size_t len = make_options_with_body(
        buffer, size, via, "small", OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE / 2);
    testrun(0 != len);
    testrun(raw_write(raw, buffer, len));
    testrun(wait_messages(&f, 1));
    testrun(0 == f.closed_count);
    close(raw);
    testrun(wait_closed(&f, 1));
    fixture_drop_messages(&f);

    // a body announced beyond the limit closes the connection at once,
    // without waiting for the body
    raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);
    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK2",
             raw_port);

    len = make_options_with_body(buffer, size, via, "large",
                                 OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE);
    testrun(0 != len);
    // the header only
    testrun(raw_write(raw, buffer, len - OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE));
    testrun(wait_closed(&f, 1));
    testrun(0 == f.count);
    close(raw);

    free(buffer);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tcp_send(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_TCP);

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    char via[512] = {0};
    char one[2048] = {0};
    char two[2048] = {0};
    char three[2048] = {0};
    char buffer[8192] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1", port);

    size_t len1 = make_options(one, sizeof(one), via, "one");
    size_t len2 = make_options(two, sizeof(two), via, "two");
    size_t len3 = make_options(three, sizeof(three), via, "three");

    ov_sip_message *msg1 = parse(one);
    ov_sip_message *msg2 = parse(two);
    ov_sip_message *msg3 = parse(three);
    testrun(msg1 && msg2 && msg3);

    // (1) the first request opens a connection, what is sent meanwhile is
    //     sent in order once it is open
    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = listen_port};

    testrun(ov_sip_transport_send(f.transport, msg1, &peer));
    testrun(ov_sip_transport_send(f.transport, msg2, &peer));
    testrun(ov_sip_transport_send(f.transport, msg3, &peer));
    testrun(1 == f.transport->pending);

    int raw = raw_tcp_accept(f.loop, listener);
    testrun(raw >= 0);

    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer),
                           len1 + len2 + len3));
    testrun(0 == strncmp(buffer, one, len1));
    testrun(0 == strncmp(buffer + len1, two, len2));
    testrun(0 == strncmp(buffer + len1 + len2, three, len3));
    testrun(0 == f.transport->pending);
    testrun(raw_empty(raw));

    // (2) the connection is used again, and told
    ov_sip_peer again = {.transport = OV_SIP_TRANSPORT_TCP,
                         .host = "127.0.0.1",
                         .port = listen_port};

    testrun(ov_sip_transport_send(f.transport, msg2, &again));
    testrun(again.socket > 0);
    testrun(0 != again.connection);
    testrun(again.connection ==
            ov_io_get_connection_id(f.io, again.socket));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len2));
    testrun(0 == strcmp(buffer, two));

    // (the connection of the first send, if it was known by then)
    testrun((0 == peer.connection) || (peer.connection == again.connection));

    // no second connection
    testrun(accept(listener, NULL, NULL) < 0);
    testrun(NULL != f.transport->streams);
    testrun(NULL == f.transport->streams->next);

    // (3) what the peer sends over it is received from that connection
    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1", port);
    size_t len = make_response(buffer, sizeof(buffer), via, "response");
    testrun(raw_write(raw, buffer, len));
    testrun(wait_messages(&f, 1));
    testrun(msg_is(f.msg[0], buffer));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    listen_port));
    testrun(f.source[0].socket == again.socket);
    testrun(f.source[0].connection == again.connection);

    // (4) the peer closes: told as closed, the next request opens a new
    //     connection
    close(raw);
    testrun(wait_closed(&f, 1));
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    listen_port));
    testrun(f.closed[0].connection == again.connection);
    testrun(NULL == f.transport->streams);

    // (a connection which is told to be used, but is closed)
    testrun(ov_sip_transport_send(f.transport, msg3, &again));

    raw = raw_tcp_accept(f.loop, listener);
    testrun(raw >= 0);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len3));
    testrun(0 == strcmp(buffer, three));

    ov_sip_peer third = {.transport = OV_SIP_TRANSPORT_TCP,
                         .host = "127.0.0.1",
                         .port = listen_port};

    testrun(ov_sip_transport_send(f.transport, msg1, &third));
    testrun(0 != third.connection);
    testrun(third.connection != f.closed[0].connection);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len1));

    close(raw);
    testrun(wait_closed(&f, 2));
    fixture_drop_messages(&f);

    /* (6) TCP stream message missing Content-Length is rejected (RFC 3261 §18.3) */
    uint16_t nocl_port = 0;
    int nocl = raw_tcp_connect(port, &nocl_port);
    testrun(nocl >= 0);

    const char *no_cl =
        "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
        "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=z9hG4bKnocl1\r\n"
        "From: <sip:alice@example.com>;tag=1\r\n"
        "To: <sip:bob@example.com>\r\n"
        "Call-ID: nocl-tcp\r\n"
        "CSeq: 1 OPTIONS\r\n"
        "Max-Forwards: 70\r\n\r\n";

    size_t prev_count = f.count;
    testrun(raw_write(nocl, no_cl, strlen(no_cl)));
    run_slices(f.loop, 20);
    testrun(f.count == prev_count);
    close(nocl);
    run_slices(f.loop, 5);
    fixture_drop_messages(&f);

    /* (5) The response of a request whose connection is closed: over a
     *     new connection to received and the port of sent-by. */

    uint16_t client_port = 0;
    int client = raw_tcp_connect(port, &client_port);
    testrun(client >= 0);

    snprintf(via, sizeof(via), "SIP/2.0/TCP client.example.com:%u;branch=z9hG4bK2",
             listen_port);
    len = make_options(buffer, sizeof(buffer), via, "request");
    testrun(raw_write(client, buffer, len));
    testrun(wait_messages(&f, 1));

    ov_sip_via parsed = {0};
    testrun(ov_sip_message_get_via(f.msg[0], &parsed));
    testrun(ov_sip_params_get(&parsed.params, "received"));

    ov_sip_message *response =
        ov_sip_message_create_response(f.msg[0], 200, NULL, "totag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    close(client);
    testrun(wait_closed(&f, 1));
    testrun(f.closed[0].connection == f.source[0].connection);

    testrun(ov_sip_transport_send_response(f.transport, response,
                                           &f.source[0]));

    raw = raw_tcp_accept(f.loop, listener);
    testrun(raw >= 0);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer),
                           response->buffer->length));
    testrun(0 == memcmp(buffer, response->buffer->start,
                        response->buffer->length));

    // a second response over the connection which was opened
    testrun(ov_sip_transport_send_response(f.transport, response,
                                           &f.source[0]));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer),
                           response->buffer->length));
    testrun(accept(listener, NULL, NULL) < 0);

    response = ov_sip_message_free(response);
    close(raw);
    testrun(wait_closed(&f, 2));

    // (6) not to be sent: a name in place of the address, no port
    ov_sip_peer bad = {.transport = OV_SIP_TRANSPORT_TCP,
                       .host = "localhost",
                       .port = listen_port};
    testrun(!ov_sip_transport_send(f.transport, msg1, &bad));

    strcpy(bad.host, "127.0.0.1");
    bad.port = 0;
    testrun(!ov_sip_transport_send(f.transport, msg1, &bad));

    bad.port = listen_port;
    bad.transport = OV_SIP_TRANSPORT_TLS;
    testrun(!ov_sip_transport_send(f.transport, msg1, &bad));

    testrun(NULL == f.transport->streams);
    testrun(0 == f.transport->pending);

    msg1 = ov_sip_message_free(msg1);
    msg2 = ov_sip_message_free(msg2);
    msg3 = ov_sip_message_free(msg3);

    close(listener);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tcp_connect_failure(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    f.transport->connect_timeout_usec = 20 * 1000;

    // a port nobody listens at: bound, so nobody else gets it meanwhile
    uint16_t closed_port = 0;
    int bound = raw_socket(SOCK_STREAM, &closed_port);
    testrun(bound >= 0);

    char string[2048] = {0};
    make_options(string, sizeof(string), "SIP/2.0/TCP 127.0.0.1", "one");

    ov_sip_message *msg = parse(string);
    testrun(msg);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = closed_port};

    // queued, the failure is told with the callback
    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    testrun(0 == peer.connection);
    testrun(0 == peer.socket);
    testrun(1 == f.transport->pending);
    testrun(0 == f.closed_count);

    // a second one waits for the same connection
    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    testrun(1 == f.transport->pending);
    testrun(NULL == f.transport->streams->next);

    testrun(wait_closed(&f, 1));
    testrun(1 == f.closed_count);
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    closed_port));
    testrun(0 == f.closed[0].connection);
    testrun(0 == f.closed[0].socket);
    testrun(0 == f.transport->pending);
    testrun(NULL == f.transport->streams);

    // what is queued for a connection is limited
    size_t sent = 0;

    while (ov_sip_transport_send(f.transport, msg, &peer)) {
        sent++;
        testrun(sent <= IMPL_QUEUE_MAX_BYTES);
    }

    testrun(sent > 1);
    testrun(sent == IMPL_QUEUE_MAX_BYTES / msg->buffer->length);
    testrun(f.transport->streams);
    testrun(f.transport->streams->queue->length <= IMPL_QUEUE_MAX_BYTES);

    testrun(wait_closed(&f, 2));
    testrun(NULL == f.transport->streams);

    // the number of connections which are opened at once is limited
    f.transport->pending = IMPL_PENDING_MAX;
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    testrun(NULL == f.transport->streams);
    f.transport->pending = 0;

    // the response of a request whose connection is closed, to a peer
    // which does not listen: told as closed too
    char via[512] = {0};
    snprintf(via, sizeof(via), "SIP/2.0/TCP 10.0.0.1:%u;received=127.0.0.1",
             closed_port);
    make_response(string, sizeof(string), via, "response");

    ov_sip_message *response = parse(string);
    testrun(response);

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_TCP,
                          .host = "127.0.0.1",
                          .port = 1234,
                          .socket = 5,
                          .connection = 987654321};

    testrun(ov_sip_transport_send_response(f.transport, response, &source));
    testrun(wait_closed(&f, 3));
    testrun(peer_is(&f.closed[2], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    closed_port));

    response = ov_sip_message_free(response);
    msg = ov_sip_message_free(msg);

    close(bound);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_free(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_TCP);
    uint16_t udp_port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    uint16_t raw_udp_port = 0;
    int udp = raw_udp(&raw_udp_port);
    testrun(udp >= 0);

    char string[2048] = {0};
    char buffer[2048] = {0};
    size_t len = make_options(string, sizeof(string), "SIP/2.0/TCP 127.0.0.1",
                              "one");

    ov_sip_message *msg = parse(string);
    testrun(msg);

    /* (1) Free with connections open (an accepted one with a message which
     *     is not complete, one which was opened) and with something queued
     *     for a connection which is not open yet. */

    int client = raw_tcp_connect(port, NULL);
    testrun(client >= 0);
    testrun(raw_write(client, string, len));
    testrun(wait_messages(&f, 1));
    testrun(raw_write(client, string, len / 2));
    run_slices(f.loop, 5);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = listen_port};

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    int accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));

    uint16_t closed_port = 0;
    int bound = raw_socket(SOCK_STREAM, &closed_port);
    testrun(bound >= 0);

    ov_sip_peer pending = {.transport = OV_SIP_TRANSPORT_TCP,
                           .host = "127.0.0.1",
                           .port = closed_port};

    testrun(ov_sip_transport_send(f.transport, msg, &pending));
    testrun(ov_sip_transport_send(f.transport, msg, &pending));
    testrun(1 == f.transport->pending);

    fixture_drop_messages(&f);

    f.transport = ov_sip_transport_free(f.transport);
    testrun(NULL == f.transport);

    // the connections are closed, nothing is called back
    testrun(0 == raw_recv(f.loop, client, buffer, sizeof(buffer)));
    testrun(0 == raw_recv(f.loop, accepted, buffer, sizeof(buffer)));

    // nobody listens any more: UDP, and the timer of the connection
    testrun(raw_udp_send(udp, udp_port, string, len));
    run_slices(f.loop, 20);
    testrun(0 == f.count);
    testrun(0 == f.closed_count);

    close(client);
    close(accepted);

    /* (2) Free while something is queued for a connection which is
     *     connected, but not told as connected yet (the loop did not run) */

    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    f.transport = ov_sip_transport_free(f.transport);

    accepted = raw_tcp_accept(f.loop, listener);

    if (accepted >= 0) {
        testrun(0 == raw_recv(f.loop, accepted, buffer, sizeof(buffer)));
        close(accepted);
    }

    run_slices(f.loop, 5);
    testrun(0 == f.count);
    testrun(0 == f.closed_count);

    /* (3) Free within the callback of a message: UDP */

    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);

    udp_port = local_port(&f, OV_SIP_TRANSPORT_UDP);
    f.free_on_message = true;

    testrun(raw_udp_send(udp, udp_port, string, len));
    testrun(raw_udp_send(udp, udp_port, string, len));
    testrun(raw_udp_send(udp, udp_port, string, len));
    testrun(wait_messages(&f, 1));
    run_slices(f.loop, 5);
    testrun(1 == f.count);
    testrun(NULL == f.transport);
    testrun(0 == f.closed_count);

    fixture_drop_messages(&f);

    /* (4) Free within the callback of a message of a connection, with more
     *     messages behind it and other connections open */

    f.free_on_message = false;
    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);

    port = local_port(&f, OV_SIP_TRANSPORT_TCP);

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));

    client = raw_tcp_connect(port, NULL);
    testrun(client >= 0);

    f.free_on_message = true;

    int bytes = snprintf(buffer, sizeof(buffer), "%s%s\r\n\r\n%s%.30s", string,
                         string, string, string);
    testrun(raw_write(client, buffer, (size_t)bytes));
    testrun(wait_messages(&f, 1));
    run_slices(f.loop, 5);
    testrun(1 == f.count);
    testrun(NULL == f.transport);
    testrun(0 == f.closed_count);
    testrun(0 == raw_recv(f.loop, client, buffer, sizeof(buffer)));
    testrun(0 == raw_recv(f.loop, accepted, buffer, sizeof(buffer)));

    close(client);
    close(accepted);
    f.free_on_message = false;
    fixture_drop_messages(&f);

    /* (4b) Free within the callback of a closed connection: closed by the
     *      peer, with another connection open */

    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);

    port = local_port(&f, OV_SIP_TRANSPORT_TCP);

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));

    client = raw_tcp_connect(port, NULL);
    testrun(client >= 0);
    testrun(raw_write(client, string, len));
    testrun(wait_messages(&f, 1));

    f.free_on_closed = true;
    close(client);

    testrun(wait_closed(&f, 1));
    run_slices(f.loop, 5);
    testrun(1 == f.closed_count);
    testrun(NULL == f.transport);
    testrun(0 == raw_recv(f.loop, accepted, buffer, sizeof(buffer)));

    close(accepted);
    fixture_drop_messages(&f);

    /* (4c) ... which could not be opened */

    f.free_on_closed = false;
    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);
    f.transport->connect_timeout_usec = 20 * 1000;
    f.free_on_closed = true;

    testrun(ov_sip_transport_send(f.transport, msg, &pending));
    testrun(wait_closed(&f, 1));
    run_slices(f.loop, 5);
    testrun(1 == f.closed_count);
    testrun(NULL == f.transport);

    fixture_drop_messages(&f);

    /* (4d) ... closed by the free of the io */

    f.free_on_closed = false;
    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);

    port = local_port(&f, OV_SIP_TRANSPORT_TCP);

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));

    client = raw_tcp_connect(port, NULL);
    testrun(client >= 0);
    testrun(raw_write(client, string, len));
    testrun(wait_messages(&f, 1));

    f.free_on_closed = true;
    f.io = ov_io_free(f.io);
    testrun(NULL == f.io);
    testrun(1 == f.closed_count);
    testrun(NULL == f.transport);

    run_slices(f.loop, 5);
    testrun(1 == f.closed_count);

    close(client);
    close(accepted);
    f.free_on_closed = false;
    fixture_drop_messages(&f);

    f.io = ov_io_create((ov_io_config){.loop = f.loop});
    testrun(f.io);

    /* (5) The io is freed before the transport: its connections are told
     *     as closed, UDP still works, the free of the transport does not
     *     use the io. */

    f.transport = ov_sip_transport_create(fixture_config(&f, true, true));
    testrun(f.transport);

    port = local_port(&f, OV_SIP_TRANSPORT_TCP);
    udp_port = local_port(&f, OV_SIP_TRANSPORT_UDP);
    f.transport->connect_timeout_usec = 60ULL * 1000 * 1000;

    client = raw_tcp_connect(port, NULL);
    testrun(client >= 0);
    testrun(raw_write(client, string, len));
    testrun(wait_messages(&f, 1));

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));

    // (one which is not opened yet)
    testrun(ov_sip_transport_send(f.transport, msg, &pending));

    testrun(0 == f.closed_count);

    f.io = ov_io_free(f.io);
    testrun(NULL == f.io);

    testrun(3 == f.closed_count);
    testrun(NULL == f.transport->streams);
    testrun(0 == f.transport->pending);
    testrun(!ov_sip_transport_has(f.transport, OV_SIP_TRANSPORT_TCP));
    testrun(ov_sip_transport_has(f.transport, OV_SIP_TRANSPORT_UDP));
    testrun(!ov_sip_transport_send(f.transport, msg, &peer));
    testrun(!ov_sip_transport_send_response(f.transport, msg, &f.source[0]));

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t number = 0;
    testrun(!ov_sip_transport_sent_by(f.transport, OV_SIP_TRANSPORT_TCP, host,
                                      sizeof(host), &number));

    testrun(0 == raw_recv(f.loop, client, buffer, sizeof(buffer)));
    testrun(0 == raw_recv(f.loop, accepted, buffer, sizeof(buffer)));

    // UDP in both directions
    ov_sip_peer udp_peer = {.transport = OV_SIP_TRANSPORT_UDP,
                            .host = "127.0.0.1",
                            .port = raw_udp_port};

    testrun(ov_sip_transport_send(f.transport, msg, &udp_peer));
    testrun((ssize_t)len == raw_recv(f.loop, udp, buffer, sizeof(buffer)));

    testrun(raw_udp_send(udp, udp_port, string, len));
    testrun(wait_messages(&f, 2));

    f.transport = ov_sip_transport_free(f.transport);
    testrun(NULL == f.transport);
    testrun(3 == f.closed_count);

    close(client);
    close(accepted);
    close(bound);
    close(udp);
    close(listener);

    msg = ov_sip_message_free(msg);

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_tls(void) {

    /* Two transports with TLS: a request over a connection which is
     * opened for it (the certificate of the server is verified), and its
     * response over the same connection. */

    struct fixture a = {0};
    struct fixture b = {0};

    testrun(fixture_init(&a, false, false));

    b.loop = a.loop;
    b.io = a.io;

    ov_sip_transport_config config = fixture_config(&a, false, false);
    config.tls = (ov_socket_configuration){.host = "127.0.0.1"};
    strcpy(config.ssl.domain, TEST_DOMAIN);
    strcpy(config.ssl.certificate.cert, test_cert);
    strcpy(config.ssl.certificate.key, test_key);
    strcpy(config.ssl.ca.file, test_cert);

    // no certificate, no listener
    ov_sip_transport_config bad = config;
    bad.ssl.certificate.key[0] = 0;
    testrun(!ov_sip_transport_create(bad));

    // no CA to verify with
    bad = config;
    bad.ssl.ca.file[0] = 0;
    testrun(!ov_sip_transport_create(bad));

    // none is needed if no client certificates are used
    bad.ssl.no_client_cert = true;
    a.transport = ov_sip_transport_create(bad);
    testrun(a.transport);
    testrun(ov_sip_transport_has(a.transport, OV_SIP_TRANSPORT_TLS));
    testrun(NULL == ov_sip_transport_free(a.transport));

    a.transport = ov_sip_transport_create(config);
    testrun(a.transport);

    config.callbacks.userdata = &b;
    b.transport = ov_sip_transport_create(config);
    testrun(b.transport);

    testrun(ov_sip_transport_has(a.transport, OV_SIP_TRANSPORT_TLS));
    testrun(!ov_sip_transport_has(a.transport, OV_SIP_TRANSPORT_TCP));
    testrun(!ov_sip_transport_has(a.transport, OV_SIP_TRANSPORT_UDP));

    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port_a = 0;
    uint16_t port_b = 0;

    testrun(ov_sip_transport_sent_by(a.transport, OV_SIP_TRANSPORT_TLS, host,
                                     sizeof(host), &port_a));
    testrun(ov_sip_transport_sent_by(b.transport, OV_SIP_TRANSPORT_TLS, host,
                                     sizeof(host), &port_b));
    testrun(0 == strcmp(host, "127.0.0.1"));
    testrun(port_a != port_b);

    // the peer of a sips URI
    char string[2048] = {0};
    snprintf(string, sizeof(string), "sips:bob@127.0.0.1:%u", port_a);

    ov_sip_uri uri = {0};
    ov_sip_peer peer = {0};
    testrun(ov_sip_uri_parse_string(string, &uri));
    testrun(ov_sip_transport_resolve(b.transport, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TLS, "127.0.0.1", port_a));

    char via[512] = {0};
    snprintf(via, sizeof(via), "SIP/2.0/TLS 127.0.0.1:%u;branch=z9hG4bK1",
             port_b);
    make_options(string, sizeof(string), via, "tls-one");

    ov_sip_message *msg = parse(string);
    testrun(msg);

    testrun(ov_sip_transport_send(b.transport, msg, &peer));
    testrun(ov_sip_transport_send(b.transport, msg, &peer));
    msg = ov_sip_message_free(msg);

    testrun(wait_messages(&a, 2));
    testrun(msg_is(a.msg[0], string));
    testrun(msg_is(a.msg[1], string));
    testrun(OV_SIP_TRANSPORT_TLS == a.source[0].transport);
    testrun(0 == strcmp(a.source[0].host, "127.0.0.1"));
    testrun(0 != a.source[0].connection);
    testrun(a.source[0].connection == a.source[1].connection);
    testrun(0 == b.count);

    // the response over the connection of the request
    ov_sip_message *response =
        ov_sip_message_create_response(a.msg[0], 200, NULL, "totag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);
    testrun(ov_sip_transport_send_response(a.transport, response,
                                           &a.source[0]));

    testrun(wait_messages(&b, 1));
    testrun(ov_sip_message_is_response(b.msg[0]));
    testrun(b.msg[0]->buffer->length == response->buffer->length);
    testrun(0 == memcmp(b.msg[0]->buffer->start, response->buffer->start,
                        response->buffer->length));
    testrun(peer_is(&b.source[0], OV_SIP_TRANSPORT_TLS, "127.0.0.1", port_a));
    response = ov_sip_message_free(response);

    // one connection, known to both
    testrun(b.transport->streams && !b.transport->streams->next);
    testrun(a.transport->streams && !a.transport->streams->next);
    testrun(0 == a.closed_count);
    testrun(0 == b.closed_count);

    // the keep alive of RFC 5626 over it: answered, nothing is delivered
    testrun(ov_io_send(b.io, b.source[0].socket,
                       (ov_memory_pointer){.start = (const uint8_t *)"\r\n\r\n",
                                           .length = 4}));

    snprintf(via, sizeof(via), "SIP/2.0/TLS 127.0.0.1:%u;branch=z9hG4bK2",
             port_b);
    make_options(string, sizeof(string), via, "tls-two");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send(b.transport, msg, &peer));
    testrun(peer.connection == b.source[0].connection);
    msg = ov_sip_message_free(msg);

    testrun(wait_messages(&a, 3));
    run_slices(a.loop, 5);
    testrun(msg_is(a.msg[2], string));
    testrun(1 == b.count);
    testrun(0 == b.closed_count);

    // the one which opened the connection is freed: closed for the other
    b.transport = ov_sip_transport_free(b.transport);
    testrun(wait_closed(&a, 1));
    testrun(a.closed[0].connection == a.source[0].connection);
    testrun(0 == b.closed_count);

    /* The certificate of the server is verified: it is none of the CA of
     * this one, the connection is told as closed and nothing is sent. */

    strcpy(config.ssl.certificate.cert, other_cert);
    strcpy(config.ssl.certificate.key, other_key);
    strcpy(config.ssl.ca.file, other_cert);
    b.transport = ov_sip_transport_create(config);
    testrun(b.transport);

    make_options(string, sizeof(string), "SIP/2.0/TLS 127.0.0.1", "tls-three");
    msg = parse(string);
    testrun(msg);

    peer.socket = 0;
    peer.connection = 0;
    testrun(ov_sip_transport_send(b.transport, msg, &peer));
    msg = ov_sip_message_free(msg);

    testrun(wait_closed(&b, 1));
    testrun(peer_is(&b.closed[0], OV_SIP_TRANSPORT_TLS, "127.0.0.1", port_a));
    run_slices(a.loop, 5);
    testrun(3 == a.count);

    b.transport = ov_sip_transport_free(b.transport);

    /* ... and by its name: a certificate of the CA, but not for the name
     * of the peer. */

    strcpy(config.ssl.certificate.cert, test_cert);
    strcpy(config.ssl.certificate.key, test_key);
    strcpy(config.ssl.ca.file, test_cert);
    strcpy(config.ssl.domain, "other.test");
    b.transport = ov_sip_transport_create(config);
    testrun(b.transport);

    msg = parse(string);
    testrun(msg);

    peer.socket = 0;
    peer.connection = 0;
    testrun(ov_sip_transport_send(b.transport, msg, &peer));
    msg = ov_sip_message_free(msg);

    testrun(wait_closed(&b, 2));
    run_slices(a.loop, 5);
    testrun(3 == a.count);

    b.transport = ov_sip_transport_free(b.transport);
    fixture_drop_messages(&b);

    fixture_clear(&a);
    return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TESTS OF THE DECISIONS WITHIN                                   #IMPL
 *
 *      ------------------------------------------------------------------------
 */

/* something which is no transport, for whatever takes userdata */
static uint64_t no_transport = 0;

/*----------------------------------------------------------------------------*/

static size_t count_streams(const ov_sip_transport *self) {

    size_t count = 0;

    for (const Stream *stream = self->streams; stream; stream = stream->next)
        count++;

    return count;
}

/*----------------------------------------------------------------------------*/

/* @returns 1 if the Via is the one of the transport, 0 if it is not, -1 if
 * value is no Via */
static int via_own(const ov_sip_transport *self, ov_sip_transport_type type,
                   const char *value) {

    ov_sip_via via = {0};

    if (!ov_sip_via_parse(ov_sip_pointer_from_string(value), &via))
        return -1;

    return via_is_own(self, type, &via) ? 1 : 0;
}

/*----------------------------------------------------------------------------*/

/* An OPTIONS with the Via, as request_set_received leaves it when it was
 * received from host and port over UDP */
static ov_sip_message *set_received(const char *via, const char *host,
                                    uint16_t port) {

    char string[2048] = {0};

    if (0 == make_options(string, sizeof(string), via, "received"))
        return NULL;

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP, .port = port};
    snprintf(source.host, sizeof(source.host), "%s", host);

    return request_set_received(parse(string), &source);
}

/*----------------------------------------------------------------------------*/

static bool msg_via_is(const ov_sip_message *msg, const char *via) {

    char string[2048] = {0};

    return (0 != make_options(string, sizeof(string), via, "received")) &&
           msg_is(msg, string);
}

/*----------------------------------------------------------------------------*/

int test_impl_addresses(void) {

    struct sockaddr_storage sa = {0};
    char host[OV_HOST_NAME_MAX] = {0};
    uint16_t port = 0;

    // numeric addresses only
    testrun(!address_parse(NULL, 5060, &sa));
    testrun(!address_parse("127.0.0.1", 5060, NULL));
    testrun(!address_parse("localhost", 5060, &sa));
    testrun(!address_parse("", 5060, &sa));
    testrun(!address_parse("[::1]", 5060, &sa));

    testrun(address_parse("192.0.2.7", 5070, &sa));
    testrun(AF_INET == sa.ss_family);
    testrun(5070 == ntohs(((struct sockaddr_in *)&sa)->sin_port));

    testrun(address_to_string(&sa, host, sizeof(host), &port));
    testrun(0 == strcmp(host, "192.0.2.7"));
    testrun(5070 == port);

    // the port is optional
    port = 1;
    memset(host, 0, sizeof(host));
    testrun(address_to_string(&sa, host, sizeof(host), NULL));
    testrun(0 == strcmp(host, "192.0.2.7"));
    testrun(1 == port);

    // bad input, a buffer which may be too small for an address
    testrun(!address_to_string(NULL, host, sizeof(host), &port));
    testrun(!address_to_string(&sa, NULL, sizeof(host), &port));
    testrun(!address_to_string(&sa, host, INET6_ADDRSTRLEN - 1, &port));
    testrun(address_to_string(&sa, host, INET6_ADDRSTRLEN, &port));

    // IPv6: written in one way
    testrun(address_parse("2001:DB8:0:0::7", 5071, &sa));
    testrun(AF_INET6 == sa.ss_family);
    testrun(5071 == ntohs(((struct sockaddr_in6 *)&sa)->sin6_port));
    testrun(address_to_string(&sa, host, sizeof(host), &port));
    testrun(0 == strcmp(host, "2001:db8::7"));
    testrun(5071 == port);

    port = 1;
    testrun(address_to_string(&sa, host, sizeof(host), NULL));
    testrun(0 == strcmp(host, "2001:db8::7"));
    testrun(1 == port);

    // an IPv4 address which is mapped to IPv6 is the IPv4 address
    testrun(address_parse("::ffff:192.0.2.9", 5072, &sa));
    testrun(AF_INET6 == sa.ss_family);
    testrun(address_to_string(&sa, host, sizeof(host), &port));
    testrun(0 == strcmp(host, "192.0.2.9"));
    testrun(5072 == port);

    // some other family
    sa.ss_family = AF_UNIX;
    testrun(!address_to_string(&sa, host, sizeof(host), &port));
    testrun(0 == host[0]);

    testrun(host_normalize("0:0:0:0:0:0:0:1", host, sizeof(host)));
    testrun(0 == strcmp(host, "::1"));
    testrun(host_normalize("192.0.2.7", host, sizeof(host)));
    testrun(0 == strcmp(host, "192.0.2.7"));
    testrun(!host_normalize("example.com", host, sizeof(host)));
    testrun(!host_normalize(NULL, host, sizeof(host)));

    /* host_resolve: a numeric address as it is, whatever the family asked
     * for, a name is looked up */

    testrun(!host_resolve(NULL, OV_SIP_TRANSPORT_UDP, AF_INET, host,
                          sizeof(host)));
    testrun(!host_resolve("", OV_SIP_TRANSPORT_UDP, AF_INET, host,
                          sizeof(host)));
    testrun(!host_resolve("127.0.0.1", OV_SIP_TRANSPORT_UDP, AF_INET, NULL,
                          sizeof(host)));

    testrun(host_resolve("192.0.2.7", OV_SIP_TRANSPORT_UDP, AF_INET6, host,
                         sizeof(host)));
    testrun(0 == strcmp(host, "192.0.2.7"));
    testrun(host_resolve("2001:DB8::7", OV_SIP_TRANSPORT_TCP, AF_INET, host,
                         sizeof(host)));
    testrun(0 == strcmp(host, "2001:db8::7"));

    testrun(host_resolve("localhost", OV_SIP_TRANSPORT_UDP, AF_INET, host,
                         sizeof(host)));
    testrun(0 == strcmp(host, "127.0.0.1"));

    testrun(host_resolve("localhost", OV_SIP_TRANSPORT_TCP, AF_INET, host,
                         sizeof(host)));
    testrun(0 == strcmp(host, "127.0.0.1"));

    // (the first address if there is none of the family)
    testrun(host_resolve("localhost", OV_SIP_TRANSPORT_UDP, AF_INET6, host,
                         sizeof(host)));
    testrun((0 == strcmp(host, "::1")) || (0 == strcmp(host, "127.0.0.1")));

    testrun(host_resolve("localhost", OV_SIP_TRANSPORT_TCP, AF_UNSPEC, host,
                         sizeof(host)));
    testrun((0 == strcmp(host, "::1")) || (0 == strcmp(host, "127.0.0.1")));

    /* pointer_to_string */

    char out[8] = {0};

    testrun(pointer_to_string(ov_sip_pointer_from_string("1234567"), out,
                              sizeof(out)));
    testrun(0 == strcmp(out, "1234567"));

    // only the bytes of the pointer
    testrun(pointer_to_string(
        (ov_memory_pointer){.start = (const uint8_t *)"abcdef", .length = 3},
        out, sizeof(out)));
    testrun(0 == strcmp(out, "abc"));

    memset(out, 0, sizeof(out));
    testrun(!pointer_to_string(ov_sip_pointer_from_string("12345678"), out,
                               sizeof(out)));
    testrun(0 == out[0]);
    testrun(!pointer_to_string((ov_memory_pointer){0}, out, sizeof(out)));
    testrun(!pointer_to_string(
        (ov_memory_pointer){.start = (const uint8_t *)"abc", .length = 0}, out,
        sizeof(out)));
    testrun(!pointer_to_string(ov_sip_pointer_from_string("abc"), NULL,
                               sizeof(out)));

    // nothing which ends within
    testrun(!pointer_to_string(
        (ov_memory_pointer){.start = (const uint8_t *)"a\0b", .length = 3},
        out, sizeof(out)));

    /* pointer_is_address: the same address, however it is written */

    testrun(pointer_is_address(ov_sip_pointer_from_string("192.0.2.7"),
                               "192.0.2.7"));
    testrun(!pointer_is_address(ov_sip_pointer_from_string("192.0.2.8"),
                                "192.0.2.7"));
    testrun(pointer_is_address(ov_sip_pointer_from_string("0:0:0:0:0:0:0:1"),
                               "::1"));
    testrun(pointer_is_address(ov_sip_pointer_from_string("2001:DB8::7"),
                               "2001:db8:0:0:0:0:0:7"));
    testrun(!pointer_is_address(ov_sip_pointer_from_string("::1"),
                                "127.0.0.1"));
    testrun(!pointer_is_address(ov_sip_pointer_from_string("192.0.2.7"),
                                NULL));
    testrun(!pointer_is_address((ov_memory_pointer){0}, "192.0.2.7"));

    // a name is no address, on either side
    testrun(!pointer_is_address(ov_sip_pointer_from_string("example.com"),
                                "192.0.2.7"));
    testrun(!pointer_is_address(ov_sip_pointer_from_string("192.0.2.7"),
                                "example.com"));
    testrun(!pointer_is_address(ov_sip_pointer_from_string("example.com"),
                                "example.com"));

    /* address_is_multicast */

    testrun(!address_is_multicast(NULL));

    testrun(address_parse("224.0.0.1", 0, &sa));
    testrun(address_is_multicast(&sa));
    testrun(address_parse("239.255.255.255", 0, &sa));
    testrun(address_is_multicast(&sa));
    testrun(address_parse("223.255.255.255", 0, &sa));
    testrun(!address_is_multicast(&sa));
    testrun(address_parse("127.0.0.1", 0, &sa));
    testrun(!address_is_multicast(&sa));

    testrun(address_parse("ff02::1", 0, &sa));
    testrun(address_is_multicast(&sa));
    testrun(address_parse("fe80::1", 0, &sa));
    testrun(!address_is_multicast(&sa));

    sa.ss_family = AF_UNIX;
    testrun(!address_is_multicast(&sa));

    testrun(5061 == default_port(OV_SIP_TRANSPORT_TLS));
    testrun(5060 == default_port(OV_SIP_TRANSPORT_TCP));
    testrun(5060 == default_port(OV_SIP_TRANSPORT_UDP));

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_local(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    Local local = {.socket = -1};

    uint16_t port = 0;
    int fd = raw_udp(&port);
    testrun(fd >= 0);

    // bad input
    testrun(!local_init(NULL, fd));
    testrun(!local_init(&local, -1));
    testrun(-1 == local.socket);

    // a socket bound to an address
    testrun(local_init(&local, fd));
    testrun(fd == local.socket);
    testrun(AF_INET == local.family);
    testrun(0 == strcmp(local.host, "127.0.0.1"));
    testrun(port == local.port);
    testrun(!local.wildcard);

    // something which is no socket (any more)
    close(fd);
    local = (Local){.socket = -1};
    testrun(!local_init(&local, fd));
    testrun(-1 == local.socket);

    // a socket which is none of IP
    int pair[2] = {-1, -1};
    testrun(0 == socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    testrun(!local_init(&local, pair[0]));
    testrun(-1 == local.socket);
    close(pair[0]);
    close(pair[1]);

    // bound to any address
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    testrun(fd >= 0);

    struct sockaddr_in any = {0};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_ANY);
#ifdef __APPLE__
    any.sin_len = sizeof(any);
#endif
    testrun(0 == bind(fd, (struct sockaddr *)&any, sizeof(any)));

    testrun(local_init(&local, fd));
    testrun(local.wildcard);
    testrun(0 == strcmp(local.host, "0.0.0.0"));
    testrun(0 != local.port);
    close(fd);

    fd = socket(AF_INET6, SOCK_DGRAM, 0);

    struct sockaddr_in6 any6 = {0};
    any6.sin6_family = AF_INET6;
    any6.sin6_addr = in6addr_any;
#ifdef __APPLE__
    any6.sin6_len = sizeof(any6);
#endif

    if ((fd >= 0) && (0 == bind(fd, (struct sockaddr *)&any6, sizeof(any6)))) {

        local = (Local){.socket = -1};
        testrun(local_init(&local, fd));
        testrun(local.wildcard);
        testrun(AF_INET6 == local.family);
        testrun(0 == strcmp(local.host, "::"));

    } else {

        testrun_log("IPv6 not available - skipped");
    }

    if (fd >= 0)
        close(fd);

    /* local_get: the socket of a transport which is there and usable */

    ov_sip_transport *self = f.transport;

    testrun(NULL == local_get(NULL, OV_SIP_TRANSPORT_UDP));
    testrun(&self->udp == local_get(self, OV_SIP_TRANSPORT_UDP));
    testrun(&self->tcp == local_get(self, OV_SIP_TRANSPORT_TCP));
    testrun(NULL == local_get(self, OV_SIP_TRANSPORT_TLS));
    testrun(NULL == local_get(self, OV_SIP_TRANSPORT_NONE));
    testrun(NULL == local_get(self, (ov_sip_transport_type)77));

    // TCP needs the io, UDP does not
    self->io_gone = true;
    testrun(NULL == local_get(self, OV_SIP_TRANSPORT_TCP));
    testrun(&self->udp == local_get(self, OV_SIP_TRANSPORT_UDP));
    testrun(!ov_sip_transport_has(self, OV_SIP_TRANSPORT_TCP));
    testrun(ov_sip_transport_has(self, OV_SIP_TRANSPORT_UDP));
    self->io_gone = false;

    ov_io *io = self->config.io;
    self->config.io = NULL;
    testrun(NULL == local_get(self, OV_SIP_TRANSPORT_TCP));
    testrun(&self->udp == local_get(self, OV_SIP_TRANSPORT_UDP));
    self->config.io = io;
    testrun(&self->tcp == local_get(self, OV_SIP_TRANSPORT_TCP));

    /* resolve_family: the family of the socket of UDP, any for the rest */

    testrun(AF_INET == resolve_family(self, OV_SIP_TRANSPORT_UDP));
    testrun(AF_UNSPEC == resolve_family(self, OV_SIP_TRANSPORT_TCP));
    testrun(AF_UNSPEC == resolve_family(self, OV_SIP_TRANSPORT_TLS));

    int udp = self->udp.socket;
    self->udp.socket = -1;
    testrun(AF_UNSPEC == resolve_family(self, OV_SIP_TRANSPORT_UDP));
    testrun(NULL == local_get(self, OV_SIP_TRANSPORT_UDP));
    self->udp.socket = udp;

    /* leave without enter: nothing is released */

    testrun(0 == self->depth);
    leave(self);
    testrun(0 == self->depth);
    testrun(ov_sip_transport_cast(self));
    testrun(ov_sip_transport_has(self, OV_SIP_TRANSPORT_UDP));

    enter(self);
    enter(self);
    testrun(2 == self->depth);
    leave(self);
    leave(self);
    testrun(0 == self->depth);
    testrun(ov_sip_transport_cast(self));

    // sent_by with bad input
    char host[OV_HOST_NAME_MAX] = {0};
    testrun(!ov_sip_transport_sent_by((ov_sip_transport *)&no_transport,
                                      OV_SIP_TRANSPORT_UDP, host, sizeof(host),
                                      &port));
    testrun(!ov_sip_transport_sent_by(self, OV_SIP_TRANSPORT_UDP, host, 0,
                                      &port));

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_streams(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    testrun(NULL == stream_find_socket(self, 901));
    testrun(NULL == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                     5060, false));

    Stream *a = stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5060);
    Stream *b = stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5060);
    Stream *c = stream_create(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5060);
    Stream *d = stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.2", 5060);
    Stream *e = stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5061);
    testrun(a && b && c && d && e);
    testrun(5 == count_streams(self));
    testrun(e == self->streams);

    // not opened yet
    testrun(-1 == a->socket);
    testrun(0 == a->id);
    testrun(!a->connected);
    testrun(OV_TIMER_INVALID == a->timer);
    testrun(self == a->transport);

    ov_sip_peer peer = stream_peer(a);
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5060));
    testrun(0 == peer.socket);
    testrun(0 == peer.connection);

    // the first one to the peer as long as none is open
    testrun(b == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                  5060, false));
    testrun(b == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                  5060, true));

    a->socket = 901;
    a->id = 11;
    a->connected = true;

    b->socket = 902;
    b->id = 12;

    peer = stream_peer(a);
    testrun(901 == peer.socket);
    testrun(11 == peer.connection);

    // by socket, and by socket and id of the connection
    testrun(NULL == stream_find_socket(self, -1));
    testrun(a == stream_find_socket(self, 901));
    testrun(b == stream_find_socket(self, 902));
    testrun(NULL == stream_find_socket(self, 903));

    testrun(a == stream_find(self, 901, 11));
    testrun(NULL == stream_find(self, 901, 0));
    testrun(NULL == stream_find(self, 901, 12));
    testrun(NULL == stream_find(self, 903, 11));
    testrun(NULL == stream_find(self, -1, 11));
    testrun(b == stream_find(self, 902, 12));

    // by peer: the open one before one which is being opened
    testrun(a == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                  5060, false));

    // ... no one without a socket is left
    testrun(NULL == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                     5060, true));

    // transport, address and port are the peer
    testrun(c == stream_find_peer(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1",
                                  5060, false));
    testrun(c == stream_find_peer(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1",
                                  5060, true));
    testrun(d == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.2",
                                  5060, false));
    testrun(e == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                  5061, false));
    testrun(NULL == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.3",
                                     5060, false));
    testrun(NULL == stream_find_peer(self, OV_SIP_TRANSPORT_UDP, "192.0.2.1",
                                     5060, false));
    testrun(NULL == stream_find_peer(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1",
                                     5061, false));

    a->connected = false;
    testrun(b == stream_find_peer(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1",
                                  5060, false));

    // nothing to free
    stream_free(NULL, a);
    stream_free(self, NULL);
    testrun(5 == count_streams(self));

    // one which was being opened is not pending any more
    self->pending = 1;
    stream_free(self, a);
    testrun(0 == self->pending);
    testrun(4 == count_streams(self));
    testrun(NULL == stream_find_socket(self, 901));
    testrun(b == stream_find_socket(self, 902));

    stream_free(self, b);
    testrun(0 == self->pending);
    testrun(3 == count_streams(self));
    testrun(NULL == stream_find_socket(self, 902));

    // an open one was not pending
    self->pending = 1;
    c->connected = true;
    stream_free(self, c);
    testrun(1 == self->pending);
    self->pending = 0;
    testrun(2 == count_streams(self));
    testrun(e == self->streams);
    testrun(d == e->next);

    // nobody was told so far
    testrun(0 == f.closed_count);

    stream_closed(self, d);
    testrun(1 == f.closed_count);
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "192.0.2.2", 5060));
    testrun(0 == f.closed[0].socket);
    testrun(0 == f.closed[0].connection);
    testrun(1 == count_streams(self));

    // nobody to tell
    self->config.callbacks.closed = NULL;
    stream_closed(self, e);
    testrun(1 == f.closed_count);
    testrun(NULL == self->streams);
    self->config.callbacks.closed = cb_closed;

    /* The timeout of a connection which is opened: of the stream it was
     * set for only. */

    Stream lost = {.timer = 5};

    testrun(!stream_connect_timeout(5, NULL));
    testrun(!stream_connect_timeout(5, &lost));
    testrun(5 == lost.timer);

    Stream *g = stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.9", 5099);
    testrun(g);
    self->pending = 1;
    g->timer = 7;

    testrun(!stream_connect_timeout(8, g));
    testrun(g == self->streams);
    testrun(7 == g->timer);
    testrun(1 == f.closed_count);

    testrun(stream_connect_timeout(7, g));
    testrun(NULL == self->streams);
    testrun(0 == self->pending);
    testrun(2 == f.closed_count);
    testrun(peer_is(&f.closed[1], OV_SIP_TRANSPORT_TCP, "192.0.2.9", 5099));
    testrun(0 == f.closed[1].connection);

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_udp_send(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    static uint8_t big[IMPL_UDP_MAX_SEND + 1] = {0};
    memset(big, 'x', sizeof(big));

    char buffer[2048] = {0};
    const uint8_t *data = (const uint8_t *)"datagram";

    testrun(!udp_send(NULL, "127.0.0.1", raw_port, data, 8));
    testrun(!udp_send(self, "127.0.0.1", raw_port, NULL, 8));
    testrun(!udp_send(self, "127.0.0.1", raw_port, data, 0));
    testrun(!udp_send(self, "127.0.0.1", 0, data, 8));

    // more than a datagram is able to carry
    testrun(!udp_send(self, "127.0.0.1", raw_port, big, sizeof(big)));

    // no numeric address
    testrun(!udp_send(self, "localhost", raw_port, data, 8));
    testrun(!udp_send(self, NULL, raw_port, data, 8));

    // an address the socket is not able to send to
    testrun(!udp_send(self, "::1", raw_port, data, 8));

    testrun(raw_empty(raw));

    testrun(udp_send(self, "127.0.0.1", raw_port, data, 8));
    ssize_t bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(8 == bytes);
    testrun(0 == memcmp(buffer, "datagram", 8));

    /* The answers of the transport itself: to where something came from */

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP,
                          .host = "127.0.0.1",
                          .port = raw_port};

    testrun(source_send(self, &source, data, 4));
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(4 == bytes);
    testrun(0 == memcmp(buffer, "data", 4));

    // a connection which is not there (any more)
    source.transport = OV_SIP_TRANSPORT_TCP;
    source.socket = 901;
    source.connection = 11;
    testrun(!source_send(self, &source, data, 4));

    // ... which is not open yet, or of an io which is gone
    Stream *stream =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", raw_port);
    testrun(stream);
    stream->socket = 901;
    stream->id = 11;
    testrun(!source_send(self, &source, data, 4));

    stream->connected = true;
    self->io_gone = true;
    testrun(!source_send(self, &source, data, 4));
    self->io_gone = false;

    // (nothing the io knows)
    testrun(!source_send(self, &source, data, 4));
    stream_free(self, stream);
    testrun(NULL == self->streams);
    testrun(raw_empty(raw));

    // no socket of UDP
    f.transport = ov_sip_transport_free(f.transport);
    f.transport = ov_sip_transport_create(fixture_config(&f, false, true));
    testrun(f.transport);
    testrun(!udp_send(f.transport, "127.0.0.1", raw_port, data, 8));
    testrun(raw_empty(raw));
    f.transport = ov_sip_transport_free(f.transport);

    /* A socket of IPv6: IPv4 is sent as mapped address, if the socket is
     * one for both. */

    ov_sip_transport_config config = fixture_config(&f, false, false);
    config.io = NULL;
    config.udp = (ov_socket_configuration){.host = "::"};

    f.transport = ov_sip_transport_create(config);

    if (f.transport) {

        testrun(AF_INET6 == f.transport->udp.family);
        testrun(f.transport->udp.wildcard);

        if (udp_send(f.transport, "127.0.0.1", raw_port, data, 8)) {

            bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
            testrun(8 == bytes);
            testrun(0 == memcmp(buffer, "datagram", 8));

        } else {

            testrun_log("socket of IPv6 only - IPv4 not sent");
            testrun(raw_empty(raw));
        }

    } else {

        testrun_log("IPv6 not available - skipped");
    }

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_io_socket_config(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    ov_io_socket_config config = io_socket_config(
        self, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5070, "example.com");

    testrun(TCP == config.socket.type);
    testrun(5070 == config.socket.port);
    testrun(0 == strcmp(config.socket.host, "192.0.2.1"));
    testrun(!config.auto_reconnect);
    testrun(self == config.callbacks.userdata);
    testrun(cb_io_tcp == config.callbacks.io);
    testrun(cb_close == config.callbacks.close);
    testrun(cb_connected_tcp == config.callbacks.connected);

    // the name of the peer is for TLS only
    testrun(0 == config.ssl.domain[0]);

    config = io_socket_config(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5071,
                              "example.com");

    testrun(TLS == config.socket.type);
    testrun(5071 == config.socket.port);
    testrun(0 == strcmp(config.socket.host, "192.0.2.1"));
    testrun(self == config.callbacks.userdata);
    testrun(cb_io_tls == config.callbacks.io);
    testrun(cb_close == config.callbacks.close);
    testrun(cb_connected_tls == config.callbacks.connected);
    testrun(0 == strcmp(config.ssl.domain, "example.com"));

    // no name of the peer
    config =
        io_socket_config(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5071, NULL);
    testrun(0 == config.ssl.domain[0]);

    config =
        io_socket_config(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5071, "");
    testrun(0 == config.ssl.domain[0]);

    // the name which is configured is the one to verify
    strcpy(self->config.ssl.domain, TEST_DOMAIN);
    strcpy(self->config.ssl.ca.file, test_cert);

    config = io_socket_config(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5071,
                              "example.com");
    testrun(0 == strcmp(config.ssl.domain, TEST_DOMAIN));
    testrun(0 == strcmp(config.ssl.ca.file, test_cert));

    config =
        io_socket_config(self, OV_SIP_TRANSPORT_TLS, "192.0.2.1", 5071, NULL);
    testrun(0 == strcmp(config.ssl.domain, TEST_DOMAIN));

    // ... and nothing of TLS for TCP
    config = io_socket_config(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5070,
                              "example.com");
    testrun(0 == config.ssl.domain[0]);
    testrun(0 == config.ssl.ca.file[0]);

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_request_set_received(void) {

    /* The semicolon a parameter starts with */

    const uint8_t *value = (const uint8_t *)"host ;\t\r\n rport;x";

    testrun(value + 5 == param_start(value, value + 10));
    testrun(value + 15 == param_start(value, value + 16));
    testrun(value + 15 == param_start(value + 15, value + 16));

    // something else than white space in front of the name
    testrun(NULL == param_start(value, value + 4));
    testrun(NULL == param_start(value, value + 12));

    // nothing in front of it
    testrun(NULL == param_start(value, value));
    testrun(NULL == param_start(value + 6, value + 10));
    testrun(NULL == param_start(NULL, value + 10));
    testrun(NULL == param_start(value, NULL));

    testrun(is_lws(' ') && is_lws('\t') && is_lws('\r') && is_lws('\n'));
    testrun(!is_lws(';') && !is_lws('a') && !is_lws(0));

    /* The writer of the new value: never more than it has room for */

    uint8_t room[8] = {0};
    struct writer writer = {.start = room, .size = sizeof(room)};

    testrun(writer_add(&writer, "abcd", 4));
    testrun(4 == writer.used);
    testrun(!writer_add(&writer, NULL, 1));
    testrun(!writer_add(&writer, "12345", 5));
    testrun(4 == writer.used);
    testrun(writer_add(&writer, "", 0));
    testrun(writer_add(&writer, "1234", 4));
    testrun(8 == writer.used);
    testrun(0 == memcmp(room, "abcd1234", 8));
    testrun(!writer_add(&writer, "x", 1));
    testrun(0 == memcmp(room, "abcd1234", 8));

    /* request_set_received */

    char string[2048] = {0};

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP,
                          .host = "192.0.2.5",
                          .port = 4001};

    testrun(NULL == request_set_received(NULL, &source));

    testrun(make_options(string, sizeof(string),
                         "SIP/2.0/UDP 192.0.2.5:5060;branch=z9hG4bK1",
                         "received"));

    ov_sip_message *msg = parse(string);
    testrun(msg);
    testrun(NULL == request_set_received(msg, NULL));

    // sent-by is the address of the source: the message as it is
    msg = parse(string);
    testrun(msg);

    ov_sip_message *out = request_set_received(msg, &source);
    testrun(out == msg);
    testrun(msg_is(out, string));
    out = ov_sip_message_free(out);

    // ... however the address is written
    testrun(make_options(string, sizeof(string),
                         "SIP/2.0/UDP [2001:DB8:0:0::7]:5060;branch=z9hG4bK1",
                         "received"));
    msg = parse(string);
    testrun(msg);

    strcpy(source.host, "2001:db8::7");
    out = request_set_received(msg, &source);
    testrun(out == msg);
    testrun(msg_is(out, string));
    out = ov_sip_message_free(out);
    strcpy(source.host, "192.0.2.5");

    // some other address, no parameter at all
    out = set_received("SIP/2.0/UDP 192.0.2.6", "192.0.2.5", 4001);
    testrun(msg_via_is(out, "SIP/2.0/UDP 192.0.2.6;received=192.0.2.5"));
    out = ov_sip_message_free(out);

    // a name
    out = set_received("SIP/2.0/UDP client.example.com:5062;branch=z9hG4bK1",
                       "192.0.2.5", 4001);
    testrun(msg_via_is(out, "SIP/2.0/UDP client.example.com:5062"
                            ";branch=z9hG4bK1;received=192.0.2.5"));
    out = ov_sip_message_free(out);

    // rport: the port of the source, and always with received
    out = set_received("SIP/2.0/UDP 192.0.2.5:5060;rport;branch=z9hG4bK1",
                       "192.0.2.5", 4001);
    testrun(msg_via_is(out, "SIP/2.0/UDP 192.0.2.5:5060;rport=4001"
                            ";branch=z9hG4bK1;received=192.0.2.5"));
    out = ov_sip_message_free(out);

    // a received the request came with is not kept, neither a port of
    // rport
    out = set_received("SIP/2.0/UDP 192.0.2.5:5060;received=10.1.1.1"
                       ";branch=z9hG4bK1",
                       "192.0.2.5", 4001);
    testrun(msg_via_is(out, "SIP/2.0/UDP 192.0.2.5:5060;branch=z9hG4bK1"));
    out = ov_sip_message_free(out);

    out = set_received("SIP/2.0/UDP 192.0.2.5:5060;branch=z9hG4bK1"
                       ";RECEIVED=10.1.1.1;RPort=9",
                       "192.0.2.5", 4001);
    testrun(msg_via_is(out, "SIP/2.0/UDP 192.0.2.5:5060;branch=z9hG4bK1"
                            ";rport=4001;received=192.0.2.5"));
    out = ov_sip_message_free(out);

    out = set_received("SIP/2.0/UDP 192.0.2.6;received=10.1.1.1",
                       "2001:db8::7", 4002);
    testrun(msg_via_is(out, "SIP/2.0/UDP 192.0.2.6;received=2001:db8::7"));
    out = ov_sip_message_free(out);

    // white space around the parameters stays with what is kept
    out = set_received("SIP/2.0/UDP 192.0.2.5:5060 ;\treceived=10.1.1.1 "
                       "; branch=z9hG4bK1",
                       "192.0.2.5", 4001);
    testrun(msg_via_is(out, "SIP/2.0/UDP 192.0.2.5:5060 ; branch=z9hG4bK1"));
    out = ov_sip_message_free(out);

    // only the topmost Via is changed
    int bytes = snprintf(string, sizeof(string),
                         "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                         "Via: SIP/2.0/UDP proxy.example.com;branch=z9hG4bK2\r\n"
                         "Via: SIP/2.0/UDP client.example.com;branch=z9hG4bK1\r\n"
                         "Max-Forwards: 70\r\n"
                         "From: <sip:alice@example.com>;tag=1928301774\r\n"
                         "To: <sip:bob@example.com>\r\n"
                         "Call-ID: two\r\n"
                         "CSeq: 1 OPTIONS\r\n"
                         "Content-Length: 0\r\n"
                         "\r\n");
    testrun(bytes > 0);

    out = request_set_received(parse(string), &source);
    testrun(out);
    testrun(msg_is(out,
                   "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                   "Via: SIP/2.0/UDP proxy.example.com;branch=z9hG4bK2"
                   ";received=192.0.2.5\r\n"
                   "Via: SIP/2.0/UDP client.example.com;branch=z9hG4bK1\r\n"
                   "Max-Forwards: 70\r\n"
                   "From: <sip:alice@example.com>;tag=1928301774\r\n"
                   "To: <sip:bob@example.com>\r\n"
                   "Call-ID: two\r\n"
                   "CSeq: 1 OPTIONS\r\n"
                   "Content-Length: 0\r\n"
                   "\r\n"));
    out = ov_sip_message_free(out);

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_via_is_own(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    uint16_t port = self->udp.port;
    uint16_t tcp_port = self->tcp.port;
    testrun(port && tcp_port);

    char via[512] = {0};

    // address and port of the socket
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK1",
             port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    ov_sip_via parsed = {0};
    testrun(ov_sip_via_parse(ov_sip_pointer_from_string(via), &parsed));
    testrun(!via_is_own(self, OV_SIP_TRANSPORT_UDP, NULL));
    testrun(!via_is_own(NULL, OV_SIP_TRANSPORT_UDP, &parsed));

    // ... of the transport the response came over
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_TLS, via));
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_NONE, via));

    if (port != tcp_port) {
        testrun(0 == via_own(self, OV_SIP_TRANSPORT_TCP, via));
    }

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u", tcp_port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_TCP, via));

    // some other port, the default port
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u",
             (uint16_t)((port == 65535) ? 1024 : port + 1));
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, "SIP/2.0/UDP 127.0.0.1"));

    // some other address, a name
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.2:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP sip.example.com:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP [::1]:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    /* The default port, if it is the one of the socket */

    self->udp.port = 5060;
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, "SIP/2.0/UDP 127.0.0.1"));
    testrun(1 ==
            via_own(self, OV_SIP_TRANSPORT_UDP, "SIP/2.0/UDP 127.0.0.1:5060"));
    testrun(0 ==
            via_own(self, OV_SIP_TRANSPORT_UDP, "SIP/2.0/UDP 127.0.0.1:5061"));
    self->udp.port = port;

    /* A public host: the name, whatever its case, and the address of the
     * socket as before */

    strcpy(self->config.public_host, "Sip.Example.com");

    snprintf(via, sizeof(via), "SIP/2.0/UDP sip.example.COM:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP other.example.com:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.2:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    // the port is the one of the socket in each case
    testrun(0 ==
            via_own(self, OV_SIP_TRANSPORT_UDP, "SIP/2.0/UDP sip.example.com"));

    // an address: with or without brackets, however it is written
    strcpy(self->config.public_host, "[2001:db8::1]");

    snprintf(via, sizeof(via), "SIP/2.0/UDP [2001:db8::1]:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP [2001:DB8:0:0::1]:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP [2001:db8::2]:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    strcpy(self->config.public_host, "2001:db8::1");

    snprintf(via, sizeof(via), "SIP/2.0/UDP [2001:db8::1]:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP [2001:db8:0::1]:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    strcpy(self->config.public_host, "192.0.2.50");

    snprintf(via, sizeof(via), "SIP/2.0/UDP 192.0.2.50:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP 192.0.2.51:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    // (brackets around nothing are no address)
    strcpy(self->config.public_host, "[]");
    snprintf(via, sizeof(via), "SIP/2.0/UDP 192.0.2.50:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    f.transport = ov_sip_transport_free(f.transport);

    /* Bound to any address: there is no address to compare with, unless
     * a public host is configured. */

    ov_sip_transport_config config = fixture_config(&f, false, false);
    config.io = NULL;
    config.udp = (ov_socket_configuration){.host = "0.0.0.0"};

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    self = f.transport;
    port = self->udp.port;
    testrun(self->udp.wildcard);

    snprintf(via, sizeof(via), "SIP/2.0/UDP 192.0.2.77:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP whatever.example.com:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP 192.0.2.77:%u",
             (uint16_t)((port == 65535) ? 1024 : port + 1));
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    strcpy(self->config.public_host, "sip.example.com");

    snprintf(via, sizeof(via), "SIP/2.0/UDP 192.0.2.77:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP 0.0.0.0:%u", port);
    testrun(0 == via_own(self, OV_SIP_TRANSPORT_UDP, via));
    snprintf(via, sizeof(via), "SIP/2.0/UDP sip.example.com:%u", port);
    testrun(1 == via_own(self, OV_SIP_TRANSPORT_UDP, via));

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_process_message(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;
    uint16_t port = self->udp.port;

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char string[2048] = {0};
    char buffer[4096] = {0};

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP,
                          .host = "127.0.0.1",
                          .port = raw_port};

    /* request_reject: 400 or 505, to where the request came from */

    testrun(make_options(string, sizeof(string),
                         "SIP/2.0/UDP 192.0.2.99:5060;branch=z9hG4bK1",
                         "rejected"));

    ov_sip_message *msg = parse(string);
    testrun(msg);

    request_reject(self, msg, 400, &source);
    ssize_t bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 12);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));
    testrun(NULL != strstr(buffer, "rejected"));
    testrun(NULL != strstr(buffer, "z9hG4bK1"));

    request_reject(self, msg, 505, &source);
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 12);
    testrun(0 == strncmp(buffer, "SIP/2.0 505 ", 12));

    // whatever else: 400
    request_reject(self, msg, 0, &source);
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 12);
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));

    request_reject(self, msg, 488, &source);
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 12);
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));

    // over a connection which is gone: nothing
    ov_sip_peer gone = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = raw_port,
                        .socket = 901,
                        .connection = 11};

    request_reject(self, msg, 400, &gone);
    testrun(raw_empty(raw));
    testrun(NULL == self->streams);
    msg = ov_sip_message_free(msg);

    // an ACK is never answered
    testrun(make_request(string, sizeof(string), "ACK", "Via",
                         "SIP/2.0/UDP 192.0.2.99:5060;branch=z9hG4bK1", "ack",
                         NULL));
    msg = parse(string);
    testrun(msg);
    request_reject(self, msg, 400, &source);
    testrun(raw_empty(raw));
    msg = ov_sip_message_free(msg);

    /* process_message */

    testrun(make_options(string, sizeof(string),
                         "SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK1",
                         "processed"));

    // nobody to deliver to, nothing to deliver, no source
    process_message(NULL, parse(string), &source);
    process_message(self, NULL, &source);
    process_message(self, parse(string), NULL);
    testrun(0 == f.count);
    testrun(raw_empty(raw));

    // a request: delivered with the source
    process_message(self, parse(string), &source);
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], string));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_UDP, "127.0.0.1",
                    raw_port));
    testrun(raw_empty(raw));

    // a request which is not valid: answered, not delivered
    testrun(make_request(string, sizeof(string), "OPTIONS", "Via",
                         "SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK1",
                         "mismatch", "INVITE"));
    process_message(self, parse(string), &source);
    testrun(1 == f.count);
    bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun(bytes > 12);
    buffer[bytes] = 0;
    testrun(0 == strncmp(buffer, "SIP/2.0 400 ", 12));
    testrun(NULL != strstr(buffer, "mismatch"));

    // a response with the Via of the transport is delivered as it is
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK1",
             port);
    testrun(make_response(string, sizeof(string), via, "own"));
    process_message(self, parse(string), &source);
    testrun(2 == f.count);
    testrun(msg_is(f.msg[1], string));

    // ... the one of someone else is dropped, and nobody is answered
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.2:%u;branch=z9hG4bK1",
             port);
    testrun(make_response(string, sizeof(string), via, "foreign"));
    process_message(self, parse(string), &source);
    testrun(2 == f.count);

    // over a transport which is not there
    snprintf(via, sizeof(via), "SIP/2.0/TLS 127.0.0.1:%u;branch=z9hG4bK1",
             port);
    testrun(make_response(string, sizeof(string), via, "tls"));
    source.transport = OV_SIP_TRANSPORT_TLS;
    process_message(self, parse(string), &source);
    source.transport = OV_SIP_TRANSPORT_UDP;
    testrun(2 == f.count);
    testrun(raw_empty(raw));

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Wait until what was sent to a socket of UDP arrived: something is there
 * to be read, and nothing was added for a moment.
 *
 * That something is there is asked of poll(): FIONREAD of Linux is the size
 * of the next datagram only (not of all of them, as of macOS), which is 0
 * for as long as an empty datagram is the first one. */
static bool udp_settled(int fd) {

    int last = -1;

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);) {

        int bytes = 0;

        if (0 != ioctl(fd, FIONREAD, &bytes))
            return false;

        struct pollfd pfd = {.fd = fd, .events = POLLIN};

        bool readable = (1 == poll(&pfd, 1, 0)) && (pfd.revents & POLLIN);

        if (readable && (bytes == last))
            return true;

        last = readable ? bytes : -1;
        usleep(2000);
    }

    return false;
}

/*----------------------------------------------------------------------------*/

int test_impl_cb_udp(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));

    ov_sip_transport *self = f.transport;

    int fd = self->udp.socket;
    uint16_t port = self->udp.port;

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char string[2048] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK1",
             raw_port);
    size_t len = make_options(string, sizeof(string), via, "datagram");
    testrun(len);

    testrun(raw_udp_send(raw, port, string, len));
    testrun(udp_settled(fd));

    // not the callback of this socket, or of this transport
    testrun(!cb_udp(fd, OV_EVENT_IO_IN, NULL));
    testrun(!cb_udp(fd, OV_EVENT_IO_IN, &no_transport));
    testrun(!cb_udp(fd + 1000, OV_EVENT_IO_IN, self));
    testrun(!cb_udp(-1, OV_EVENT_IO_IN, self));

    uint8_t *datagram = self->datagram;
    self->datagram = NULL;
    testrun(!cb_udp(fd, OV_EVENT_IO_IN, self));
    self->datagram = datagram;

    // nothing to read
    testrun(cb_udp(fd, 0, self));
    testrun(cb_udp(fd, OV_EVENT_IO_ERR, self));
    testrun(0 == f.count);

    // the datagram is still there
    testrun(cb_udp(fd, OV_EVENT_IO_IN, self));
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], string));
    testrun(peer_is(&f.source[0], OV_SIP_TRANSPORT_UDP, "127.0.0.1",
                    raw_port));
    testrun(0 == self->depth);

    // nothing waits: nothing happens
    testrun(cb_udp(fd, OV_EVENT_IO_IN, self));
    testrun(1 == f.count);

    // an empty datagram and one which is no SIP are skipped, the one
    // behind them is read with the same event
    testrun(raw_udp_send(raw, port, "", 0));
    testrun(raw_udp_send(raw, port, "no SIP at all", 13));
    testrun(raw_udp_send(raw, port, string, len));
    testrun(udp_settled(fd));
    testrun(cb_udp(fd, OV_EVENT_IO_IN | OV_EVENT_IO_ERR, self));
    testrun(2 == f.count);
    testrun(msg_is(f.msg[1], string));
    testrun(raw_empty(raw));

    fixture_drop_messages(&f);

    // a limited number of datagrams per event
    for (size_t i = 0; i < IMPL_UDP_BURST + 4; i++)
        testrun(raw_udp_send(raw, port, string, len));

    testrun(udp_settled(fd));
    testrun(cb_udp(fd, OV_EVENT_IO_IN, self));
    testrun(IMPL_UDP_BURST == f.count);

    testrun(udp_settled(fd));
    testrun(cb_udp(fd, OV_EVENT_IO_IN, self));
    testrun(IMPL_UDP_BURST + 4 == f.count);

    for (size_t i = 0; i < TEST_MESSAGES_MAX; i++)
        testrun(msg_is(f.msg[i], string));

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_stream_input(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;
    uint16_t port = self->tcp.port;

    uint16_t raw_port = 0;
    int raw = raw_tcp_connect(port, &raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char one[2048] = {0};
    char two[2048] = {0};
    char buffer[4096] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1",
             raw_port);

    size_t len1 = make_options(one, sizeof(one), via, "one");
    size_t len2 = make_options(two, sizeof(two), via, "two");
    testrun(len1 && len2);

    testrun(raw_write(raw, one, len1));
    testrun(wait_messages(&f, 1));

    const int socket = f.source[0].socket;
    const uint64_t id = f.source[0].connection;

    testrun(1 == count_streams(self));

    Stream *stream = stream_find(self, socket, id);
    testrun(stream);
    testrun(stream->connected);
    testrun(0 == stream->partial);

    ov_memory_pointer data_one = {.start = (const uint8_t *)one,
                                  .length = len1};
    ov_memory_pointer data_two = {.start = (const uint8_t *)two,
                                  .length = len2};

    /* The callbacks of the io: of a transport only */

    testrun(!cb_io_tcp(NULL, socket, NULL, data_one));
    testrun(!cb_io_tls(NULL, socket, NULL, data_one));
    testrun(!cb_io_tcp(&no_transport, socket, NULL, data_one));
    testrun(!cb_io_tls(&no_transport, socket, NULL, data_one));

    cb_close(NULL, socket);
    cb_close(&no_transport, socket);
    cb_close(&no_transport, self->tcp.socket);
    cb_connected_tcp(NULL, socket);
    cb_connected_tcp(&no_transport, socket);
    cb_connected_tls(NULL, socket);
    cb_connected_tls(&no_transport, socket);
    cb_io_freed(NULL);
    cb_io_freed(&no_transport);

    testrun(1 == f.count);
    testrun(0 == f.closed_count);
    testrun(stream == stream_find(self, socket, id));
    testrun(ov_sip_transport_has(self, OV_SIP_TRANSPORT_TCP));
    testrun(!self->io_gone);
    testrun(id == ov_io_get_connection_id(f.io, socket));

    /* A message the io buffer parsed, but no input is processed: dropped */

    cb_stream_message(NULL, socket, parse(one));
    cb_stream_message(&no_transport, socket, parse(one));
    testrun(NULL == self->rx);
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);

    struct rx rx = {
        .socket = socket + 1,
        .id = id,
        .data = (const uint8_t *)one,
        .length = len1,
    };

    self->rx = &rx;

    // of some other socket than the one of the input
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);
    testrun(!rx.error);
    testrun(0 == rx.offset);

    // the input failed already
    rx.socket = socket;
    rx.error = true;
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);
    testrun(0 == rx.offset);

    // no message
    rx.error = false;
    cb_stream_message(self, socket, NULL);
    testrun(1 == f.count);
    testrun(!rx.error);

    // of a connection which is gone
    rx.id = id + 1000;
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);
    testrun(!rx.error);
    rx.id = id;

    // a message which ends behind the input, or in front of it
    rx.length = len1 - 1;
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);
    testrun(rx.error);

    rx.error = false;
    rx.length = len1;
    rx.start = -(int64_t)len1;
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);
    testrun(rx.error);

    rx.error = false;
    rx.start = -(int64_t)len1 - 5;
    cb_stream_message(self, socket, parse(one));
    testrun(1 == f.count);
    testrun(rx.error);

    // without Content-Length there is no end of a message of a stream
    const char *no_length = "OPTIONS sip:bob@127.0.0.1 SIP/2.0\r\n"
                            "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=z9hG4bK9\r\n"
                            "Max-Forwards: 70\r\n"
                            "From: <sip:alice@example.com>;tag=1\r\n"
                            "To: <sip:bob@example.com>\r\n"
                            "Call-ID: no-length\r\n"
                            "CSeq: 1 OPTIONS\r\n"
                            "\r\n";

    ov_sip_message *msg = parse(no_length);
    testrun(msg);

    rx.error = false;
    rx.start = 0;
    rx.data = (const uint8_t *)no_length;
    rx.length = strlen(no_length);
    cb_stream_message(self, socket, msg);
    testrun(1 == f.count);
    testrun(rx.error);

    // the message of the input: delivered, the next one starts behind it
    rx.error = false;
    rx.start = 0;
    rx.offset = 0;
    rx.data = (const uint8_t *)one;
    rx.length = len1;
    cb_stream_message(self, socket, parse(one));
    testrun(2 == f.count);
    testrun(!rx.error);
    testrun(len1 == rx.offset);
    testrun((int64_t)len1 == rx.start);
    testrun(msg_is(f.msg[1], one));
    testrun(peer_is(&f.source[1], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    raw_port));
    testrun(socket == f.source[1].socket);
    testrun(id == f.source[1].connection);

    // ... one which started within the input before
    snprintf(buffer, sizeof(buffer), "%s\r\n", one + 10);
    rx.data = (const uint8_t *)buffer;
    rx.length = len1 - 10 + 2;
    rx.start = -10;
    rx.offset = 0;
    cb_stream_message(self, socket, parse(one));
    testrun(3 == f.count);
    testrun(!rx.error);
    testrun(len1 - 10 + 2 == rx.offset);
    testrun(2 == stream->crlf);
    stream->crlf = 0;

    // ... and one with something behind it which is no line end
    snprintf(buffer, sizeof(buffer), "%s\rX", one);
    rx.data = (const uint8_t *)buffer;
    rx.length = len1 + 2;
    rx.start = 0;
    rx.offset = 0;
    cb_stream_message(self, socket, parse(one));
    testrun(4 == f.count);
    testrun(rx.error);
    stream->crlf = 0;

    self->rx = NULL;
    fixture_drop_messages(&f);

    /* stream_input */

    // nothing
    stream_input(self, OV_SIP_TRANSPORT_TCP, socket, (ov_memory_pointer){0});
    stream_input(self, OV_SIP_TRANSPORT_TCP, socket,
                 (ov_memory_pointer){.start = (const uint8_t *)one});
    stream_input(self, OV_SIP_TRANSPORT_TCP, socket,
                 (ov_memory_pointer){.length = len1});
    testrun(0 == f.count);

    // of something which is no connection of the io
    stream_input(self, OV_SIP_TRANSPORT_TCP, 9001, data_one);
    testrun(0 == f.count);
    testrun(1 == count_streams(self));

    // the io is gone
    self->io_gone = true;
    stream_input(self, OV_SIP_TRANSPORT_TCP, socket, data_one);
    self->io_gone = false;
    testrun(0 == f.count);

    testrun(cb_io_tcp(self, socket, NULL, data_one));
    testrun(1 == f.count);
    testrun(msg_is(f.msg[0], one));
    testrun(id == f.source[0].connection);
    testrun(0 == self->depth);
    testrun(NULL == self->rx);

    // a part of a message is counted, the rest completes it
    testrun(cb_io_tcp(self, socket, NULL,
                      (ov_memory_pointer){.start = (const uint8_t *)two,
                                          .length = 25}));
    testrun(1 == f.count);
    testrun(25 == stream->partial);

    testrun(cb_io_tcp(self, socket, NULL,
                      (ov_memory_pointer){.start = (const uint8_t *)two + 25,
                                          .length = len2 - 25}));
    testrun(2 == f.count);
    testrun(msg_is(f.msg[1], two));
    testrun(0 == stream->partial);

    /* The stream of a connection which was closed without a word, and
     * whose socket is the one of a new connection: forgotten, the input is
     * the one of the new connection. */

    stream->id = id + 1000;
    stream->partial = 17;
    stream = NULL;

    testrun(cb_io_tcp(self, socket, NULL, data_two));
    testrun(3 == f.count);
    testrun(msg_is(f.msg[2], two));
    testrun(id == f.source[2].connection);
    testrun(peer_is(&f.source[2], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    raw_port));
    testrun(1 == count_streams(self));
    testrun(id == self->streams->id);
    testrun(self->streams->connected);
    testrun(0 == self->streams->partial);
    testrun(0 == f.closed_count);

    stream = self->streams;

    /* Keep alives: a limited number is answered per input */

    testrun(raw_empty(raw));

    memset(buffer, 0, sizeof(buffer));
    for (size_t i = 0; i < IMPL_PONGS_MAX + 2; i++)
        strcat(buffer, "\r\n\r\n");

    testrun(cb_io_tcp(self, socket, NULL,
                      (ov_memory_pointer){.start = (const uint8_t *)buffer,
                                          .length = strlen(buffer)}));

    char pongs[64] = {0};
    testrun(raw_recv_exact(f.loop, raw, pongs, sizeof(pongs),
                           2 * IMPL_PONGS_MAX));
    testrun(0 == strcmp(pongs, "\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n"));
    run_slices(f.loop, 5);
    testrun(raw_empty(raw));
    testrun(0 == stream->crlf);
    testrun(0 == stream->partial);
    testrun(3 == f.count);
    testrun(0 == f.closed_count);

    // the next input is answered again
    testrun(cb_io_tcp(self, socket, NULL,
                      (ov_memory_pointer){.start = (const uint8_t *)"\r\n\r\n",
                                          .length = 4}));
    testrun(raw_recv_exact(f.loop, raw, pongs, sizeof(pongs), 2));
    testrun(0 == strcmp(pongs, "\r\n"));

    /* connected: nothing to do for a connection which is open */

    connected(self, OV_SIP_TRANSPORT_TCP, socket);
    cb_connected_tcp(self, socket);
    testrun(stream == stream_find(self, socket, id));
    testrun(stream->connected);
    testrun(id == ov_io_get_connection_id(f.io, socket));

    // ... and without the io
    self->io_gone = true;
    connected(self, OV_SIP_TRANSPORT_TCP, socket + 1000);
    self->io_gone = false;
    testrun(1 == count_streams(self));

    run_slices(f.loop, 3);
    testrun(raw_empty(raw));
    testrun(0 == f.closed_count);

    /* A CR which is no line end as first input of a connection: closed */

    uint16_t other_port = 0;
    int other = raw_tcp_connect(port, &other_port);
    testrun(other >= 0);
    testrun(raw_write(other, "\rOPTIONS", 8));
    testrun(wait_closed(&f, 1));
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    other_port));
    testrun(0 == raw_recv(f.loop, other, buffer, sizeof(buffer)));
    testrun(3 == f.count);
    testrun(1 == count_streams(self));
    close(other);

    /* Connected, but the stream of the socket is one of a connection which
     * is gone, and nobody waits for one to this peer: closed, and nobody
     * is told about a connection nobody knew. */

    stream->id = id + 1000;
    connected(self, OV_SIP_TRANSPORT_TCP, socket);
    testrun(NULL == self->streams);
    testrun(0 == raw_recv(f.loop, raw, buffer, sizeof(buffer)));
    run_slices(f.loop, 3);
    testrun(1 == f.closed_count);
    testrun(0 == ov_io_get_connection_id(f.io, socket));

    // a socket which is no connection at all
    connected(self, OV_SIP_TRANSPORT_TCP, 9001);
    testrun(NULL == self->streams);
    testrun(1 == f.closed_count);

    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_connected_background(void) {

    /* A connection the io opened later on: it is the one of the stream
     * which waits for a connection to this peer. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    char one[2048] = {0};
    char buffer[4096] = {0};

    size_t len1 = make_options(one, sizeof(one),
                               "SIP/2.0/TCP 127.0.0.1;branch=z9hG4bK1", "one");
    testrun(len1);

    Stream *stream =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port);
    testrun(stream);
    self->pending = 1;

    stream->queue = ov_buffer_create(len1);
    testrun(stream->queue);
    testrun(ov_buffer_push(stream->queue, one, len1));

    stream->timer = ov_event_loop_timer_set(f.loop, 30 * 1000, stream,
                                            stream_connect_timeout);
    testrun(OV_TIMER_INVALID != stream->timer);

    int socket = ov_io_open_connection(
        f.io, io_socket_config(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                               listen_port, NULL));
    testrun(socket >= 0);

    int raw = raw_tcp_accept(f.loop, listener);
    testrun(raw >= 0);

    // what waited for the connection is sent over it
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len1));
    testrun(0 == strcmp(buffer, one));

    testrun(stream == self->streams);
    testrun(socket == stream->socket);
    testrun(0 != stream->id);
    testrun(stream->id == ov_io_get_connection_id(f.io, socket));
    testrun(stream->connected);
    testrun(NULL == stream->queue);
    testrun(OV_TIMER_INVALID == stream->timer);
    testrun(0 == self->pending);

    // ... and it is used from now on
    ov_sip_message *msg = parse(one);
    testrun(msg);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = listen_port};

    testrun(ov_sip_transport_send(self, msg, &peer));
    testrun(socket == peer.socket);
    testrun(stream->id == peer.connection);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len1));
    testrun(0 == strcmp(buffer, one));
    msg = ov_sip_message_free(msg);

    // the time to open it is over: nothing happens
    run_slices(f.loop, 15);
    testrun(0 == f.closed_count);
    testrun(1 == count_streams(self));

    /* A connection nobody waits for is closed */

    int unwanted = ov_io_open_connection(
        f.io, io_socket_config(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                               listen_port, NULL));
    testrun(unwanted >= 0);

    int raw2 = raw_tcp_accept(f.loop, listener);
    testrun(raw2 >= 0);
    testrun(0 == raw_recv(f.loop, raw2, buffer, sizeof(buffer)));
    close(raw2);

    testrun(0 == ov_io_get_connection_id(f.io, unwanted));
    testrun(1 == count_streams(self));
    testrun(stream == self->streams);
    testrun(0 == f.closed_count);
    testrun(raw_empty(raw));

    /* A stream which waits with nothing to send, no timeout and without
     * being counted */

    uint16_t second_port = 0;
    int second = raw_tcp_listen(&second_port);
    testrun(second >= 0);

    Stream *idle =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", second_port);
    testrun(idle);
    testrun(0 == self->pending);

    socket = ov_io_open_connection(
        f.io, io_socket_config(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                               second_port, NULL));
    testrun(socket >= 0);

    raw2 = raw_tcp_accept(f.loop, second);
    testrun(raw2 >= 0);

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !idle->connected &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(idle->connected);
    testrun(socket == idle->socket);
    testrun(idle->id == ov_io_get_connection_id(f.io, socket));
    testrun(0 == self->pending);
    testrun(raw_empty(raw2));
    testrun(2 == count_streams(self));

    // the peer closes: told with the connection
    close(raw2);
    testrun(wait_closed(&f, 1));
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    second_port));
    testrun(socket == f.closed[0].socket);
    testrun(1 == count_streams(self));

    close(second);
    close(raw);
    close(listener);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_stream_send(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;
    self->connect_timeout_usec = 20 * 1000;

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    char buffer[2048] = {0};
    const uint8_t *data = (const uint8_t *)"0123456789";

    ov_sip_peer out = {0};

    // nothing to send, nowhere to send to, no such transport
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port,
                         NULL, 0, 0, NULL, 10, &out));
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port,
                         NULL, 0, 0, data, 0, &out));
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", 0, NULL, 0,
                         0, data, 10, &out));
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TLS, "127.0.0.1", listen_port,
                         NULL, 0, 0, data, 10, &out));
    testrun(!stream_send(self, OV_SIP_TRANSPORT_NONE, "127.0.0.1",
                         listen_port, NULL, 0, 0, data, 10, &out));
    testrun(NULL == self->streams);
    testrun(0 == self->pending);
    testrun(accept(listener, NULL, NULL) < 0);

    /* Streams of connections the io does not know (any more): forgotten.
     * Not more than one per send. */

    Stream *s1 =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port);
    Stream *s2 =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port);
    testrun(s1 && s2);

    s1->socket = 9001;
    s1->id = 71;
    s1->connected = true;

    s2->socket = 9002;
    s2->id = 72;
    s2->connected = true;

    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port,
                         NULL, 0, 0, data, 10, &out));
    testrun(1 == count_streams(self));
    testrun(s1 == self->streams);
    testrun(0 == out.connection);
    testrun(0 == self->pending);
    testrun(accept(listener, NULL, NULL) < 0);

    // the last one is gone: a connection is opened
    testrun(stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port,
                        NULL, 0, 0, data, 10, &out));
    testrun(1 == count_streams(self));
    testrun(NULL == stream_find_socket(self, 9001));
    testrun(out.socket == self->streams->socket);
    testrun(out.connection == self->streams->id);

    int raw = raw_tcp_accept(f.loop, listener);
    testrun(raw >= 0);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 10));
    testrun(0 == strcmp(buffer, "0123456789"));
    testrun(self->streams->connected);
    testrun(0 == self->pending);

    const int socket = self->streams->socket;
    const uint64_t id = self->streams->id;
    testrun(socket > 0);
    testrun(0 != id);

    // without a place to tell the connection
    testrun(stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", listen_port,
                        NULL, socket, id, data, 5, NULL));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 5));
    testrun(0 == strcmp(buffer, "01234"));

    // a connection to prefer which is not the one of this peer is used
    // as long as it is open
    out = (ov_sip_peer){0};
    testrun(stream_send(self, OV_SIP_TRANSPORT_TCP, "192.0.2.200", 5060, NULL,
                        socket, id, data, 4, &out));
    testrun(socket == out.socket);
    testrun(id == out.connection);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), 4));
    testrun(0 == strcmp(buffer, "0123"));
    testrun(1 == count_streams(self));

    /* A stream which is open, but the io fails to send over it */

    Stream *broken =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.77", 5060);
    testrun(broken);
    broken->socket = 9003;
    broken->connected = true;

    out = (ov_sip_peer){0};
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "192.0.2.77", 5060, NULL,
                         0, 0, data, 10, &out));
    testrun(0 == out.socket);
    testrun(0 == out.connection);
    testrun(2 == count_streams(self));
    stream_free(self, broken);
    testrun(1 == count_streams(self));
    testrun(0 == self->pending);

    close(raw);
    testrun(wait_closed(&f, 1));
    testrun(NULL == self->streams);
    fixture_drop_messages(&f);

    /* What waits for a connection is limited */

    uint16_t closed_port = 0;
    int bound = raw_socket(SOCK_STREAM, &closed_port);
    testrun(bound >= 0);

    uint8_t *big = calloc(1, IMPL_QUEUE_MAX_BYTES + 1);
    testrun(big);
    memset(big, 'x', IMPL_QUEUE_MAX_BYTES + 1);

    // more than is ever kept: the connection is opened nevertheless
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", closed_port,
                         NULL, 0, 0, big, IMPL_QUEUE_MAX_BYTES + 1, &out));
    testrun(1 == count_streams(self));
    testrun(1 == self->pending);
    testrun(NULL == self->streams->queue);
    testrun(!self->streams->connected);

    // as much as is kept
    out = (ov_sip_peer){.socket = 5, .connection = 5};
    testrun(stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", closed_port,
                        NULL, 0, 0, big, IMPL_QUEUE_MAX_BYTES, &out));
    testrun(1 == count_streams(self));
    testrun(1 == self->pending);
    testrun(self->streams->queue);
    testrun(IMPL_QUEUE_MAX_BYTES == self->streams->queue->length);
    testrun(0 == out.socket);
    testrun(0 == out.connection);

    // ... and nothing more
    testrun(!stream_send(self, OV_SIP_TRANSPORT_TCP, "127.0.0.1", closed_port,
                         NULL, 0, 0, data, 1, &out));
    testrun(IMPL_QUEUE_MAX_BYTES == self->streams->queue->length);

    free(big);

    // not opened in time: told, nothing is left
    testrun(wait_closed(&f, 1));
    testrun(peer_is(&f.closed[0], OV_SIP_TRANSPORT_TCP, "127.0.0.1",
                    closed_port));
    testrun(NULL == self->streams);
    testrun(0 == self->pending);

    close(bound);
    close(listener);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_stream_of_other_transport(void) {

    /* A connection which is told to be used is used for its own transport
     * only: TLS is never sent over a connection of TCP. */

    struct fixture f = {0};
    testrun(fixture_init(&f, false, false));

    ov_sip_transport_config config = fixture_config(&f, true, true);
    config.tls = (ov_socket_configuration){.host = "127.0.0.1"};
    strcpy(config.ssl.domain, TEST_DOMAIN);
    strcpy(config.ssl.certificate.cert, test_cert);
    strcpy(config.ssl.certificate.key, test_key);
    strcpy(config.ssl.ca.file, test_cert);

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    ov_sip_transport *self = f.transport;

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    uint16_t raw_port = 0;
    int raw = raw_tcp_connect(self->tcp.port, &raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char string[2048] = {0};
    char buffer[4096] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1",
             listen_port);
    size_t len = make_options(string, sizeof(string), via, "tcp");
    testrun(raw_write(raw, string, len));
    testrun(wait_messages(&f, 1));
    testrun(OV_SIP_TRANSPORT_TCP == f.source[0].transport);
    testrun(1 == count_streams(self));

    ov_sip_message *msg = parse(string);
    testrun(msg);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TLS,
                        .host = "127.0.0.1",
                        .port = listen_port,
                        .socket = f.source[0].socket,
                        .connection = f.source[0].connection};

    testrun(ov_sip_transport_send(self, msg, &peer));
    msg = ov_sip_message_free(msg);

    // a stream of TLS to the peer, the connection of TCP is still there
    testrun(2 == count_streams(self));
    testrun(OV_SIP_TRANSPORT_TLS == self->streams->type);
    testrun(listen_port == self->streams->port);
    testrun(!self->streams->connected);
    testrun(1 == self->pending);
    testrun(peer.connection != f.source[0].connection);
    testrun(stream_find(self, f.source[0].socket, f.source[0].connection));

    // the response of the request, told to be one of TLS: the same
    ov_sip_message *response =
        ov_sip_message_create_response(f.msg[0], 200, NULL, "totag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    ov_sip_peer source = f.source[0];
    source.transport = OV_SIP_TRANSPORT_TLS;

    testrun(ov_sip_transport_send_response(self, response, &source));
    testrun(2 == count_streams(self));
    testrun(1 == self->pending);

    // nothing of it over the connection of TCP
    run_slices(f.loop, 5);
    testrun(raw_empty(raw));

    // ... but something of TLS (a handshake) for the peer
    int accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    ssize_t bytes = raw_recv(f.loop, accepted, buffer, sizeof(buffer));
    testrun(bytes > 0);
    testrun(0x16 == (uint8_t)buffer[0]);
    testrun(accept(listener, NULL, NULL) < 0);

    // as TCP it is sent over the connection of the request
    testrun(ov_sip_transport_send_response(self, response, &f.source[0]));
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer),
                           response->buffer->length));
    testrun(0 == memcmp(buffer, response->buffer->start,
                        response->buffer->length));
    response = ov_sip_message_free(response);

    close(accepted);
    close(raw);
    close(listener);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_freed_within_callback(void) {

    /* The transport is freed while a callback of it is running: everything
     * is closed at once, nothing is done with it any more, and it is
     * released when the callback returned. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;
    uint16_t port = self->udp.port;
    const int udp = self->udp.socket;

    uint16_t udp_port = 0;
    int raw_dgram = raw_udp(&udp_port);
    testrun(raw_dgram >= 0);

    uint16_t raw_port = 0;
    int raw = raw_tcp_connect(self->tcp.port, &raw_port);
    testrun(raw >= 0);

    char via[512] = {0};
    char string[2048] = {0};
    char buffer[2048] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1",
             raw_port);
    size_t len = make_options(string, sizeof(string), via, "one");
    testrun(raw_write(raw, string, len));
    testrun(wait_messages(&f, 1));

    ov_sip_peer source = f.source[0];
    testrun(1 == count_streams(self));

    ov_sip_message *msg = parse(string);
    testrun(msg);

    ov_sip_message *response =
        ov_sip_message_create_response(f.msg[0], 200, NULL, "totag");
    response = ov_sip_message_finish(response, NULL, (ov_memory_pointer){0});
    testrun(response);

    ov_sip_uri uri = {0};
    testrun(ov_sip_uri_parse_string("sip:alice@127.0.0.1", &uri));

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_UDP,
                        .host = "127.0.0.1",
                        .port = udp_port};

    // (as within a callback)
    enter(self);

    testrun(NULL == ov_sip_transport_free(self));
    testrun(ov_sip_transport_cast(self));
    testrun(self->freed);
    testrun(1 == self->depth);

    // the connection is closed, nobody is told
    testrun(NULL == self->streams);
    testrun(0 == f.closed_count);
    testrun(0 == raw_recv(f.loop, raw, buffer, sizeof(buffer)));
    testrun(0 == ov_io_get_connection_id(f.io, source.socket));
    testrun(-1 == self->udp.socket);
    testrun(-1 == self->tcp.socket);

    // once more: nothing
    testrun(NULL == ov_sip_transport_free(self));
    testrun(1 == self->depth);

    testrun(!ov_sip_transport_has(self, OV_SIP_TRANSPORT_UDP));
    testrun(!ov_sip_transport_has(self, OV_SIP_TRANSPORT_TCP));
    testrun(NULL == local_get(self, OV_SIP_TRANSPORT_UDP));

    uint16_t number = 0;
    testrun(!ov_sip_transport_sent_by(self, OV_SIP_TRANSPORT_UDP, buffer,
                                      sizeof(buffer), &number));

    ov_sip_peer resolved = {0};
    testrun(!ov_sip_transport_resolve(self, &uri, &resolved));

    testrun(!ov_sip_transport_send(self, msg, &peer));
    peer.transport = OV_SIP_TRANSPORT_TCP;
    testrun(!ov_sip_transport_send(self, msg, &peer));
    testrun(!ov_sip_transport_send_response(self, response, &source));
    source.transport = OV_SIP_TRANSPORT_UDP;
    testrun(!ov_sip_transport_send_response(self, response, &source));
    testrun(NULL == self->streams);

    // callbacks which are still to come
    ov_memory_pointer data = {.start = (const uint8_t *)string, .length = len};

    testrun(!cb_udp(udp, OV_EVENT_IO_IN, self));
    testrun(cb_io_tcp(self, source.socket, NULL, data));
    testrun(cb_io_tls(self, source.socket, NULL, data));
    cb_connected_tcp(self, source.socket);
    cb_connected_tls(self, source.socket);
    cb_close(self, source.socket);
    testrun(1 == self->depth);
    testrun(NULL == self->streams);

    struct rx rx = {.socket = source.socket,
                    .id = source.connection,
                    .data = (const uint8_t *)string,
                    .length = len};
    self->rx = &rx;
    cb_stream_message(self, source.socket, parse(string));
    self->rx = NULL;
    testrun(!rx.error);
    testrun(0 == rx.offset);

    source.transport = OV_SIP_TRANSPORT_UDP;
    snprintf(source.host, sizeof(source.host), "127.0.0.1");
    source.port = udp_port;
    process_message(self, parse(string), &source);

    // nothing was delivered or told, nothing was sent
    testrun(1 == f.count);
    testrun(0 == f.closed_count);
    testrun(raw_empty(raw_dgram));

    // a stream which is closed now: nobody is told any more
    Stream *stream =
        stream_create(self, OV_SIP_TRANSPORT_TCP, "192.0.2.1", 5060);
    testrun(stream);
    stream_closed(self, stream);
    testrun(NULL == self->streams);
    testrun(0 == f.closed_count);

    // the callback returns: released
    leave(self);
    f.transport = NULL;

    // the port is free again
    ov_sip_transport_config config = fixture_config(&f, true, false);
    config.udp.port = port;
    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);
    testrun(port == f.transport->udp.port);

    msg = ov_sip_message_free(msg);
    response = ov_sip_message_free(response);

    close(raw);
    close(raw_dgram);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_resolve_and_send_checks(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    char string[2048] = {0};
    char buffer[4096] = {0};

    ov_sip_uri uri = {0};
    ov_sip_peer peer = {0};

    /* resolve: a multicast maddr refuses the URI, of IPv6 with or without
     * brackets */

    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1;maddr=224.0.0.9",
                                    &uri));
    testrun(1 == uri.params.count);
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    uri.params.item[0].value = ov_sip_pointer_from_string("[ff02::9]");
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    uri.params.item[0].value = ov_sip_pointer_from_string("ff02::9");
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    uri.params.item[0].value = ov_sip_pointer_from_string("[::]");
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    // no multicast address, no address, nothing
    uri.params.item[0].value = ov_sip_pointer_from_string("[2001:db8::9]");
    testrun(ov_sip_transport_resolve(self, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    uri.params.item[0].value = ov_sip_pointer_from_string("[]");
    testrun(ov_sip_transport_resolve(self, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    uri.params.item[0].value = ov_sip_pointer_from_string("[224.0.0.9");
    testrun(ov_sip_transport_resolve(self, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    uri.params.item[0].value = ov_sip_pointer_from_string("");
    testrun(ov_sip_transport_resolve(self, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    uri.params.item[0].value = (ov_memory_pointer){0};
    testrun(ov_sip_transport_resolve(self, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    // (longer than a name of a host)
    static char name[OV_HOST_NAME_MAX + 64] = {0};
    memset(name, 'a', sizeof(name) - 1);

    uri.params.item[0].value = ov_sip_pointer_from_string(name);
    testrun(ov_sip_transport_resolve(self, &uri, &peer));
    testrun(peer_is(&peer, OV_SIP_TRANSPORT_UDP, "192.0.2.1", 5060));

    // a host which is none: too long, nothing, something with an end
    // within
    testrun(ov_sip_uri_parse_string("sip:alice@192.0.2.1", &uri));

    uri.host = ov_sip_pointer_from_string(name);
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    uri.host = (ov_memory_pointer){0};
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    uri.host = (ov_memory_pointer){.start = (const uint8_t *)"192.0.2.1\0x",
                                   .length = 11};
    testrun(!ov_sip_transport_resolve(self, &uri, &peer));

    testrun(!ov_sip_transport_resolve((ov_sip_transport *)&no_transport, &uri,
                                      &peer));

    /* send */

    testrun(make_options(string, sizeof(string),
                         "SIP/2.0/UDP 127.0.0.1;branch=z9hG4bK1", "one"));
    size_t len = strlen(string);

    ov_sip_message *msg = parse(string);
    testrun(msg);

    peer = (ov_sip_peer){.transport = OV_SIP_TRANSPORT_UDP,
                         .host = "127.0.0.1",
                         .port = raw_port};

    testrun(!ov_sip_transport_send(NULL, msg, &peer));
    testrun(!ov_sip_transport_send((ov_sip_transport *)&no_transport, msg,
                                   &peer));
    testrun(!ov_sip_transport_send(self, NULL, &peer));
    testrun(!ov_sip_transport_send(self, msg, NULL));

    // a message without bytes
    ov_sip_message empty = {0};
    ov_buffer bytes = {0};

    testrun(!ov_sip_transport_send(self, &empty, &peer));
    empty.buffer = &bytes;
    testrun(!ov_sip_transport_send(self, &empty, &peer));
    bytes.length = 5;
    testrun(!ov_sip_transport_send(self, &empty, &peer));
    bytes.start = (uint8_t *)string;
    bytes.length = 0;
    testrun(!ov_sip_transport_send(self, &empty, &peer));

    // no transport, a host which does not end
    peer.transport = OV_SIP_TRANSPORT_NONE;
    testrun(!ov_sip_transport_send(self, msg, &peer));
    peer.transport = OV_SIP_TRANSPORT_UDP;

    memset(peer.host, '1', sizeof(peer.host));
    testrun(!ov_sip_transport_send(self, msg, &peer));
    testrun(raw_empty(raw));

    // UDP has no connection: none is told, whatever was told before
    peer = (ov_sip_peer){.transport = OV_SIP_TRANSPORT_UDP,
                         .host = "127.0.0.1",
                         .port = raw_port,
                         .socket = 7,
                         .connection = 9};

    bytes.length = len;
    testrun(ov_sip_transport_send(self, &empty, &peer));
    testrun(0 == peer.socket);
    testrun(0 == peer.connection);

    ssize_t got = raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(0 == memcmp(buffer, string, len));

    // a name of the peer which does not end is none
    peer = (ov_sip_peer){.transport = OV_SIP_TRANSPORT_TCP,
                         .host = "127.0.0.1",
                         .port = listen_port};
    memset(peer.domain, 'd', sizeof(peer.domain));

    testrun(ov_sip_transport_send(self, msg, &peer));

    int accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));
    testrun(0 == strcmp(buffer, string));
    testrun(1 == count_streams(self));

    // ... and one which is there changes nothing for TCP
    peer = (ov_sip_peer){.transport = OV_SIP_TRANSPORT_TCP,
                         .host = "127.0.0.1",
                         .domain = "peer.example.com",
                         .port = listen_port};

    testrun(ov_sip_transport_send(self, msg, &peer));
    testrun(0 != peer.connection);
    testrun(peer.connection == self->streams->id);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));
    testrun(0 == strcmp(buffer, string));
    testrun(1 == count_streams(self));
    testrun(accept(listener, NULL, NULL) < 0);

    msg = ov_sip_message_free(msg);

    close(accepted);
    close(listener);
    close(raw);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_send_response_routing(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_transport *self = f.transport;

    uint16_t port1 = 0;
    uint16_t port2 = 0;
    int raw1 = raw_udp(&port1);
    int raw2 = raw_udp(&port2);
    testrun((raw1 >= 0) && (raw2 >= 0));

    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    char via[1024] = {0};
    char string[2048] = {0};
    char buffer[4096] = {0};

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP,
                          .host = "127.0.0.1",
                          .port = port1};

    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;branch=z9hG4bK1",
             port2);
    size_t len = make_response(string, sizeof(string), via, "plain");

    ov_sip_message *msg = parse(string);
    testrun(msg);

    /* bad input */

    testrun(!ov_sip_transport_send_response(NULL, msg, &source));
    testrun(!ov_sip_transport_send_response((ov_sip_transport *)&no_transport,
                                            msg, &source));
    testrun(!ov_sip_transport_send_response(self, NULL, &source));
    testrun(!ov_sip_transport_send_response(self, msg, NULL));

    ov_sip_message empty = {0};
    ov_buffer bytes = {0};

    testrun(!ov_sip_transport_send_response(self, &empty, &source));
    empty.buffer = &bytes;
    testrun(!ov_sip_transport_send_response(self, &empty, &source));
    bytes.length = 5;
    testrun(!ov_sip_transport_send_response(self, &empty, &source));
    bytes.start = (uint8_t *)string;
    bytes.length = 0;
    testrun(!ov_sip_transport_send_response(self, &empty, &source));

    // a transport which is not there
    source.transport = OV_SIP_TRANSPORT_TLS;
    testrun(!ov_sip_transport_send_response(self, msg, &source));
    source.transport = OV_SIP_TRANSPORT_UDP;

    // a source whose host does not end
    memset(source.host, '1', sizeof(source.host));
    testrun(!ov_sip_transport_send_response(self, msg, &source));
    snprintf(source.host, sizeof(source.host), "127.0.0.1");

    testrun(raw_empty(raw1));
    testrun(raw_empty(raw2));

    /* Without received: to sent-by, whatever the source is */

    testrun(ov_sip_transport_send_response(self, msg, &source));
    ssize_t got = raw_recv(f.loop, raw2, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(0 == memcmp(buffer, string, len));
    testrun(raw_empty(raw1));

    // the transport of the Via if the source tells none
    source.transport = OV_SIP_TRANSPORT_NONE;
    testrun(ov_sip_transport_send_response(self, msg, &source));
    got = raw_recv(f.loop, raw2, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(raw_empty(raw1));
    msg = ov_sip_message_free(msg);

    // ... which is none of this implementation
    snprintf(via, sizeof(via), "SIP/2.0/SCTP 127.0.0.1:%u;branch=z9hG4bK1",
             port2);
    make_response(string, sizeof(string), via, "sctp");
    msg = parse(string);
    testrun(msg);
    testrun(!ov_sip_transport_send_response(self, msg, &source));
    source.transport = OV_SIP_TRANSPORT_UDP;
    msg = ov_sip_message_free(msg);
    testrun(raw_empty(raw2));

    // a request is no response
    make_options(string, sizeof(string), via, "request");
    msg = parse(string);
    testrun(msg);
    testrun(!ov_sip_transport_send_response(self, msg, &source));
    msg = ov_sip_message_free(msg);

    // a name as sent-by is resolved
    snprintf(via, sizeof(via), "SIP/2.0/UDP localhost:%u;branch=z9hG4bK1",
             port2);
    len = make_response(string, sizeof(string), via, "name");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(self, msg, &source));
    got = raw_recv(f.loop, raw2, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(0 == memcmp(buffer, string, len));
    msg = ov_sip_message_free(msg);

    // a received which is no address is none
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 127.0.0.1:%u;received=nothing;rport=%u", port2,
             port1);
    len = make_response(string, sizeof(string), via, "received-name");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(self, msg, &source));
    got = raw_recv(f.loop, raw2, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(0 == memcmp(buffer, string, len));
    testrun(raw_empty(raw1));
    msg = ov_sip_message_free(msg);

    /* With received: to it, and to the port of rport if it is one */

    static const struct {
        const char *rport;
        bool used;
    } rports[] = {
        {"", false},           {";rport", false},      {";rport=0", false},
        {";rport=70000", false}, {";rport=abc", false}, {NULL, true},
    };

    for (size_t i = 0; i < sizeof(rports) / sizeof(rports[0]); i++) {

        char rport[32] = {0};

        if (rports[i].rport) {
            snprintf(rport, sizeof(rport), "%s", rports[i].rport);
        } else {
            snprintf(rport, sizeof(rport), ";rport=%u", port1);
        }

        snprintf(via, sizeof(via),
                 "SIP/2.0/UDP 192.0.2.99:%u;received=127.0.0.1%s", port2,
                 rport);
        len = make_response(string, sizeof(string), via, "received");
        msg = parse(string);
        testrun(msg);
        testrun(ov_sip_transport_send_response(self, msg, &source));

        int to = rports[i].used ? raw1 : raw2;
        int other = rports[i].used ? raw2 : raw1;

        got = raw_recv(f.loop, to, buffer, sizeof(buffer) - 1);
        testrun((ssize_t)len == got);
        testrun(0 == memcmp(buffer, string, len));
        testrun(raw_empty(other));
        msg = ov_sip_message_free(msg);
    }

    /* maddr is never used for a response: not even a multicast one,
     * whoever sends the request would choose a group to reflect to */

    // some other address, a name, a multicast group: as without
    static const char *ignored[] = {"192.0.2.200", "evil.invalid",
                                    "224.2.0.1", "239.255.255.250"};

    for (size_t i = 0; i < sizeof(ignored) / sizeof(ignored[0]); i++) {

        snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u;maddr=%s", port2,
                 ignored[i]);
        len = make_response(string, sizeof(string), via, "maddr");
        msg = parse(string);
        testrun(msg);
        testrun(ov_sip_transport_send_response(self, msg, &source));
        got = raw_recv(f.loop, raw2, buffer, sizeof(buffer) - 1);
        testrun((ssize_t)len == got);
        testrun(0 == memcmp(buffer, string, len));
        msg = ov_sip_message_free(msg);
    }

    // ... and received before it
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 192.0.2.99:%u;maddr=192.0.2.200"
             ";received=127.0.0.1;rport=%u",
             port2, port1);
    len = make_response(string, sizeof(string), via, "maddr");
    msg = parse(string);
    testrun(msg);
    testrun(ov_sip_transport_send_response(self, msg, &source));
    got = raw_recv(f.loop, raw1, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(raw_empty(raw2));

    // a multicast maddr does not take the place of received either
    snprintf(via, sizeof(via),
             "SIP/2.0/UDP 192.0.2.99:%u;maddr=224.2.0.1;ttl=1"
             ";received=127.0.0.1;rport=%u",
             port2, port1);
    len = make_response(string, sizeof(string), via, "maddr");
    ov_sip_message *group = parse(string);
    testrun(group);
    testrun(ov_sip_transport_send_response(self, group, &source));
    got = raw_recv(f.loop, raw1, buffer, sizeof(buffer) - 1);
    testrun((ssize_t)len == got);
    testrun(0 == memcmp(buffer, string, len));
    testrun(raw_empty(raw2));
    group = ov_sip_message_free(group);

    /* A multicast address of IPv6 is ignored as any other maddr, with or
     * without brackets: sent to received and rport. */

    ov_sip_via parsed = {0};
    testrun(ov_sip_message_get_via(msg, &parsed));
    testrun(ov_sip_params_get(&parsed.params, "maddr"));

    static const char *multicast[] = {"[ff02::9]", "ff02::9"};

    for (size_t i = 0; i < sizeof(multicast) / sizeof(multicast[0]); i++) {

        snprintf(via, sizeof(via),
                 "SIP/2.0/UDP 127.0.0.1:%u;maddr=%s;received=127.0.0.1"
                 ";rport=%u",
                 port2, multicast[i], port1);
        make_response(string, sizeof(string), via, "multicast");

        ov_sip_message *multi = parse(string);

        if (!multi) {
            testrun_log("Via with maddr=%s is not parsed - skipped",
                        multicast[i]);
            continue;
        }

        testrun(ov_sip_transport_send_response(self, multi, &source));
        got = raw_recv(f.loop, raw1, buffer, sizeof(buffer) - 1);
        testrun((ssize_t)strlen(string) == got);
        testrun(raw_empty(raw2));
        ov_sip_message_free(multi);
    }

    msg = ov_sip_message_free(msg);

    // a name as sent-by which is longer than a name of a host
    memset(buffer, 0, sizeof(buffer));
    memset(buffer, 'a', OV_HOST_NAME_MAX + 5);
    snprintf(via, sizeof(via), "SIP/2.0/UDP %s:%u", buffer, port2);
    make_response(string, sizeof(string), via, "long");
    msg = parse(string);
    testrun(msg);
    testrun(!ov_sip_transport_send_response(self, msg, &source));
    testrun(raw_empty(raw2));
    msg = ov_sip_message_free(msg);

    /* Over TCP, the connection of the request is gone: to the address of
     * the source and the port of sent-by. */

    source = (ov_sip_peer){.transport = OV_SIP_TRANSPORT_TCP,
                           .host = "127.0.0.1",
                           .port = 4000,
                           .socket = 901,
                           .connection = 11};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 192.0.2.99:%u;branch=z9hG4bK1",
             listen_port);
    len = make_response(string, sizeof(string), via, "tcp");
    msg = parse(string);
    testrun(msg);

    testrun(ov_sip_transport_send_response(self, msg, &source));
    testrun(1 == count_streams(self));
    testrun(OV_SIP_TRANSPORT_TCP == self->streams->type);
    testrun(listen_port == self->streams->port);
    testrun(0 == strcmp(self->streams->host, "127.0.0.1"));

    /* The connection which is opened for it is told as the one of the
     * request, but is not open yet: the next response waits with the
     * first one. */

    source.socket = self->streams->socket;
    source.connection = self->streams->id;

    testrun(ov_sip_transport_send_response(self, msg, &source));
    testrun(1 == count_streams(self));

    int accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), 2 * len));
    testrun(0 == strncmp(buffer, string, len));
    testrun(0 == strncmp(buffer + len, string, len));
    testrun(accept(listener, NULL, NULL) < 0);

    close(accepted);
    testrun(wait_closed(&f, 1));
    testrun(NULL == self->streams);

    // no address of the source, and none within received: nowhere to
    // send to
    source = (ov_sip_peer){.transport = OV_SIP_TRANSPORT_TCP, .port = 4000};
    testrun(!ov_sip_transport_send_response(self, msg, &source));

    snprintf(source.host, sizeof(source.host), "client.example.com");
    testrun(!ov_sip_transport_send_response(self, msg, &source));
    testrun(NULL == self->streams);
    testrun(accept(listener, NULL, NULL) < 0);
    msg = ov_sip_message_free(msg);

    // ... with received: to it
    snprintf(via, sizeof(via), "SIP/2.0/TCP 192.0.2.99:%u;received=127.0.0.1",
             listen_port);
    len = make_response(string, sizeof(string), via, "tcp-received");
    msg = parse(string);
    testrun(msg);

    source.host[0] = 0;
    testrun(ov_sip_transport_send_response(self, msg, &source));

    accepted = raw_tcp_accept(f.loop, listener);
    testrun(accepted >= 0);
    testrun(raw_recv_exact(f.loop, accepted, buffer, sizeof(buffer), len));
    testrun(0 == strcmp(buffer, string));
    msg = ov_sip_message_free(msg);

    close(accepted);
    close(listener);
    close(raw1);
    close(raw2);
    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_tls_ca_path(void) {

    /* TLS needs something to verify with: a file or a path of CAs */

    struct fixture f = {0};
    testrun(fixture_init(&f, false, false));

    ov_sip_transport_config config = fixture_config(&f, false, false);
    config.tls = (ov_socket_configuration){.host = "127.0.0.1"};
    strcpy(config.ssl.domain, TEST_DOMAIN);
    strcpy(config.ssl.certificate.cert, test_cert);
    strcpy(config.ssl.certificate.key, test_key);

    testrun(!ov_sip_transport_create(config));

    // no certificate
    strcpy(config.ssl.ca.path, test_dir);
    config.ssl.certificate.cert[0] = 0;
    testrun(!ov_sip_transport_create(config));
    strcpy(config.ssl.certificate.cert, test_cert);

    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);
    testrun(ov_sip_transport_has(f.transport, OV_SIP_TRANSPORT_TLS));
    testrun(!ov_sip_transport_has(f.transport, OV_SIP_TRANSPORT_TCP));
    testrun(0 != f.transport->tls.port);
    testrun(0 == strcmp(f.transport->tls.host, "127.0.0.1"));
    testrun(!f.transport->tls.wildcard);

    // the listener is closed: no TLS any more
    const int listener = f.transport->tls.socket;
    testrun(ov_io_close(f.io, listener));
    testrun(-1 == f.transport->tls.socket);
    testrun(!ov_sip_transport_has(f.transport, OV_SIP_TRANSPORT_TLS));
    testrun(0 == f.closed_count);

    fixture_clear(&f);
    return testrun_log_success();
}

typedef struct {
    bool called;
    bool ok;
    ov_sip_peer peer;
    int cancelled;
} AsyncResolveTestCtx;

static void cb_test_async_resolve(void *userdata, bool ok,
                                  const ov_sip_peer *peer) {
    AsyncResolveTestCtx *ctx = userdata;
    ctx->called = true;
    ctx->ok = ok;
    if (ok && peer)
        ctx->peer = *peer;
}

static void cb_test_async_cancel(void *userdata) {
    AsyncResolveTestCtx *ctx = userdata;
    ctx->cancelled++;
}

static int test_ov_sip_transport_resolve_async(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));

    ov_sip_uri uri = {0};
    ov_sip_peer peer = {0};

    // Numeric fast path: succeeds without DNS
    testrun(ov_sip_uri_parse_string("sip:alice@127.0.0.1:5070", &uri));
    testrun(ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));
    testrun(OV_SIP_TRANSPORT_UDP == peer.transport);
    testrun(0 == strcmp(peer.host, "127.0.0.1"));
    testrun(5070 == peer.port);

    // Non-numeric hostname: numeric-only helper returns false without DNS
    testrun(ov_sip_uri_parse_string("sip:alice@localhost:5071;transport=tcp",
                                    &uri));
    testrun(!ov_sip_transport_resolve_numeric(f.transport, &uri, &peer));

    // Async resolver resolves hostname on worker thread and calls back on loop
    AsyncResolveTestCtx ctx = {0};
    testrun(ov_sip_transport_resolve_async(
        f.transport, &uri, &ctx, cb_test_async_resolve, cb_test_async_cancel));

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         !ctx.called &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        f.loop->run(f.loop, 10 * 1000);

    testrun(ctx.called);
    testrun(ctx.ok);
    testrun(OV_SIP_TRANSPORT_TCP == ctx.peer.transport);
    testrun(5071 == ctx.peer.port);
    testrun(0 == strcmp(ctx.peer.domain, "localhost"));
    testrun((0 == strcmp(ctx.peer.host, "127.0.0.1")) ||
            (0 == strcmp(ctx.peer.host, "::1")));
    testrun(0 == ctx.cancelled);

    // Invalid inputs rejected cleanly
    testrun(!ov_sip_transport_resolve_async(NULL, &uri, &ctx,
                                            cb_test_async_resolve, NULL));
    testrun(!ov_sip_transport_resolve_async(f.transport, NULL, &ctx,
                                            cb_test_async_resolve, NULL));
    testrun(!ov_sip_transport_resolve_async(f.transport, &uri, &ctx, NULL,
                                            NULL));

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

typedef struct {
    size_t called;
    size_t failed;
    size_t cancelled;
    ov_sip_peer peer;
} LookupCount;

static void cb_lookup_count(void *userdata, bool ok, const ov_sip_peer *peer) {

    LookupCount *c = userdata;
    c->called++;
    if (!ok)
        c->failed++;
    if (ok && peer)
        c->peer = *peer;
}

static void cb_lookup_cancel(void *userdata) {

    LookupCount *c = userdata;
    c->cancelled++;
}

/*----------------------------------------------------------------------------*/

static bool resolve_peer_name(ov_sip_transport *transport, const char *name,
                              LookupCount *count) {

    char string[OV_HOST_NAME_MAX + 32] = {0};
    snprintf(string, sizeof(string), "sip:bob@%s", name);

    ov_sip_uri uri = {0};
    if (!ov_sip_uri_parse_string(string, &uri))
        return false;

    return ov_sip_transport_resolve_async_peer(
        transport, &uri, count, cb_lookup_count, cb_lookup_cancel);
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_budget(void) {

    /* The names a peer chose (Contact, Record-Route) go to a resolver of
     * their own, IMPL_LOOKUP_PEER_MAX (32) at most, the names of the
     * application to another one, IMPL_PENDING_MAX (64) at most: a peer
     * whose names take long to look up neither takes the slots of the
     * application nor delays its lookups. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, true));
    fake_reset();
    fake.hold = true;

    testrun(32 == IMPL_LOOKUP_PEER_MAX);
    testrun(64 == IMPL_PENDING_MAX);

    ov_sip_uri uri = {0};
    testrun(ov_sip_uri_parse_string("sip:bob@peer.test:5070", &uri));

    LookupCount peer = {0};
    LookupCount app = {0};

    /* limit - 1, limit, limit + 1 for the names of peers (different ones:
     * lookups of one name wait for one result) */
    char name[64] = {0};
    for (size_t i = 0; i < IMPL_LOOKUP_PEER_MAX - 1; i++) {
        snprintf(name, sizeof(name), "p%zu.peer.test:5070", i);
        testrun(resolve_peer_name(f.transport, name, &peer));
    }

    testrun(IMPL_LOOKUP_PEER_MAX - 1 == f.transport->lookup.held_peer);
    testrun(resolve_peer_name(f.transport, "last.peer.test:5070", &peer));
    testrun(IMPL_LOOKUP_PEER_MAX == f.transport->lookup.held_peer);
    testrun(!ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));
    // a resolver gets one lookup at a time, the others wait
    testrun(1 == fake.count);
    testrun(0 == f.transport->lookup.held);

    // the application has all of its own: limit - 1, limit, limit + 1
    for (size_t i = 0; i < IMPL_PENDING_MAX - 1; i++)
        testrun(ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                               cb_lookup_count,
                                               cb_lookup_cancel));

    testrun(IMPL_PENDING_MAX - 1 == f.transport->lookup.held);
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                           cb_lookup_count, cb_lookup_cancel));
    testrun(IMPL_PENDING_MAX == f.transport->lookup.held);
    testrun(!ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                            cb_lookup_count, cb_lookup_cancel));
    testrun(!ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));
    testrun(2 == fake.count);
    testrun(IMPL_LOOKUP_PEER_MAX == f.transport->lookup.held_peer);
    testrun(0 == peer.called);
    testrun(0 == app.called);

    // two resolvers
    testrun(f.transport->resolver);
    testrun(f.transport->resolver_peer);
    testrun(f.transport->resolver != f.transport->resolver_peer);
    testrun(f.transport->resolver_peer == fake.lookup[0].resolver);
    testrun(f.transport->resolver == fake.lookup[1].resolver);

    /* an answer of a name of a peer frees a slot for a name of a peer, and
     * the resolver gets the next name of a peer */
    testrun(fake_answer(0, "127.0.0.1"));
    testrun(1 == peer.called);
    testrun(0 == peer.failed);
    testrun(5070 == peer.peer.port);
    testrun(0 == strcmp(peer.peer.host, "127.0.0.1"));
    testrun(0 == strcmp(peer.peer.domain, "p0.peer.test"));
    testrun(3 == fake.count);
    testrun(f.transport->resolver_peer == fake.lookup[2].resolver);
    testrun(0 == strcmp(fake.lookup[2].host, "p1.peer.test"));

    testrun(IMPL_LOOKUP_PEER_MAX - 1 == f.transport->lookup.held_peer);
    testrun(IMPL_PENDING_MAX == f.transport->lookup.held);
    testrun(!ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                            cb_lookup_count, cb_lookup_cancel));
    testrun(ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));
    testrun(!ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));

    // ... and an answer for the application one for the application
    testrun(fake_answer(1, NULL));
    testrun(1 == app.called);
    testrun(1 == app.failed);
    testrun(4 == fake.count);
    testrun(f.transport->resolver == fake.lookup[3].resolver);
    testrun(!ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                           cb_lookup_count, cb_lookup_cancel));
    testrun(IMPL_PENDING_MAX == f.transport->lookup.held);
    testrun(4 == fake.count);

    /* Freed: on_cancel for each lookup without answer, in this thread,
     * and no callback, for those the resolvers have and those which
     * wait. */

    size_t peer_called = peer.called;
    size_t app_called = app.called;

    fixture_clear(&f);

    testrun(peer_called == peer.called);
    testrun(app_called == app.called);
    testrun(IMPL_LOOKUP_PEER_MAX == peer.cancelled);
    testrun(IMPL_PENDING_MAX == app.cancelled);

    /* A resolver which refuses: the slot is not kept, the lookup which is
     * started is not taken; one which waited is answered as failed */

    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;
    f.transport->lookup.tick_usec = 5 * 1000;

    LookupCount first = {0};
    LookupCount waited = {0};
    LookupCount refused = {0};

    fake.refuse = true;
    testrun(!ov_sip_transport_resolve_async(f.transport, &uri, &refused,
                                            cb_lookup_count, cb_lookup_cancel));
    testrun(0 == f.transport->lookup.held);
    fake.refuse = false;

    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &first,
                                           cb_lookup_count, cb_lookup_cancel));
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &waited,
                                           cb_lookup_count, cb_lookup_cancel));
    testrun(2 == f.transport->lookup.held);
    testrun(1 == fake.count);

    fake.refuse = true;
    testrun(fake_answer(0, "127.0.0.1"));
    testrun(1 == first.called);
    testrun(0 == f.transport->lookup.held);
    testrun(!f.transport->lookup.busy);
    testrun(0 == waited.called);

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == waited.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(1 == waited.called);
    testrun(1 == waited.failed);
    testrun(0 == refused.called + refused.cancelled);
    fake.refuse = false;

    fixture_clear(&f);
    testrun(0 == waited.cancelled);

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_peer_no_delay(void) {

    /* A worker does one lookup after the other. With one resolver for
     * all, 32 names of a peer which take long were in front of the name
     * of the application: it waited for all of them (each up to the
     * deadline of 10 s). Each resolver has its own workers now.
     *
     * The resolvers are replaced by the fake (ov_socket_async has no seam
     * for getaddrinfo, a real worker cannot be held): what is shown here is
     * that the names go to two different resolvers, each of which the
     * transport creates with workers of its own (resolver_get). Workers
     * which are stuck are shown by test_impl_lookup_free_stall, slow names
     * of peers by test_impl_lookup_peer_hostile. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;

    ov_sip_uri uri = {0};

    LookupCount peer = {0};
    LookupCount app = {0};

    char name[64] = {0};
    for (size_t i = 0; i < IMPL_LOOKUP_PEER_MAX; i++) {
        snprintf(name, sizeof(name), "s%zu.slow.peer.test", i);
        testrun(resolve_peer_name(f.transport, name, &peer));
    }

    testrun(ov_sip_uri_parse_string("sip:registrar.test", &uri));
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                           cb_lookup_count, cb_lookup_cancel));
    // one at a time each: the first name of the peer, the application
    testrun(2 == fake.count);

    // the worker of the application is done with its next lookup
    ov_socket_async *app_resolver = fake.lookup[1].resolver;
    testrun(1 == fake_answer_next(app_resolver, "127.0.0.1"));
    testrun(1 == app.called);
    testrun(0 == app.failed);
    testrun(0 == peer.called);

    // the names of the peer are still in the work of the other one
    ov_socket_async *peer_resolver = fake.lookup[0].resolver;
    testrun(peer_resolver != app_resolver);
    testrun(0 == fake_answer_next(peer_resolver, NULL));
    testrun(1 == peer.called);
    testrun(FAKE_MAX == fake_answer_next(app_resolver, NULL));

    // ... it gets the next one of them
    testrun(3 == fake.count);
    testrun(2 == fake_answer_next(peer_resolver, NULL));
    testrun(2 == peer.called);

    fixture_clear(&f);
    testrun(IMPL_LOOKUP_PEER_MAX - 2 == peer.cancelled);
    testrun(0 == app.cancelled);

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_response_counted(void) {

    /* The sent-by of a response which is a name was handed to the
     * resolver beside the count and without deadline: it took slots of
     * the application unseen. It is a lookup of the application now. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;

    f.transport->lookup.timeout_usec = 30 * 1000;
    f.transport->lookup.tick_usec = 5 * 1000;

    uint16_t port = 0;
    int raw = raw_udp(&port);
    testrun(raw >= 0);

    ov_sip_peer source = {.transport = OV_SIP_TRANSPORT_UDP,
                          .host = "127.0.0.1",
                          .port = port};

    char via[256] = {0};
    char string[2048] = {0};
    snprintf(via, sizeof(via), "SIP/2.0/UDP sent-by.test:%u;branch=z9hG4bK1",
             port);
    make_response(string, sizeof(string), via, "counted");
    ov_sip_message *msg = parse(string);
    testrun(msg);

    ov_sip_uri uri = {0};
    testrun(ov_sip_uri_parse_string("sip:registrar.test", &uri));
    LookupCount app = {0};

    // the response first (the resolver gets it), limit - 1 lookups wait
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    testrun(1 == f.transport->lookup.held);
    testrun(1 == fake.count);
    testrun(0 == strcmp(fake.lookup[0].host, "sent-by.test"));

    for (size_t i = 0; i < IMPL_PENDING_MAX - 1; i++)
        testrun(ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                               cb_lookup_count,
                                               cb_lookup_cancel));

    testrun(IMPL_PENDING_MAX == f.transport->lookup.held);

    // limit + 1: neither a response nor a lookup
    testrun(!ov_sip_transport_send_response(f.transport, msg, &source));
    testrun(!ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                            cb_lookup_count, cb_lookup_cancel));
    testrun(1 == fake.count);

    /* the deadline: all are given up, the slot of the one the resolver
     * has stays taken, those which waited are never handed on */
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (app.called < IMPL_PENDING_MAX - 1) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(IMPL_PENDING_MAX - 1 == app.called);
    testrun(IMPL_PENDING_MAX - 1 == app.failed);
    testrun(1 == f.transport->lookup.held);
    testrun(1 == fake.count);

    // a late answer for the response: it was given up, nothing is sent
    testrun(fake_answer(0, "127.0.0.1"));
    testrun(0 == f.transport->lookup.held);
    run_slices(f.loop, 10);
    testrun(raw_empty(raw));
    testrun(1 == fake.count);

    // in time: sent
    testrun(ov_sip_transport_send_response(f.transport, msg, &source));
    testrun(2 == fake.count);
    testrun(fake_answer(1, "127.0.0.1"));
    testrun(0 == f.transport->lookup.held);

    char buffer[4096] = {0};
    ssize_t bytes = raw_recv(f.loop, raw, buffer, sizeof(buffer));
    testrun(bytes == (ssize_t)strlen(string));

    msg = ov_sip_message_free(msg);
    close(raw);
    fixture_clear(&f);
    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_resolver_not_freed(void) {

    /* A resolver whose worker cannot be stopped is not freed, and it may
     * still hand back a lookup in its worker. The transport was freed
     * anyway, with its lock: the worker used freed memory. The transport
     * is kept (leaked) then. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;

    ov_sip_uri uri = {0};
    testrun(ov_sip_uri_parse_string("sip:bob@stuck.test", &uri));

    LookupCount app = {0};
    LookupCount answered = {0};
    LookupCount peer = {0};
    LookupCount waiting = {0};

    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &answered,
                                           cb_lookup_count, cb_lookup_cancel));
    testrun(fake_answer(0, "127.0.0.1"));
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &app,
                                           cb_lookup_count, cb_lookup_cancel));

    // both resolvers stuck: a name of a peer, another one waits
    testrun(ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));
    testrun(ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &waiting, cb_lookup_count, cb_lookup_cancel));
    testrun(3 == fake.count);

    ov_sip_transport *transport = f.transport;
    ov_socket_async *resolver = transport->resolver;
    ov_socket_async *resolver_peer = transport->resolver_peer;
    testrun(resolver);
    testrun(resolver_peer);
    testrun(resolver == fake.lookup[1].resolver);
    testrun(resolver_peer == fake.lookup[2].resolver);

    // the resolvers use the loop: they are freed before the loop below
    fake.keep = true;
    f.transport = ov_sip_transport_free(f.transport);
    fake.keep = false;
    testrun(NULL == f.transport);

    // the requesters are told, in this thread
    testrun(1 == app.cancelled);
    testrun(0 == app.called);
    testrun(1 == answered.called);
    testrun(0 == answered.cancelled);
    testrun(1 == peer.cancelled);
    testrun(0 == peer.called);
    testrun(1 == waiting.cancelled);
    testrun(0 == waiting.called);

    // the workers give their lookups back afterwards: no use after free
    testrun(transport->resolver == resolver);
    testrun(transport->resolver_peer == resolver_peer);
    testrun(fake_discard(1));
    testrun(fake_discard(2));
    testrun(1 == app.cancelled);
    testrun(0 == app.called);
    testrun(1 == peer.cancelled);
    testrun(0 == peer.called);

    // what the test kept is freed by the test
    testrun(NULL == ov_socket_async_free(resolver));
    testrun(NULL == ov_socket_async_free(resolver_peer));
    pthread_mutex_destroy(&transport->lookup.lock);
    free(transport);
    fixture_clear(&f);

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_timeout(void) {

    /* A lookup which takes too long is answered as failed (the worker of
     * the resolver may be stuck within getaddrinfo), and one which the
     * resolver discards is answered as failed too: before, its requester
     * only got on_cancel (in the worker thread), a call waited in
     * CALL_CALLING for ever. Each requester gets exactly one answer. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;

    f.transport->lookup.timeout_usec = 30 * 1000;
    f.transport->lookup.tick_usec = 5 * 1000;

    ov_sip_uri uri = {0};
    testrun(ov_sip_uri_parse_string("sip:bob@slow.test", &uri));

    LookupCount slow = {0};
    LookupCount discarded = {0};
    LookupCount fast = {0};

    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &slow,
                                           cb_lookup_count, cb_lookup_cancel));
    testrun(ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &discarded, cb_lookup_count, cb_lookup_cancel));
    testrun(ov_sip_transport_resolve_async_peer(
        f.transport, &uri, &fast, cb_lookup_count, cb_lookup_cancel));
    // fast waits for discarded
    testrun(2 == fake.count);

    // never within the call
    testrun(0 == slow.called + discarded.called + fast.called);

    // discarded: told as failed in the loop, with the callback
    testrun(fake_discard(1));
    testrun(0 == discarded.called);
    testrun(0 == discarded.cancelled);
    // returned by the resolver: its slot is free
    testrun(1 == f.transport->lookup.held_peer);
    testrun(!f.transport->lookup.busy_peer);

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == discarded.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(1 == discarded.called);
    testrun(1 == discarded.failed);
    testrun(0 == discarded.cancelled);
    testrun(1 == f.transport->lookup.held_peer);
    testrun(1 == f.transport->lookup.held);

    // the resolver is free: the tick handed fast on
    testrun(3 == fake.count);
    testrun(f.transport->lookup.busy_peer);

    // answered in time
    testrun(fake_answer(2, "127.0.0.1"));
    testrun(1 == fast.called);
    testrun(0 == fast.failed);
    testrun(0 == f.transport->lookup.held_peer);
    testrun(1 == f.transport->lookup.held);

    // too long: failed, but the slot stays taken until it is returned
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == slow.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(1 == slow.called);
    testrun(1 == slow.failed);
    testrun(1 == f.transport->lookup.held);

    // the late answer is not told again
    testrun(fake_answer(0, "127.0.0.1"));
    testrun(1 == slow.called);
    testrun(0 == f.transport->lookup.held);
    testrun(NULL == f.transport->lookup.list);

    run_slices(f.loop, 20);
    testrun(1 == slow.called);
    testrun(1 == discarded.called);
    testrun(1 == fast.called);
    testrun(0 == slow.cancelled + discarded.cancelled + fast.cancelled);

    // nothing waits: no tick
    testrun(OV_TIMER_INVALID == f.transport->lookup.timer);

    /* A timed out one which the resolver still has when the transport is
     * freed: no on_cancel (it was answered) */

    LookupCount stuck = {0};
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &stuck,
                                           cb_lookup_count, cb_lookup_cancel));
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == stuck.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);
    testrun(1 == stuck.called);

    LookupCount waiting = {0};
    testrun(ov_sip_transport_resolve_async(f.transport, &uri, &waiting,
                                           cb_lookup_count, cb_lookup_cancel));

    fixture_clear(&f);

    testrun(1 == stuck.called);
    testrun(0 == stuck.cancelled);
    testrun(0 == waiting.called);
    testrun(1 == waiting.cancelled);

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_peer_hostile(void) {

    /* The resolver of peers did one lookup after the other: a name whose
     * name server does not answer (chosen by a hostile peer) held all
     * other names of peers, which failed at the deadline. A lookup which
     * runs long steps aside now (another worker gets the next one), a name
     * which is being resolved is not handed on again, and one which failed
     * that way fails at once for a while. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;

    testrun(4 == IMPL_LOOKUP_PEER_WORKERS);
    testrun(2ULL * 1000 * 1000 == f.transport->lookup.slow_usec);

    f.transport->lookup.timeout_usec = 300 * 1000;
    f.transport->lookup.tick_usec = 5 * 1000;
    f.transport->lookup.slow_usec = 20 * 1000;

    LookupCount evil = {0};
    LookupCount evil_again = {0};
    LookupCount a = {0};
    LookupCount b = {0};

    testrun(resolve_peer_name(f.transport, "evil.test", &evil));
    testrun(resolve_peer_name(f.transport, "evil.test", &evil_again));
    testrun(resolve_peer_name(f.transport, "a.test", &a));
    testrun(resolve_peer_name(f.transport, "b.test", &b));

    // a lookup which is not slow (yet) is not overtaken
    testrun(1 == fake.count);
    testrun(0 == strcmp(fake.lookup[0].host, "evil.test"));

    // evil.test runs long: the next name goes to another worker
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (fake.count < 2) && (0 == a.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(2 == fake.count);
    testrun(0 == strcmp(fake.lookup[1].host, "a.test"));
    testrun(0 == a.called + b.called + evil.called + evil_again.called);

    testrun(fake_answer(1, "127.0.0.1"));
    testrun(1 == a.called);
    testrun(0 == a.failed);
    testrun(0 == strcmp(a.peer.domain, "a.test"));

    // the worker of a.test is free again, evil.test is still slow
    testrun(3 == fake.count);
    testrun(0 == strcmp(fake.lookup[2].host, "b.test"));
    testrun(fake_answer(2, "127.0.0.2"));
    testrun(1 == b.called);
    testrun(0 == b.failed);
    testrun(0 == evil.called + evil_again.called);

    // the deadline: both lookups of evil.test fail, the second one was
    // never handed on
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         ((0 == evil.called) || (0 == evil_again.called)) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(1 == evil.called);
    testrun(1 == evil.failed);
    testrun(1 == evil_again.called);
    testrun(1 == evil_again.failed);
    testrun(3 == fake.count);

    // repeated: failed from the negative cache, never within the call
    LookupCount repeated = {0};
    testrun(resolve_peer_name(f.transport, "EVIL.test", &repeated));
    testrun(0 == repeated.called);

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == repeated.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(1 == repeated.called);
    testrun(1 == repeated.failed);
    testrun(3 == fake.count);

    // other names are not in the cache
    LookupCount c = {0};
    testrun(resolve_peer_name(f.transport, "c.test", &c));
    testrun(4 == fake.count);
    testrun(fake_answer(3, "127.0.0.3"));
    testrun(1 == c.called);
    testrun(0 == c.failed);

    // the cache forgets: evil.test is handed on again
    fake_clock_usec += IMPL_LOOKUP_NEGATIVE_USEC - 1;
    LookupCount cached = {0};
    testrun(resolve_peer_name(f.transport, "evil.test", &cached));
    testrun(4 == fake.count);
    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (0 == cached.called) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);
    testrun(1 == cached.failed);

    // ... and a worker still has the first lookup: the new one waits for it
    fake_clock_usec += 1;
    LookupCount later = {0};
    testrun(resolve_peer_name(f.transport, "evil.test", &later));
    testrun(4 == fake.count);
    testrun(0 == later.called);

    // the late answer of the first lookup is not told again
    testrun(fake_answer(0, "127.0.0.1"));
    testrun(1 == evil.called);
    testrun(1 == evil_again.called);
    testrun(1 == later.called);
    testrun(0 == later.failed);
    testrun(0 == strcmp(later.peer.host, "127.0.0.1"));
    testrun(0 == f.transport->lookup.held_peer);
    testrun(0 == f.transport->lookup.busy_peer);

    /* Lookups of one name at the same time: the worker gets it once, each
     * requester gets the result with its own port */

    LookupCount first = {0};
    LookupCount second = {0};
    testrun(resolve_peer_name(f.transport, "same.test:5070", &first));
    testrun(resolve_peer_name(f.transport, "same.test:5080", &second));
    testrun(5 == fake.count);
    testrun(2 == f.transport->lookup.held_peer);

    testrun(fake_answer(4, "127.0.0.5"));
    testrun(1 == first.called);
    testrun(1 == second.called);
    testrun(0 == first.failed + second.failed);
    testrun(5070 == first.peer.port);
    testrun(5080 == second.peer.port);
    testrun(0 == strcmp(second.peer.host, "127.0.0.5"));
    testrun(0 == strcmp(second.peer.domain, "same.test"));
    testrun(0 == f.transport->lookup.held_peer);
    testrun(5 == fake.count);

    /* All workers stuck in slow names: no more is handed on, the next one
     * goes as soon as one of them is done */

    LookupCount stuck = {0};
    LookupCount waits = {0};
    testrun(resolve_peer_name(f.transport, "s1.test", &stuck));
    testrun(resolve_peer_name(f.transport, "s2.test", &stuck));
    testrun(resolve_peer_name(f.transport, "s3.test", &stuck));
    testrun(resolve_peer_name(f.transport, "s4.test", &stuck));
    testrun(resolve_peer_name(f.transport, "next.test", &waits));

    for (uint64_t start_ = ov_time_get_current_time_usecs();
         (fake.count < 9) &&
         (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
        ov_event_loop_run(f.loop, TEST_SLICE_USEC);

    testrun(9 == fake.count);
    testrun(IMPL_LOOKUP_PEER_WORKERS == f.transport->lookup.busy_peer);
    testrun(0 == stuck.called + waits.called);

    // as long as all of them are stuck (ticks pass), next.test waits
    run_slices(f.loop, 10);
    testrun(9 == fake.count);
    testrun(0 == waits.called);

    testrun(fake_answer(5, NULL));
    testrun(10 == fake.count);
    testrun(0 == strcmp(fake.lookup[9].host, "next.test"));
    testrun(fake_answer(9, "127.0.0.10"));
    testrun(1 == waits.called);
    testrun(0 == waits.failed);

    fixture_clear(&f);
    testrun(0 == evil.cancelled + a.cancelled + b.cancelled + later.cancelled);
    testrun(3 == stuck.cancelled);

    fake_reset();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_lookup_free_stall(void) {

    /* Freeing a resolver waits for the lookup its worker is doing. Both
     * resolvers had all of their lookups: while the loop waited for the
     * worker of the application, the one of peers was done with its
     * lookup and started the next one, the loop waited for that one too
     * (two stalls, with more lookups of peers in the queue no more). Each
     * worker has one lookup at most now: while the loop waits for the
     * first worker, the other one gets done with its only lookup.
     *
     * Counted, not timed: no worker is given (or starts) a second lookup
     * which the loop would have to wait for. */

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));
    fake_reset();
    fake.hold = true;
    fake.stall_usec = 50 * 1000;

    ov_sip_uri uri = {0};
    testrun(ov_sip_uri_parse_string("sip:bob@stuck.test", &uri));

    LookupCount peer = {0};
    LookupCount app = {0};

    for (size_t i = 0; i < 3; i++) {
        testrun(ov_sip_transport_resolve_async_peer(
            f.transport, &uri, &peer, cb_lookup_count, cb_lookup_cancel));
        testrun(ov_sip_transport_resolve_async(
            f.transport, &uri, &app, cb_lookup_count, cb_lookup_cancel));
    }

    fixture_clear(&f);

    testrun(3 == peer.cancelled);
    testrun(3 == app.cancelled);
    testrun(0 == peer.called + app.called);

    // one lookup each: one stall, not two
    testrun(1 == fake.worker_jobs_max);
    testrun(1 >= fake.worker_started_max);

    fake_reset();
    return testrun_log_success();
}

/* The class a socket of IPv4 marks with, -1 on error */
static int tos_of(int socket) {

    int value = 0;
    socklen_t len = sizeof(value);

    if (0 != getsockopt(socket, IPPROTO_IP, IP_TOS, &value, &len))
        return -1;

    return value >> 2;
}

/*----------------------------------------------------------------------------*/

int test_impl_dscp(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, false, false));

    // more than 63 is refused
    ov_sip_transport_config config = fixture_config(&f, true, true);
    config.dscp = 64;
    testrun(!ov_sip_transport_create(config));

    // without: nothing marked
    config.dscp = 0;
    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);
    testrun(0 == tos_of(f.transport->udp.socket));
    testrun(0 == tos_of(f.transport->tcp.socket));
    f.transport = ov_sip_transport_free(f.transport);

    config.dscp = 40;
    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    // the UDP socket and the TCP listener
    testrun(40 == tos_of(f.transport->udp.socket));
    testrun(40 == tos_of(f.transport->tcp.socket));

    // a connection which is opened
    uint16_t listen_port = 0;
    int listener = raw_tcp_listen(&listen_port);
    testrun(listener >= 0);

    char via[512] = {0};
    char one[2048] = {0};
    char buffer[4096] = {0};

    snprintf(via, sizeof(via), "SIP/2.0/TCP 127.0.0.1:%u;branch=z9hG4bK1",
             local_port(&f, OV_SIP_TRANSPORT_TCP));
    size_t len = make_options(one, sizeof(one), via, "one");
    ov_sip_message *msg = parse(one);
    testrun(msg);

    ov_sip_peer peer = {.transport = OV_SIP_TRANSPORT_TCP,
                        .host = "127.0.0.1",
                        .port = listen_port};

    testrun(ov_sip_transport_send(f.transport, msg, &peer));
    int raw = raw_tcp_accept(f.loop, listener);
    testrun(raw >= 0);
    testrun(raw_recv_exact(f.loop, raw, buffer, sizeof(buffer), len));

    testrun(f.transport->streams);
    testrun(40 == tos_of(f.transport->streams->socket));
    msg = ov_sip_message_free(msg);
    close(raw);
    close(listener);

    // a connection which is accepted
    f.transport = ov_sip_transport_free(f.transport);
    f.transport = ov_sip_transport_create(config);
    testrun(f.transport);

    raw = raw_tcp_connect(local_port(&f, OV_SIP_TRANSPORT_TCP), NULL);
    testrun(raw >= 0);
    testrun(raw_write(raw, one, len));
    testrun(wait_messages(&f, 1));

    testrun(f.transport->streams);
    testrun(40 == tos_of(f.transport->streams->socket));
    close(raw);

    fixture_clear(&f);
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_impl_reject_limit(void) {

    struct fixture f = {0};
    testrun(fixture_init(&f, true, false));

    uint16_t port = local_port(&f, OV_SIP_TRANSPORT_UDP);

    uint16_t raw_port = 0;
    int raw = raw_udp(&raw_port);
    testrun(raw >= 0);

    char sent[2048] = {0};
    char buffer[4096] = {0};

    size_t len = make_request(sent, sizeof(sent), "OPTIONS", "Via",
                              "SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK1", "bad",
                              "INVITE");

    // IMPL_REJECT_MAX answers within the window
    for (size_t i = 0; i < IMPL_REJECT_MAX; i++) {
        testrun(raw_udp_send(raw, port, sent, len));
        testrun(0 < raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1));
    }

    // then none (a valid request after it still arrives, and first)
    testrun(raw_udp_send(raw, port, sent, len));

    char good[2048] = {0};
    char via[256] = {0};
    snprintf(via, sizeof(via), "SIP/2.0/UDP 127.0.0.1:%u", raw_port);
    size_t good_len = make_options(good, sizeof(good), via, "good");
    testrun(raw_udp_send(raw, port, good, good_len));
    testrun(wait_messages(&f, 1));
    testrun(raw_empty(raw));

    // the next window
    fake_clock_usec += IMPL_REJECT_WINDOW_USEC;
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(0 < raw_recv(f.loop, raw, buffer, sizeof(buffer) - 1));

    // a source which finds no slot gets no answer
    for (size_t i = 0; i < IMPL_REJECT_SOURCES; i++) {
        snprintf(f.transport->reject[i].host, OV_HOST_NAME_MAX, "192.0.2.%zu",
                 i + 1);
        f.transport->reject[i].since_usec = fake_clock_usec;
        f.transport->reject[i].count = 1;
    }

    testrun(!reject_allowed(f.transport, "198.51.100.1"));
    testrun(raw_udp_send(raw, port, sent, len));
    testrun(raw_udp_send(raw, port, good, good_len));
    testrun(wait_messages(&f, 2));
    testrun(raw_empty(raw));

    // free again after the window
    fake_clock_usec += IMPL_REJECT_WINDOW_USEC;
    testrun(reject_allowed(f.transport, "198.51.100.1"));

    close(raw);
    fixture_clear(&f);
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

/* The loop has no timer for a while: for the next ones asked for (refuse), or
 * for none at all (none) */
static struct {

    uint32_t (*set)(ov_event_loop *, uint64_t, void *,
                    bool (*)(uint32_t, void *));
    bool none;
    size_t refuse;
    size_t refused;

} gate;

static uint32_t gate_set(ov_event_loop *l, uint64_t usec, void *data,
                         bool (*callback)(uint32_t, void *)) {

    if (gate.none || (0 < gate.refuse)) {

        if (0 < gate.refuse)
            gate.refuse--;
        gate.refused++;
        return OV_TIMER_INVALID;
    }

    return gate.set(l, usec, data, callback);
}

static void gate_open(ov_event_loop *l) {

    memset(&gate, 0, sizeof(gate));
    gate.set = l->timer.set;
    l->timer.set = gate_set;
}

static void gate_close(ov_event_loop *l) { l->timer.set = gate.set; }

/*----------------------------------------------------------------------------*/

static int check_lookup_without_timer(void) {

    // 0: the spare timer stands in, 1: there is none until some event
    for (int round = 0; round < 2; round++) {

        struct fixture f = {0};
        testrun(fixture_init(&f, true, false));
        fake_reset();
        fake.hold = true;

        f.transport->lookup.timeout_usec = 30 * 1000;
        f.transport->lookup.tick_usec = 5 * 1000;

        ov_sip_uri uri = {0};
        testrun(ov_sip_uri_parse_string("sip:registrar.test", &uri));
        LookupCount app = {0};

        gate_open(f.loop);
        gate.refuse = 1;
        gate.none = (1 == round);

        testrun(ov_sip_transport_resolve_async(
            f.transport, &uri, &app, cb_lookup_count, cb_lookup_cancel));
        testrun(0 < gate.refused);

        if (1 == round) {

            run_slices(f.loop, 20);
            testrun(0 == app.called);

            gate.none = false;
            enter(f.transport);
            leave(f.transport);
        }

        for (uint64_t start_ = ov_time_get_current_time_usecs();
             (0 == app.called) &&
             (ov_time_get_current_time_usecs() - start_ < WAIT_USEC);)
            ov_event_loop_run(f.loop, TEST_SLICE_USEC);

        testrun(1 == app.called);
        testrun(1 == app.failed);

        gate_close(f.loop);
        fixture_clear(&f);
        fake_reset();
    }

    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int all_tests(void) {

    testrun_init();

    testrun_test(certificate_init);

    testrun_test(test_ov_sip_transport_cast);
    testrun_test(test_ov_sip_transport_create);
    testrun_test(test_ov_sip_transport_type);
    testrun_test(test_ov_sip_transport_sent_by);
    testrun_test(test_ov_sip_transport_resolve);
    testrun_test(test_ov_sip_transport_resolve_async);

    testrun_test(test_udp_receive_request);
    testrun_test(test_udp_receive_request_ipv6);
    testrun_test(test_udp_receive_invalid);
    testrun_test(test_udp_receive_response);
    testrun_test(test_udp_send);

    testrun_test(test_tcp_receive);
    testrun_test(test_tcp_default_stream_limit);
    testrun_test(test_tcp_send);
    testrun_test(test_tcp_connect_failure);

    testrun_test(test_free);
    testrun_test(test_tls);

    testrun_test(test_impl_addresses);
    testrun_test(test_impl_local);
    testrun_test(test_impl_streams);
    testrun_test(test_impl_udp_send);
    testrun_test(test_impl_io_socket_config);
    testrun_test(test_impl_request_set_received);
    testrun_test(test_impl_via_is_own);
    testrun_test(test_impl_process_message);
    testrun_test(test_impl_cb_udp);
    testrun_test(test_impl_stream_input);
    testrun_test(test_impl_connected_background);
    testrun_test(test_impl_stream_send);
    testrun_test(test_impl_stream_of_other_transport);
    testrun_test(test_impl_freed_within_callback);
    testrun_test(test_impl_resolve_and_send_checks);
    testrun_test(test_impl_send_response_routing);
    testrun_test(test_impl_tls_ca_path);
    testrun_test(test_impl_lookup_budget);
    testrun_test(test_impl_lookup_peer_no_delay);
    testrun_test(test_impl_lookup_response_counted);
    testrun_test(test_impl_lookup_resolver_not_freed);
    testrun_test(test_impl_lookup_timeout);
    testrun_test(check_lookup_without_timer);
    testrun_test(test_impl_lookup_peer_hostile);
    testrun_test(test_impl_lookup_free_stall);
    testrun_test(test_impl_dscp);
    testrun_test(test_impl_reject_limit);

    testrun_test(certificate_deinit);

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
