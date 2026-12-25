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
        @file           ov_app_internal.h
        @author         Markus Töpfer

        @date           2026-11-06

        Private internal declarations shared across the ov_app implementation
        modules (ov_app_core.c, ov_app_io.c, ov_app_login.c, ov_app_mfa.c).
        Not installed as part of the public header surface.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_internal_h
#define ov_app_internal_h

#include "../include/ov_app.h"
#include "../include/ov_auth.h"
#include "../include/ov_peer_login.h"

#include <ov_arch/ov_arch_compile.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_base64.h>
#include <ov_base/ov_buffer.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_file.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_list.h>
#include <ov_base/ov_node.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_time.h>

#include <ov_auth/ov_auth_throttle.h>
#include "../include/ov_event_cc.h"
#include "../include/ov_event_session.h"
#include <ov_value/ov_value_io_json_buffer.h>
#include <ov_net/ov_timer_keep.h>

#include <errno.h>
#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define MAGIC_BYTES 0x42ee

// Matches MAX_NUM_THREADS in ov_thread_pool.c
#define OV_APP_MAX_THREADS 10
#define OV_APP_DEFAULT_MAX_CONNECTION_BYTES (1024 * 1024)
#define OV_APP_MAX_CONNECTION_BYTES_CAP (64 * 1024 * 1024)
#define OV_APP_AUTH_THROTTLE_BUCKETS 512
#define OV_APP_AUTH_THROTTLE_TTL_USEC ((uint64_t)15 * 60 * 1000 * 1000)
#define OV_APP_MFA_MAX_CLIENT_DATA_CHARS 16384
#define OV_APP_MAX_CLIENT_CHARS 255 // "client" of a login, the key of a session
#define APP_ASYNC_SWEEP_INTERVAL_USEC ((uint64_t)100 * 1000)

/* Messages of the thread loop */
#define APP_MSG_SEND 23        // to the loop: send value
#define APP_MSG_CLOSE 24       // to the loop: close the socket
#define APP_MSG_LDAP 25        // to the loop: check a password with LDAP
#define APP_MSG_BROADCAST 26   // to the loop: send text to the receivers
#define APP_MSG_AUTHENTICATED 27 // to the loop: the peer logged in
#define APP_MSG_UNAUTHENTICATED 28 // to the loop: the peer logged out
#define APP_MSG_LOGIN_RESULT 29 // to the loop: tell who subscribed to logins
#define APP_MSG_INPUT 42       // to the workers: process what is ready
#define APP_MSG_LOGIN 43       // to the login threads: check a password

// Logins waiting for their password check, more are refused
#define LOGIN_QUEUE_CAPACITY 1000

// Failed logins of a connection in a row without a delay
#define LOGIN_FREE_FAILURES 3
#define LOGIN_DELAY_USEC ((uint64_t)1000 * 1000)
#define LOGIN_DELAY_MAX_USEC ((uint64_t)30 * 1000 * 1000)
// Passwords checked at once for one address: many users behind one NAT
// log in at the same time (e.g. after a restart)
#define LOGIN_IP_PENDING_MAX 128

/* What a pending request keeps of its connection, within the message */
#define ASYNC_KEY_CONNECTION "_connection"
/* the peer IP at the start of a pending request, for the throttle */
#define ASYNC_KEY_PEER_IP "_peer_ip"
#define ASYNC_KEY_DOMAIN "_domain"
#define ASYNC_KEY_DROPS "_drops"
/* the id the request is stored with */
#define ASYNC_KEY_ID "_id"

/* Password checks which timed out but may still be under way, and how long
 * they are kept: as long as the throttle keeps a check begun (2 minutes) */
#define LOGIN_LATE_MAX 1024
#define LOGIN_LATE_USEC ((uint64_t)120 * 1000 * 1000)

#define AUTH_KEY_USER "user"
#define AUTH_KEY_PASSWORD "authenticated_password"
#define AUTH_KEY_MFA "authenticated_mfa"
#define AUTH_KEY_MFA_USEC "authenticated_mfa_usec" // when, see below

/* Another authenticator is registered this long after the login with one
 * only: an open connection somebody else took over (an unlocked browser)
 * does not get one of its own, which would outlast the session */
#define OV_APP_MFA_ADD_KEY_USEC (5ULL * 60ULL * 1000ULL * 1000ULL)
#define AUTH_KEY_SESSION "authenticated_session"
#define AUTH_KEY_CHALLENGE "mfa_challenge"
#define AUTH_KEY_CHALLENGE_TYPE "mfa_type"

