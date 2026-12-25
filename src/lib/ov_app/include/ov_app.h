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
        @file           ov_app.h
        @author         Markus Töpfer

        @date           2026-11-06

        App, multithreaded for any IO input.

        The thread of the event loop receives and sends. Whatever is received
        is parsed, and processed by the callbacks, within limits.threads
        worker threads:

            - Different connections are processed in parallel: a callback is
              called by several threads at once, for different sockets. Data
              shared between sockets is to be locked by the callback.
            - The input of one connection is processed by one thread at a time,
              in the order received.
            - A slow callback delays the input of its own connection only,
              as long as there are more threads.

        The callbacks of the config are called by the event loop.
        An app is to be created and freed in the thread of the event loop.
        ov_app_open_listener, ov_app_open_connection, and
        ov_app_enable_websocket_events must also be called in the thread of
        the event loop.

        Without worker threads (events_in_loop of the config) the callbacks of
        events are called by the event loop, one after the other: for services
        whose work is done by the event loop anyway, e.g. the mixer. Whatever
        they do delays everything else of the loop.

        ------------------------------------------------------------------------
*/
#ifndef ov_app_h
#define ov_app_h

#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_thread_loop.h>
#include <ov_value/ov_value_api.h>
#include <ov_io/ov_io.h>
#include <ov_ldap/ov_ldap.h>
#include <ov_vocs_db/ov_vocs_db.h>
#include <ov_value/ov_value.h>

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque multithreaded application instance handle. */
typedef struct ov_app ov_app;

