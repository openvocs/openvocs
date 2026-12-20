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
*/
#include "ov_io_internal.h"
#include <ov_base/ov_utils.h>

#include <ov_value/ov_value_io_json_buffer.h>

static bool init_config(ov_io_config *config) {

    if (!config || !config->loop)
        goto error;

    if (0 == config->limits.reconnect_interval_usec)
        config->limits.reconnect_interval_usec = 3000000;

    if (0 == config->limits.connect_timeout_usec)
        config->limits.connect_timeout_usec =
            OV_IO_DEFAULT_CONNECT_TIMEOUT_USEC;

    if (0 == config->limits.timeout_usec)
        config->limits.timeout_usec = 3000000;

    if (0 == config->limits.threadlock_timeout_usec)
        config->limits.threadlock_timeout_usec = 300000;

    if (0 == config->limits.max_send_queue_bytes)
        config->limits.max_send_queue_bytes =
            OV_IO_DEFAULT_MAX_SEND_QUEUE_BYTES;

    if (0 == config->limits.max_recv_buffer_bytes)
        config->limits.max_recv_buffer_bytes =
            OV_IO_DEFAULT_MAX_RECV_BUFFER_BYTES;

    if (0 == config->limits.max_websocket_message_bytes)
        config->limits.max_websocket_message_bytes =
            OV_IO_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES;

    if ((0 == config->limits.max_unauthenticated_bytes) ||
        (config->limits.max_unauthenticated_bytes >
         config->limits.max_websocket_message_bytes))
        config->limits.max_unauthenticated_bytes =
            (OV_IO_DEFAULT_MAX_UNAUTHENTICATED_BYTES <
             config->limits.max_websocket_message_bytes)
                ? OV_IO_DEFAULT_MAX_UNAUTHENTICATED_BYTES
                : config->limits.max_websocket_message_bytes;

    if (0 == config->limits.incomplete_timeout_usec)
        config->limits.incomplete_timeout_usec =
            OV_IO_DEFAULT_INCOMPLETE_TIMEOUT_USEC;

    if (0 == config->limits.max_connections)
        config->limits.max_connections = OV_IO_DEFAULT_MAX_CONNECTIONS;

    if (0 == config->limits.max_total_buffer_bytes)
        config->limits.max_total_buffer_bytes =
            OV_IO_DEFAULT_MAX_TOTAL_BUFFER_BYTES;

    if (config->limits.max_send_queue_bytes > SIZE_MAX)
        config->limits.max_send_queue_bytes = SIZE_MAX;

    if (config->limits.max_recv_buffer_bytes > SIZE_MAX)
        config->limits.max_recv_buffer_bytes = SIZE_MAX;

    if (config->limits.max_websocket_message_bytes > SIZE_MAX)
        config->limits.max_websocket_message_bytes = SIZE_MAX;

    if (config->limits.max_total_buffer_bytes > SIZE_MAX)
        config->limits.max_total_buffer_bytes = SIZE_MAX;

    if (0 == config->limits.idle_timeout_usec)
        config->limits.idle_timeout_usec = OV_IO_DEFAULT_IDLE_TIMEOUT_USEC;

    if (0 == config->frame.buffer.max_payload_bytes)
        config->frame.buffer.max_payload_bytes =
            (size_t)config->limits.max_recv_buffer_bytes;

    if (0 == config->name[0])
        strncat(config->name, "io", PATH_MAX - 1);

    /* A HTTP body is limited by ov_http (default
     * OV_HTTP_DEFAULT_MAX_BODY_BYTES, 1 MB) unless http_message.body.max_bytes
     * is configured: it is received before anybody is logged in, so not
     * each connection may hold max_recv_buffer_bytes of it. */

    config->http_message = ov_http_message_config_init(config->http_message);

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      STREAMING JSON BUFFER (ov_value)
 *
 *      ------------------------------------------------------------------------
 */

struct IoJsonBuffer {

    size_t max_bytes;
    void *userdata;
    void (*success)(void *userdata, int socket, ov_value *val);
    void (*failure)(void *userdata, int socket);
    ov_dict *streams;
};

typedef struct io_json_dispatch {
    IoJsonBuffer *buf;
    int socket;
} io_json_dispatch;

/*----------------------------------------------------------------------------*/

static void *io_json_stream_free_cb(void *ptr) {

    return ov_value_json_stream_free(ptr);
}

/*----------------------------------------------------------------------------*/

static bool io_json_on_value(void *userdata, ov_value *val) {

    io_json_dispatch *d = userdata;
    d->buf->success(d->buf->userdata, d->socket, val);
    return true;
}

/*----------------------------------------------------------------------------*/

static IoJsonBuffer *io_json_buffer_create(
    size_t max_bytes, void *userdata,
    void (*success)(void *userdata, int socket, ov_value *val),
    void (*failure)(void *userdata, int socket)) {

    if (!success || !failure) return NULL;

    IoJsonBuffer *buf = calloc(1, sizeof(IoJsonBuffer));
    if (!buf) return NULL;

    buf->max_bytes = max_bytes ? max_bytes : OV_IO_DEFAULT_MAX_WEBSOCKET_MESSAGE_BYTES;
    buf->userdata = userdata;
    buf->success = success;
    buf->failure = failure;

    ov_dict_config cfg = ov_dict_intptr_key_config(255);
    cfg.value.data_function.free = io_json_stream_free_cb;
    buf->streams = ov_dict_create(cfg);
    if (!buf->streams) return ov_data_pointer_free(buf);

    return buf;
}

/*----------------------------------------------------------------------------*/

static IoJsonBuffer *io_json_buffer_free(IoJsonBuffer *buf) {

    if (!buf) return NULL;
    buf->streams = ov_dict_free(buf->streams);
    return ov_data_pointer_free(buf);
}

/*----------------------------------------------------------------------------*/

bool io_json_buffer_drop(IoJsonBuffer *buf, int socket) {

    if (!buf || !buf->streams) return false;
    ov_dict_del(buf->streams, (void *)(intptr_t)socket);
    return true;
}

/*----------------------------------------------------------------------------*/

size_t io_json_buffer_pending_bytes(IoJsonBuffer *buf, int socket) {

    if (!buf || !buf->streams) return 0;

    return ov_value_json_stream_pending(
        ov_dict_get(buf->streams, (void *)(intptr_t)socket));
}

/*----------------------------------------------------------------------------*/

bool io_json_buffer_pending(IoJsonBuffer *buf, int socket) {

    if (!buf || !buf->streams) return false;

    ov_value_json_stream *s = ov_dict_get(buf->streams, (void *)(intptr_t)socket);
    return ov_value_json_stream_pending(s) > 0;
}

/*----------------------------------------------------------------------------*/

bool io_json_buffer_push(IoJsonBuffer *buf, int socket,
                         ov_memory_pointer content) {

    if (!buf || !buf->streams || !content.start) return false;
    if (0 == content.length) return true;

    ov_value_json_stream *s = ov_dict_get(buf->streams, (void *)(intptr_t)socket);
    if (!s) {
        s = ov_value_json_stream_create((ov_value_json_stream_config){
            .max_bytes = buf->max_bytes,
            .mode = OV_VALUE_JSON_STREAM_CONTAINERS,
            .wipe_on_clear = true,
        });
        if (!s) return false;
        if (!ov_dict_set(buf->streams, (void *)(intptr_t)socket, s, NULL)) {
            ov_value_json_stream_free(s);
            return false;
        }
    }

    io_json_dispatch dispatch = {.buf = buf, .socket = socket};
    ov_value_json_stream_status st = ov_value_json_stream_push(
        s, content.start, content.length, io_json_on_value, &dispatch);

    if (OV_VALUE_JSON_STREAM_OK == st || OV_VALUE_JSON_STREAM_STOPPED == st)
        return true;

    buf->failure(buf->userdata, socket);
    return false;
}

/*----------------------------------------------------------------------------*/

static void json_success(void *userdata, int socket, ov_value *val) {

    if (!userdata || !val)
        goto error;

    ov_io *self = (ov_io *)userdata;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn) ov_log_debug("JSON IO - connection gone.");

    if (!self || !conn || conn->closing)
        goto error;

    // see check_connection_timeout
    conn->messages++;

    /* Not logged in: a message of thousands of tiny values ("[][][]...")
     * was as many calls of the login of the app within one turn */
    if ((-1 != conn->listener) && !conn->authenticated &&
        !conn->tls.peer_verified &&
        (++conn->message_values > OV_IO_UNAUTHENTICATED_VALUES_MAX)) {

        ov_log_warning("more than %d JSON values in a message at socket %i "
                       "(not authenticated) - closing",
                       OV_IO_UNAUTHENTICATED_VALUES_MAX, socket);
        peer_reason(conn, OV_IO_PEER_REASON_PROTOCOL);
        close_after_flush(self, conn);
        goto error;
    }

    ov_domain *domain = ov_io_get_domain(self, conn->domain);
    if (!domain) {
        ov_log_debug("JSON IO - domain %s not found", conn->domain);
        goto error;
    }

    Callback *cb = ov_dict_get(domain->event_handler.uri, conn->uri);
    if (!cb) {

        ov_log_debug("JSON IO - domain %s URI %s no callback - closing %i",
                     conn->domain, conn->uri, socket);
        ov_value_free(val);
        ov_io_close(self, socket);
        return;
    }

    void (*function)(void *, int, ov_value *) = cb->callback;
    void *cb_userdata = cb->userdata;

    io_enter_scope(self);
    function(cb_userdata, socket, val);
    io_leave_scope(self);
    return;
error:
    ov_value_free(val);
    return;
}

