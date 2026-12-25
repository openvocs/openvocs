/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
*/
#ifndef ov_io_internal_h
#define ov_io_internal_h

#include "../include/ov_io.h"
#include "../include/ov_domain.h"
#include <ov_http/ov_mimetype.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_arch/ov_arch_pthread.h>
#include <ov_arch/ov_arch_socket.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dir.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_list.h>
#include <ov_base/ov_random.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_net/ov_thread_loop.h>
#include <ov_base/ov_time.h>
#include <ov_base/ov_uri.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_linked_list.h>
#include <math.h>

#include <openssl/conf.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <ov_encryption/ov_pqc.h>

#include <stdatomic.h>

#include <arpa/inet.h>
#include <netdb.h>

#define OV_IO_MAGIC_BYTES 0xf1f0

#define OV_SSL_MAX_BUFFER 16000 // 16kb SSL buffer max
#define OV_SSL_ERROR_STRING_BUFFER_SIZE 200

#define OV_IO_STREAM_BUFFER 65536      // bytes read at once, TCP and local

/* Calls of the input callback for one event of a connection which reads
 * all there is (a close, input buffered within TLS): the rest is read by a
 * deferred action (OV_IO_DEFERRED_READ), so that one peer with a full
 * socket of tiny TLS records does not stall the loop for all others. */
#define OV_IO_INPUT_BUDGET 32
#define OV_IO_SEND_CHUNK_DEFAULT 16384 // min size of the chunks of a send
#define OV_IO_HTTP_STREAM_CHUNK (64 * 1024) // chunked static-file streaming size
#define OV_IO_HTTP_STREAM_BURST (256 * 1024) // max file bytes pumped per loop tick

/* Threads which connect: one waits for all the connects together, up to
 * OV_IO_RESOLVE_THREADS look up host names (which blocks), and one is left
 * to take what comes next. */
#define OV_IO_RESOLVE_THREADS 6
#define OV_IO_CONNECT_THREADS (OV_IO_RESOLVE_THREADS + 2)
/* Time after which the next address of a host is tried in addition to the
 * ones which did not answer yet */
#define OV_IO_CONNECT_NEXT_USEC (250 * 1000)
#define OV_IO_CONNECT_PARALLEL 4 // addresses of a host tried at the same time
/* Time after which the connecting thread looks for new connects, and for an
 * io which is to be freed */
#define OV_IO_CONNECT_SLICE_MSEC 50
#define OV_IO_LOOPBACK_WAIT_MSEC 5     // fast kernel-local loopback wait

/* A timer which could not be set is not tried again with each event */
#define OV_IO_TIMERS_RETRY_USEC (100 * 1000)

/* Time without output taken by the socket after which a connection is
 * closed which has something left to send before its close (see
 * close_after_flush). A peer that does not read is cut off then, one that
 * reads slowly is not. */
#define OV_IO_CLOSE_FLUSH_TIMEOUT_USEC (5 * 1000 * 1000)

/* Time the whole of such a flush has: OV_IO_CLOSE_FLUSH_TOTAL_USEC and a
 * second for each OV_IO_CLOSE_FLUSH_MIN_RATE bytes which wait when it
 * starts. A peer which takes a byte from time to time is cut off then, a
 * large file over a slow line is not. */
#define OV_IO_CLOSE_FLUSH_TOTAL_USEC (60 * 1000 * 1000)
#define OV_IO_CLOSE_FLUSH_MIN_RATE (16 * 1024) // bytes per second

/* Time the peer of a refused request has to read the answer, see linger_start */
#define OV_IO_CLOSE_LINGER_USEC (2 * 1000 * 1000)
/* Maximum discarded bytes while lingering before closing immediately */
#define OV_IO_CLOSE_LINGER_MAX_BYTES (256 * 1024)

/* Short backoff pause for a listener when EMFILE/ENFILE cannot be drained */
#define OV_IO_EMFILE_BACKOFF_USEC (50 * 1000)