/* A login at a manager is sent again after this time, doubled each time */
#define PEER_RETRY_FIRST_USEC ((uint64_t)1000 * 1000)
#define PEER_RETRY_MAX_USEC ((uint64_t)60 * 1000 * 1000)

#define MFA_TYPE_CREATE "webauthn.create"
#define MFA_TYPE_GET "webauthn.get"

/*----------------------------------------------------------------------------*/

typedef struct AppAsyncData {

    int socket;
    ov_value *value;

    struct {
        void *userdata;
        void (*callback)(void *userdata, struct AppAsyncData data);
    } timedout;

} AppAsyncData;

typedef struct AppAsyncEntry {

    struct AppAsyncEntry *next; // of the ones expired, while they are told
    uint64_t created_usec;
    uint64_t max_lifetime_usec;
    AppAsyncData data;

} AppAsyncEntry;

typedef struct AppAsyncStore {

    ov_event_loop *loop;
    ov_thread_lock lock;
    bool lock_init;
    ov_dict *dict;
    uint32_t invalidate_timer;

    // called with each sweep, in the event loop, without a lock (or NULL)
    void (*swept)(void *userdata);
    void *userdata;

} AppAsyncStore;

/* Something to be processed for a connection: one of the members */
typedef struct Input {

    struct Input *next;

    ov_buffer *bytes; // as received
    ov_value *event;  // an event

    // result of the password check of a pending request
    struct {

        ov_value *request;
        ov_ldap_auth_result result;

    } auth;

} Input;

typedef struct Connection {

    ov_app *app;
    struct Connection *next_ready;

    /* A socket is used again for the next connection, the id is not (see
     * ov_io_get_connection_id). 0 if the io does not know the socket. */
    int socket;
    uint64_t id;
    char *domain;

    // locked by app->connections.lock

    ov_list *inputs;
    size_t pending_bytes;

    bool scheduled; // some worker has, or will get it
    bool closed;    // not within app->connections.dict any more

    struct {

        bool pending;

        /* name of the pending login, begun at the throttle
         * (ov_auth_throttle_begin) and to be ended there */
        char *user;

    } login;

    // used by the worker the connection is scheduled for

    ov_value_json_stream *buffer;
    bool failed;       // invalid input: to be closed
    bool close_called;

    // events parsed, to be processed one by one
    Input *first_event;
    Input *last_event;
    size_t parsed_events;

    char peer_ip[OV_HOST_NAME_MAX];
    uint16_t peer_port;

    /* accepted by a listener: logged in, or only events registered as
     * public are processed (if login is enabled), see ov_app_enable_login */
    bool accepted;

    bool peer; // sent the password of the services (peer.password_path)

} Connection;

/* Receiver of a broadcast */
typedef struct Receiver {

    int socket;
    uint64_t connection;

} Receiver;

typedef struct AppMessage {

    ov_thread_message public;

    uint64_t connection; // 0 if not known

    // APP_MSG_SEND
    ov_value *value;

    // APP_MSG_LDAP, APP_MSG_LOGIN (secrets kept outside JSON & wiped on free)
    char *id;
    char *user;
    char *password;
    uint64_t deadline_usec;

    // APP_MSG_BROADCAST
    char *text;
    Receiver *receivers;
    size_t count;

    // APP_MSG_LOGIN_RESULT, with user, and the host as text
    ov_app_login login;

} AppMessage;

/* Wakes a worker (APP_MSG_INPUT). Part of the app, so that there is one
 * without any memory left: free gives it back. */
typedef struct WakeMessage {

    ov_thread_message public;
    atomic_bool used;

} WakeMessage;

struct ov_app {

    uint16_t magic_bytes;
    ov_app_config config;

    // the io is used within this thread ONLY, it is not thread safe
    bool has_loop_thread;
    pthread_t loop_thread;

    /* The open connections, by socket.
     *
     * Socket data is changed and dropped with the lock held: once a connection
     * is closed, nothing is stored for its socket on its behalf any more.
     *
     * The lock is never held while some callback is called. */
    struct {

        ov_thread_lock lock;
        bool lock_init;
        ov_dict *dict;

    } connections;

    /* Connections with something to process, first come first served.
     * Locked by connections.lock. */
    struct {

        struct Connection *first;
        struct Connection *last;

