/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_io.c
        @author         Markus Töpfer

        @date           2024-12-20


        ------------------------------------------------------------------------
*/
#include "../include/ov_io.h"
#include "../include/ov_domain.h"
#include "../include/ov_mimetype.h"

#include <ov_base/ov_dict.h>
#include <ov_base/ov_list.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_thread_loop.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_uri.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_json_io_buffer.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_utf8.h>

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <openssl/conf.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

#define OV_IO_MAGIC_BYTES 0xf1f0

/* The whole content of a TLS record (2^14 bytes): with less the rest of a record
 * stayed within OpenSSL, where the event loop does not see it, until the peer
 * sent something else. */
#define OV_SSL_MAX_BUFFER 16384
#define OV_SSL_ERROR_STRING_BUFFER_SIZE 200

#define IMPL_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES (16 * 1024 * 1024)
#define IMPL_DEFAULT_MAX_SEND_QUEUE_BYTES (16 * 1024 * 1024)

// output waiting for the peer, with more of it no ping is answered
#define IMPL_MAX_OUT_BYTES_FOR_PONG (64 * 1024)

// a peer which is gone without a close is noticed after about 40 seconds
#define IMPL_KEEPALIVE_IDLE_SEC 20
#define IMPL_KEEPALIVE_INTERVAL_SEC 5
#define IMPL_KEEPALIVE_COUNT 4

// status codes of a websocket close, RFC 6455 7.4.1
#define IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR 1002
#define IMPL_WEBSOCKET_CLOSE_NO_STATUS 1005 // never sent
#define IMPL_WEBSOCKET_CLOSE_INVALID_DATA 1007
#define IMPL_WEBSOCKET_CLOSE_TOO_BIG 1009

/*----------------------------------------------------------------------------*/

typedef enum ConnectionType {

    OV_IO_LISTENER,
    OV_IO_CONNECTION,
    OV_IO_CLIENT_CONNECTION,
    OV_IO_WEB_CONNECTION,
    OV_IO_WEBSOCKET_CONNECTION

} ConnectionType;

/*----------------------------------------------------------------------------*/

typedef struct Connection {

    ov_io *io;
    ConnectionType type;

    ov_thread_lock lock;

    uint64_t created_usec;
    uint64_t last_update_usec;

    /* Set for each connection: a socket is reused as soon as it is closed, with
     * the id it is known if a connection is still the same one. */
    uint64_t id;

    // closed as soon as all the output is sent, input is ignored
    bool closing;
    uint64_t closing_usec;

    int socket;
    int listener;

    char domain[PATH_MAX];
    char uri[PATH_MAX];

    ov_io_socket_config config;
    ov_io_https_config https;

    struct {

        bool handshaked;
        SSL_CTX *ctx;
        SSL *ssl;

    } tls;

    struct {

        bool (*callback)(int, uint8_t, void *);

        struct {

            ov_buffer *buffer;
            ov_list *queue;
            size_t bytes; // of buffer and queue

        } out;

        struct {

            ov_buffer *buffer;

        } in;

    } io_data;

    struct {

        ov_buffer *fragments; // content of the message not complete yet
        ov_websocket_opcode opcode;
        ov_websocket_fragmentation_state last;

        // bytes delivered since the last JSON value
        uint64_t open_json;

    } websocket;

    uint32_t timer_id;

} Connection;

/*----------------------------------------------------------------------------*/

typedef struct Callback {

    void *userdata;
    void (*callback)(void *userdata, int socket, ov_json_value *msg);

} Callback;

/*----------------------------------------------------------------------------*/

struct ov_io {

    uint16_t magic_bytes;
    ov_io_config config;

    ov_thread_loop *tloop;

    struct {

        ssize_t default_domain;
        size_t size;
        ov_domain *array;

    } domain;

    struct {

        bool websocket;
        bool ssl;

    } debug;

    struct {

        uint32_t reconnects;
        uint32_t timeouts;

    } timer;

    struct {

        ov_thread_lock lock;
        ov_list *list;

    } reconnects;

    ov_thread_lock lock;
    ov_dict *connections;
    uint64_t last_id;

    ov_json_io_buffer *json_io_buffer;
};

/*----------------------------------------------------------------------------*/

static void *connection_free(void *self) {

    if (!self)
        return NULL;
    Connection *conn = (Connection *)self;
    const int socket = conn->socket;

    ov_thread_lock_clear(&conn->lock);

    if (conn->timer_id != OV_TIMER_INVALID) {

        ov_event_loop_timer_unset(conn->io->config.loop, conn->timer_id, NULL);
    }

    if (conn->https.callbacks.close) {

        conn->https.callbacks.close(conn->https.callbacks.userdata,
                                     conn->socket);
    }

    if (conn->config.callbacks.close) {

        conn->config.callbacks.close(conn->config.callbacks.userdata,
                                     conn->socket);
    }

    if (conn->tls.ssl) {
        SSL_shutdown(conn->tls.ssl);
        SSL_free(conn->tls.ssl);
        conn->tls.ssl = NULL;
    }

    if (conn->tls.ctx) {
        SSL_CTX_free(conn->tls.ctx);
        conn->tls.ctx = NULL;
    }

    if (-1 != conn->socket) {

        OV_ASSERT(conn->io);

        ov_event_loop_unset(conn->io->config.loop, conn->socket, NULL);

        close(conn->socket);
        conn->socket = -1;
    }

    if (conn->config.auto_reconnect) {

        if (ov_thread_lock_try_lock(&conn->io->reconnects.lock)) {

            ov_io_socket_config *conf = calloc(1, sizeof(ov_io_socket_config));

            *conf = conn->config;
            if (!ov_list_queue_push(conn->io->reconnects.list, conf)) {
    
                conf = ov_data_pointer_free(conf);
                ov_log_error("failed to enable auto reconnect");
            }

            ov_thread_lock_unlock(&conn->io->reconnects.lock);

        }
    }

    conn->io_data.in.buffer = ov_buffer_free(conn->io_data.in.buffer);
    conn->io_data.out.buffer = ov_buffer_free(conn->io_data.out.buffer);
    conn->io_data.out.queue = ov_list_free(conn->io_data.out.queue);
    conn->websocket.fragments = ov_buffer_free(conn->websocket.fragments);

    /* The start of a JSON value the peer did not complete was set in front of
     * the first message of the next connection with the same socket. */
    if (conn->io && (0 < socket))
        ov_json_io_buffer_drop(conn->io->json_io_buffer, socket);

    conn = ov_data_pointer_free(conn);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static Connection *connection_create(ov_io *self, int socket, 
    bool (*callback)(int socket, uint8_t events, void *userdata)){

    OV_ASSERT(self);
    OV_ASSERT(callback);

    Connection *conn = calloc(1, sizeof(Connection));
    if (!conn)
        goto error;

    if (!ov_thread_lock_init(&conn->lock, 
        self->config.limits.threadlock_timeout_usec)){
        conn = ov_data_pointer_free(conn);
        goto error;
    }

    if (!ov_dict_set(self->connections, (void *)(intptr_t)socket, conn, NULL)) {
        conn = connection_free(conn);
        goto error;
    }

    self->last_id++;

    conn->id = self->last_id;
    conn->socket = socket;
    conn->io = self;
    conn->created_usec = ov_time_get_current_time_usecs();
    conn->last_update_usec = ov_time_get_current_time_usecs();
    conn->io_data.callback = callback;
    conn->io_data.out.queue = ov_list_create((ov_list_config){
        .item.free = ov_buffer_free});

    return conn;
error:
    return NULL;

}

/*----------------------------------------------------------------------------*/

static Connection *connection_get(ov_io *self, int socket, uint64_t id) {

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn || (conn->id != id))
        return NULL;

    return conn;
}

/*----------------------------------------------------------------------------*/

/* Close when the output is sent. Nothing is sent or received behind this call. */
static void connection_close_after_send(Connection *conn) {

    if (conn->closing)
        return;

    conn->closing = true;
    conn->closing_usec = ov_time_get_current_time_usecs();
}

/*----------------------------------------------------------------------------*/

typedef struct ThreadMsg {

    ov_thread_message public;
    ov_list *list;

} ThreadMsg;

/*----------------------------------------------------------------------------*/

static ov_thread_message *thread_message_free(ov_thread_message *msg){

    if (!msg) goto error;
    if (msg->type != 123) goto error;

    ThreadMsg *in = (ThreadMsg*)msg;
    in->list = ov_list_free(in->list);

    in = ov_data_pointer_free(in);
    return NULL;

error:
    return msg;
}

/*----------------------------------------------------------------------------*/