/* Cap for exponential auto-reconnect backoff (60 s) */
#define OV_IO_RECONNECT_BACKOFF_MAX_USEC (60ULL * 1000 * 1000)

// certificates of clients of which is known when they were logged last
#define OV_IO_CLIENT_CERTIFICATES 64

#define OV_IO_THREAD_MSG_RECONNECT 123
#define OV_IO_THREAD_MSG_CONNECTED 124
#define OV_IO_THREAD_MSG_RESOLVE 125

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

    /* Unique within the io. The socket is no identity: a callback MAY close
     * the connection and open another one, which gets the same fd (and the
     * allocator MAY hand out the same memory). Whoever called something
     * which MAY have closed the connection looks it up again with
     * connection_get(io, socket, id). */
    uint64_t id;

    ov_thread_lock lock;

    uint64_t created_usec;
    uint64_t last_update_usec;

    /* false until the peer did what is expected of a new connection, see
     * check_connection_timeout */
    bool established;

    /* Address of the peer of an accepted connection (listener != -1) */
    struct sockaddr_storage peer;
    char ip_bucket[64];
    /* "net:<prefix>/48" of an IPv6 peer (counted in ip_counts too), empty
     * for others, see peer_net_bucket */
    char net_bucket[64];
    bool counted_ip;

    /* the peer logged in (ov_io_set_authenticated): not given up for
     * another peer when all connections are taken, see evict_for_peer,
     * and never closed for being idle, see check_connection_timeout */
    bool authenticated;

    /* Messages received completely (HTTP messages, JSON values, websocket
     * messages to an input callback), and since when the connection holds
     * the start of a message without completing one, see
     * check_connection_timeout */
    uint64_t messages;

    struct {

        uint64_t since_usec;
        uint64_t messages;

    } incomplete;

    /* to be closed by run_deferred, nothing is sent or delivered any more */
    bool closing;
    /* drain pending outbound queue before closing (HTTP Connection: close,
     * WebSocket Close echo) */
    bool close_after_flush;

    /* Why the io closes it, told with OV_IO_PEER_CLOSED (peer_reason) */
    ov_io_peer_reason peer_reason;
    bool peer_accepted; // OV_IO_PEER_ACCEPTED was told, CLOSED is due
    uint32_t message_values; // JSON values of the websocket message received
    /* when the flush of close_after_flush is given up, however much the
     * peer took (0: none started), see check_connection_timeout */
    uint64_t flush_deadline_usec;

    /* linger: what the peer still sends is taken before the close, lingering:
     * that is going on, see linger_start */
    bool linger;
    bool lingering;
    size_t linger_bytes;

    /* Slow-reader stall tracking for non-closing connections with pending output */
    uint64_t out_stall_since_usec;
    size_t out_stall_bytes;
    size_t out_stall_file_remaining;

    /* the fd was closed by someone else and belongs to another connection */
    bool fd_stale;

    int socket;
    int listener;
    uint64_t listener_id;

    char domain[PATH_MAX];
    char uri[PATH_MAX];

    ov_io_socket_config config;
    ov_io_https_config https;

    struct {

        bool handshaked;
        bool sni_present;      // peer sent an explicit TLS SNI hostname
        bool peer_verified;    // accepted with a verified client certificate
        bool read_wants_write; // SSL_read is to be repeated when writable
        SSL_CTX *ctx;
        SSL *ssl;

    } tls;

    struct {

        bool (*callback)(int, uint8_t, void *);

        /* state of the registration at the event loop */
        bool registered;
        bool out_enabled;
        bool in_disabled; // registered without input, see in_eof, in_paused

        /* the peer is done sending (EOF during a close_after_flush): the
         * socket is readable forever, so input is not watched any more,
         * see set_events */
        bool in_eof;

        /* HTTP requests of the input wait until the output is sent: a peer
         * which sends requests, but does not read, has one answer in memory
         * at most. Nothing is read meanwhile, see input_pause and
         * tls_event. */
        bool in_paused;

        /* the rest of the input is read by a deferred action, see
         * OV_IO_INPUT_BUDGET */
        bool in_deferred;

        struct {

            ov_buffer *buffer; // in transmission
            size_t offset;     // bytes of buffer which are sent
            size_t bytes;      // bytes waiting, buffer and queue
            size_t accounted_bytes; // bytes accounted in io->total_out_bytes
            ov_list *queue;

        } out;

        struct {

            bool active;
            int fd;
            off_t offset;
            size_t remaining;

            /* The header of the answer with the file is queued: what is
             * sent from here on (the answer of a pipelined request) waits
             * in behind until the file is sent, see io_send. Queued as
             * usual it was sent between two chunks of the file. */
            bool header_queued;
            ov_list *behind;

        } file_stream;

        struct {

            ov_buffer *buffer;

            /* websocket frames: start of the next frame within buffer,
             * the frames before are processed (see
             * process_websocket_input), 0 outside of it */
            size_t offset;

            /* chunks of a HTTP message in buffer parsed already */
            ov_http_parser_progress http;

        } in;

    } io_data;

    struct {

        ov_buffer *fragments; // payload of the fragments of a message
        uint64_t counter;
        uint8_t opcode; // initial opcode of an in-flight fragmented message
        ov_websocket_fragmentation_state last;
        uint64_t ping_window_start_usec;
        uint32_t ping_window_count;

    } websocket;

    uint32_t timer_id;

    /* to be closed by the ov_io_close_userdata with this number */
    uint64_t close_mark;

    /* Its close callbacks run: the next one of io->in_close */
    struct Connection *in_close_next;

} Connection;