/*----------------------------------------------------------------------------*/

static void json_failure(void *userdata, int socket) {

    if (!userdata)
        goto error;

    ov_io *self = (ov_io *)userdata;

    ov_log_error("JSON IO failure at %i - closing", socket);
    ov_io_close(self, socket);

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
    self->input_budget = OV_IO_INPUT_BUDGET;
    self->config = config;
    self->domain.default_domain = -1;
    self->evict_gen = 1;
    atomic_init(&self->freeing, false);

    // first, ov_io_free clears it
    uint64_t lock_timeout = self->config.limits.threadlock_timeout_usec;
    if (lock_timeout < 100000)
        lock_timeout = 100000;

    if (!ov_thread_lock_init(&self->reconnects.lock, lock_timeout))
        goto error;
    self->reconnects_lock_init = true;

    if (0 != self->config.domain.path[0]) {

        if (!load_domains(self))
            goto error;
    }

    ov_dict_config d_config = ov_dict_intptr_key_config(255);
    d_config.value.data_function.free = connection_free;

    self->connections = ov_dict_create(d_config);
    {
        ov_dict_config ip_cfg = ov_dict_string_key_config(255);
        ip_cfg.value.data_function.free = ov_data_pointer_free;
        self->ip_counts = ov_dict_create(ip_cfg);
    }

    self->reconnects.list = ov_list_create(
        (ov_list_config){.item.free = ov_data_pointer_free});

    self->reconnects.cancelled =
        ov_list_create((ov_list_config){.item.free = ov_data_pointer_free});

    atomic_init(&self->reconnects.in_flight, 0);

    if (!self->connections || !self->ip_counts || !self->reconnects.list ||
        !self->reconnects.cancelled)
        goto error;

    self->timer.reconnects = ov_event_loop_timer_set(
        self->config.loop, self->config.limits.reconnect_interval_usec, self,
        run_reconnect);

    self->timer.timeouts = ov_event_loop_timer_set(
        self->config.loop, self->config.limits.timeout_usec, self,
        run_timeout_check);

    if ((OV_TIMER_INVALID == self->timer.reconnects) ||
        (OV_TIMER_INVALID == self->timer.timeouts))
        goto error;

    self->tloop = start_connect_thread(config.loop, self);

    if (!ov_thread_loop_reconfigure(
        self->tloop,
        (ov_thread_loop_config){
            .disable_to_loop_queue = false,
            .message_queue_capacity = 1000,
            .lock_timeout_usecs = config.limits.threadlock_timeout_usec,
            .num_threads = OV_IO_CONNECT_THREADS
        })) goto error;

    if ((0 == self->tloop) || (!ov_thread_loop_start_threads(self->tloop))) {
        ov_log_error("Could not start connect thread");
        goto error;
    }

    /* A JSON value left open over several websocket messages was
     * buffered up to the default of the JSON buffer (64 MB), beyond the
     * limit of a websocket message. */
    self->json_io_buffer = io_json_buffer_create(
        self->config.limits.max_websocket_message_bytes, self, json_success,
        json_failure);

    if (!self->json_io_buffer)
        goto error;

    /* Initialize OpenSSL */
    SSL_load_error_strings();
    OpenSSL_add_ssl_algorithms();

    return self;
error:
    ov_io_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

OV_IO_INTERNAL ov_io *ov_io_free_finish(ov_io *self) {

    if (!self || self->freeing_active)
        return NULL;

    self->freeing_active = true;
    self->free_requested = false;

    // nothing is queued for a reconnect or deferred from here on
    atomic_store(&self->freeing, true);

    /* The threads use reconnects.lock, they are stopped before it is
     * cleared. Sockets connected by them, which the loop did not take
     * over yet, are closed with their messages. */
    self->tloop = ov_thread_loop_free(self->tloop);

    /* A thread loop which could not be stopped is not freed, the
     * threads of it still run: everything they use is kept (leaked) */
    if (self->tloop) {
        ov_log_error("%s connect threads still run - not freed",
                     self->config.name);
        self->freeing_active = false;
        return self;
    }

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

    if (OV_TIMER_INVALID != self->timer.deferred) {
        ov_event_loop_timer_unset(self->config.loop, self->timer.deferred,
                                  NULL);
        self->timer.deferred = OV_TIMER_INVALID;
    }

    self->connections = ov_dict_free(self->connections);
    self->ip_counts = ov_dict_free(self->ip_counts);

    self->deferred = ov_list_free(self->deferred);

    // the sockets are closed, the owners are told not to use this io
    struct owner *owner = ov_list_queue_pop(self->owners);

    while (owner) {

        if (owner->io_freed)
            owner->io_freed(owner->userdata);

        owner = ov_data_pointer_free(owner);
        owner = ov_list_queue_pop(self->owners);
    }

    self->owners = ov_list_free(self->owners);

    self->domain.array =
        ov_domain_array_free(self->domain.size, self->domain.array);

    self->reconnects.list = ov_list_free(self->reconnects.list);
    self->reconnects.cancelled = ov_list_free(self->reconnects.cancelled);
    connecting_clear(self);

    self->json_io_buffer = io_json_buffer_free(self->json_io_buffer);

    if (self->reconnects_lock_init)
        ov_thread_lock_clear(&self->reconnects.lock);

    self->magic_bytes = 0;
    self = ov_data_pointer_free(self);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_io *ov_io_free(ov_io *self) {

    if (!ov_io_cast(self))
        return self;

    if (self->freeing_active)
        return NULL;

    // nothing is queued for a reconnect or deferred from here on
    atomic_store(&self->freeing, true);

    if (self->callback_depth > 0) {
        self->free_requested = true;
        return NULL;
    }

    return ov_io_free_finish(self);
}

/*----------------------------------------------------------------------------*/

ov_io *ov_io_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_IO_MAGIC_BYTES)
        return NULL;

    return (ov_io *)data;
}