static ov_thread_message *thread_message_reconnect(ov_io *self) {

    struct ThreadMsg *msg = calloc(1, sizeof(struct ThreadMsg));
    if (!msg) goto error;

    if (!ov_thread_lock_try_lock(&self->reconnects.lock)) goto error;

    msg->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    msg->public.type = 123;
    msg->list = self->reconnects.list;
    msg->public.free = thread_message_free;

    self->reconnects.list = ov_list_create(
        (ov_list_config){.item.free = ov_data_pointer_free});

    ov_thread_lock_unlock(&self->reconnects.lock);

    return (ov_thread_message*) msg;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static int tls_client_hello_callback(SSL *ssl, int *al, void *arg) {

    /* This function provides SNI for multiple secure domains.
     *
     * It will use the hostname provided by the SSL client hello.
     * If no hostname was used by the client, some fallback is implemented,
     * to use the standard domain of the instance.
     * If no hostname is used and no standard domain is set,
     * the function will use the first domain configured.
     *
     * If some hostname is used, but the hostname is NOT known (configured)
     * the handshake will be stopped. */

    ov_io *base = ov_io_cast(arg);
    if (!base)
        goto error;

    /*
            Example from dump of browser request to https://openvocs.test:12345

             0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F  10 20
                17       13 o  p  e  n  v  o  c  s  .  t  e  s  t
             00 10 00 00 0d 6f 70 65 6e 76 6f 63 73 2e 74 65 73 74
             ^  ^     ^  ^  ^
             |  |     |  |  content ( == openvocs.test )
             |  |     |  length ( 8 bit == 13 )
             |  |     name type ( 0 == hostname )
             |  length ( 16 bit == 17 )
             type ( 8 bit SNI == 0 )

             0                   1                   2                   3
             0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
            |     TYPE      |         List Length             |   NAME-TYPE |
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
            | ContentLength |      Content (variable length 0 .. 255)       |
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
            | next NAME-TYPE| ContentLength |         next Content          |
            +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

            NOTE SSL_client_hello_get0_ext seems to deliver the length in
            little endian on Intel (macOS) (which is host byte order) TBC
            RFC 8446 states the byte order is network byte order.

            For our use case this may be important if more than one Servername
            is included, but we do not support this yet, so we do not check
            the whole buffer, but the first element of the Servernamelist.

            Here the length is given in ONE byte at start[4]
    */

    const unsigned char *str = NULL;
    size_t str_len = 0;

    ov_domain *domain = NULL;

    if (0 == SSL_client_hello_get0_ext(ssl, TLSEXT_NAMETYPE_host_name, &str,
                                       &str_len)) {

        /* In case the header extension for host name is NOT set,
         * the default certificate of the configured domains will be used.
         *
         * This will allow access to e.g. https://127.0.0.1:12345 with some
         * certificate response for local tests or in general IP address based
         * access to the default domain of some webserver. */

        if (-1 == base->domain.default_domain) {
            domain = &base->domain.array[0];
        } else {
            domain = &base->domain.array[base->domain.default_domain];
        }

    } else {

        /* Perform SNI */

        OV_ASSERT(str);
        OV_ASSERT(0 < str_len);

        /* min valid length without chars for hostname content */
        if (4 >= str_len)
            goto error;

        /* check if the first entry is host name */
        if (0 != str[3])
            goto error;

        size_t hostname_length = str[4];

        if (str_len < hostname_length + 5)
            goto error;

        uint8_t *hostname = (uint8_t *)str + 5;

        for (size_t i = 0; i < base->domain.size; i++) {

            if (base->domain.array[i].config.name.length != hostname_length)
                continue;

            if (0 == memcmp(hostname, base->domain.array[i].config.name.start,
                            hostname_length)) {
                domain = &base->domain.array[i];
                break;
            }
        }

        /*  If some SNI is present and the domain is not enabled.
         *  the handshake will be stopped. */

        if (!domain)
            goto error;
    }

    OV_ASSERT(domain);

    if (!SSL_set_SSL_CTX(ssl, domain->context.tls))
        goto error;

    return SSL_CLIENT_HELLO_SUCCESS;

error:
    if (al)
        *al = SSL_TLSEXT_ERR_ALERT_FATAL;
    return SSL_CLIENT_HELLO_ERROR;
}

/*----------------------------------------------------------------------------*/

static bool tls_init_context(ov_io *base, ov_domain *domain) {

    if (!base || !domain)
        goto error;

    if (!domain->context.tls) {
        ov_log_error("TLS context for |%s| not set", domain->config.name);
        goto error;
    }

    SSL_CTX_set_client_hello_cb(domain->context.tls, tls_client_hello_callback,
                                base);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool load_domains(ov_io *self) {

    OV_ASSERT(self);

    /* Load domains */
    if (!ov_domain_load(self->config.domain.path, &self->domain.size,
                        &self->domain.array)) {
        ov_log_error("failed to load domains from %s",
                     self->config.domain.path);
        goto error;
    }

    self->domain.default_domain = -1;

    /* Init additional (specific) SSL functions in domain context */
    for (size_t i = 0; i < self->domain.size; i++) {

        if (!tls_init_context(self, &self->domain.array[i]))
            goto error;

        if (self->domain.array[i].config.is_default) {

            if (-1 != self->domain.default_domain) {
                ov_log_error("more than ONE domain configured as default");
                goto error;
            }

            self->domain.default_domain = i;
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

struct container1 {

    uint64_t now;
    int listener;
    ov_list *list;
};

/*----------------------------------------------------------------------------*/

static bool check_connection_timeout(const void *key, void *val, void *data) {

    if (!key)
        return true;
    Connection *conn = (Connection *)val;
    struct container1 *container = (struct container1 *)data;

    if (conn->type == OV_IO_LISTENER) return true;

    // the peer does not take what is to be sent before the close
    if (conn->closing) {

        if (container->now - conn->closing_usec >=
            conn->io->config.limits.timeout_usec)
            ov_list_push(container->list, (void*) key);

        return true;
    }

    if (conn->created_usec == conn->last_update_usec){

        if (container->now - conn->created_usec >=
            conn->io->config.limits.timeout_usec){

            ov_list_push(container->list, (void*) key);
        }

    }
    
    return true;
}

/*----------------------------------------------------------------------------*/

static bool drop_connection(void *val, void *data) {

    ov_io *self = ov_io_cast(data);
    return ov_dict_del(self->connections, val);
}

/*----------------------------------------------------------------------------*/

static bool run_timeout_check(uint32_t timer, void *data) {

    ov_io *self = ov_io_cast(data);
    OV_ASSERT(timer == self->timer.timeouts);
    self->timer.timeouts = OV_TIMER_INVALID;

    uint64_t now = ov_time_get_current_time_usecs();

    self->timer.timeouts = ov_event_loop_timer_set(
        self->config.loop, self->config.limits.timeout_usec, self,
        run_timeout_check);

    struct container1 container = (struct container1){
        .now = now, .list = ov_list_create((ov_list_config){0})};

    ov_dict_for_each(self->connections, &container, check_connection_timeout);

    ov_list_for_each(container.list, self, drop_connection);

    container.list = ov_list_free(container.list);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool run_reconnect(uint32_t timer, void *data) {

    ov_io *self = ov_io_cast(data);
    OV_ASSERT(timer == self->timer.reconnects);
    self->timer.reconnects = OV_TIMER_INVALID;

    ov_thread_message *msg = thread_message_reconnect(self);

    ov_thread_loop_send_message(self->tloop, msg, OV_RECEIVER_THREAD);

    self->timer.reconnects = ov_event_loop_timer_set(
        self->config.loop, self->config.limits.reconnect_interval_usec, self,
        run_reconnect);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool init_config(ov_io_config *config) {

    if (!config || !config->loop)
        goto error;

    if (0 == config->limits.reconnect_interval_usec)
        config->limits.reconnect_interval_usec = 3000000;

    if (0 == config->limits.timeout_usec)
        config->limits.timeout_usec = 3000000;

    if (0 == config->limits.threadlock_timeout_usec)
        config->limits.threadlock_timeout_usec = 300000;

    if (0 == config->name[0])
        strncat(config->name, "io", PATH_MAX);

    if (0 == config->limits.max_websocket_message_bytes)
        config->limits.max_websocket_message_bytes =
            IMPL_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES;

    if (0 == config->limits.max_send_queue_bytes)
        config->limits.max_send_queue_bytes = IMPL_DEFAULT_MAX_SEND_QUEUE_BYTES;

    if (0 == config->frame.buffer.max_payload_bytes)
        config->frame.buffer.max_payload_bytes =
            config->limits.max_websocket_message_bytes;

    config->http_message = ov_http_message_config_init(config->http_message);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int open_connection(ov_io *self, ov_io_socket_config config);

/*----------------------------------------------------------------------------*/

static bool handle_in_thread(ov_thread_loop *self, ov_thread_message *msg) {

    if (!self || !msg)
        goto error;

    if (msg->type != 123)
        goto error;

    ThreadMsg *in = (ThreadMsg*) msg;

    ov_io *io = ov_thread_loop_get_data(self);
    if (!io)
        goto error;

    ov_list *reconnects = in->list;
    if (!reconnects) goto error;

    ov_io_socket_config *config = ov_list_pop(reconnects);

    int socket = -1;
    while (config) {

        socket = open_connection(io, *config);
        
        if (socket < 0) {
            ov_log_error("reconnect attempt to %s:%i failed",
                         config->socket.host, config->socket.port);
        } else {
            ov_log_debug("reconnected to %s:%i", config->socket.host,
                         config->socket.port);
        }

        config = ov_data_pointer_free(config);

        sleep(1);

        config = ov_list_pop(reconnects);
        
    }

error:
    msg = ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

static bool handle_in_loop(ov_thread_loop *self, ov_thread_message *msg) {

    if (!self || !msg)
        goto error;

error:
    msg = ov_thread_message_free(msg);
    return true;
}

/*----------------------------------------------------------------------------*/

static ov_thread_loop *start_connect_thread(ov_event_loop *loop,
                                            ov_io *manager) {
    return ov_thread_loop_create(
        loop,
        (ov_thread_loop_callbacks){
            .handle_message_in_thread = handle_in_thread,
            .handle_message_in_loop = handle_in_loop,
        },
        manager);
}

/*----------------------------------------------------------------------------*/

static void json_success(void *userdata, int socket, ov_json_value *val) {

    if (!userdata || !val)
        goto error;

    ov_io *self = (ov_io *)userdata;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn) ov_log_debug("JSON IO - connection gone.");

    if (!self || !conn)
        goto error;

    conn->websocket.open_json = 0;

    ov_domain *domain = ov_io_get_domain(self, conn->domain);
    if (!domain) {
        ov_log_debug("JSON IO - domain %s not found", conn->domain);
        goto error;
    }

    Callback *cb = ov_dict_get(domain->event_handler.uri, conn->uri);
    if (!cb) {

        ov_log_debug("JSON IO - domain %s URI %s no callback", conn->domain, conn->uri);
        goto error;
    }

    void (*function)(void *, int, ov_json_value *) = cb->callback;

    function(cb->userdata, socket, val);
    return;
error:
    ov_json_value_free(val);
    return;
}

/*----------------------------------------------------------------------------*/

static bool websocket_close(ov_io *self, Connection *conn, uint16_t code);

/*----------------------------------------------------------------------------*/

static void json_failure(void *userdata, int socket) {

    if (!userdata)
        goto error;

    ov_io *self = (ov_io *)userdata;

    /* Called as well if the connection was closed by the callback of the
     * message, which is no failure. */

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn || conn->closing || (OV_IO_WEBSOCKET_CONNECTION != conn->type))
        goto error;

    ov_log_error("JSON IO failure at %i - closing", socket);
    websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_INVALID_DATA);

error:
    return;
}

/*----------------------------------------------------------------------------*/

ov_io *ov_io_create(ov_io_config config) {

    ov_io *self = NULL;
    if (!init_config(&config))
        goto error;

    size_t size = sizeof(ov_io);

    self = calloc(1, size);
    if (!self)
        goto error;

    self->magic_bytes = OV_IO_MAGIC_BYTES;
    self->config = config;

    if (0 != self->config.domain.path[0]) {

        if (!load_domains(self))
            goto error;
    }

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = connection_free;

    self->connections = ov_dict_create(d_config);

    self->reconnects.list = ov_list_create(
        (ov_list_config){.item.free = ov_data_pointer_free});

    self->timer.reconnects = ov_event_loop_timer_set(
        self->config.loop, self->config.limits.reconnect_interval_usec, self,
        run_reconnect);

    self->timer.timeouts = ov_event_loop_timer_set(
        self->config.loop, self->config.limits.timeout_usec, self,
        run_timeout_check);

    self->tloop = start_connect_thread(config.loop, self);
    if ((0 == self->tloop) || (!ov_thread_loop_start_threads(self->tloop))) {
        ov_log_error("Could not start connect thread");
        goto error;
    }

    if (!ov_thread_lock_init(&self->reconnects.lock, 100000))
        goto error;

    self->json_io_buffer = ov_json_io_buffer_create((ov_json_io_buffer_config){
        .callback.userdata = self,
        .callback.success = json_success,
        .callback.failure = json_failure
    });

    /* Initialize OpenSSL */
    SSL_load_error_strings();
    OpenSSL_add_ssl_algorithms();

    if (!ov_thread_lock_init(&self->lock, self->config.limits.threadlock_timeout_usec))
        goto error;

    return self;
error:
    ov_io_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_io *ov_io_free(ov_io *self) {

    if (!ov_io_cast(self))
        return self;

    ov_thread_lock_clear(&self->lock);
    ov_thread_lock_clear(&self->reconnects.lock);
    self->tloop = ov_thread_loop_free(self->tloop);

    if (OV_TIMER_INVALID != self->timer.reconnects) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.reconnects,
                                  NULL);
        self->timer.reconnects = OV_TIMER_INVALID;
    }

    if (OV_TIMER_INVALID != self->timer.timeouts) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.timeouts,
                                  NULL);
        self->timer.timeouts = OV_TIMER_INVALID;
    }

    self->connections = ov_dict_free(self->connections);

    self->domain.array =
        ov_domain_array_free(self->domain.size, self->domain.array);

    self->reconnects.list = ov_list_free(self->reconnects.list);

    self->json_io_buffer = ov_json_io_buffer_free(self->json_io_buffer);

    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_io *ov_io_cast(const void *data) {

    if (!data)
        return NULL;

    if (*(uint16_t *)data != OV_IO_MAGIC_BYTES)
        return NULL;

    return (ov_io *)data;
}

/*----------------------------------------------------------------------------*/

static bool search_listener(const void *key, void *val, void *data) {

    if (!key)
        return true;
    Connection *conn = (Connection *)val;
    struct container1 *container = (struct container1 *)data;

    if (conn->listener == container->listener)
        ov_list_push(container->list, (void *)key);

    return true;
}

/*----------------------------------------------------------------------------*/

static bool close_listener(ov_io *self, int socket) {

    if (!self || !socket)
        goto error;

    struct container1 container =
        (struct container1){.now = 0,
                            .listener = socket,
                            .list = ov_list_create((ov_list_config){0})};

    ov_dict_for_each(self->connections, &container, search_listener);

    ov_list_for_each(container.list, self, drop_connection);

    ov_dict_del(self->connections, (void *)(intptr_t)socket);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool stream_recv_unbuffered(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    size_t size = ov_socket_get_recv_buffer_size(conn->socket);
    uint8_t buffer[size];
    memset(buffer, 0, size);

    ssize_t bytes = 0;

    bytes = recv(conn->socket, buffer, size, 0);
    conn->last_update_usec = ov_time_get_current_time_usecs();

    if (0 == bytes) {

        ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);
        return false;

    } else if (-1 == bytes) {

        if (errno != EAGAIN) {
            ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);
            return false;

        } else {

            return true;
        }

    } else {

        if (conn->config.callbacks.io) {

            return conn->config.callbacks.io(
                conn->config.callbacks.userdata, conn->socket, conn->domain,
                (ov_memory_pointer){.start = buffer, .length = bytes});
        }
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static void output_done(Connection *conn) {

    const ov_buffer *buffer = conn->io_data.out.buffer;

    if (buffer)
        conn->io_data.out.bytes -= buffer->length;

    conn->io_data.out.buffer = ov_buffer_free(conn->io_data.out.buffer);
}

/*----------------------------------------------------------------------------*/

static bool stream_send(ov_io *self, Connection *conn) {

    if (!self || !conn)
        goto error;

    ssize_t bytes = 0;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if (conn->io_data.out.buffer) {

        bytes = send(conn->socket, conn->io_data.out.buffer->start,
                     conn->io_data.out.buffer->length, 0);
        if (bytes < 1) {
            goto done;
        } else {
            output_done(conn);
            goto done;
        }

    } else {

        ov_buffer *buffer = ov_list_queue_pop(conn->io_data.out.queue);

        if (!buffer) {

            ov_event_loop *loop = self->config.loop;

            if (!loop->callback.set(loop, conn->socket,
                                    OV_EVENT_IO_IN | OV_EVENT_IO_ERR |
                                        OV_EVENT_IO_CLOSE,
                                    self, conn->io_data.callback))
                goto error;

        } else {

            bytes = send(conn->socket, buffer->start, buffer->length, 0);
            if (bytes > 1) {
                conn->io_data.out.buffer = buffer;
                output_done(conn);
                goto done;
            } else {
                conn->io_data.out.buffer = buffer;
                goto done;
            }
        }
    }

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_stream(int socket, uint8_t events, void *data) {

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {

        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        goto done;
    }

    if (events & OV_EVENT_IO_OUT)
        return stream_send(self, conn);

    if (!(events & OV_EVENT_IO_IN))
        goto error;

    return stream_recv_unbuffered(self, conn);

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool tls_perform_handshake(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE];
    int errorcode = -1;
    int n = 0, r = 0;

    r = SSL_accept(conn->tls.ssl);

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if (1 == r) {

        const char *hostname =
            SSL_get_servername(conn->tls.ssl, TLSEXT_NAMETYPE_host_name);

        if (!hostname) {

            if (-1 == self->domain.default_domain) {

                if (!ov_string_copy(
                        conn->domain,
                        (char *)self->domain.array[0].config.name.start,
                        PATH_MAX))
                    goto error;

            } else {

                if (!ov_string_copy(
                        conn->domain,
                        (char *)self->domain.array[self->domain.default_domain]
                            .config.name.start,
                        PATH_MAX))
                    goto error;
            }

        } else {

            if (!ov_string_copy(conn->domain, (char *)hostname, PATH_MAX))
                goto error;
        }

        conn->tls.handshaked = true;

    } else {

        n = SSL_get_error(conn->tls.ssl, r);

        switch (n) {

        case SSL_ERROR_NONE:
            /* no error */
            break;
        case SSL_ERROR_WANT_READ:
            /* return to loop to reread */
            break;
        case SSL_ERROR_WANT_WRITE:
            /* return to loop to rewrite */
            break;
        case SSL_ERROR_WANT_CONNECT:
            /* return to loop to reconnect */
            break;
        case SSL_ERROR_WANT_ACCEPT:
            /* return to loop to reaccept */
            break;
        case SSL_ERROR_WANT_X509_LOOKUP:
            /* return to loop for loopup */
            break;

        case SSL_ERROR_ZERO_RETURN:
            // connection close
            goto error;
            break;

        case SSL_ERROR_SYSCALL:

            if (r == 0)
                break;

            goto error;
            break;

        case SSL_ERROR_SSL:

            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);

            ov_log_error("SSL_ERROR_SSL %s at socket %i", errorstring,
                         conn->socket);

            /* in case of some SSL_ERROR we cannot send the shutdown */
            goto send_no_shutdown;
            break;

        default:
            goto error;
            break;
        }
    }

    return true;

send_no_shutdown:

    if (conn->tls.ssl) {
        SSL_free(conn->tls.ssl);
        conn->tls.ssl = NULL;
    }

error:

    if (self && conn)
        ov_dict_del(self->connections, (void *)(intptr_t)conn->socket);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_stream_ssl(int socket, uint8_t events, void *data) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
    int errorcode = -1, n = 0;
    Connection *conn = 0;

    ssize_t bytes = 0;

    bool result = false;

    uint8_t buffer[OV_SSL_MAX_BUFFER] = {0};

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn)
        goto error;

    if (!ov_thread_lock_try_lock(&conn->lock)) goto done;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if ( (events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)){
        ov_log_debug("Closing socket %i", socket);
        ov_thread_lock_unlock(&conn->lock);
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        goto done;
    }

    if (!conn->tls.handshaked){

        result = tls_perform_handshake(self, conn);
        goto done;

    }

    if (events & OV_EVENT_IO_OUT){

        if (!conn->io_data.out.buffer)
            conn->io_data.out.buffer = ov_list_queue_pop(conn->io_data.out.queue);

        if (!conn->io_data.out.buffer ){

            ov_event_loop *loop = self->config.loop;

            if (!loop->callback.set(loop, conn->socket,
                                        OV_EVENT_IO_IN | OV_EVENT_IO_ERR |
                                            OV_EVENT_IO_CLOSE,
                                        self, conn->io_data.callback)){
    
                ov_log_error("failed to reset eventloop, closing socket %i", socket);
                ov_thread_lock_unlock(&conn->lock);
                ov_dict_del(self->connections, (void *)(intptr_t)socket);
                goto done;
            
            }

            result = true;
            goto done;
        
        } else {

            bytes = SSL_write(conn->tls.ssl, 
                conn->io_data.out.buffer->start, 
                conn->io_data.out.buffer->length);

            if (bytes > 0) {

                output_done(conn);
                result = true;
                goto done;
            
            }

            n = SSL_get_error(conn->tls.ssl, bytes);

            switch (n) {
        
                case SSL_ERROR_NONE:
                case SSL_ERROR_WANT_READ:
                case SSL_ERROR_WANT_WRITE:
                    /* retry */
                    result = true;
                    goto done;
                    break;
        
                case SSL_ERROR_WANT_CONNECT:
                case SSL_ERROR_WANT_ACCEPT:
                case SSL_ERROR_WANT_X509_LOOKUP:
                case SSL_ERROR_WANT_ASYNC:
                case SSL_ERROR_WANT_ASYNC_JOB:
                case SSL_ERROR_WANT_CLIENT_HELLO_CB:
                    ov_log_error("SSL return %i? Should never happen here", n);
                    result = true;
                    goto done;
                    break;

                case SSL_ERROR_ZERO_RETURN:
                    // connection close
                    ov_log_debug("SSL returned close.");
                    ov_thread_lock_unlock(&conn->lock);
                    ov_dict_del(self->connections, (void *)(intptr_t)socket);
                    return true;
                    break;
        
                case SSL_ERROR_SYSCALL:
        
                    /* close ? */
                    if (bytes == 0){
                        // connection close
                        ov_log_debug("SSL returned close.");
                        ov_thread_lock_unlock(&conn->lock);
                        ov_dict_del(self->connections, (void *)(intptr_t)socket);
                        return true;
                    }
        
                    if ((0 == errno) || (EAGAIN == errno)){
                        result = true;
                        goto done;
                    }

                    ov_log_error("SSL_ERROR_SYSCALL"
                                 "%d | %s",
                                 errno, strerror(errno));
        
                    ov_log_debug("SSL_ERROR_SYSCALL - closing.");
                    ov_thread_lock_unlock(&conn->lock);
                    ov_dict_del(self->connections, (void *)(intptr_t)socket);
                    return true;
                    break;

                case SSL_ERROR_SSL:
        
                    errorcode = ERR_get_error();
                    ERR_error_string_n(errorcode, errorstring,
                                       OV_SSL_ERROR_STRING_BUFFER_SIZE);
                    ov_log_error("SSL_ERROR_SSL %s at socket %i", errorstring,
                                 conn->socket);
        
                    ov_log_debug("SSL_ERROR_SSL - closing.");
        
                    if (conn->tls.ssl) {
                        SSL_free(conn->tls.ssl);
                        conn->tls.ssl = NULL;
                    }
                    ov_thread_lock_unlock(&conn->lock);
                    ov_dict_del(self->connections, (void *)(intptr_t)socket);
                    return true;
                    break;
        
            }
        }
        // SHOULD NOT COME TO HERE
        OV_ASSERT(1 == 0);
    }
    
    if (!events & OV_EVENT_IO_IN){
        result = true;
        goto done;
    }

    bytes = SSL_read(conn->tls.ssl, buffer, OV_SSL_MAX_BUFFER);

    if (bytes > 0) {

        if (conn->config.callbacks.io) {

            ov_thread_lock_unlock(&conn->lock);

            return conn->config.callbacks.io(
                conn->config.callbacks.userdata, conn->socket, conn->domain,
                (ov_memory_pointer){.start = buffer, .length = bytes});

        }

    } else if (bytes == 0) {

        ov_log_debug("SSL returned close.");
        ov_thread_lock_unlock(&conn->lock);
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        return true;


    } else {

        n = SSL_get_error(conn->tls.ssl, bytes);

        switch (n) {
        case SSL_ERROR_NONE:
        case SSL_ERROR_WANT_READ:
        case SSL_ERROR_WANT_WRITE:
        case SSL_ERROR_WANT_CONNECT:
        case SSL_ERROR_WANT_ACCEPT:
        case SSL_ERROR_WANT_X509_LOOKUP:
            break;

        case SSL_ERROR_ZERO_RETURN:
            // connection close
            ov_log_debug("SSL returned close.");
            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
            break;

        case SSL_ERROR_SYSCALL:

            if ((0 == errno) || (EAGAIN == errno)){
                result = true;
                goto done;
            }

            ov_log_error("SSL_ERROR_SYSCALL"
                         "%d | %s",
                         errno, strerror(errno));

            ov_log_debug("SSL_ERROR_SYSCALL - closing.");
            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
            break;

        case SSL_ERROR_SSL:

            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);
            ov_log_error("SSL_ERROR_SSL %s at socket %i", errorstring,
                         conn->socket);

            ov_log_debug("SSL_ERROR_SSL - closing.");

            if (conn->tls.ssl) {
                SSL_free(conn->tls.ssl);
                conn->tls.ssl = NULL;
            }
            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
            break;

        }
    }

    /* Try to read again */
done:
    ov_thread_lock_unlock(&conn->lock);
    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_stream_https(int socket, uint8_t events, void *data);

/*----------------------------------------------------------------------------*/

static Connection *accept_stream_base(
    ov_io *self, Connection *listener, int socket,
    bool (*callback)(int socket, uint8_t events, void *userdata)) {

    OV_ASSERT(self);
    OV_ASSERT(listener);
    OV_ASSERT(callback);

    int nfd = -1;

    struct sockaddr_storage sa = {0};
    socklen_t sa_len = sizeof(sa);

    nfd = accept(socket, (struct sockaddr *)&sa, &sa_len);
    if (!ov_socket_ensure_nonblocking(nfd))
        goto error;

    if (NULL != listener->config.callbacks.accept) {

        if (!listener->config.callbacks.accept(
                listener->config.callbacks.userdata, socket, nfd))
            goto error;
    }

    Connection *conn = connection_create(self, nfd, callback);
    if (!conn) goto error;

    conn->type = OV_IO_CONNECTION;
    conn->listener = socket;
    conn->config = listener->config;
    conn->https = listener->https;
    
    if (!ov_event_loop_set(self->config.loop, nfd,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, callback)) {

        ov_dict_del(self->connections, (void *)(intptr_t)nfd);
        goto error;
    }

    return conn;

error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool accept_stream(int socket, uint8_t events, void *data) {

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *listener_conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!listener_conn)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {
        close_listener(self, socket);
        goto done;
    }

    if (!(events & OV_EVENT_IO_IN))
        goto error;

    Connection *conn =
        accept_stream_base(self, listener_conn, socket, io_stream);

    if (!conn)
        goto error;

done:
    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool accept_tls(int socket, uint8_t events, void *data) {

    SSL *ssl = NULL;

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *listener_conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!listener_conn)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {
        close_listener(self, socket);
        goto done;
    }

    if (!(events & OV_EVENT_IO_IN))
        goto error;

    Connection *conn =
        accept_stream_base(self, listener_conn, socket, io_stream_ssl);
    if (!conn)
        goto error;

    if (listener_conn->tls.ctx) {

        ssl = SSL_new(listener_conn->tls.ctx);

    } else {

        int id = 0;
        if (-1 != self->domain.default_domain)
            id = self->domain.default_domain;

        ssl = SSL_new(self->domain.array[id].context.tls);
    }

    if (!ssl)
        goto unroll;

    if (1 != SSL_set_fd(ssl, conn->socket))
        goto unroll;

    SSL_set_accept_state(ssl);
    //SSL_set_mode(ssl, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    conn->tls.handshaked = false;
    conn->tls.ssl = ssl;

done:
    return true;

unroll:
    ov_dict_del(self->connections, (void *)(intptr_t)socket);

error:
    if (ssl)
        SSL_free(ssl);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool load_certificate(SSL_CTX *ctx, ov_io_ssl_config *config) {

    if (!ctx || !config)
        goto error;

    if (SSL_CTX_use_certificate_chain_file(ctx, config->certificate.cert) !=
        1) {
        ov_log_error("%s failed to load certificate "
                     "from %s | error %d | %s",
                     config->domain, config->certificate.cert, errno,
                     strerror(errno));
        goto error;
    }

    if (SSL_CTX_use_PrivateKey_file(ctx, config->certificate.key,
                                    SSL_FILETYPE_PEM) != 1) {
        ov_log_error("%s failed to load key "
                     "from %s | error %d | %s",
                     config->domain, config->certificate.key, errno,
                     strerror(errno));
        goto error;
    }

    if (SSL_CTX_check_private_key(ctx) != 1) {
        ov_log_error("%s failure private key for\n"
                     "CERT | %s\n"
                     " KEY | %s",
                     config->domain, config->certificate.cert,
                     config->certificate.key);
        goto error;
    }

    ov_log_debug("loaded SSL certificate \n file %s\n key %s\n",
                 config->certificate.cert, config->certificate.key);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool load_verify_locations(SSL_CTX *ctx, ov_io_ssl_config *config) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE];
    int errorcode = -1;
    int r = 0;

    if (!ctx || !config)
        goto error;

    if (0 == config->verify_depth)
        config->verify_depth = 1;

    const char *file = NULL;
    const char *path = NULL;
    const char *client_ca = NULL;

    if (0 != config->ca.file[0])
        file = config->ca.file;
    if (0 != config->ca.path[0])
        path = config->ca.path;

    if (file || path) {

        r = SSL_CTX_load_verify_locations(ctx, file, path);

        if (r != 1) {

            errorcode = ERR_get_error();

            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);

            ov_log_error("SSL_CTX_load_verify_locations failed | %s",
                         errorstring);

            goto error;
        }

        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);

    } else {

        ov_log_error(
            "SSL without verify - cannot verify any incoming certs - abort");

        goto error;
    }

    if (client_ca) {

        SSL_CTX_set_client_CA_list(ctx, SSL_load_client_CA_file(client_ca));

        SSL_CTX_set_verify(
            ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);

        SSL_CTX_set_verify_depth(ctx, config->verify_depth);
    }

    SSL_CTX_set_mode(ctx, SSL_MODE_AUTO_RETRY);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int tls_client_hello_callback_no_sni(SSL *ssl, int *al, void *arg) {

    Connection *conn = (Connection *)arg;

    const unsigned char *str = NULL;
    size_t str_len = 0;

    if (0 == SSL_client_hello_get0_ext(ssl, TLSEXT_NAMETYPE_host_name, &str,
                                       &str_len)) {

        /* In case the header extension for host name is NOT set,
         * the default certificate of the configured will be used.*/

    } else {

        /* check SNI */

        OV_ASSERT(str);
        OV_ASSERT(0 < str_len);

        /* min valid length without chars for hostname content */
        if (4 >= str_len)
            goto error;

        /* check if the first entry is host name */
        if (0 != str[3])
            goto error;

        size_t hostname_length = str[4];

        if (str_len < hostname_length + 5)
            goto error;

        uint8_t *hostname = (uint8_t *)str + 5;

        if (0 !=
            strncmp((char *)hostname, conn->config.ssl.domain, hostname_length))
            goto error;
    }

    return SSL_CLIENT_HELLO_SUCCESS;

error:
    if (al)
        *al = SSL_TLSEXT_ERR_ALERT_FATAL;
    return SSL_CLIENT_HELLO_ERROR;
}

/*----------------------------------------------------------------------------*/

static bool open_listener_ctx(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    SSL_CTX *ctx = NULL;

    if (TLS != conn->config.socket.type)
        return true;
    if (0 == conn->config.ssl.certificate.cert[0])
        return true;

    // dedicated ctx required

    ctx = SSL_CTX_new(TLS_server_method());
    SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_set_ciphersuites(ctx, "TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256");

    if (!load_certificate(ctx, &conn->config.ssl))
        goto error;
    if (!load_verify_locations(ctx, &conn->config.ssl))
        goto error;

    SSL_CTX_set_client_hello_cb(ctx, tls_client_hello_callback_no_sni, conn);

    conn->tls.ctx = ctx;
    return true;
error:
    if (ctx)
        SSL_CTX_free(ctx);
    return false;
}

/*----------------------------------------------------------------------------*/

int ov_io_open_listener(ov_io *self, ov_io_socket_config config) {

    if (!self)
        goto error;
    if (!config.callbacks.io)
        goto error;
    if (0 == config.socket.host[0])
        goto error;

    bool (*accept_handler)(int socket, uint8_t events, void *data) = NULL;

    switch (config.socket.type) {

    case TCP:
        accept_handler = accept_stream;
        break;
    case LOCAL:
        accept_handler = accept_stream;
        break;
    case TLS:
        accept_handler = accept_tls;
        break;
    default:
        ov_log_error("Socket type unsupported");
        goto error;
    }

    int listener = ov_socket_create(config.socket, false, NULL);
    if (!ov_socket_ensure_nonblocking(listener))
        goto error;

    Connection *conn = connection_create(self, listener, accept_handler);
    if (!conn) goto error;

    conn->type = OV_IO_LISTENER;
    conn->socket = listener;
    conn->config = config;

    if (!open_listener_ctx(self, conn)){
        ov_dict_del(self->connections, (void*) (intptr_t) listener);
        goto error;
    }

    if (!ov_event_loop_set(self->config.loop, listener,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, accept_handler)){

        ov_dict_del(self->connections, (void*) (intptr_t) listener);
         goto error;
    }
       
    ov_log_debug("created listener %s:%i", config.socket.host,
                 config.socket.port);

    return listener;

error:
    return -1;
}

/*----------------------------------------------------------------------------*/
/*
static void callback_connection_success(Connection *conn) {

    if (!conn)
        return;

    if (conn->config.callbacks.connected)
        conn->config.callbacks.connected(conn->config.callbacks.userdata,
                                         conn->socket);

    return;
}
*/

/*----------------------------------------------------------------------------*/

static int tls_client_hello_cb(SSL *s, int *al, void *arg) {

    /*
     *      At some point @perform_ssl_client_handshake
     *      may stop with SSL_ERROR_WANT_CLIENT_HELLO_CB,
     *      so we add some dummy callback, to resume
     *      standard SSL operation.
     */
    if (!s)
        return SSL_CLIENT_HELLO_ERROR;

    if (al || arg) { /* ignored */
    };
    return SSL_CLIENT_HELLO_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static bool tls_perform_client_handshake(Connection *conn);

/*----------------------------------------------------------------------------*/

static bool perform_client_handshake_triggered(uint32_t timer_id, void *data) {

    Connection *conn = (Connection *)data;

    OV_ASSERT(timer_id == conn->timer_id);
    conn->timer_id = OV_TIMER_INVALID;

    return tls_perform_client_handshake(conn);
}

/*----------------------------------------------------------------------------*/

static bool tls_perform_client_handshake(Connection *conn) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE];
    int errorcode = -1;
    int n = 0, r = 0;

    OV_ASSERT(conn);

    if (!conn)
        goto error;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if (-1 == conn->socket)
        goto error;

    OV_ASSERT(conn->tls.ssl);

    ov_io *base = conn->io;
    ov_event_loop *loop = base->config.loop;

    /* Switch of the timer */

    if (conn->timer_id != OV_TIMER_INVALID) {

        loop->timer.unset(loop, conn->timer_id, NULL);
        conn->timer_id = OV_TIMER_INVALID;
    }

    r = SSL_connect(conn->tls.ssl);

    switch (r) {

    case 1:
        goto success;
        break;

    default:

        /* The TLS/SSL handshake was not successful
         * but was shut down controlled and by the
         * specifications of the TLS/SSL protocol.
         *
         * Call SSL_get_error() with the return value ret
         * to find out the reason.
         */

        n = SSL_get_error(conn->tls.ssl, r);
        switch (n) {

        case SSL_ERROR_NONE:
            /* SHOULD not ne returned in 0 */
            break;

        case SSL_ERROR_ZERO_RETURN:
            /* close */
            goto error;
            break;

        case SSL_ERROR_WANT_READ:
            /* try read again */
            goto call_again_later;
            break;

        case SSL_ERROR_WANT_WRITE:
            /* try write again */
            goto call_again_later;
            break;

        case SSL_ERROR_WANT_CONNECT:
            /* try connect again */
            goto call_again_later;
            break;

        case SSL_ERROR_WANT_X509_LOOKUP:
            /* try lookup again */
            goto call_again_later;
            break;

        case SSL_ERROR_WANT_ASYNC:
            /* try async again */
            goto call_again_later;
            break;

        case SSL_ERROR_WANT_ASYNC_JOB:
            /* try async job again */
            goto call_again_later;
            break;

        case SSL_ERROR_WANT_CLIENT_HELLO_CB:
            /* try client hello again */
            goto call_again_later;
            break;

        case SSL_ERROR_SYSCALL:
            /* nonrecoverable IO error */
            goto error;
            break;

        case SSL_ERROR_SSL:
            /* nonrecoverable SSL error */
            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);

            SSL_free(conn->tls.ssl);
            conn->tls.ssl = NULL;
            goto error;
            break;

        case SSL_ERROR_WANT_ACCEPT:
            /* falltrough to accept */
            break;
        }
        break;
    }

    /*
     *      Accept the handshake
     *
     *      This stage SHOULD be reached only with SSL_ERROR_WANT_ACCEPT
     */

    if (n != SSL_ERROR_WANT_ACCEPT)
        goto error;

    // accept
    r = SSL_accept(conn->tls.ssl);

    switch (r) {

    case 1:
        /* The TLS/SSL handshake was successfully
         * completed, a TLS/SSL connection has been
         * established.
         */
        goto success;
        break;

    default:

        /* The TLS/SSL handshake was not successful
         * but was shut down controlled and by the
         * specifications of the TLS/SSL protocol.
         *
         * Call SSL_get_error() with the return value ret
         * to find out the reason.
         */

        n = SSL_get_error(conn->tls.ssl, r);
        switch (n) {

        case SSL_ERROR_NONE:
            /* SHOULD not ne returned in 0 */
            break;

        case SSL_ERROR_ZERO_RETURN:
            /* close */
            goto error;
            break;

        case SSL_ERROR_WANT_READ:
        case SSL_ERROR_WANT_WRITE:
        case SSL_ERROR_WANT_CONNECT:
        case SSL_ERROR_WANT_X509_LOOKUP:
        case SSL_ERROR_WANT_ASYNC:
        case SSL_ERROR_WANT_ASYNC_JOB:
        case SSL_ERROR_WANT_CLIENT_HELLO_CB:
        case SSL_ERROR_WANT_ACCEPT:
            goto call_again_later;
            break;

        case SSL_ERROR_SYSCALL:
            /* nonrecoverable IO error */
            goto error;
            break;

        case SSL_ERROR_SSL:
            /* nonrecoverable SSL error */
            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);

            SSL_free(conn->tls.ssl);
            conn->tls.ssl = NULL;
            goto error;
            break;

        default:
            goto error;
        }
        break;
    }

    OV_ASSERT(1 == 0);

call_again_later:

    /*
     *      Handshake not successfull, but also not failed yet.
     *      Need to recall the function. This will be done
     *      via a timed callback.
     */

    conn->timer_id =
        loop->timer.set(loop, 50000, conn, perform_client_handshake_triggered);

    if (OV_TIMER_INVALID == conn->timer_id) {
        ov_log_error("Failed to reenable trigger "
                     "for SSL client handshake");
        goto error;
    }

    return true;

success:

    if (conn->config.ssl.certificate.cert[0]) {
        if (SSL_get_verify_result(conn->tls.ssl) != X509_V_OK)
            goto error;
    }
    conn->tls.handshaked = true;
    //callback_connection_success(conn);
    return true;

error:
    if (conn)
        ov_dict_del(conn->io->connections, (void *)(intptr_t)conn->socket);
    return false;
}