/*----------------------------------------------------------------------------*/

typedef struct IoJsonBuffer IoJsonBuffer;

typedef struct Callback {

    void *userdata;
    void (*callback)(void *userdata, int socket, ov_value *msg);
    void (*close)(void *userdata, int socket);
    bool (*input)(void *userdata, int socket, const ov_memory_pointer content);

} Callback;

/*----------------------------------------------------------------------------*/

struct ov_io {

    uint16_t magic_bytes;
    ov_io_config config;

    ov_thread_loop *tloop;

    // set by ov_io_free, nothing is queued for later any more
    atomic_bool freeing;
    bool freeing_active;
    bool free_requested;
    uint32_t callback_depth;
    bool reconnects_lock_init;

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
        uint32_t deferred;

        /* since when reconnects or timeouts could not be set (0: they
         * are), see timers_retry */
        uint64_t lost_usec;

    } timer;

    struct {

        ov_thread_lock lock;
        ov_list *list; // of Reconnect, waiting for the next timer

        /* Reconnects which are with a thread (in flight) are not within
         * the list, but each has a Flight, which was allocated with it: to
         * cancel the ones of some userdata needs no memory, and each is
         * checked before it is used again.
         *
         * The list of flights is used by the thread of the event loop only,
         * which frees those which are done (flights_purge). */

        uint64_t serial;
        struct Flight *flights;
        atomic_size_t in_flight;

        /* With the threads (in flight), used with the lock held: the
         * hosts to look up, the ones to connect, the number of threads
         * which look up, and if there is one which connects. */
        struct Connecting *names;
        struct Connecting *due;
        size_t resolvers;
        bool connector;

    } reconnects;

    /* What is to be done for a connection once the function which is
     * running returned to the event loop (struct deferred) */
    ov_list *deferred;

    /* calls of the input callback per event, OV_IO_INPUT_BUDGET (a member
     * for the tests) */
    size_t input_budget;

    /* Used within the thread of the event loop ONLY. The threads of tloop
     * connect sockets and hand them over to the loop, see handle_in_loop. */
    ov_dict *connections;

    /* The connections whose close callbacks run right now, the innermost
     * first. They are not in connections any more, but the userdata may be
     * torn down by one of these callbacks (closing_forget_userdata). */
    Connection *in_close;

    ov_dict *ip_counts;
    uint64_t accepted_connections;

    /* see ov_io_subscribe_peers */
    struct {
        void *userdata;
        void (*callback)(void *userdata, const ov_io_peer_event *event);
    } peer_subscribers[OV_IO_PEER_SUBSCRIBERS_MAX];
    uint64_t lingering_connections;
    uint64_t evict_gen;
    uint64_t evict_fail_gen;
    uint64_t evict_fail_min_count;
    uint64_t evict_fail_usec;
    uint64_t connection_counter;
    uint64_t close_marks; // calls of ov_io_close_userdata
    size_t total_out_bytes;

    IoJsonBuffer *json_io_buffer;

    /* When it was logged how long the certificates are still valid, see
     * io_certificates_check */
    struct {

        uint64_t all_usec;

        /* of the clients, by a hash of the path: when it was logged, 0 is a
         * free one */
        struct {

            uint64_t path;
            uint64_t usec;

        } client[OV_IO_CLIENT_CERTIFICATES];

    } certificates;

    /* Who is to be told when this io is freed (struct owner) */
    ov_list *owners;
};