/*----------------------------------------------------------------------------*/

int ov_io_open_listener(ov_io *self, ov_io_socket_config config) {

    int listener = -1;

    if (!self || atomic_load(&self->freeing))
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

    if ((TLS == config.socket.type) &&
        (0 == config.ssl.certificate.cert[0]) && (0 == self->domain.size)) {

        /* Refused here: the first connection used the context of a domain
         * which does not exist. */

        ov_log_error("TLS listener %s:%i without certificate and without "
                     "domains",
                     config.socket.host, config.socket.port);
        goto error;
    }

    // "only used for clients"
    config.auto_reconnect = false;

    ov_event_loop_reserve_spare_fd();

    listener = ov_socket_create(config.socket, false, NULL);
    if (listener < 0)
        goto error;

    if (!ov_socket_ensure_nonblocking(listener))
        goto error;

    Connection *conn = connection_create(self, listener, accept_handler);
    if (!conn) goto error;

    // closed with the connection from here on
    int socket = listener;
    listener = -1;

    conn->type = OV_IO_LISTENER;
    conn->established = true;
    conn->config = config;

    if (!open_listener_ctx(self, conn)){
        ov_dict_del(self->connections, (void*) (intptr_t) socket);
        goto error;
    }

    if (!set_events(self, conn, false)){

        ov_dict_del(self->connections, (void*) (intptr_t) socket);
         goto error;
    }

    ov_log_debug("created listener %s:%i", config.socket.host,
                 config.socket.port);

    return socket;

error:
    if (-1 != listener)
        close(listener);
    return -1;
}