        size_t workers; // which are, or will be, busy with it
        bool stop;

        /* One for each worker at most is on its way: it is given back
         * before the worker is none of workers any more */
        WakeMessage wake[OV_APP_MAX_THREADS];

    } ready;

    ov_thread_loop *tloop;

    /* Passwords are checked by threads of their own: it takes long, whoever is
     * logged in must not wait for it. */
    struct {

        ov_thread_loop *tloop;
        atomic_size_t queued;

        /* Checks which timed out, still begun at the throttle: their
         * result is counted when it comes. Locked by connections.lock. */
        struct LateCheck {
            ov_id id;
            char *user;
            char *ip;
            uint64_t since_usec;
        } late[LOGIN_LATE_MAX];
        size_t late_count;

    } login;

    // Unified thread-safe auth throttle (per-socket, per-IP, per-user)
    ov_auth_throttle *throttle;

    struct {

        // MUST be held for any access to dict, NOT while a callback is called
        ov_thread_lock lock;
        bool lock_init;
        ov_dict *dict;

        /* set by ov_app_enable_login: accepted connections not logged in
         * get the public events only */
        bool login_required;

        // set by ov_app_protect_events: what is within dict is not replaced
        bool protected;

        /* set once the first event was processed: the subscriptions are
         * walked without lock from then on, none is removed any more */
        bool started;

        /* First one of a list. A subscription is neither changed nor removed
         * before the app is freed: a list once read is used without lock. */
        struct Subscription *subscriptions;
        struct LoginSubscription *logins; // the same

    } events;

    // data of the sockets (intptr socket -> ov_value*), locked by connections.lock
    ov_dict *clients;

    // authentication state of the sockets, NOT accessible from outside,
    // locked by connections.lock
    ov_dict *logins;

    ov_auth *auth;

    // how often the logins of some user were dropped
    atomic_uint_fast64_t drops;

    // these are NULL with events_in_loop
    AppAsyncStore *async;
    ov_event_session *sessions;

    // login of services
    struct {

        ov_peer_login *check; // of those which connect, NULL if not used

        /* The connections we log in at: socket -> PeerRetry, NULL if not
         * used. Used by the event loop only. */
        ov_dict *retries;
        uint64_t first_usec;
        uint64_t max_usec;

    } peer;

    ov_event_cc *cc; // NULL if not connected, used by the event loop only

};

typedef struct ListenerEvent {

    void *userdata;
    void (*callback)(
        void *userdata, const char *name, int socket, const ov_value *msg);

    // processed before login too
    bool public;

} ListenerEvent;

typedef struct Subscription {

    char *name;
    void *userdata;
    void (*callback)(
        void *userdata, const char *name, int socket, const ov_value *msg);

    struct Subscription *next;

} Subscription;

typedef struct LoginSubscription {

    void *userdata;
    void (*callback)(void *userdata, const ov_app_login *login);

    struct LoginSubscription *next;

} LoginSubscription;

/* The connection this thread currently works for */
typedef struct Context {

    ov_app *app;
    int socket;
    uint64_t connection; // 0 if not known
    const char *domain;

} Context;

typedef enum LoginResult {

    LOGIN_GRANTED,
    LOGIN_REJECTED,
    LOGIN_NOT_CHECKED

} LoginResult;

extern _Thread_local Context ov_app_i_context;

/*----------------------------------------------------------------------------*/
/* Inline utility helpers shared across ov_app modules                        */
/*----------------------------------------------------------------------------*/

/* All locks are held for short only, they are waited for on ETIMEDOUT.
 * Never spin forever on permanent errors (EDEADLK / EINVAL). */
static inline bool lock(ov_thread_lock *l) {

    while (!ov_thread_lock_try_lock(l)) {
        if (ETIMEDOUT != errno) {
            char errbuf[128] = {0};
            ov_log_critical("Fatal lock error: %s",
                            ov_arch_strerror(errno, errbuf, sizeof(errbuf)));
            return false;
        }
        ov_log_warning("lock busy");
    }

    return true;
}

static inline void unlock(ov_thread_lock *l) { ov_thread_lock_unlock(l); }

static inline bool in_loop_thread(const ov_app *self) {

    return self->has_loop_thread &&
           pthread_equal(self->loop_thread, pthread_self());
}

static inline char *wipe_string_free(char *s) {

    if (!s) return NULL;
    ov_arch_explicit_bzero(s, strlen(s));
    return ov_data_pointer_free(s);
}