/*----------------------------------------------------------------------------*/

struct owner {

    void *userdata;
    void (*io_freed)(void *userdata);
};

/*----------------------------------------------------------------------------*/

typedef enum DeferredAction {

    OV_IO_DEFERRED_CLOSE,
    OV_IO_DEFERRED_CONNECTED,
    OV_IO_DEFERRED_READ // the rest of the input, see OV_IO_INPUT_BUDGET

} DeferredAction;

/*----------------------------------------------------------------------------*/

struct deferred {

    int socket;
    uint64_t id;
    DeferredAction action;
    uint8_t events; // OV_IO_DEFERRED_READ: the events to handle again
};

/*----------------------------------------------------------------------------*/

/* A reconnect which is with a thread, or on its way back to the loop. Whoever
 * holds it sets done as the last thing it does with it. */
typedef struct Flight {

    struct Flight *next;
    ov_io *io;
    const void *userdata;
    atomic_bool cancelled; // set by the loop, see ov_io_close_userdata
    atomic_bool done;      // to be freed by the loop

} Flight;

/*----------------------------------------------------------------------------*/

typedef struct Reconnect {

    ov_io_socket_config config;
    Flight *flight; // allocated with it, NULL once handed on
    bool flying;    // flight is one of io->reconnects.flights
    uint64_t serial;
    uint32_t failures;
    uint64_t next_try_usec;

} Reconnect;

/*----------------------------------------------------------------------------*/

/* One target on its way to a connection, see handle_in_thread */
typedef struct Connecting {

    struct Connecting *next;
    Reconnect *item;

    struct addrinfo *addresses; // of the host, none for a LOCAL one
    struct addrinfo *open;      // the next one to try
    uint64_t open_usec;         // when it is tried

    uint64_t deadline_usec; // LOCAL: tried again until then

    struct {

        int socket; // -1: none
        uint64_t deadline_usec;

    } tries[OV_IO_CONNECT_PARALLEL];

} Connecting;

/*----------------------------------------------------------------------------*/

typedef struct ThreadMsg {

    ov_thread_message public;

    ov_io *io;

    // OV_IO_THREAD_MSG_RECONNECT: the Reconnects to connect, for the threads
    ov_list *list;

    // OV_IO_THREAD_MSG_CONNECTED: a connected socket, for the loop
    int socket;
    ov_io_socket_config config;
    Flight *flight;

} ThreadMsg;

/*----------------------------------------------------------------------------*/

typedef enum HandshakeState {

    OV_IO_HANDSHAKE_DONE,
    OV_IO_HANDSHAKE_AGAIN,
    OV_IO_HANDSHAKE_FAILED

} HandshakeState;