/*----------------------------------------------------------------------------*/

int ov_io_open_connection(ov_io *self, ov_io_socket_config config) {

    if (!self || atomic_load(&self->freeing))
        goto error;
    if (!config.callbacks.io)
        goto error;

    switch (config.socket.type) {

    case TCP:
    case LOCAL:
    case TLS:
        break;
    default:
        ov_log_error("Socket type unsupported.");
        goto error;
    }

    /* Non-blocking fast-path on the event-loop thread: LOCAL sockets and
     * loopback numeric IP literals connect immediately without DNS I/O;
     * hostnames and remote IPs are handed directly to the reconnect worker
     * thread pool so the event loop never blocks on DNS or remote SYN-ACK. */

    bool at_once = false;
    int socket = connect_nonblocking_fast(config.socket, &at_once);

    if (-1 == socket) {

        /* Tried (again) by a worker thread, which MAY block on DNS/connect.
         * As before this is done once without auto_reconnect, too. */

        if (queue_reconnect(self, &config)) {
            ov_log_debug("enabled async connect/reconnect to %s:%i",
                         config.socket.host, config.socket.port);
            /* Not tried yet: not left for the reconnect interval, as one
             * which was refused is. */
            if (at_once)
                kick_reconnect(self);
        }

        goto error;
    }

    /* The connected callback is NOT called from within this function, but
     * when the caller returned to the event loop: the caller MAY not be
     * ready for it before this function returned. */

    return register_client_connection(self, socket, config, true);

error:
    return -1;
}

/*----------------------------------------------------------------------------*/