static inline void wipe_value_secret(ov_value *obj, const char *key) {

    if (!obj || !key) return;

    ov_value *v = ov_value_object_get(obj, key);
    const char *val = ov_value_get_string(v);
    if (val) {
        size_t len = ov_value_get_string_len(v);
        if (len > 0) ov_arch_explicit_bzero((void *)val, len);
    }
    ov_value_object_del(obj, key);
}

static inline void sanitize_log_str(const char *src, char *dst,
                                    size_t dst_size) {

    if (!dst || (0 == dst_size)) return;

    if (!src) {
        snprintf(dst, dst_size, "(null)");
        return;
    }

    size_t i = 0;
    for (; (i + 1 < dst_size) && (0 != src[i]); ++i) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = ((c < 0x20) || (c == 0x7f)) ? '?' : (char)c;
    }
    dst[i] = '\0';
}

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_app_core.c                                   */
/*----------------------------------------------------------------------------*/

ov_dict *ov_app_i_create_value_socket_dict(void);
void ov_app_i_async_data_clear(AppAsyncData *data);
AppAsyncStore *ov_app_i_async_store_create(ov_event_loop *loop,
                                           uint64_t lock_timeout_usec);
AppAsyncStore *ov_app_i_async_store_free(AppAsyncStore *store);
bool ov_app_i_async_set(AppAsyncStore *store, const char *id,
                        AppAsyncData data, uint64_t max_lifetime_usec);
AppAsyncData ov_app_i_async_unset(AppAsyncStore *store, const char *id);

ov_thread_message *ov_app_i_message_free(ov_thread_message *msg);
AppMessage *ov_app_i_message_create(int type, int socket, uint64_t connection);

/* Tell the io the peer of the connection logged in completely, or not any
 * more (from any thread) */
bool ov_app_i_io_authenticated(ov_app *self, int socket, uint64_t connection,
                             bool authenticated);
void ov_app_i_auth_record_authenticated(ov_app *self, int socket,
                                        const char *user);
AppMessage *ov_app_i_message_cast(ov_thread_message *msg);

bool ov_app_i_drop_from_unlocked(ov_dict *store, int socket);
void ov_app_i_drop_socket_data(ov_app *self, int socket);
bool ov_app_i_may_change_unlocked(ov_app *self, int socket);
ov_value *ov_app_i_store_get(ov_app *self, ov_dict *store, int socket);
ov_value *ov_app_i_login_get(ov_app *self, int socket);
bool ov_app_i_login_set(ov_app *self, int socket, ov_value **data);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_app_io.c                                     */
/*----------------------------------------------------------------------------*/

void *ov_app_i_input_free(void *data);
/* Accepted connections not logged in get public events only from now */
void ov_app_i_require_login(ov_app *self);
void ov_app_i_unregister(ov_app *self, const char *name);
void ov_app_i_unsubscribe(ov_app *self, const char *name, void *userdata,
                          void (*callback)(void *userdata, const char *name,
                                           int socket, const ov_value *input));
void ov_app_i_unsubscribe_login(ov_app *self, void *userdata,
                                void (*callback)(void *userdata,
                                                 const ov_app_login *login));

Connection *ov_app_i_connection_create(ov_app *app, int socket, uint64_t id,
                                       const char *domain);
Connection *ov_app_i_connection_free(Connection *self);
void *ov_app_i_connection_removed(void *data);
uint64_t ov_app_i_connection_id_unlocked(ov_app *self, int socket);
uint64_t ov_app_i_connection_id(ov_app *self, int socket);

/* Close the connection id, not whoever got its socket meanwhile.
 * @returns false if it is open still */
bool ov_app_i_close_connection(ov_app *self, int socket, uint64_t id);
bool ov_app_i_connection_is_open(ov_app *self, int socket, uint64_t id);
Connection *ov_app_i_connection_get_unlocked(ov_app *self, int socket,
                                             uint64_t id);
Connection *ov_app_i_ready_pop_unlocked(ov_app *self);
bool ov_app_i_connection_push(ov_app *self, int socket, uint64_t id,
                              Input *input);
/* Wake a worker for connections which are ready, if none could be woken when
 * they were (called every 100 ms). Processes nothing itself. */
void ov_app_i_ready_sweep(void *app);
bool ov_app_i_handle_in_app_thread(ov_thread_loop *tloop,
                                   ov_thread_message *tmsg);