/*----------------------------------------------------------------------------*/
/*
static bool io_ssl_client(int socket, uint8_t events, void *data) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
    int errorcode = -1, n = 0;

    size_t size = OV_SSL_MAX_BUFFER;
    uint8_t buffer[size];
    memset(buffer, 0, size);

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn)
        goto error;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    OV_ASSERT(self);

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {
        ov_log_error("OV_EVENT_IO_CLOSE");
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        return true;
    }

    if (!conn->tls.handshaked)
        return tls_perform_client_handshake(conn);

    if ((events & OV_EVENT_IO_OUT))
        return io_stream_ssl_send(self, conn);

    if (!(events & OV_EVENT_IO_IN))
        goto done;

    if (!ov_thread_lock_try_lock(&conn->lock)) goto error;
    ssize_t bytes = SSL_read(conn->tls.ssl, buffer, size);
    ov_thread_lock_unlock(&self->lock);

    bool result = false;

    if (bytes < 1) {

        n = SSL_get_error(conn->tls.ssl, bytes);

            switch (n) {

                case SSL_ERROR_NONE:
                    break;
    
                case SSL_ERROR_WANT_READ:
                    break;
                case SSL_ERROR_WANT_WRITE:
                    break;
                case SSL_ERROR_WANT_CONNECT:
                    break;
                case SSL_ERROR_WANT_ACCEPT:
                    break;
                case SSL_ERROR_WANT_X509_LOOKUP:
                    break;
    
                case SSL_ERROR_ZERO_RETURN:
                    // connection close
                    ov_log_debug("SSL_ERROR_ZERO_RETURN");
                    goto error;
                    break;
    
                case SSL_ERROR_SYSCALL:
                    break;
    
                case SSL_ERROR_SSL:
    
                    errorcode = ERR_get_error();
                    ERR_error_string_n(errorcode, errorstring,
                                       OV_SSL_ERROR_STRING_BUFFER_SIZE);
    
                    ov_log_error("SSL_ERROR_SSL %s at socket %i", errorstring,
                                 conn->socket);
                    
                    goto error;
                    break;
    
                default:
                    goto error;
                    break;
            }


    } else {

        if (conn->config.callbacks.io) {

            result = conn->config.callbacks.io(
                conn->config.callbacks.userdata, conn->socket, NULL,
                (ov_memory_pointer){.start = buffer, .length = bytes});
        }
    }
    
    return result;
done:

    return true;
error:
    ov_log_debug("SSL_READ error");
    if (self && conn)
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
    return false;
}
*/