/** Key for broadcast interests within a socket's data, see ov_app_set_interest. */
#define OV_APP_KEY_INTERESTS "interests"

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_app instance. */
typedef struct ov_app_config {

    ov_event_loop *loop; /**< Event loop driving I/O, timers, and callbacks */
    ov_io *io;           /**< Underlying I/O manager for sockets and WebSockets */
    ov_vocs_db *db;      /**< VOCS database used for authentication and MFA */

    char name[OV_HOST_NAME_MAX]; /**< Application name used for session storage */

    /** Connection lifecycle callbacks invoked on the event loop thread. */
    struct {

        void *userdata;                               /**< Opaque userdata passed to callbacks */
        void (*connected)(void *userdata, int socket); /**< Invoked when an outgoing connection is established */
        void (*close)(void *userdata, int socket);     /**< Invoked when a connection is closed */

    } callbacks; /**< Connection lifecycle callbacks */

    /** Resource, concurrency, and timeout limits (0 selects defaults). */
    struct {

        uint64_t max_lifetime_usec;       /**< Max lifetime of sessions and async entries in microseconds */
        uint64_t threadlock_timeout_usec; /**< Thread lock acquisition timeout in microseconds */
        uint64_t message_queue_capacity;  /**< Max messages queued between event loop and worker threads */
        uint64_t connection_inputs;       /**< Max pending inputs per connection before it is closed */
        size_t max_connection_bytes;      /**< Max buffered/JSON bytes per connection (0 = default 1 MiB) */
        uint64_t response_usec;           /**< Default async response timeout in microseconds */
        size_t threads;                   /**< Worker threads (0 = number of processors) */
        size_t login_threads;             /**< Threads checking passwords against the DB (0 = threads / 2) */
        uint64_t login_usec;              /**< Max time in microseconds to wait for DB password verification */

    } limits; /**< Resource, concurrency, and timeout limits */

    /** Optional LDAP authentication configuration. */
    struct {

        bool enabled;          /**< Enable LDAP password authentication */
        ov_ldap_config config; /**< LDAP server and bind configuration */

    } ldap; /**< Optional LDAP authentication configuration */

    /** Process the events within the event loop, there are no threads then.
     * All functions are to be called by the thread of the event loop, and
     * the app is not to be freed by a callback. There is no login of users
     * (ov_app_enable_login). */
    bool events_in_loop;

    /** Login of services with a password both sides have in a file, see
     * ov_peer_login.h. Empty: not used. */
    struct {

        /** Connections accepted by a listener get the events registered with
         * ov_app_register only once they sent this password. */
        char password_path[PATH_MAX];

        /** Each connection opened is logged in with this password, before
         * callbacks.connected is called. A login which is refused, or not
         * sent as there is no password yet, is sent again after 1 s, doubled
         * up to 60 s. Needs events_in_loop. */
        char login_path[PATH_MAX];

    } peer; /**< Login of services */

    bool mfa; /**< Require WebAuthn MFA in addition to password authentication */

    char session[PATH_MAX]; /**< Directory path for persisted login sessions,
                                 empty: OV_EVENT_SESSIONS_PATH */

    /** Options of the WebAuthn MFA (mfa), 0: the defaults. ov_app reads no
     * JSON config itself: whoever creates the app fills this, e.g. from
     * ov_auth_config_from_value(json).webauthn, which reads
     * "webauthn"/"require_user_verification" (of "auth" or the top level). */
    struct {

        /** Require user verification (PIN, biometrics) of the
         * authenticator, see ov_webauthn_config.require_user_verification.
         * false: user presence is enough. */
        bool require_user_verification;

    } webauthn; /**< Optional WebAuthn MFA verification policy */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_app_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new ov_app instance (must be called on the event loop thread). */
ov_app *ov_app_create(ov_app_config config);

/** Free an ov_app instance (must be called on the event loop thread). */
ov_app *ov_app_free(ov_app *self);

/** Cast a generic pointer to ov_app if its magic bytes match, else NULL. */
ov_app *ov_app_cast(const void *self);

/*----------------------------------------------------------------------------*/

/** Enable WebSocket event handling for a domain and URI (event loop thread). */
bool ov_app_enable_websocket_events(ov_app *self,
                                       const char *domain,
                                       const char *uri);

/*----------------------------------------------------------------------------*/

/**
    Push msg to the worker threads, as if received at socket.

    On success the ownership of msg is transferred,
    on failure msg stays owned by the caller.
*/
bool ov_app_push(ov_app *self, int socket, ov_value *msg);

/*----------------------------------------------------------------------------*/

/**
    Register the callback of an event.

    With login enabled (ov_app_enable_login), it gets the event of a
    connection accepted by a listener only if the peer is logged in
    (ov_app_is_authenticated); else the peer gets an error response
    OV_ERROR_CODE_AUTH. Connections opened with ov_app_open_connection
    are not concerned.

    @param self     app
    @param name     name of the event
    @param userdata given to the callback, not NULL
    @param callback called by a worker thread for each event
    @returns true if registered
*/
bool ov_app_register(ov_app *self, 
                              const char *name, 
                              void *userdata,
                              void (*callback)(void *userdata, const char *name,
                                            int socket, const ov_value *input));

/**
    Register the callback of an event which peers not logged in get too
    (as the events of the login do), see ov_app_register. The callback
    checks itself what such a peer may do.

    @param self     app
    @param name     name of the event
    @param userdata given to the callback, not NULL
    @param callback called by a worker thread for each event
    @returns true if registered
*/
bool ov_app_register_public(ov_app *self, const char *name, void *userdata,
                            void (*callback)(void *userdata, const char *name,
                                             int socket,
                                             const ov_value *input));

/** @returns true if there is a callback for the event name, which the next
 * ov_app_register would replace. */
bool ov_app_is_registered(ov_app *self, const char *name);

/** From now on ov_app_register and ov_app_register_public add events, but do
 * not replace the callback of one any more: they return false instead. */
void ov_app_protect_events(ov_app *self);

/**
    Subscribe to an event somebody else registered, e.g. to tell others about
    it. Any number of subscriptions is possible, until the app is freed.

    The callback is called after the one of the event returned, by the same
    thread. It gets a copy of the event without password and session, any other
    secret (see ov_event_cc_redact) is replaced, e.g. the one of LDAP within a
    configuration. It must not answer the event. It is not called for events
    which are refused, as the peer is not logged in, nor for ones which are
    nested too deep for ov_event_cc_redact.

    NOTE The event is what the peer asked for, not whether this was successful.
    The answer may be sent later, e.g. for a login. After a logout ov_app_get_user
    has no user any more.

    @returns false if there is no such event (yet)
*/
bool ov_app_subscribe(ov_app *self, const char *name, void *userdata,
                      void (*callback)(void *userdata, const char *name,
                                       int socket, const ov_value *input));

/*----------------------------------------------------------------------------*/

/** What a client logged in with */
typedef enum ov_app_login_step {

    OV_APP_LOGIN_PASSWORD = 0,
    OV_APP_LOGIN_SESSION, /**< of a former login, instead of the password */
    OV_APP_LOGIN_MFA      /**< second factor, after the password */

} ov_app_login_step;

/** What became of a login */
typedef enum ov_app_login_result {

    OV_APP_LOGIN_GRANTED = 0, /**< logged in completely */
    OV_APP_LOGIN_REJECTED,    /**< wrong password, session or second factor */
    OV_APP_LOGIN_BLOCKED      /**< not checked: too many failed before */

} ov_app_login_result;

/** Outcome of a login, see ov_app_subscribe_login.
 * Allocated by the library only: members are
 * appended in later versions. */
typedef struct ov_app_login {

    ov_app_login_step step;     /**< what the client logged in with */
    ov_app_login_result result; /**< what became of it */

    const char *user; /**< as sent by the client, empty if it is not known */
    const char *host; /**< IP of the client, empty if it is not known */
    uint16_t port;    /**< 0 if not known: the client was gone already */

} ov_app_login;

/**
    Get the outcome of each login of a client: once it is logged in completely,
    and each failure, also if the client closed the connection meanwhile. With a
    second factor required, the right password alone is not told.

    Not told are logins which could not be checked (DB or LDAP not available,
    timeout), and the ones of services (ov_app_enable_login is for clients).

    The callback is called by the event loop, in order, and must not block.
    Its argument is valid within the callback only. It is possible until the app
    is freed.
*/
bool ov_app_subscribe_login(ov_app *self, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_app_login *login));