static uint64_t value_get_limit(const ov_value *conf, const char *pointer) {

    /* 0 (use the default) for anything which is no positive number of a
     * sane size, the conversion of the double is undefined otherwise */

    const ov_value *v = ov_value_pointer_get(conf, pointer);
    if (ov_value_is_int(v)) {
        int64_t n = ov_value_get_int(v);
        if ((n < 1) || ((uint64_t)n > 1000000000000000ULL))
            return 0;
        return (uint64_t)n;
    }

    if (ov_value_is_double(v)) {
        double number = ov_value_get_double(v);
        if (!(number >= 1.0) || (number > 1e15))
            return 0;
        return (uint64_t)number;
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

static ov_socket_configuration socket_config_from_value(
    const ov_value *object, const ov_socket_configuration default_values) {

    if (!ov_value_is_object(object))
        goto error;

    ov_socket_configuration config = default_values;

    const ov_value *value = ov_value_object_get(object, "type");
    if (value) {
        ov_socket_transport transport =
            ov_socket_transport_from_string(ov_value_get_string(value));
        if (transport == NETWORK_TRANSPORT_TYPE_ERROR)
            goto error;
        config.type = transport;
    }

    /* "host": null is what socket_config_to_value writes for a config
     * without host. It is read as no host given: it was refused, and type
     * and port of the socket were lost with it. */
    value = ov_value_object_get(object, "host");
    if (value && !ov_value_is_null(value)) {
        const char *content = ov_value_get_string(value);
        if (!content)
            goto error;
        size_t len = strlen(content);
        if (len >= OV_HOST_NAME_MAX)
            goto error;
        memcpy(config.host, content, len + 1);
    }

    value = ov_value_object_get(object, "port");
    if (value) {
        if (ov_value_is_int(value)) {
            int64_t port = ov_value_get_int(value);
            if ((port < 0) || (port > UINT16_MAX))
                goto error;
            config.port = (uint16_t)port;
        } else if (ov_value_is_double(value)) {
            double port = ov_value_get_double(value);
            if (!isfinite(port) || (port < 0) || (port > UINT16_MAX) ||
                (port != floor(port)))
                goto error;
            config.port = (uint16_t)port;
        } else {
            goto error;
        }
    }

    return config;
error:
    return default_values;
}

/*----------------------------------------------------------------------------*/

static ov_value *socket_config_to_value(const ov_socket_configuration config) {

    ov_value *object = ov_value_object();
    ov_value *val = NULL;
    if (!object) goto error;

    val = config.host[0] ? ov_value_string(config.host) : ov_value_null();
    if (!val || !ov_value_object_set(object, "host", val))
        goto error;
    val = NULL;

    val = ov_value_int(config.port);
    if (!val || !ov_value_object_set(object, "port", val))
        goto error;
    val = NULL;

    const char *type = ov_socket_transport_to_string(config.type);
    if (!type) goto error;

    val = ov_value_string(type);
    if (!val || !ov_value_object_set(object, "type", val))
        goto error;
    val = NULL;

    return object;
error:
    ov_value_free(val);
    ov_value_free(object);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static bool copy_config_path(char *dst, size_t dst_size, const char *src,
                             const char *field) {

    if (!dst || (0 == dst_size) || !src)
        return true;

    size_t len = strlen(src);
    if (len >= dst_size) {
        ov_log_error("config field %s length %zu exceeds max %zu",
                     field ? field : "", len, dst_size - 1);
        return false;
    }

    memcpy(dst, src, len + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

static uint64_t value_get_size_limit(const ov_value *conf,
                                     const char *pointer) {

    uint64_t v = value_get_limit(conf, pointer);
    if (v > SIZE_MAX)
        v = SIZE_MAX;
    return v;
}

/*----------------------------------------------------------------------------*/

ov_io_config ov_io_config_from_value(const ov_value *input) {

    ov_io_config config = {0};

    const ov_value *conf = ov_value_object_get(input, OV_KEY_IO);
    if (!conf)
        conf = input;

    const char *string = ov_value_get_string(
        ov_value_pointer_get(conf, "/" OV_KEY_DOMAIN "/" OV_KEY_PATH));

    if (string && !copy_config_path(config.domain.path, PATH_MAX, string,
                                    "domain.path"))
        return (ov_io_config){0};

    config.limits.reconnect_interval_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/" OV_KEY_RECONNECT_USEC);

    config.limits.connect_timeout_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/connect_timeout_usec");

    config.limits.threadlock_timeout_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/threadlock_timeout_usec");

    config.limits.timeout_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/" OV_KEY_TIMEOUT_USEC);

    config.limits.max_send_queue_bytes =
        value_get_size_limit(conf, "/" OV_KEY_LIMITS "/max_send_queue_bytes");

    config.limits.max_recv_buffer_bytes =
        value_get_size_limit(conf, "/" OV_KEY_LIMITS "/max_recv_buffer_bytes");

    config.limits.max_websocket_message_bytes = value_get_size_limit(
        conf, "/" OV_KEY_LIMITS "/max_websocket_message_bytes");

    config.limits.incomplete_timeout_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/incomplete_timeout_usec");

    config.limits.max_connections =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/max_connections");

    config.limits.max_connections_per_ip =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/max_connections_per_ip");

    config.limits.max_total_buffer_bytes =
        value_get_size_limit(conf, "/" OV_KEY_LIMITS "/max_total_buffer_bytes");

    config.limits.max_unauthenticated_bytes = value_get_size_limit(
        conf, "/" OV_KEY_LIMITS "/max_unauthenticated_bytes");

    config.limits.idle_timeout_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/idle_timeout_usec");
    config.limits.auth_timeout_usec =
        value_get_limit(conf, "/" OV_KEY_LIMITS "/auth_timeout_usec");

    /* e.g. "http message" : { "body" : { "max" : 4194304 } } */
    const ov_value *http_message =
        ov_value_object_get(conf, OV_KEY_HTTP_MESSAGE);
    if (http_message)
        config.http_message = ov_http_message_config_from_value(http_message);

    return config;
}

/*----------------------------------------------------------------------------*/

ov_io_https_config ov_io_https_config_from_value(const ov_value *input){

    ov_io_https_config config = {0};

    const ov_value *conf = ov_value_object_get(input, "webserver");
    if (!conf)
        conf = input;

    config.socket = socket_config_from_value(
        ov_value_object_get(conf, "socket"), (ov_socket_configuration){0});

    if (ov_value_is_true(ov_value_object_get(conf, "require_origin")))
        config.require_origin = true;

    return config;
}

/*----------------------------------------------------------------------------*/

bool ov_io_close(ov_io *self, int socket) {

    if (!self)
        goto error;

    return ov_dict_del(self->connections, (void *)(intptr_t)socket);

error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_close_if(ov_io *self, int socket, uint64_t id) {

    if (!self)
        return false;

    if (0 == id)
        return ov_io_close(self, socket);

    if (!connection_get(self, socket, id))
        return false;

    return ov_dict_del(self->connections, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

bool ov_io_close_permanent(ov_io *self, int socket) {

    if (!self)
        return false;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (conn)
        conn->config.auto_reconnect = false;

    return ov_dict_del(self->connections, (void *)(intptr_t)socket);
}

/*----------------------------------------------------------------------------*/

struct sockets_of_userdata {

    const void *userdata;
    size_t count;
    DropTarget *entries;
};

/*----------------------------------------------------------------------------*/

static bool collect_sockets_of_userdata(const void *key, void *val,
                                        void *data) {

    if (!key)
        return true;

    Connection *conn = (Connection *)val;
    struct sockets_of_userdata *found = (struct sockets_of_userdata *)data;

    if (!conn || !found)
        return false;

    bool match = (conn->config.callbacks.userdata == found->userdata) ||
                 (conn->https.callbacks.userdata == found->userdata);

    if (!match && (OV_IO_WEBSOCKET_CONNECTION == conn->type) && conn->io &&
        conn->domain[0] && conn->uri[0]) {
        ov_domain *domain = ov_io_get_domain(conn->io, conn->domain);
        if (domain && domain->event_handler.uri) {
            Callback *cb = ov_dict_get(domain->event_handler.uri, conn->uri);
            if (cb && (cb->userdata == found->userdata))
                match = true;
        }
    }

    if (!match)
        return true;

    // closed for good, no reconnect is queued by the close
    conn->config.auto_reconnect = false;

    found->entries[found->count].socket = (int)(intptr_t)key;
    found->entries[found->count].id = conn->id;
    found->count++;
    return true;
}

/*----------------------------------------------------------------------------*/

static void remove_userdata_callbacks_and_owner(ov_io *self,
                                                const void *userdata) {

    // remove any WebSocket URI callbacks bound to this userdata (prevent UAF)
    for (size_t i = 0; i < self->domain.size; i++) {

        ov_dict *uris = self->domain.array[i].event_handler.uri;
        if (!uris)
            continue;

        ov_list *keys = ov_dict_get_keys(uris, NULL);
        if (!keys)
            continue;

        void *iter = keys->iter(keys);
        void *k = NULL;
        while (iter) {
            iter = keys->next(keys, iter, &k);
            if (!k)
                continue;
            Callback *cb = ov_dict_get(uris, k);
            if (cb && (cb->userdata == userdata))
                ov_dict_del(uris, k);
        }
        keys = ov_list_free(keys);
    }

    // no owner any more
    if (self->owners) {

        size_t owners = ov_list_count(self->owners);

        for (size_t i = 0; i < owners; i++) {

            struct owner *owner = ov_list_queue_pop(self->owners);

            if (!owner)
                break;

            if ((owner->userdata == userdata) ||
                !ov_list_queue_push(self->owners, owner))
                owner = ov_data_pointer_free(owner);
        }
    }
}

/*----------------------------------------------------------------------------*/

ssize_t ov_io_close_userdata(ov_io *self, const void *userdata) {

    ov_list *kept = NULL;

    struct sockets_of_userdata found = {.userdata = userdata};

    if (!ov_io_cast(self) || !userdata)
        return -1;

    io_enter_scope(self);

    size_t connections = (size_t)ov_dict_count(self->connections);

    if (0 != connections) {

        found.entries = calloc(connections, sizeof(DropTarget));
        if (!found.entries)
            goto error;

        if (!ov_dict_for_each(self->connections, &found,
                              collect_sockets_of_userdata))
            goto error;

        for (size_t i = 0; i < found.count; i++) {
            if (self->free_requested)
                break;
            if (connection_get(self, found.entries[i].socket,
                               found.entries[i].id)) {
                ov_dict_del(self->connections,
                            (void *)(intptr_t)found.entries[i].socket);
            }
        }
    }

    found.entries = ov_data_pointer_free(found.entries);

    /* Reconnects waiting for their turn: they connected with the userdata
     * again. Those which are with a thread right now are cancelled, see
     * reconnects.cancelled. */

    kept = ov_list_create((ov_list_config){.item.free = ov_data_pointer_free});
    if (!kept)
        goto error;

    if (!ov_thread_lock_lock(&self->reconnects.lock))
        goto error;

    Reconnect *conf = ov_list_queue_pop(self->reconnects.list);

    while (conf) {

        if (conf->config.callbacks.userdata == userdata) {
            conf = ov_data_pointer_free(conf);
        } else if (!ov_list_queue_push(kept, conf)) {
            conf = ov_data_pointer_free(conf);
        }

        conf = ov_list_queue_pop(self->reconnects.list);
    }

    ov_list_free(self->reconnects.list);
    self->reconnects.list = kept;
    kept = NULL;

    if (0 != atomic_load(&self->reconnects.in_flight)) {

        Cancelled *cancelled = calloc(1, sizeof(Cancelled));

        if (cancelled) {

            cancelled->userdata = userdata;
            cancelled->serial = self->reconnects.serial;

            if (!ov_list_queue_push(self->reconnects.cancelled, cancelled))
                cancelled = ov_data_pointer_free(cancelled);
        }

        if (!cancelled) {
            ov_thread_lock_unlock(&self->reconnects.lock);
            goto error;
        }
    }

    ov_thread_lock_unlock(&self->reconnects.lock);

    remove_userdata_callbacks_and_owner(self, userdata);
    io_leave_scope(self);
    return (ssize_t)found.count;

error:
    /* Always detach owner/URI callbacks even on partial failure to prevent UAF
     * when the caller proceeds to free userdata. */
    remove_userdata_callbacks_and_owner(self, userdata);
    ov_data_pointer_free(found.entries);
    ov_list_free(kept);
    io_leave_scope(self);
    return -1;
}

/*----------------------------------------------------------------------------*/

bool ov_io_register_owner(ov_io *self, void *userdata,
                          void (*io_freed)(void *userdata)) {

    struct owner *owner = NULL;

    if (!ov_io_cast(self) || !userdata || !io_freed)
        goto error;

    if (!self->owners)
        self->owners =
            ov_list_create((ov_list_config){.item.free = ov_data_pointer_free});

    if (!self->owners)
        goto error;

    owner = calloc(1, sizeof(struct owner));
    if (!owner)
        goto error;

    owner->userdata = userdata;
    owner->io_freed = io_freed;

    if (!ov_list_queue_push(self->owners, owner))
        goto error;

    return true;

error:
    ov_data_pointer_free(owner);
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_send_to(ov_io *self, int socket, uint64_t id,
                   const ov_memory_pointer buffer) {

    bool result = false;

    if (!self)
        goto error;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn || ((0 != id) && (conn->id != id)) ||
        (OV_IO_LISTENER == conn->type)) {
        goto error;
    }

    if (OV_IO_WEBSOCKET_CONNECTION == conn->type) {
        result = send_websocket_frames(self, conn, buffer);
    } else {
        result = io_send(self, conn, buffer);
    }

    return result;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

bool ov_io_send(ov_io *self, int socket, const ov_memory_pointer buffer) {

    return ov_io_send_to(self, socket, 0, buffer);
}

/*----------------------------------------------------------------------------*/

bool ov_io_poll(ov_io *self, int socket, uint64_t max_usec) {

    const uint64_t id = ov_io_get_connection_id(self, socket);
    Connection *conn = connection_get(self, socket, id);

    if ((0 == id) || !conn || conn->closing || !conn->io_data.callback)
        return false;

    struct pollfd fd = {.fd = socket};

    if (!conn->io_data.in_paused && !conn->io_data.in_eof)
        fd.events |= POLLIN;

    if (out_pending(conn))
        fd.events |= POLLOUT;

    int timeout_ms = INT_MAX;
    if (max_usec <= (uint64_t)INT_MAX * 1000ULL - 999ULL)
        timeout_ms = (int)((max_usec + 999ULL) / 1000ULL);

    int ready = poll(&fd, 1, timeout_ms);

    if (0 > ready)
        return EINTR == errno;

    uint8_t events = 0;

    if (fd.revents & POLLIN)
        events |= OV_EVENT_IO_IN;

    if (fd.revents & POLLOUT)
        events |= OV_EVENT_IO_OUT;

    // what is left to be read first, the read finds the end then
    if ((0 == events) && (0 != fd.revents))
        events = OV_EVENT_IO_CLOSE;

    io_enter_scope(self);

    if (0 != events)
        conn->io_data.callback(socket, events, self);

    // closed by the callback (or io freed re-entrantly)?
    bool alive = false;
    if (!self->free_requested) {
        conn = connection_get(self, socket, id);
        alive = conn && !conn->closing;
    }

    io_leave_scope(self);
    return alive;
}

/*----------------------------------------------------------------------------*/

ov_domain *ov_io_get_domain(ov_io *self, const char *name) {

    if (!self || !name)
        return NULL;

    ov_domain *domain = NULL;
    size_t len = strlen(name);

    for (size_t i = 0; i < self->domain.size; i++) {

        if (self->domain.array[i].config.name.length != len)
            continue;

        if (0 == strncasecmp(
                     (const char *)self->domain.array[i].config.name.start,
                     name, len)) {
            domain = &self->domain.array[i];
            break;
        }
    }

    return domain;
}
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

/*----------------------------------------------------------------------------*/

ov_io_socket_config ov_io_socket_config_from_value(const ov_value *val){

    ov_io_socket_config config = {0};

    const ov_value *conf = val;

    config.socket = socket_config_from_value(
        ov_value_object_get(conf, "socket"), (ov_socket_configuration){0});

    const char *str = NULL;

    str = ov_value_get_string(ov_value_object_get(conf, "domain"));
    if (str && !copy_config_path(config.ssl.domain, PATH_MAX, str, "ssl.domain"))
        return (ov_io_socket_config){0};

    // read first: it was ignored for a config without certificate
    if (ov_value_is_true(ov_value_object_get(conf, "auto_reconnect")))
        config.auto_reconnect = true;

    const ov_value *pqc = ov_value_object_get(conf, "pqc");
    str = ov_value_get_string(pqc);

    if (pqc && !ov_value_is_null(pqc) &&
        (!str || !ov_pqc_policy_from_string(str, &config.ssl.pqc))) {

        // no weaker one than whoever wrote it may have had in mind
        ov_log_error("pqc \"%s\" is none of hybrid, strict, classical - strict "
                     "is used", str ? str : "(no string)");

        config.ssl.pqc = OV_PQC_POLICY_STRICT;
    }

    if (ov_value_is_true(ov_value_object_get(conf, "allow_tls12")))
        config.ssl.allow_tls12 = true;

    if (ov_value_is_true(ov_value_object_get(conf, "no_client_cert")))
        config.ssl.no_client_cert = true;

    const ov_value *vd = ov_value_object_get(conf, "verify_depth");
    if (ov_value_is_int(vd)) {
        int64_t n = ov_value_get_int(vd);
        if ((n >= 0) && (n <= 255))
            config.ssl.verify_depth = (uint8_t)n;
    } else if (ov_value_is_double(vd)) {
        double d = ov_value_get_double(vd);
        if (isfinite(d) && (d >= 0.0) && (d <= 255.0) && (d == floor(d)))
            config.ssl.verify_depth = (uint8_t)d;
    }

    const ov_value *cert = ov_value_object_get(conf, "certificate");
    if (!cert) goto done;

    str = ov_value_get_string(ov_value_object_get(cert, "certificate"));
    if (str && !copy_config_path(config.ssl.certificate.cert, PATH_MAX, str,
                                 "certificate.certificate"))
        return (ov_io_socket_config){0};

    str = ov_value_get_string(ov_value_object_get(cert, "key"));
    if (str && !copy_config_path(config.ssl.certificate.key, PATH_MAX, str,
                                 "certificate.key"))
        return (ov_io_socket_config){0};

    const ov_value *ca = ov_value_object_get(cert, "ca");

    str = ov_value_get_string(ov_value_object_get(ca, "file"));
    if (str && !copy_config_path(config.ssl.ca.file, PATH_MAX, str,
                                 "certificate.ca.file"))
        return (ov_io_socket_config){0};

    str = ov_value_get_string(ov_value_object_get(ca, "path"));
    if (str && !copy_config_path(config.ssl.ca.path, PATH_MAX, str,
                                 "certificate.ca.path"))
        return (ov_io_socket_config){0};

    str = ov_value_get_string(ov_value_object_get(ca, "client_ca"));
    if (str && !copy_config_path(config.ssl.ca.client_ca, PATH_MAX, str,
                                 "certificate.ca.client_ca"))
        return (ov_io_socket_config){0};

done:
    return config;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_io_socket_config_to_value(ov_io_socket_config config){

    ov_value *out = ov_value_object();
    ov_value *val = NULL;
    if (!out) return NULL;

    val = socket_config_to_value(config.socket);
    if (val && !ov_value_object_set(out, "socket", val)) goto error;
    val = NULL;

    if (0 != config.ssl.domain[0]){
        val = ov_value_string(config.ssl.domain);
    } else {
        val = ov_value_null();
    }
    if (!val || !ov_value_object_set(out, "domain", val)) goto error;
    val = NULL;

    ov_value *cert = ov_value_object();
    if (!cert || !ov_value_object_set(out, "certificate", cert)) {
        ov_value_free(cert);
        goto error;
    }

    if (0 != config.ssl.certificate.cert[0]){
        val = ov_value_string(config.ssl.certificate.cert);
    } else {
        val = ov_value_null();
    }
    if (!val || !ov_value_object_set(cert, "certificate", val)) goto error;
    val = NULL;

    if (0 != config.ssl.certificate.key[0]){
        val = ov_value_string(config.ssl.certificate.key);
    } else {
        val = ov_value_null();
    }
    if (!val || !ov_value_object_set(cert, "key", val)) goto error;
    val = NULL;

    ov_value *ca = ov_value_object();
    if (!ca || !ov_value_object_set(cert, "ca", ca)) {
        ov_value_free(ca);
        goto error;
    }

    if (0 != config.ssl.ca.file[0]){
        val = ov_value_string(config.ssl.ca.file);
    } else {
        val = ov_value_null();
    }
    if (!val || !ov_value_object_set(ca, "file", val)) goto error;
    val = NULL;

    if (0 != config.ssl.ca.path[0]){
        val = ov_value_string(config.ssl.ca.path);
    } else {
        val = ov_value_null();
    }
    if (!val || !ov_value_object_set(ca, "path", val)) goto error;
    val = NULL;

    if (0 != config.ssl.ca.client_ca[0]){
        val = ov_value_string(config.ssl.ca.client_ca);
    } else {
        val = ov_value_null();
    }
    if (!val || !ov_value_object_set(ca, "client_ca", val)) goto error;
    val = NULL;

    if (config.auto_reconnect){
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }
    if (!val || !ov_value_object_set(out, "auto_reconnect", val)) goto error;
    val = NULL;

    val = ov_value_string(ov_pqc_policy_to_string(config.ssl.pqc));
    if (!val || !ov_value_object_set(out, "pqc", val)) goto error;
    val = NULL;

    val = config.ssl.allow_tls12 ? ov_value_true() : ov_value_false();
    if (!val || !ov_value_object_set(out, "allow_tls12", val)) goto error;
    val = NULL;

    val = config.ssl.no_client_cert ? ov_value_true() : ov_value_false();
    if (!val || !ov_value_object_set(out, "no_client_cert", val)) goto error;
    val = NULL;

    val = ov_value_number(config.ssl.verify_depth);
    if (!val || !ov_value_object_set(out, "verify_depth", val)) goto error;
    val = NULL;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;

}

/*----------------------------------------------------------------------------*/

const char *ov_io_get_socket_domain(ov_io *self, int socket){

    if (!self) goto error;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);
    if (!conn) goto error;

    return conn->domain;
error:
    return NULL;

}

/*----------------------------------------------------------------------------*/

bool ov_io_set_authenticated(ov_io *self, int socket, uint64_t id,
                             bool authenticated) {

    if (!self)
        return false;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);

    if (!conn || ((0 != id) && (conn->id != id)) || (-1 == conn->listener))
        return false;

    conn->authenticated = authenticated;
    self->evict_gen++;
    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_io_is_accepted(ov_io *self, int socket, uint64_t id) {

    if (!self) return false;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);

    return conn && ((0 == id) || (id == conn->id)) && (-1 != conn->listener);
}

/*----------------------------------------------------------------------------*/

uint64_t ov_io_get_connection_id(ov_io *self, int socket) {

    if (!self) return 0;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);

    return conn ? conn->id : 0;
}

/*----------------------------------------------------------------------------*/

size_t ov_io_get_send_queue(ov_io *self, int socket) {

    if (!self) return 0;

    Connection *conn = ov_dict_get(self->connections, (void *)(intptr_t)socket);

    return conn ? conn->io_data.out.bytes : 0;
}