/*----------------------------------------------------------------------------*/

typedef enum {

    RANGE_IGNORE = 0,   // no (supported) range, the whole file is sent
    RANGE_VALID,        // bytes from to last, both included
    RANGE_UNSATISFIABLE // behind the end of the file

} RangeState;

typedef struct DropTarget {

    int socket;
    uint64_t id;

} DropTarget;

struct container1 {

    uint64_t now;
    int listener;
    uint64_t listener_id;
    ov_list *list;
    ov_list *targets;
};

/*----------------------------------------------------------------------------*/

#define OV_IO_INTERNAL __attribute__((visibility("hidden")))

/* Streaming JSON buffer internals (ov_io.c) */
OV_IO_INTERNAL ov_io *ov_io_free_finish(ov_io *self);

static inline void io_enter_scope(ov_io *self) {
    if (self)
        self->callback_depth++;
}

static inline bool io_leave_scope(ov_io *self) {
    if (!self)
        return false;
    if (self->callback_depth > 0)
        self->callback_depth--;
    if ((0 == self->callback_depth) && self->free_requested &&
        !self->freeing_active) {
        ov_io_free_finish(self);
        return true;
    }
    return false;
}

OV_IO_INTERNAL bool io_json_buffer_push(IoJsonBuffer *buf, int socket,
                                        ov_memory_pointer content);
OV_IO_INTERNAL bool io_json_buffer_drop(IoJsonBuffer *buf, int socket);
/* true if the start of a JSON value of the socket is buffered */
OV_IO_INTERNAL bool io_json_buffer_pending(IoJsonBuffer *buf, int socket);
/* Sets the reason the io closes conn for, unless it has one already */
OV_IO_INTERNAL void peer_reason(Connection *conn, ov_io_peer_reason reason);

/* Tells the subscribers of ov_io_subscribe_peers, conn NULL for one refused
 * (peer, reason) */
OV_IO_INTERNAL void peer_tell(ov_io *self, ov_io_peer_event_type type,
                              const Connection *conn,
                              const struct sockaddr_storage *peer,
                              ov_io_peer_reason reason);

OV_IO_INTERNAL size_t io_json_buffer_pending_bytes(IoJsonBuffer *buf,
                                                  int socket);

/* Connection / event loop / reconnect internals (ov_io_connection.c) */
OV_IO_INTERNAL Connection *connection_get(ov_io *self, int socket, uint64_t id);

/* Nothing is called with userdata any more by the connections whose close
 * callbacks run right now, and none of them is queued for a reconnect */
OV_IO_INTERNAL void closing_forget_userdata(ov_io *self, const void *userdata);

/* The connection of socket is not queued for a reconnect once its close
 * callback, which runs right now, returned.
 * @returns false if there is none */
OV_IO_INTERNAL bool closing_forget_reconnect(ov_io *self, int socket);

/* Tries again to set the timers for timeouts and reconnects, if one could not
 * be set when it was due: called with whatever happens at the io, by the
 * thread of the event loop only. */