/**
    Get the peers of the io of the app: each connection accepted, refused for a
    limit, and closed, with the reason of the io, see ov_io_subscribe_peers.
    For the detection of floods, e.g. by a plugin.

    Within the thread of the event loop, before clients connect (create of a
    plugin). The callback is called by the event loop and must not block; it is
    called until ov_app_unsubscribe_peers, which is to be called before the
    userdata is gone (stop of a plugin).

    @returns false if the app has no io, or it has OV_IO_PEER_SUBSCRIBERS_MAX
*/
bool ov_app_subscribe_peers(ov_app *self, void *userdata,
                            void (*callback)(void *userdata,
                                             const ov_io_peer_event *event));

/** Undo ov_app_subscribe_peers. @returns false if there was none */
bool ov_app_unsubscribe_peers(ov_app *self, void *userdata,
                              void (*callback)(void *userdata,
                                               const ov_io_peer_event *event));

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Close a connection socket.

    NOTE Within an event callback the socket is closed later, by the event loop.
*/
bool ov_app_close(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Get the address of the client of a connection, as it was when it connected.

    Within an event callback it is the one of the connection the event is of:
    false if this one is closed, also if its socket is used by another one.

    @param self     instance pointer
    @param socket   socket of the connection
    @param host     gets the IP, OV_HOST_NAME_MAX bytes
    @param port     optional
    @returns false if there is no such connection, or its address is not known
*/
bool ov_app_get_peer(ov_app *self, int socket, char host[OV_HOST_NAME_MAX],
                     uint16_t *port);

/*----------------------------------------------------------------------------*/

/**
    @returns a number which is unique for each connection, 0 if there is none
    (any more). A socket is the one of another connection as soon as it was
    closed: for whoever wants to do something with it later.
*/
uint64_t ov_app_get_connection_id(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Open a listening socket for incoming connections (event loop thread).

    @returns listener socket descriptor on success, -1 on error
*/
int ov_app_open_listener(ov_app *self, 
    ov_io_socket_config config);

/*----------------------------------------------------------------------------*/

/**
    Open a client connection.

    NOTE The connection is tried at once (see ov_io_open_connection),
    and again in the background with auto reconnect. The socket is
    announced via the connected callback of the app config once connected,
    also if it is returned here already.

    @returns the socket if connected at once, -1 otherwise
*/
int ov_app_open_connection(ov_app *self, 
    ov_io_socket_config config);

/*----------------------------------------------------------------------------*/

/**
    @returns the TLS/HTTP domain of socket, to be freed by the caller, or
    NULL if none is known (thread-safe from worker callbacks)
*/
char *ov_app_get_domain(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Send msg.

    NOTE Within an event callback msg is sent later, by the event loop: true
    tells that it is queued. It is dropped if the connection is closed until
    then, and never sent to another connection with the same socket.
*/
bool ov_app_send(ov_app *self, int socket, const ov_value *msg);

/*----------------------------------------------------------------------------*/

/**
    Connect to some server which logs the events of the app: each one which is
    received or sent is sent there too, without its passwords. Needs
    events_in_loop.

    @returns false without a host
*/
bool ov_app_connect_cc(ov_app *self, ov_io_socket_config config);

/*
 *      ------------------------------------------------------------------------
 *
 *      LOGIN FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Register the events of the login.

    A connection has one login pending at most, others are refused meanwhile.
    After 3 failed logins in a row further ones are refused for a while, which
    gets longer with each (1 to 30 seconds). They are counted for the name, and
    for the address of the client: a login which succeeds forgets the ones of
    the name, the ones of the address are forgotten after some time only (else
    whoever has one account tries the passwords of all others).

    Nothing but too many logins checked at the same time is answered with
    OV_ERROR_CODE_AUTH_BUSY, a password which could not be checked (no LDAP
    server) with OV_ERROR_CODE_AUTH_NOT_CHECKED. Both are no failed logins.

    From then on, a peer of an accepted connection which is not logged in
    gets these events and those of ov_app_register_public only.
*/
bool ov_app_enable_login(ov_app *self);

/*----------------------------------------------------------------------------*/

/**
    Without MFA a connection is authenticated with a password, or with the
    session of a former login. With MFA both, password and MFA are required.
*/
bool ov_app_is_authenticated(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    @returns the user authenticated at socket, to be freed by the caller, or
    NULL if there is none
*/
char *ov_app_get_user(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/** Drop the login of socket, and its session. The connection stays open. */
bool ov_app_logout(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Drop all sessions of a user, to be called when the password of the user
    was changed or the user was disabled: a session logs in without the
    password, as long as it is renewed. (The sessions of a user deleted from
    the DB are dropped with the next use.) Logins of open connections stay.

    @param self app
    @param user id of the user
    @returns number of sessions dropped, 0 also if they could not be dropped
    (logged; ov_app_drop_user tells)
*/
size_t ov_app_drop_sessions(ov_app *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
    Drop all sessions of a user, and close all connections the user is logged in
    at, but the one of the event processed by this thread. A password which is
    checked right now (of any user) is answered with OV_ERROR_CODE_AUTH_BUSY: it
    may be the former one.

    @returns false if some may be left, sessions or connections. The others are
    dropped and closed nevertheless.
*/
bool ov_app_drop_user(ov_app *self, const char *user);

/*----------------------------------------------------------------------------*/

/**
    @returns the user whose password was accepted at socket, to be freed by the
    caller, NULL if there is none. With MFA the user is NOT logged in yet.
*/
char *ov_app_get_password_user(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Remove all authenticators (MFA) of a user, e.g. as they are lost. The next
    one is registered as the first one was, which needs the password only.

    Sessions of the user and logins at other connections end, as they may be
    the ones of whoever has the authenticator now: the connections are closed.
    The connection of the event which is processed by this thread goes back to
    the state after the password, a new authenticator may be registered there.

    NOTE The caller has to check who is allowed to do so.

    @returns false if the user is unknown, or the removal could not be saved
*/
bool ov_app_reset_mfa(ov_app *self, const char *user);

/*
 *      ------------------------------------------------------------------------
 *
 *      SOCKET DATA FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    NOTE The data of a socket is dropped when the connection is closed, after
    the close callback of the app was called.

    NOTE The login is not part of the data, it is neither changed nor dropped
    with it. See ov_app_get_user and ov_app_logout.

    @returns a copy of the data, to be freed by the caller
*/
ov_value *ov_app_get_socket_data(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Optional relying party of the WebAuthn MFA of the logins of the app:
    "webauthn"/"rp_id" and "allowed_origins" of config (or of config
    itself), see ov_webauthn_set_relying_party. Default: none, the domain
    of the login is the RP ID. true for an app without logins or MFA.
    To be called before the app takes logins.
*/
bool ov_app_set_webauthn_relying_party(ov_app *self, const ov_value *config);

/*----------------------------------------------------------------------------*/

/**
    Replace the stored data associated with socket.

    On success ownership of `*data` is transferred to the app and `*data`
    is set to NULL.
*/
bool ov_app_set_socket_data(ov_app *self, int socket, ov_value **data);

/*----------------------------------------------------------------------------*/

/** Drop and free any stored data associated with socket. */
bool ov_app_drop_socket_data(ov_app *self, int socket);

/*----------------------------------------------------------------------------*/

/**
    Set whether socket gets the broadcasts for some interest. Interests are part
    of the data of the socket (OV_APP_KEY_INTERESTS).
*/
bool ov_app_set_interest(ov_app *self, int socket, const char *interest,
                         bool on);

/*----------------------------------------------------------------------------*/

/**
    Send msg to all authenticated connections.

    @returns false if some of them will not get msg. Within an event callback
    msg is sent later, by the event loop: true tells that it is queued.
*/
bool ov_app_broadcast(ov_app *self, const ov_value *msg);

/*----------------------------------------------------------------------------*/

/** Broadcast msg to connections with the given interest, or to all if interest is NULL. */
bool ov_app_broadcast_loop(
    ov_app *self, 
    const ov_value *msg,
    const char *interest);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_app_h */