/*----------------------------------------------------------------------------*/

static bool init_ssl_client(ov_io *self, Connection *conn) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE];
    int errorcode = -1;

    int r = 0;

    conn->tls.ctx = SSL_CTX_new(TLS_client_method());
    if (!conn->tls.ctx)
        goto error;

    if (conn->config.ssl.verify_depth == 0)
        conn->config.ssl.verify_depth = 1;

    const char *file = NULL;
    const char *path = NULL;

    if (0 != conn->config.ssl.ca.file[0])
        file = conn->config.ssl.ca.file;
    if (0 != conn->config.ssl.ca.path[0])
        path = conn->config.ssl.ca.path;

    if (file || path) {

        r = SSL_CTX_load_verify_locations(conn->tls.ctx, file, path);

        if (r != 1) {

            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);
            ov_log_error("SSL_CTX_load_verify_locations failed "
                         "at socket %i | %s",
                         conn->socket, errorstring);
            goto error;
        }

    } else {

        ov_log_error("SSL client %i without verify "
                     "- cannot verify any incoming certs - abort",
                     conn->socket);

        goto error;
    }

    if (0 != conn->config.ssl.certificate.cert[0]) {

        if (1 != SSL_CTX_use_certificate_file(conn->tls.ctx,
                                              conn->config.ssl.certificate.cert,
                                              SSL_FILETYPE_PEM))
            goto error;

        if (1 != SSL_CTX_use_PrivateKey_file(conn->tls.ctx,
                                             conn->config.ssl.certificate.key,
                                             SSL_FILETYPE_PEM))
            goto error;

        if (1 != SSL_CTX_check_private_key(conn->tls.ctx))
            goto error;
    }

    SSL_CTX_set_mode(conn->tls.ctx, SSL_MODE_AUTO_RETRY);
    SSL_CTX_set_verify(conn->tls.ctx, SSL_VERIFY_PEER, NULL);
    SSL_CTX_set_verify_depth(conn->tls.ctx, conn->config.ssl.verify_depth);
    SSL_CTX_set_client_hello_cb(conn->tls.ctx, tls_client_hello_cb, NULL);

    /* init ssl */

    conn->tls.ssl = SSL_new(conn->tls.ctx);
    if (!conn->tls.ssl)
        goto error;
    conn->io_data.callback = io_stream_ssl;

    /* create read bio */

    if (1 != SSL_set_fd(conn->tls.ssl, conn->socket)) {
        ov_log_error("SSL_set_fd failed "
                     "at socket %i | %s",
                     conn->socket, errorstring);
        goto error;
    }

    SSL_set_connect_state(conn->tls.ssl);
    //SSL_set_mode(conn->tls.ssl, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    if (0 != conn->config.ssl.domain[0]) {

        if (1 != SSL_set_tlsext_host_name(conn->tls.ssl,
                                          (char *)conn->config.ssl.domain)) {

            goto error;
        }
    }

    tls_perform_client_handshake(conn);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static int open_connection(ov_io *self, ov_io_socket_config config) {

    if (!self)
        goto error;

    if (!config.callbacks.io)
        goto error;

    bool (*io)(int socket, uint8_t events, void *data) = NULL;

    switch (config.socket.type) {

    case TCP:
    case LOCAL:
        io = io_stream;
        break;
    case TLS:
        io = io_stream_ssl;
        break;
    default:
        ov_log_error("Socket type unsupported.");
        goto error;
    }

    int socket = ov_socket_create(config.socket, true, NULL);

    if (-1 == socket) {

        if (config.auto_reconnect) {

            if (!ov_thread_lock_try_lock(&self->reconnects.lock)) goto error;

            ov_io_socket_config *conf = calloc(1, sizeof(ov_io_socket_config));

            *conf = config;
            if (!ov_list_queue_push(self->reconnects.list, conf)) {

                conf = ov_data_pointer_free(conf);
                ov_log_error("failed to enable auto reconnect");

            }

            ov_thread_lock_unlock(&self->reconnects.lock);

        } else {

            ov_log_error("failed to create socket %s:%i %i|%s",
                         config.socket.host, config.socket.port, errno,
                         strerror(errno));
        }

        goto error;
    }

    if (!ov_socket_ensure_nonblocking(socket)) {
        close(socket);
        goto error;
    }

    Connection *conn = connection_create(self, socket, io);
    if (!conn) goto error;

    conn->listener = -1;
    conn->type = OV_IO_CLIENT_CONNECTION;
    conn->config = config;

    if (TLS == config.socket.type) {

        if (!init_ssl_client(self, conn)) {
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            goto error;
        }
    }

    if (!ov_event_loop_set(self->config.loop, socket,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, conn->io_data.callback)) {

        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        goto error;
    }

    if (config.callbacks.connected)
        config.callbacks.connected(config.callbacks.userdata, socket);

    return socket;

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

int ov_io_open_connection(ov_io *self, ov_io_socket_config config) {

    if (!self)
        goto error;
    if (!config.callbacks.io)
        goto error;

    if (ov_thread_lock_try_lock(&self->reconnects.lock)) {

        ov_io_socket_config *conf = calloc(1, sizeof(ov_io_socket_config));
        *conf = config;

        if (!ov_list_queue_push(self->reconnects.list, conf)) {

            conf = ov_data_pointer_free(conf);
            ov_log_error("failed to enable auto reconnect");
        }

        ov_thread_lock_unlock(&self->reconnects.lock);

        ov_log_debug("enabled reconnect to %s:%i", config.socket.host,
                     config.socket.port);
    } else {

        ov_log_debug("failed to enable reconnect to %s:%i", config.socket.host,
                     config.socket.port);
    }

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

ov_io_config ov_io_config_from_json(const ov_json_value *input) {

    ov_io_config config = {0};

    const ov_json_value *conf = ov_json_object_get(input, OV_KEY_IO);
    if (!conf)
        conf = input;

    const char *string = ov_json_string_get(
        ov_json_get(conf, "/" OV_KEY_DOMAIN "/" OV_KEY_PATH));

    if (string)
        strncpy(config.domain.path, string, PATH_MAX);

    config.limits.reconnect_interval_usec = ov_json_number_get(
        ov_json_get(conf, "/" OV_KEY_LIMITS "/" OV_KEY_RECONNECT_USEC));

    config.limits.threadlock_timeout_usec = ov_json_number_get(
        ov_json_get(conf, "/" OV_KEY_LIMITS "/threadlock_timeout_usec"));

    config.limits.timeout_usec = ov_json_number_get(
        ov_json_get(conf, "/" OV_KEY_LIMITS "/" OV_KEY_TIMEOUT_USEC));

    config.limits.max_websocket_message_bytes = ov_json_number_get(
        ov_json_get(conf, "/" OV_KEY_LIMITS "/max_websocket_message_bytes"));

    config.limits.max_send_queue_bytes = ov_json_number_get(
        ov_json_get(conf, "/" OV_KEY_LIMITS "/max_send_queue_bytes"));

    return config;
}

/*----------------------------------------------------------------------------*/

ov_io_https_config ov_io_https_config_from_json(const ov_json_value *input){

    ov_io_https_config config = {0};

    const ov_json_value *conf = ov_json_object_get(input, "webserver");
    if (!conf)
        conf = input;

    config.socket = ov_socket_configuration_from_json(
        ov_json_get(conf, "/socket"), (ov_socket_configuration){0});

    return config;
}

/*----------------------------------------------------------------------------*/

bool ov_io_close(ov_io *self, int socket) {

    ov_log_debug("ov_io_close");

    if (!self)
        goto error;

    return ov_dict_del(self->connections, (void *)(intptr_t)socket);

error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_send(ov_io *self, Connection *conn, ov_memory_pointer buffer){

    OV_ASSERT(self);
    OV_ASSERT(conn);

    if (conn->closing)
        goto error;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    ov_event_loop *loop = self->config.loop;

    /* Ensure outgoing readiness listening */

    if (!loop->callback.set(loop, conn->socket,
                            OV_EVENT_IO_IN | OV_EVENT_IO_ERR |
                                OV_EVENT_IO_CLOSE | OV_EVENT_IO_OUT,
                            self, conn->io_data.callback)){

        ov_log_error("Failed to set SEND in IO");
        goto error;
    }

    size_t max = ov_socket_get_send_buffer_size(conn->socket);
    if (max < buffer.length) {

        ov_buffer *temp = NULL;
        ssize_t open = buffer.length;
        uint8_t *ptr = (uint8_t *)buffer.start;
        size_t len = 0;

        while (open > 0) {

            temp = ov_buffer_create(max);
            if (!temp)
                goto error;

            if (open > (ssize_t)max) {
                len = max;
            } else {
                len = (size_t)open;
            }

            if (!ov_buffer_set(temp, ptr, len)) {
                temp = ov_buffer_free(temp);
                goto error;
            }

            if (!ov_list_queue_push(conn->io_data.out.queue, temp)) {
                temp = ov_buffer_free(temp);
                goto error;
            }

            temp = NULL;
            conn->io_data.out.bytes += len;
            open = open - max;

            if (open > 0)
                ptr = ptr + max;
        }

        return true;
    }

    // Push to queue

    ov_buffer *buf = ov_buffer_create(buffer.length);
    if (!buf)
        goto error;

    if (!ov_buffer_push(buf, (void *)buffer.start, buffer.length))
        goto error;

    if (!ov_list_queue_push(conn->io_data.out.queue, buf)) {
        buf = ov_buffer_free(buf);
        goto error;
    }

    conn->io_data.out.bytes += buffer.length;

    // NOTE conn MAY be closed (and freed) by the following calls

    if (conn->tls.ssl){
        io_stream_ssl(conn->socket, OV_EVENT_IO_OUT, self);
    } else {
        io_stream(conn->socket, OV_EVENT_IO_OUT, self);
    }


    return true;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* The buffer as one text message, in frames with up to 1000 bytes of payload. */
static bool send_websocket_frames(ov_io *self, Connection *conn, ov_memory_pointer buffer){

    OV_ASSERT(self);
    OV_ASSERT(conn);

    const size_t chunk = 1000;
    const size_t header = 4; // at most, for a frame of a chunk
    const int socket = conn->socket;

    size_t counter = 0;

    ov_buffer *out = NULL;
    ov_websocket_frame *frame = NULL;

    if (conn->closing)
        goto error;

    /* All the frames are one send. Each frame was sent for itself, and the
     * connection was used for the next one, even if it was closed (and freed)
     * by the send of the last one. */

    const size_t size = buffer.length + (buffer.length / chunk + 1) * header;

    if ((0 < conn->io_data.out.bytes) &&
        (conn->io_data.out.bytes + size >
         self->config.limits.max_send_queue_bytes)) {

        /* What is queued is of no use for the peer anymore, as some message is
         * missing. Closed by the event loop, the caller may iterate over the
         * connections. */

        ov_log_error("socket %i does not read, %zu bytes waiting - closing",
                     socket, conn->io_data.out.bytes);

        conn->io_data.out.queue = ov_list_free(conn->io_data.out.queue);
        conn->io_data.out.queue = ov_list_create((ov_list_config){
            .item.free = ov_buffer_free});

        connection_close_after_send(conn);
        goto error;
    }

    out = ov_buffer_create(size);
    frame = ov_websocket_frame_create(self->config.frame);
    if (!out || !frame)
        goto error;

    const uint8_t *ptr = buffer.start;
    size_t open = buffer.length;

    do {

        const size_t len = (open > chunk) ? chunk : open;

        frame->buffer->start[0] =
            ((0 == counter) ? OV_WEBSOCKET_OPCODE_TEXT
                            : OV_WEBSOCKET_OPCODE_CONTINUATION) |
            ((len == open) ? 0x80 : 0x00);

        if (!ov_websocket_set_data(frame, ptr, len, false))
            goto error;

        if (!ov_buffer_push(out, frame->buffer->start, frame->buffer->length))
            goto error;

        open -= len;
        ptr += len;
        counter++;

    } while (0 < open);

    // NOTE conn MAY be freed behind this call

    if (!io_send(self, conn, (ov_memory_pointer){.start = out->start,
                                                 .length = out->length}))
        goto error;

    if (self->debug.websocket)
        ov_log_debug("Send %zu websocket frames at %i", counter, socket);

    ov_buffer_free(out);
    ov_websocket_frame_free(frame);
    return true;
error:
    ov_buffer_free(out);
    ov_websocket_frame_free(frame);
    return false;
}

/*----------------------------------------------------------------------------*/

/* Send a close frame and close the connection when it is sent.
 * NOTE conn MAY be freed behind this call */
static bool websocket_close(ov_io *self, Connection *conn, uint16_t code) {

    OV_ASSERT(self);
    OV_ASSERT(conn);

    const int socket = conn->socket;
    const uint64_t id = conn->id;

    if (conn->closing)
        return true;

    uint8_t frame[4] = {0x80 | OV_WEBSOCKET_OPCODE_CLOSE, 2, code >> 8,
                        code & 0xff};
    size_t length = 4;

    if (IMPL_WEBSOCKET_CLOSE_NO_STATUS == code) {
        frame[1] = 0;
        length = 2;
    }

    bool result = io_send(
        self, conn, (ov_memory_pointer){.start = frame, .length = length});

    conn = connection_get(self, socket, id);
    if (!conn)
        return true;

    connection_close_after_send(conn);

    if (!result)
        return ov_io_close(self, socket);

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_io_send(ov_io *self, int socket, const ov_memory_pointer buffer) {

    bool result = false;

    if (!self)
        goto error;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn){
        goto error;
    }

    if (OV_IO_WEBSOCKET_CONNECTION == conn->type){
        result = send_websocket_frames(self, conn, buffer);
    } else {
        result = io_send(self, conn, buffer);
    }

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

ov_domain *ov_io_get_domain(ov_io *self, const char *name) {

    OV_ASSERT(self);
    OV_ASSERT(name);

    ov_domain *domain = NULL;
    size_t len = strlen(name);

    for (size_t i = 0; i < self->domain.size; i++) {

        if (self->domain.array[i].config.name.length != len)
            continue;

        if (0 == memcmp(self->domain.array[i].config.name.start, name, len)) {
            domain = &self->domain.array[i];
            break;
        }
    }

    return domain;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      HTTPS FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

static bool clean_path(Connection *conn,
    const ov_http_message *msg, size_t len, char *out) {

    ov_uri *uri = NULL;
    if (len < PATH_MAX)
        goto error;

    uri = ov_uri_from_string((char *)msg->request.uri.start,
                             msg->request.uri.length);

    if (!uri || !uri->path)
        goto error;

    ov_domain *domain = ov_io_get_domain(conn->io, conn->domain);
    if (!domain) goto error;

    char cleaned_path[PATH_MAX + 1] = {0};
    if (!ov_uri_path_remove_dot_segments(uri->path, cleaned_path))
        goto error;

    /* clean empty paths between document root and uri path,
     *
     * (A) document root may finish with /
     * (B) we ensure to add some /
     * (C) uri may contain some initial /
     *
     * --> delete any non requried for some clean path */

    char full_path[PATH_MAX + 1] = {0};

    ssize_t bytes =
        snprintf(full_path, PATH_MAX, "%s/%s", domain->config.path, cleaned_path);

    if (bytes < 1)
        goto error;

    if (!ov_uri_path_remove_dot_segments(full_path, out))
        goto error;

    uri = ov_uri_free(uri);
    return true;
error:
    uri = ov_uri_free(uri);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool parse_content_range(const ov_http_header *range, size_t *from,
                                size_t *to) {

    OV_ASSERT(range);
    OV_ASSERT(from);
    OV_ASSERT(to);

    long n1 = 0;
    long n2 = 0;

    if (!ov_string_startswith((const char *)range->value.start, "bytes="))
        goto error;

    char *end_ptr = NULL;

    char *ptr = memchr(range->value.start, '=', range->value.length);
    if (!ptr)
        goto error;

    ptr++;

    n1 = strtol(ptr, &end_ptr, 10);

    ptr = end_ptr;
    ptr++;

    n2 = strtol(ptr, &end_ptr, 10);

    *from = n1;
    *to = n2;

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

static bool answer_range(Connection *conn, const char *path,
                         const ov_http_header *range,
                         const ov_http_message *msg, bool add_body) {

    ov_http_message *response = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;

    OV_ASSERT(conn);
    OV_ASSERT(msg);
    OV_ASSERT(path);
    OV_ASSERT(range);

    size_t from = 0;
    size_t to = 0;
    size_t all = 0;

    if (!parse_content_range(range, &from, &to))
        goto error;

    if (OV_FILE_SUCCESS !=
        ov_file_read_partial(path, &buffer, &size, from, to, &all)) {
        ov_log_error("failed to partial read file %s", path);
        goto error;
    }

    response = ov_http_create_status_string(msg->config, msg->version, 206,
                                            OV_HTTP_PARTIAL_CONTENT);

    if (!ov_http_message_add_header_string(response, "server",
                                           conn->io->config.name))
        goto error;

    if (!ov_http_message_set_date(response))
        goto error;

    if (!ov_http_message_set_content_length(response, size))
        goto error;

    if (to == 0)
        to = all;

    if (!ov_http_message_set_content_range(response, all, from, to))
        goto error;

    if (!ov_http_message_add_header_string(response,
                                           "Access-Control-Allow-Origin", "*"))
        goto error;

    if (!ov_http_message_close_header(response))
        goto error;

    if (add_body) {

        if (!ov_http_message_add_body(
                response, (ov_memory_pointer){.start = buffer, .length = size}))
            goto error;
    }

    if (!ov_io_send(conn->io, conn->socket, (ov_memory_pointer){
        .start = response->buffer->start,
        .length = response->buffer->length
    })) goto error;

    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return true;
error:
    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool process_get(Connection *conn,
                        const ov_http_message *msg) {

    char path[PATH_MAX] = {0};

    ov_http_message *response = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    if (!clean_path(conn, msg, PATH_MAX, path))
        goto error;

    size_t path_len = strlen(path);

    if (path[path_len - 1] == '/')
        strcat(path, "index.html");

    const ov_http_header *range =
        ov_http_header_get(msg->header, msg->config.header.capacity, "Range");

    if (range)
        return answer_range(conn, path, range, msg, true);

    if (OV_FILE_SUCCESS != ov_file_read(path, &buffer, &size)) {
        ov_log_error("failed to read file %s", path);
        goto error;
    }

    const char *ext = NULL;
    char *ptr = path + strlen(path);

    while (ptr[0] != '.') {
        ptr--;
        if (ptr == path)
            break;
    }

    ext = ptr + 1;

    const char *mimetype = ov_mimetype_from_file_extension(ext, strlen(ext));

    response = ov_http_create_status_string(
        conn->io->config.http_message, (ov_http_version){.major = 1, .minor = 1},
        200, OV_HTTP_OK);

    if (!ov_http_message_add_header_string(response, "server",
                                           conn->io->config.name))
        goto error;

    if (!ov_http_message_set_date(response))
        goto error;

    if (!ov_http_message_set_content_length(response, size))
        goto error;

    if (mimetype) {

        if (!ov_http_message_add_content_type(response, mimetype, NULL))
            goto error;

    } else {

        if (!ov_http_message_add_content_type(response, "text/plain", NULL))
            goto error;
    }

    if (!ov_http_message_add_header_string(response, "Accept-Ranges", "bytes"))
        goto error;

    if (!ov_http_message_close_header(response))
        goto error;

    if (!ov_http_message_add_body(
            response, (ov_memory_pointer){.start = buffer, .length = size}))
        goto error;

    if (!ov_io_send(conn->io, conn->socket, (ov_memory_pointer){
        .start = response->buffer->start,
        .length = response->buffer->length
    })) goto error;

    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return true;
error:
    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool process_head(Connection *conn,
                         const ov_http_message *msg) {

    char path[PATH_MAX] = {0};

    ov_http_message *response = NULL;

    uint8_t *buffer = NULL;
    size_t size = 0;

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    if (!clean_path(conn, msg, PATH_MAX, path))
        goto error;

    const ov_http_header *range =
        ov_http_header_get(msg->header, msg->config.header.capacity, "Range");

    if (range)
        return answer_range(conn, path, range, msg, false);

    if (OV_FILE_SUCCESS != ov_file_read(path, &buffer, &size)) {
        ov_log_error("failed to read file %s", path);
        goto error;
    }

    const char *ext = NULL;
    char *ptr = path + strlen(path);

    while (ptr[0] != '.') {
        ptr--;
        if (ptr == path)
            break;
    }

    ext = ptr + 1;

    const char *mimetype = ov_mimetype_from_file_extension(ext, strlen(ext));

    response = ov_http_create_status_string(
        conn->io->config.http_message, (ov_http_version){.major = 1, .minor = 1},
        200, OV_HTTP_OK);

    if (!ov_http_message_add_header_string(response, "server",
                                           conn->io->config.name))
        goto error;

    if (!ov_http_message_set_date(response))
        goto error;

    if (!ov_http_message_set_content_length(response, size))
        goto error;

    if (mimetype) {

        if (!ov_http_message_add_content_type(response, mimetype, NULL))
            goto error;

    } else {

        if (!ov_http_message_add_content_type(response, "text/plain", NULL))
            goto error;
    }

    if (!ov_http_message_add_header_string(response, "Accept-Ranges", "bytes"))
        goto error;

    if (!ov_http_message_close_header(response))
        goto error;

    if (!ov_io_send(conn->io, conn->socket, (ov_memory_pointer){
        .start = response->buffer->start,
        .length = response->buffer->length
    })) goto error;

    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return true;
error:
    response = ov_http_message_free(response);
    buffer = ov_data_pointer_free(buffer);
    return false;
}


/*----------------------------------------------------------------------------*/

static bool process_https_message(Connection *conn, const ov_http_message *msg) {

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    const ov_http_header *header_host = ov_http_header_get_unique(
        msg->header, msg->config.header.capacity, OV_HTTP_KEY_HOST);

    if (!header_host)
        goto error;

    ov_domain *domain = ov_io_get_domain(conn->io, conn->domain);
    if (!domain) goto error;

    if (conn->https.callbacks.callback){

        if (!conn->https.callbacks.callback(
            conn->https.callbacks.userdata,
            conn->socket,
            conn->domain,
            domain->config.path,
            msg)) goto error;

        return true;
    
    } else {

        if (ov_http_is_request(msg, OV_HTTP_METHOD_GET))
            return process_get(conn, msg);

        if (ov_http_is_request(msg, OV_HTTP_METHOD_HEAD))
            return process_head(conn, msg);

        ov_log_debug("HTTP METHOD NOT IMPLEMENTED.");
        goto error;
    }

error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* Answer a request without body and close the connection behind it. */
static bool answer_and_close(Connection *conn, const ov_http_message *msg,
                             uint16_t code, const char *phrase) {

    bool result = false;

    ov_io *self = conn->io;
    const int socket = conn->socket;
    const uint64_t id = conn->id;

    ov_http_message *out =
        ov_http_create_status_string(msg->config, msg->version, code, phrase);

    if (!out || !ov_http_message_set_content_length(out, 0) ||
        !ov_http_message_add_header_string(out, OV_HTTP_KEY_CONNECTION,
                                           "close") ||
        !ov_http_message_close_header(out))
        goto error;

    result = io_send(self, conn,
                     (ov_memory_pointer){.start = out->buffer->start,
                                         .length = out->buffer->length});

    conn = connection_get(self, socket, id);
    if (conn)
        connection_close_after_send(conn);

error:
    ov_http_message_free(out);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool process_handshake(Connection *conn, const ov_http_message *msg,
                              const ov_http_message *response) {

    ov_io *self = conn->io;
    const int socket = conn->socket;
    const uint64_t id = conn->id;

    int length = snprintf(conn->uri, PATH_MAX, "%.*s",
                          (int)msg->request.uri.length, msg->request.uri.start);

    ov_domain *domain = ov_io_get_domain(self, conn->domain);

    /* Without a callback for the uri each message was dropped, the client was
     * connected and never got an answer. */

    if ((length < 0) || (length >= PATH_MAX) || !domain ||
        !domain->event_handler.uri ||
        !ov_dict_get(domain->event_handler.uri, conn->uri)) {

        ov_log_error("no websocket at %s%s - refused socket %i", conn->domain,
                     conn->uri, socket);

        return answer_and_close(conn, msg, 404, OV_HTTP_NOT_FOUND);
    }

    if (!io_send(self, conn,
                 (ov_memory_pointer){.start = response->buffer->start,
                                     .length = response->buffer->length}))
        return false;

    conn = connection_get(self, socket, id);
    if (conn)
        conn->type = OV_IO_WEBSOCKET_CONNECTION;

    return true;
}

/*----------------------------------------------------------------------------*/

static bool process_https(Connection *conn, ov_http_message *msg) {

    OV_ASSERT(conn);
    OV_ASSERT(msg);

    bool result = false;
    bool is_handshake = false;

    ov_http_message *out = NULL;

    if (ov_websocket_process_handshake_request(msg, &out, &is_handshake)) {

        OV_ASSERT(out);
        OV_ASSERT(is_handshake);

        result = process_handshake(conn, msg, out);

    } else if (out) {

        // version not supported, the response tells the one which is

        ov_io *self = conn->io;
        const int socket = conn->socket;
        const uint64_t id = conn->id;

        result = io_send(self, conn,
                         (ov_memory_pointer){.start = out->buffer->start,
                                             .length = out->buffer->length});

        conn = connection_get(self, socket, id);
        if (conn)
            connection_close_after_send(conn);

    } else if (is_handshake) {

        result = answer_and_close(conn, msg, 400, OV_HTTP_BAD_REQUEST);

    } else {

        result = process_https_message(conn, msg);
    }

    ov_http_message_free(out);
    ov_http_message_free(msg);
    return result;
}

/*----------------------------------------------------------------------------*/

static bool process_websocket_input(ov_io *self, int socket, uint64_t id);

/*----------------------------------------------------------------------------*/

/* @returns false if the connection is to be closed */
static bool process_https_input(ov_io *self, int socket, uint64_t id) {

    OV_ASSERT(self);

    ov_http_parser_state state = OV_HTTP_PARSER_ERROR;

    while (true) {

        // MAY have been closed by what was called for the last message

        Connection *conn = connection_get(self, socket, id);

        if (!conn || conn->closing || !conn->io_data.in.buffer)
            return true;

        // what follows the handshake are frames

        if (OV_IO_WEBSOCKET_CONNECTION == conn->type)
            return process_websocket_input(self, socket, id);

        ov_http_message *msg = ov_http_message_pop(
            &conn->io_data.in.buffer, &self->config.http_message, &state);

        switch (state) {

        case OV_HTTP_PARSER_SUCCESS:

            if (!msg)
                return true;

            if (!process_https(conn, msg))
                return false;

            break;

        case OV_HTTP_PARSER_PROGRESS:

            ov_http_message_free(msg);
            return true;

        default:
            return false;
        }
    }
}

/*----------------------------------------------------------------------------*/

/* conn MAY be freed behind this call */
static bool process_wss_control_frame(ov_io *self, Connection *conn,
                                      ov_websocket_frame *frame) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(frame);

    const uint8_t *content = frame->content.start;
    const size_t length = frame->content.length;

    switch (frame->opcode) {

    case OV_WEBSOCKET_OPCODE_PONG:
        return true;

    case OV_WEBSOCKET_OPCODE_PING: {

        // not each ping needs a pong, RFC 6455 5.5.3

        if (conn->io_data.out.bytes > IMPL_MAX_OUT_BYTES_FOR_PONG)
            return true;

        uint8_t pong[2 + 125] = {0x80 | OV_WEBSOCKET_OPCODE_PONG, length};

        OV_ASSERT(length <= 125);
        if (content)
            memcpy(pong + 2, content, length);

        /* Sent as it is: ov_io_send made the frame the content of a text
         * message, the peer never got a pong. */

        return io_send(
            self, conn,
            (ov_memory_pointer){.start = pong, .length = length + 2});
    }

    case OV_WEBSOCKET_OPCODE_CLOSE: {

        uint16_t code = IMPL_WEBSOCKET_CLOSE_NO_STATUS;

        if (1 == length) {

            code = IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR;

        } else if (content) {

            code = (content[0] << 8) | content[1];

            // 1004, 1005 and 1006 MUST NOT be sent, RFC 6455 7.4
            if ((code < 1000) || ((code > 1003) && (code < 1007)) ||
                ((code > 1014) && (code < 3000)) || (code > 4999))
                code = IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR;
        }

        return websocket_close(self, conn, code);
    }

    default:
        return websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR);
    }
}

/*----------------------------------------------------------------------------*/

/* Deliver a complete message. conn MAY be freed behind this call */
static bool websocket_deliver(ov_io *self, Connection *conn,
                              const ov_memory_pointer message) {

    // valid, but no JSON
    if (!message.start || (0 == message.length))
        return true;

    if ((OV_WEBSOCKET_OPCODE_TEXT == conn->websocket.opcode) &&
        !ov_utf8_validate_sequence(message.start, message.length)) {

        ov_log_error("websocket text is no UTF-8 at %i - closing",
                     conn->socket);

        return websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_INVALID_DATA);
    }

    /* A JSON value MAY be contained in more than one message, but it has to
     * be complete at some point. */

    conn->websocket.open_json += message.length;

    if (conn->websocket.open_json >
        self->config.limits.max_websocket_message_bytes) {

        ov_log_error("websocket JSON too large at %i - closing", conn->socket);
        return websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_TOO_BIG);
    }

    if (self->debug.websocket)
        ov_log_debug("IO websocket push to JSON at %i", conn->socket);

    /* We expect only JSON. The connection is closed by json_failure if it is
     * none, so the result is of no interest here. */

    ov_json_io_buffer_push(self->json_io_buffer, conn->socket, message);
    return true;
}

/*----------------------------------------------------------------------------*/

/* conn MAY be freed behind this call */
static bool process_wss_data_frame(ov_io *self, Connection *conn,
                                   const ov_websocket_frame *frame) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(frame);

    const bool first = (OV_WEBSOCKET_FRAGMENTATION_NONE == frame->state) ||
                       (OV_WEBSOCKET_FRAGMENTATION_START == frame->state);

    const bool open =
        (OV_WEBSOCKET_FRAGMENTATION_START == conn->websocket.last) ||
        (OV_WEBSOCKET_FRAGMENTATION_CONTINUE == conn->websocket.last);

    /* A new message MUST NOT start within a fragmented one, and a continuation
     * needs a start. */

    if (first == open) {

        ov_log_error("websocket fragmentation mismatch at %i - closing",
                     conn->socket);

        return websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR);
    }

    conn->websocket.last = frame->state;

    if (first)
        conn->websocket.opcode = frame->opcode;

    if (OV_WEBSOCKET_FRAGMENTATION_NONE == frame->state)
        return websocket_deliver(self, conn, frame->content);

    /* Only the content of the fragments is kept, up to the limit. Each frame
     * was kept in a list without limit. */

    if (!conn->websocket.fragments)
        conn->websocket.fragments = ov_buffer_create(2048);

    ov_buffer *fragments = conn->websocket.fragments;
    if (!fragments)
        return false;

    if (fragments->length + frame->content.length >
        self->config.limits.max_websocket_message_bytes) {

        ov_log_error("websocket message too large at %i - closing",
                     conn->socket);

        return websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_TOO_BIG);
    }

    if ((0 < frame->content.length) &&
        !ov_buffer_push(fragments, (void *)frame->content.start,
                        frame->content.length))
        return false;

    if (OV_WEBSOCKET_FRAGMENTATION_LAST != frame->state)
        return true;

    // taken from the connection, which MAY be closed by the delivery

    conn->websocket.fragments = NULL;

    bool result = websocket_deliver(
        self, conn, (ov_memory_pointer){.start = fragments->start,
                                        .length = fragments->length});

    ov_buffer_free(fragments);
    return result;
}

/*----------------------------------------------------------------------------*/

/* conn MAY be freed behind this call */
static bool process_websocket(ov_io *self, Connection *conn,
                              ov_websocket_frame *frame) {

    OV_ASSERT(self);
    OV_ASSERT(conn);
    OV_ASSERT(frame);

    if (self->debug.websocket)
        ov_log_debug("IO websocket at %i", conn->socket);

    // a client MUST mask each frame, RFC 6455 5.1

    if (!frame->mask || !ov_websocket_frame_unmask(frame)) {

        ov_log_error("WSS frame without mask rejected socket=%i opcode=0x%x",
                     conn->socket, frame->opcode);

        return websocket_close(self, conn, IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR);
    }

    if (frame->opcode >= OV_WEBSOCKET_OPCODE_CLOSE)
        return process_wss_control_frame(self, conn, frame);

    return process_wss_data_frame(self, conn, frame);
}

/*----------------------------------------------------------------------------*/

/* Status code for input which is refused by the parser. */
static uint16_t websocket_refused_code(const ov_io *self,
                                       const ov_buffer *buffer) {

    if (!buffer || (buffer->length < 10) || (127 != (buffer->start[1] & 0x7f)))
        return IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR;

    uint64_t length = 0;
    for (size_t i = 2; i < 10; i++)
        length = (length << 8) | buffer->start[i];

    if (length > self->config.frame.buffer.max_payload_bytes)
        return IMPL_WEBSOCKET_CLOSE_TOO_BIG;

    return IMPL_WEBSOCKET_CLOSE_PROTOCOL_ERROR;
}

/*----------------------------------------------------------------------------*/

/* @returns false if the connection is to be closed */
static bool process_websocket_input(ov_io *self, int socket, uint64_t id) {

    OV_ASSERT(self);

    ov_websocket_parser_state state = OV_WEBSOCKET_PARSER_ERROR;

    while (true) {

        /* The connection MAY have been closed (and freed) by what was called
         * for the last frame: a callback, the failure of a send, or input
         * which is no JSON. It was used here nevertheless. */

        Connection *conn = connection_get(self, socket, id);

        if (!conn || conn->closing || !conn->io_data.in.buffer)
            return true;

        ov_websocket_frame *frame = ov_websocket_frame_pop(
            &conn->io_data.in.buffer, &self->config.frame, &state);

        switch (state) {

        case OV_WEBSOCKET_PARSER_SUCCESS: {

            OV_ASSERT(frame);

            bool result = process_websocket(self, conn, frame);
            ov_websocket_frame_free(frame);

            if (!result)
                return false;

            break;
        }

        case OV_WEBSOCKET_PARSER_PROGRESS:

            ov_websocket_frame_free(frame);
            return true;

        default:

            ov_log_error("WSS frame rejected socket=%i", socket);

            return websocket_close(
                self, conn,
                websocket_refused_code(self, conn->io_data.in.buffer));
        }
    }
}

/*----------------------------------------------------------------------------*/

static bool process_https_io(ov_io *self, Connection *conn, 
    const uint8_t *buffer, size_t size){

    if (!self || !conn || !buffer) return false;

    const int socket = conn->socket;
    const uint64_t id = conn->id;

    bool result = false;

    // the connection will be closed, input is of no interest anymore
    if (conn->closing) return true;

    if (0 == conn->io_data.in.buffer)
        conn->io_data.in.buffer = ov_buffer_create(size);

    if (!ov_buffer_push(conn->io_data.in.buffer, (uint8_t*)buffer, size))
        goto error;

    switch(conn->type){

        case OV_IO_WEB_CONNECTION:
            result = process_https_input(self, socket, id);
            break;
        case OV_IO_WEBSOCKET_CONNECTION:
            result = process_websocket_input(self, socket, id);
            break;
        default:
            goto error;
    }

    if (result) return true;

error:

    // conn MAY be freed already

    if (connection_get(self, socket, id))
        ov_dict_del(self->connections, (void*)(intptr_t)socket);

    return false;
}

/*----------------------------------------------------------------------------*/

/* Let the system notice a peer which is gone without a close (cable, sleep,
 * crash): the connection, and the user logged in with it, stayed for ever. */
static void set_keepalive(int socket) {

    const int on = 1;
    const int idle = IMPL_KEEPALIVE_IDLE_SEC;
    const int interval = IMPL_KEEPALIVE_INTERVAL_SEC;
    const int count = IMPL_KEEPALIVE_COUNT;

#if defined(TCP_KEEPIDLE)
    const int idle_option = TCP_KEEPIDLE;
#else
    const int idle_option = TCP_KEEPALIVE; // macOS
#endif

    if ((0 != setsockopt(socket, IPPROTO_TCP, idle_option, &idle,
                         sizeof(idle))) ||
        (0 != setsockopt(socket, IPPROTO_TCP, TCP_KEEPINTVL, &interval,
                         sizeof(interval))) ||
        (0 != setsockopt(socket, IPPROTO_TCP, TCP_KEEPCNT, &count,
                         sizeof(count))) ||
        (0 != setsockopt(socket, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on))))
        ov_log_warning("no keepalive at socket %i", socket);

#if defined(TCP_USER_TIMEOUT)

    /* No keepalive is sent while data is on its way, which is sent again for
     * about 15 minutes. */

    const unsigned int timeout = 1000 * (idle + interval * count);

    if (0 != setsockopt(socket, IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout,
                        sizeof(timeout)))
        ov_log_warning("no user timeout at socket %i", socket);

#endif
}

/*----------------------------------------------------------------------------*/

static bool accept_https(int socket, uint8_t events, void *data) {

    SSL *ssl = NULL;

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    Connection *listener_conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!listener_conn)
        goto error;

    if ((events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)) {
        close_listener(self, socket);
        goto done;
    }

    if (!(events & OV_EVENT_IO_IN))
        goto error;

    Connection *conn =
        accept_stream_base(self, listener_conn, socket, io_stream_https);
    if (!conn)
        goto error;

    conn->type = OV_IO_WEB_CONNECTION;
    conn->https = listener_conn->https;

    set_keepalive(conn->socket);

    if (listener_conn->tls.ctx) {

        ssl = SSL_new(listener_conn->tls.ctx);

    } else {

        int id = 0;
        if (-1 != self->domain.default_domain)
            id = self->domain.default_domain;

        ssl = SSL_new(self->domain.array[id].context.tls);
    }

    if (!ssl)
        goto unroll;

/*
    if (1 != SSL_set_ciphersuites(ssl, "TLS_AES_256_GCM_SHA384"))
        goto unroll;
*/
    if (1 != SSL_set_fd(ssl, conn->socket))
        goto unroll;

    SSL_set_accept_state(ssl);
    SSL_set_mode(ssl, SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);

    conn->tls.handshaked = false;
    conn->tls.ssl = ssl;

done:
    return true;

unroll:
    ov_dict_del(self->connections, (void *)(intptr_t)socket);

error:
    if (ssl)
        SSL_free(ssl);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool io_stream_https(int socket, uint8_t events, void *data) {

    char errorstring[OV_SSL_ERROR_STRING_BUFFER_SIZE] = {0};
    int errorcode = -1, n = 0;
    Connection *conn = 0;

    ssize_t bytes = 0;

    bool result = false;

    uint8_t buffer[OV_SSL_MAX_BUFFER] = {0};

    ov_io *self = ov_io_cast(data);
    if (!self)
        goto error;

    conn =
        (Connection *)ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn)
        goto error;

    if (!ov_thread_lock_try_lock(&conn->lock)) goto done;

    conn->last_update_usec = ov_time_get_current_time_usecs();

    if ( (events & OV_EVENT_IO_CLOSE) || (events & OV_EVENT_IO_ERR)){
        ov_log_debug("Closing socket %i", socket);
        ov_thread_lock_unlock(&conn->lock);
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        goto done;
    }

    if (!conn->tls.handshaked){

        result = tls_perform_handshake(self, conn);
        goto done;

    }

    if (events & OV_EVENT_IO_OUT){

        if (!conn->io_data.out.buffer)
            conn->io_data.out.buffer = ov_list_queue_pop(conn->io_data.out.queue);

        if (!conn->io_data.out.buffer && conn->closing) {

            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
        }

        if (!conn->io_data.out.buffer ){

            ov_event_loop *loop = self->config.loop;

            if (!loop->callback.set(loop, conn->socket,
                                        OV_EVENT_IO_IN | OV_EVENT_IO_ERR |
                                            OV_EVENT_IO_CLOSE,
                                        self, conn->io_data.callback)){
    
                ov_log_error("failed to reset eventloop, closing socket %i", socket);
                ov_thread_lock_unlock(&conn->lock);
                ov_dict_del(self->connections, (void *)(intptr_t)socket);
                goto done;
            
            }

            result = true;
            goto done;
        
        } else {

            bytes = SSL_write(conn->tls.ssl, 
                conn->io_data.out.buffer->start, 
                conn->io_data.out.buffer->length);

            if (bytes > 0) {

                output_done(conn);
                result = true;
                goto done;
            
            }

            n = SSL_get_error(conn->tls.ssl, bytes);

            switch (n) {
        
                case SSL_ERROR_NONE:
                case SSL_ERROR_WANT_READ:
                case SSL_ERROR_WANT_WRITE:
                    /* retry */
                    result = true;
                    goto done;
                    break;
        
                case SSL_ERROR_WANT_CONNECT:
                case SSL_ERROR_WANT_ACCEPT:
                case SSL_ERROR_WANT_X509_LOOKUP:
                case SSL_ERROR_WANT_ASYNC:
                case SSL_ERROR_WANT_ASYNC_JOB:
                case SSL_ERROR_WANT_CLIENT_HELLO_CB:
                    ov_log_error("SSL return %i? Should never happen here", n);
                    result = true;
                    goto done;
                    break;

                case SSL_ERROR_ZERO_RETURN:
                    // connection close
                    ov_log_debug("SSL returned close.");
                    ov_thread_lock_unlock(&conn->lock);
                    ov_dict_del(self->connections, (void *)(intptr_t)socket);
                    return true;
                    break;
        
                case SSL_ERROR_SYSCALL:
        
                    /* close ? */
                    if (bytes == 0){
                        // connection close
                        ov_log_debug("SSL returned close.");
                        ov_thread_lock_unlock(&conn->lock);
                        ov_dict_del(self->connections, (void *)(intptr_t)socket);
                        return true;
                    }
        
                    if ((0 == errno) || (EAGAIN == errno)){
                        result = true;
                        goto done;
                    }

                    ov_log_error("SSL_ERROR_SYSCALL"
                                 "%d | %s",
                                 errno, strerror(errno));
        
                    ov_log_debug("SSL_ERROR_SYSCALL - closing.");
                    ov_thread_lock_unlock(&conn->lock);
                    ov_dict_del(self->connections, (void *)(intptr_t)socket);
                    return true;
                    break;

                case SSL_ERROR_SSL:
        
                    errorcode = ERR_get_error();
                    ERR_error_string_n(errorcode, errorstring,
                                       OV_SSL_ERROR_STRING_BUFFER_SIZE);
                    ov_log_error("SSL_ERROR_SSL %s at socket %i", errorstring,
                                 conn->socket);
        
                    ov_log_debug("SSL_ERROR_SSL - closing.");
        
                    if (conn->tls.ssl) {
                        SSL_free(conn->tls.ssl);
                        conn->tls.ssl = NULL;
                    }
                    ov_thread_lock_unlock(&conn->lock);
                    ov_dict_del(self->connections, (void *)(intptr_t)socket);
                    return true;
                    break;
        
            }
        }
        // SHOULD NOT COME TO HERE
        OV_ASSERT(1 == 0);
    }
    
    if (!events & OV_EVENT_IO_IN){
        result = true;
        goto done;
    }

    bytes = SSL_read(conn->tls.ssl, buffer, OV_SSL_MAX_BUFFER);

    if (bytes > 0) {

        ov_thread_lock_unlock(&conn->lock);
        return process_https_io(self, conn, buffer, bytes);

    } else if (bytes == 0) {

        ov_thread_lock_unlock(&conn->lock);
        ov_dict_del(self->connections, (void *)(intptr_t)socket);
        return true;


    } else {

        n = SSL_get_error(conn->tls.ssl, bytes);

        switch (n) {
        case SSL_ERROR_NONE:
        case SSL_ERROR_WANT_READ:
        case SSL_ERROR_WANT_WRITE:
        case SSL_ERROR_WANT_CONNECT:
        case SSL_ERROR_WANT_ACCEPT:
        case SSL_ERROR_WANT_X509_LOOKUP:
            break;

        case SSL_ERROR_ZERO_RETURN:
            // connection close
            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
            break;

        case SSL_ERROR_SYSCALL:

            if ((0 == errno) || (EAGAIN == errno)){
                result = true;
                goto done;
            }

            ov_log_error("SSL_ERROR_SYSCALL"
                         "%d | %s",
                         errno, strerror(errno));

            ov_log_debug("SSL_ERROR_SYSCALL - closing.");
            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
            break;

        case SSL_ERROR_SSL:

            errorcode = ERR_get_error();
            ERR_error_string_n(errorcode, errorstring,
                               OV_SSL_ERROR_STRING_BUFFER_SIZE);
            ov_log_error("SSL_ERROR_SSL %s at socket %i", errorstring,
                         conn->socket);

            ov_log_debug("SSL_ERROR_SSL - closing.");

            if (conn->tls.ssl) {
                SSL_free(conn->tls.ssl);
                conn->tls.ssl = NULL;
            }
            ov_thread_lock_unlock(&conn->lock);
            ov_dict_del(self->connections, (void *)(intptr_t)socket);
            return true;
            break;

        }
    }

    /* Try to read again */
done:
    ov_thread_lock_unlock(&conn->lock);
    return result;

error:
    return false;
}

/*----------------------------------------------------------------------------*/

int ov_io_open_https(ov_io *self, ov_io_https_config config){

    if (!self) goto error;

    if (0 == self->domain.size){
        ov_log_error("Cannot open HTTPs port without domains.");
        goto error;
    }

    if (0 == config.socket.host[0])
        goto error;

    config.socket.type = TLS;

    bool (*accept_handler)(int socket, uint8_t events, void *data) = accept_https;

    int listener = ov_socket_create(config.socket, false, NULL);
    if (!ov_socket_ensure_nonblocking(listener))
        goto error;

    Connection *conn = connection_create(self, listener, accept_handler);
    if (!conn) goto error;

    conn->type = OV_IO_LISTENER;
    conn->socket = listener;
    conn->https = config;

    if (!open_listener_ctx(self, conn)){
        ov_dict_del(self->connections, (void*)(intptr_t) socket);
        goto error;
    }

    if (!ov_event_loop_set(self->config.loop, listener,
                           OV_EVENT_IO_IN | OV_EVENT_IO_ERR | OV_EVENT_IO_CLOSE,
                           self, accept_handler)){
        ov_dict_del(self->connections, (void*)(intptr_t) socket);
        goto error;
    }

    ov_log_debug("created HTTPS listener %s:%i", config.socket.host,
                 config.socket.port);

    return listener;

error:
    return -1;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      URI FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

bool ov_io_enable_websocket_events(ov_io *self,
                                       const char *domain,
                                       const char *uri,
                                       void *userdata,
                                       void(*callback)(
                                            void *userdata,
                                            int socket,
                                            ov_json_value *msg)){

    Callback *cb = NULL;
    char *key = NULL;

    if (!self || !domain || !uri || !userdata || !callback) goto error;

    ov_domain *dom = ov_io_get_domain(self, domain);
    if (!dom) goto error;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    if (0 == dom->event_handler.uri)
        dom->event_handler.uri = ov_dict_create(d_config);

    key = ov_string_dup(uri);
    cb = calloc(1, sizeof(Callback));

    if (!key || !cb) goto error;

    if (!ov_dict_set(dom->event_handler.uri, key, cb, NULL)) goto error;

    cb->callback = callback;
    cb->userdata = userdata;

    ov_log_debug("websocket enabled at %s%s", domain, uri);

    return true;
error:
    key = ov_data_pointer_free(key);
    cb = ov_data_pointer_free(cb);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_debug_websocket(ov_io *self, bool on){

    if (!self) return false;

    self->debug.websocket = on;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_io_debug_ssl(ov_io *self, bool on){

    if (!self) return false;

    self->debug.ssl = on;
    return true;
}