bool ov_app_i_io_broadcast(ov_app *self, const char *text,
                           const Receiver *receivers, size_t count);
bool ov_app_i_handle_in_app_loop(ov_thread_loop *tloop,
                                 ov_thread_message *tmsg);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_app_login.c                                  */
/*----------------------------------------------------------------------------*/

const char *ov_app_i_socket_domain(ov_app *self, int socket);
bool ov_app_i_auth_throttle_is_blocked(ov_app *self, int socket,
                                       const char *user);
bool ov_app_i_auth_peer_is_blocked(ov_app *self, int socket);
void ov_app_i_auth_throttle_record_failure(ov_app *self, int socket,
                                           const char *user);
/* Tell who subscribed to the logins, from any thread. The user is the one the
 * client sent, may be NULL. Locks the connections. */
void ov_app_i_login_tell(ov_app *self, int socket, const char *user,
                         ov_app_login_step step, ov_app_login_result result);
char *ov_app_i_auth_password_user(ov_app *self, int socket);
bool ov_app_i_auth_mfa_passed(ov_app *self, int socket);

/* MFA passed on socket within OV_APP_MFA_ADD_KEY_USEC */
bool ov_app_i_auth_mfa_recent(ov_app *self, int socket);
/* True if users were dropped since drops was read (the login of socket is
 * reset then, see login_outdated): a login checked meanwhile is refused */
bool ov_app_i_login_outdated(ov_app *self, int socket, const char *user,
                             int64_t drops);
/* True once the app processed some event: too late for plugins */
bool ov_app_i_events_started(ov_app *self);
bool ov_app_i_session_init(ov_app *self, const char *client, const char *user,
                           ov_id out);
void ov_app_i_send_auth_error(ov_app *self, int socket, const ov_value *input);
void ov_app_i_process_auth_result(ov_app *self, AppAsyncData adata,
                                  ov_ldap_auth_result result);
void ov_app_i_login_end_closed(ov_app *self, int socket, uint64_t connection,
                               const AppAsyncData *adata);
/* End the login of a result (request with result) which nobody will process:
 * the connection is gone. Does not lock the connections. */
void ov_app_i_login_end_dropped(ov_app *self, const ov_value *request,
                                ov_ldap_auth_result result);
#include "ov_auth_internal.h"
void ov_app_i_login_check_password(ov_app *self, const char *id,
                                   const char *user, const char *pass,
                                   bool use_ldap);
/* The result of a password check which timed out (see async_timedout):
 * ends it at the throttle, a rejected one is counted as a failure.
 * @returns false if no such check is kept */
bool ov_app_i_login_late_end(ov_app *self, const char *id,
                             ov_ldap_auth_result result);
/* A password check not run as its time is over: answers it, if not done
 * by the timeout yet, and ends it */
void ov_app_i_login_expired(ov_app *self, const char *id);
bool ov_app_i_handle_in_login_thread(ov_thread_loop *tloop,
                                     ov_thread_message *tmsg);
bool ov_app_i_data_is_authenticated(const ov_app *self, const ov_value *data);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_app_peer.c                                   */
/*----------------------------------------------------------------------------*/

bool ov_app_i_peer_init(ov_app *self);
void ov_app_i_peer_free(ov_app *self);
void ov_app_i_peer_connected(ov_app *self, int socket);
void ov_app_i_peer_closed(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_app_mfa.c                                    */
/*----------------------------------------------------------------------------*/

bool ov_app_i_auth_store_challenge(ov_app *self, int socket,
                                   const ov_value *mfa, const char *type);
bool ov_app_i_auth_consume_challenge(ov_app *self, int socket,
                                     const ov_value *params, const char *type);
bool ov_app_i_user_has_mfa_credentials(ov_app *self, const char *user);
char *ov_app_i_auth_user_may_register(ov_app *self, int socket,
                                      const ov_value *input);
void ov_app_i_cb_event_login_request_mfa_challenge(void *userdata,
                                                   const char *name, int socket,
                                                   const ov_value *input);
void ov_app_i_cb_event_login_mfa_credential(void *userdata, const char *name,
                                            int socket, const ov_value *input);
void ov_app_i_cb_event_login_request_mfa_login(void *userdata, const char *name,
                                               int socket,
                                               const ov_value *input);
void ov_app_i_cb_event_login_perform_mfa_login(void *userdata, const char *name,
                                               int socket,
                                               const ov_value *input);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_app_internal_h */