OV_IO_INTERNAL void timers_retry(ov_io *self);
/* drop the processed input before in.offset (see Connection) */
OV_IO_INTERNAL void connection_input_compact(Connection *conn);
OV_IO_INTERNAL bool defer(ov_io *self, Connection *conn, DeferredAction action);
OV_IO_INTERNAL void close_deferred(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool defer_input(ov_io *self, Connection *conn,
                                uint8_t events);
/* JSON values one websocket message of a connection which is not logged in
 * may have: a browser sends one, a login is one; each is a call of the app */
#define OV_IO_UNAUTHENTICATED_VALUES_MAX 16

OV_IO_INTERNAL void close_after_flush(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool linger_start(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool linger_event(Connection *conn, uint8_t events);
OV_IO_INTERNAL bool set_events(ov_io *self, Connection *conn, bool out);
/* take no more input until the output is sent, and go on afterwards */
OV_IO_INTERNAL bool input_pause(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool input_resume(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool queue_reconnect(ov_io *self, const ov_io_socket_config *config);
/* Reconnects of userdata which are with a thread are given up (no memory is
 * needed). Before the ones of reconnects.list are: a thread which failed looks
 * at this with the lock held, when it queues one again. */
OV_IO_INTERNAL void flights_cancel(ov_io *self, const void *userdata);
/* Frees the flights which are done, or all (no thread runs any more) */
OV_IO_INTERNAL void flights_purge(ov_io *self, bool all);
OV_IO_INTERNAL void *reconnect_free(void *self);
OV_IO_INTERNAL void *connection_free(void *self);
OV_IO_INTERNAL Connection *connection_create(
    ov_io *self, int socket,
    bool (*callback)(int socket, uint8_t events, void *userdata));
OV_IO_INTERNAL ov_thread_message *thread_message_reconnect(ov_io *self);
OV_IO_INTERNAL bool check_connection_timeout(const void *key, void *val,
                                             void *data);
OV_IO_INTERNAL bool run_timeout_check(uint32_t timer, void *data);
OV_IO_INTERNAL uint64_t reconnect_interval(const ov_io *self);
OV_IO_INTERNAL bool run_reconnect(uint32_t timer, void *data);
OV_IO_INTERNAL bool handle_in_thread(ov_thread_loop *self,
                                     ov_thread_message *msg);
OV_IO_INTERNAL ov_thread_loop *start_connect_thread(ov_event_loop *loop,
                                                    ov_io *io);
OV_IO_INTERNAL bool close_listener(ov_io *self, int socket);
OV_IO_INTERNAL bool out_pending(const Connection *conn);
OV_IO_INTERNAL bool io_stream(int socket, uint8_t events, void *data);
OV_IO_INTERNAL bool is_tls(const Connection *conn);
/* Connections per peer (peer_ip_bucket) of accepted connections */
OV_IO_INTERNAL uint64_t ip_bucket_count(ov_io *self, const char *bucket);
OV_IO_INTERNAL bool ip_bucket_inc(ov_io *self, const char *bucket);
OV_IO_INTERNAL void ip_bucket_dec(ov_io *self, const char *bucket);
OV_IO_INTERNAL bool peer_net_bucket(const struct sockaddr_storage *peer,
                                    char *out, size_t out_size);
OV_IO_INTERNAL bool evict_for_peer(ov_io *self, const char *bucket,
                                   const char *net);
OV_IO_INTERNAL bool peer_ip_bucket(const struct sockaddr_storage *peer,
                                   char *out, size_t out_size);
OV_IO_INTERNAL Connection *accept_stream_base(
    ov_io *self, Connection *listener, int socket,
    bool (*callback)(int socket, uint8_t events, void *userdata));
OV_IO_INTERNAL bool accept_stream(int socket, uint8_t events, void *data);
OV_IO_INTERNAL int register_client_connection(ov_io *self, int socket,
                                              ov_io_socket_config config,
                                              bool defer_connected);
OV_IO_INTERNAL void connecting_clear(ov_io *self);
OV_IO_INTERNAL int connect_nonblocking_fast(ov_socket_configuration config,
                                            bool *at_once);
OV_IO_INTERNAL void kick_reconnect(ov_io *self);
OV_IO_INTERNAL void connection_file_stream_close(Connection *conn);
OV_IO_INTERNAL int connection_file_stream_pump(Connection *conn,
                                               size_t *budget);
OV_IO_INTERNAL bool io_send(ov_io *self, Connection *conn,
                            ov_memory_pointer buffer);
OV_IO_INTERNAL void io_out_bytes_sync(ov_io *self, Connection *conn);

/* Certificate files, for ov_domain.c and ov_io_tls.c (ov_io_certificate.c) */

/* Why a call of OpenSSL (or a check of a file before it) failed: the first
 * error OpenSSL queued, without any the errno err. Empties the queue.
 * @returns out or a constant string, never NULL */
OV_IO_INTERNAL const char *io_tls_reason(int err, char *out, size_t size);
/* false with errno set (what is wrong with the file itself is logged) */
OV_IO_INTERNAL bool io_check_regular_readable_file(const char *path,
                                                   bool is_private_key);
OV_IO_INTERNAL bool io_check_readable_dir(const char *path);
/* Certificate chain and its key to ctx, a failure is logged with its reason.
 * name: whose certificate it is, for the log only */
OV_IO_INTERNAL bool io_load_certificate(SSL_CTX *ctx, const char *name,
                                        const char *cert, const char *key);

/* How long the certificates of the domains, the listeners and the clients of
 * self are still valid, once a day (called with each timeout check) */
OV_IO_INTERNAL void io_certificates_check(ov_io *self);
/* ... of a client which is about to connect. Not with each reconnect: once a
 * day, unless it is another certificate. */
OV_IO_INTERNAL void io_client_certificate_log(ov_io *self, SSL_CTX *ctx,
                                              const char *cert);

/* TLS / SNI / domain internals (ov_io_tls.c / ov_domain.c) */
OV_IO_INTERNAL bool ov_domain_init_tls_context(ov_domain *domain);
OV_IO_INTERNAL bool parse_sni_extension(const unsigned char *str,
                                        size_t str_len,
                                        const uint8_t **hostname,
                                        size_t *hostname_length);
OV_IO_INTERNAL bool load_domains(ov_io *self);
OV_IO_INTERNAL bool tls_flush(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool tls_event(int socket, uint8_t events, void *data);
OV_IO_INTERNAL bool io_stream_ssl(int socket, uint8_t events, void *data);
OV_IO_INTERNAL bool io_stream_https(int socket, uint8_t events, void *data);
OV_IO_INTERNAL bool accept_tls(int socket, uint8_t events, void *data);
OV_IO_INTERNAL bool accept_https(int socket, uint8_t events, void *data);
OV_IO_INTERNAL bool open_listener_ctx(ov_io *self, Connection *conn);
OV_IO_INTERNAL HandshakeState tls_perform_client_handshake(Connection *conn,
                                                           bool *want_write);
OV_IO_INTERNAL bool init_ssl_client(ov_io *self, Connection *conn);

/* HTTPS static server internals (ov_io_http.c) */
OV_IO_INTERNAL const char *extract_file_extension(const char *path);
OV_IO_INTERNAL RangeState parse_range(const ov_http_header *range, size_t size,
                                      size_t *from, size_t *last);
OV_IO_INTERNAL bool process_get(Connection *conn,
                                const ov_http_message *msg);
OV_IO_INTERNAL bool process_head(Connection *conn,
                                 const ov_http_message *msg);
/* A request beyond the limit of the input: answered with 431 (its head is not
 * complete) or 413, then closed. Closed without answer, nobody could tell why.
 *
 * @returns false if there is no answer, the connection is to be closed then */
OV_IO_INTERNAL bool refuse_too_large(ov_io *self, Connection *conn);
OV_IO_INTERNAL bool process_https_input(ov_io *self, int socket, uint64_t id);

/* WebSocket framing & dispatch internals (ov_io_websocket.c) */
OV_IO_INTERNAL bool send_websocket_frames(ov_io *self, Connection *conn,
                                          ov_memory_pointer buffer);
OV_IO_INTERNAL bool process_websocket_input(ov_io *self, int socket,
                                            uint64_t id);
/* The requests which waited for the output of a paused connection */
OV_IO_INTERNAL bool process_https_held(ov_io *self, int socket, uint64_t id);
OV_IO_INTERNAL bool process_https_io(ov_io *self, int socket, uint64_t id,
                                     const uint8_t *buffer, size_t size);

#endif /* ov_io_internal_h */
