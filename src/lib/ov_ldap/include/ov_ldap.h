/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_ldap.h
        @author         Markus Töpfer

        @date           2022-03-06


        ------------------------------------------------------------------------
*/
#ifndef ov_ldap_h
#define ov_ldap_h

#include <inttypes.h>
#include <limits.h>
#include <stdint.h>

#include <ov_net/ov_thread_loop.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*---------------------------------------------------------------------------*/

/** Configuration JSON key for the LDAP section. */
#define OV_KEY_LDAP "ldap"
/** Configuration JSON key for the user DN subtree. */
#define OV_KEY_USER_DN_TREE "user_dn_tree"
/** Configuration JSON key for the role DN subtree. */
#define OV_KEY_ROLE_DN_TREE "role_dn_tree"

/*---------------------------------------------------------------------------*/

/** Structure magic byte identifying an ov_ldap instance. */
#define OV_LDAP_MAGIC_BYTE 0x7da6
/** Default LDAP network timeout in microseconds (3 s). */
#define OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC (3000 * 1000)
/**
 * Default worker queue capacity for pending LDAP requests.
 * Each request may block up to the network timeout if the server is silent.
 */
#define OV_LDAP_DEFAULT_THREAD_QUEUE_CAPACITY 100
/** Default lock acquisition timeout for LDAP worker queues in microseconds. */
#define OV_LDAP_DEFAULT_THREAD_LOCK_TIMEOUT_USEC (1000 * 1000)
/** Default number of LDAP worker threads. */
#define OV_LDAP_DEFAULT_THREADS 4

/** Maximum buffer size for user/role DN tree strings. */
#define OV_LDAP_USER_DN_TREE 1000

/** Maximum accepted username length in bytes for authentication requests. */
#define OV_LDAP_USER_MAX 255
/** Maximum accepted password length in bytes for authentication requests. */
#define OV_LDAP_PASSWORD_MAX 1023

/*---------------------------------------------------------------------------*/

/** Opaque/polymorphic asynchronous LDAP authentication client. */
typedef struct ov_ldap ov_ldap;

/*----------------------------------------------------------------------------*/

/** Result of an asynchronous LDAP password authentication request. */
typedef enum ov_ldap_auth_result {

    /** The password (or user) is wrong, or the server refuses the user, e.g.
     * one which is locked. */
    OV_LDAP_AUTH_REJECTED = 0,
    OV_LDAP_AUTH_GRANTED = 1,  /**< Bind succeeded; user authenticated. */
    OV_LDAP_AUTH_ERROR = 2     /**< Not checked, e.g. server not reachable. */

} ov_ldap_auth_result;

/*----------------------------------------------------------------------------*/

/** Completion callback specification for LDAP authentication requests. */
typedef struct ov_ldap_auth_callback {

    void *userdata; /**< Opaque caller context passed to callback. */
    /** Invoked on the event-loop thread once authentication completes. */
    void (*callback)(void *userdata, const char *uuid,
                     ov_ldap_auth_result result);

    /** For later versions, MUST be NULL. */
    void (*reserved[4])(void);

} ov_ldap_auth_callback;

/*---------------------------------------------------------------------------*/

/**
    How the connection to the LDAP server is protected.

    A simple bind sends the password as it is, so the default is StartTLS
    and a bind is never done over a connection without TLS, unless
    OV_LDAP_TLS_NONE is configured explicitly.
*/
typedef enum ov_ldap_tls_mode {

    OV_LDAP_TLS_START = 0, /**< ldap:// with StartTLS (default). */
    OV_LDAP_TLS_LDAPS = 1, /**< ldaps:// implicit TLS. */
    OV_LDAP_TLS_NONE = 2   /**< ldap:// without TLS (cleartext password). */

} ov_ldap_tls_mode;

/*---------------------------------------------------------------------------*/

/** Configuration parameters for ov_ldap_create() and ov_ldap_connect(). */
typedef struct ov_ldap_config {

    ov_event_loop *loop; /**< Event loop receiving async auth callbacks. */

    char time[25]; /**< Optional scheduled daily sync time ("HH:MM:SS"). */

    char host[OV_HOST_NAME_MAX]; /**< LDAP server host or host:port. */

    /** Transport-layer security configuration. */
    struct {

        ov_ldap_tls_mode mode; /**< TLS protection mode. */

        /**
         * Trusted CA certificate configuration for server verification.
         * System defaults are used when both file and path are empty.
         */
        struct {

            char file[PATH_MAX]; /**< Path to a PEM CA bundle file. */
            char path[PATH_MAX]; /**< Path to a directory of hashed CA certs. */

        } ca; /**< CA verification paths. */

    } tls; /**< TLS settings. */

    char user_dn_tree[OV_LDAP_USER_DN_TREE]; /**< Base DN for user lookup/bind. */
    char role_dn_tree[OV_LDAP_USER_DN_TREE]; /**< Base DN for role lookup. */
    char filter[1024];                       /**< Optional LDAP search filter. */
    char user[1024];                         /**< Bind DN for directory sync. */
    char pass[1024];                         /**< Bind password for directory sync. */
    char domain[1024];                       /**< Target openvocs domain name. */
    bool roles;                              /**< Whether to import LDAP roles. */

    /** Network timeout settings. */
    struct {

        uint64_t network_timeout_usec; /**< Per-operation network timeout in microseconds. */

    } timeout; /**< Timeout configuration. */

    ov_thread_loop_config threads; /**< Worker thread-pool configuration. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_ldap_config;

/*---------------------------------------------------------------------------*/

/** Polymorphic LDAP client interface structure. Allocated by the library only:
 * members are appended in later versions. */
struct ov_ldap {

    uint16_t magic_byte; /**< Structure magic identifier (OV_LDAP_MAGIC_BYTE). */
    uint16_t type;       /**< Implementation subtype identifier. */

    ov_ldap_config config; /**< Active client configuration. */

    /* ---------------------------------------------------------------------- */

    /** Virtual destructor freeing the client instance. */
    ov_ldap *(*free)(ov_ldap *self);

    /* ---------------------------------------------------------------------- */

    /** Virtual reconfiguration callback. */
    bool (*reconfigure)(ov_ldap *self, ov_ldap_config config);

    /* ---------------------------------------------------------------------- */

    /** Authentication operations vtable. */
    struct {

        /** Virtual asynchronous password bind operation. */
        bool (*password)(ov_ldap *self, const char *user, const char *password,
                         const char *uuid, ov_ldap_auth_callback callback);

    } authenticate; /**< Authentication methods. */
};

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
    Create a new asynchronous LDAP client with the given configuration.

    To be called by the thread of the event loop config.loop: the creating
    thread is taken as that thread, ov_ldap_reconfigure and
    ov_ldap_authenticate_password are refused from any other one.
    That thread must run the loop as long as the instance lives: once it
    has exited, its thread ID may be reused by a new thread, which then is
    taken for it.
*/
ov_ldap *ov_ldap_create(ov_ldap_config config);

/**
    Free the instance. No callback of a pending request is called any more.

    Blocks the calling thread (the one of the event loop) until the worker
    threads stopped: a worker within a request to a silent server returns
    only when its network operations time out, i.e. after up to about three
    times config.timeout.network_timeout_usec (connect/TLS, bind and the
    search or check, each bounded by it). With TLS, it bounds each read of the socket: a
    server which goes on sending single bytes of a record may take longer.
*/
ov_ldap *ov_ldap_free(ov_ldap *self);
/** Cast an untyped pointer to ov_ldap if magic bytes match. */
ov_ldap *ov_ldap_cast(const void *self);

/*----------------------------------------------------------------------------*/

/**
    Apply a new configuration to a running ov_ldap instance.

    To be called by the thread of the event loop only, like
    ov_ldap_authenticate_password and ov_ldap_free: the check for pending
    requests and the change of the config are not one step for another
    thread which sends a request in between.

    Refused (false, the old config stays in use) while a request is
    pending, with another event loop than the one of ov_ldap_create, if
    the threads cannot be set up with the new config, or from another
    thread than the one which called ov_ldap_create.

    Stops and joins the worker threads like ov_ldap_free, so it blocks the
    event loop as long as a worker waits for a silent server (up to about
    three times the network timeout).

    If the threads cannot be started again at all (false is returned),
    requests are refused by ov_ldap_authenticate_password until they run:
    each request tries to start them again.
*/
bool ov_ldap_reconfigure(ov_ldap *self, ov_ldap_config config);

/*----------------------------------------------------------------------------*/

/**
    Check the password of a user with a simple bind as
    `uid=<user>,<user_dn_tree>`.

    The callback is called once, by the thread of the event loop, with the
    uuid of the request. callback.callback is required, callback.userdata
    is optional. A result the event loop cannot take (it is busy, its queue
    is full) is kept and delivered when the loop handles messages again: it
    is late then, not lost. No callback is called for requests which were
    cancelled (ov_ldap_cancel_userdata) or pending when the instance is
    freed.

    To be called by the thread of the event loop (it sets a timer of the
    loop, which looks for results the loop did not take). Refused from any
    other thread than the one which called ov_ldap_create.

    Refused (false, no callback) are:

     - an empty user or password (a bind without password is an anonymous
       bind, which a server answers with success)
     - a user longer than OV_LDAP_USER_MAX, a password longer than
       OV_LDAP_PASSWORD_MAX
     - an uuid a request is pending for
     - a request when the queue of the threads is full
     - a request while the threads do not run (see ov_ldap_reconfigure)

    Each character of the user which has a meaning within a DN is escaped,
    a user is never able to select another entry than its own.

    Whatever fails before the server checked the password (not reachable, TLS,
    timeout, server busy) is OV_LDAP_AUTH_ERROR: the user is not authenticated,
    but this is no wrong password either.
*/
bool ov_ldap_authenticate_password(ov_ldap *self, const char *user,
                                   const char *password, const char *uuid,
                                   ov_ldap_auth_callback callback);

/*----------------------------------------------------------------------------*/

/**
    Drop each pending request of some userdata, to be called before the
    userdata is freed. The callbacks of these requests are not called.

    @returns the number of requests dropped, -1 on error
*/
int64_t ov_ldap_cancel_userdata(ov_ldap *self, const void *userdata);

/*----------------------------------------------------------------------------*/

/**
    Write `uid=<user>,<tree>` to dn, with the user escaped for a DN
    (RFC 4514).

    @returns false if user or tree are empty, the user contains something
    which is no part of a name (control characters), or the result does
    not fit.
*/
bool ov_ldap_user_dn(char *dn, size_t size, const char *user, const char *tree);

/*----------------------------------------------------------------------------*/

/**
    Create a handle for the server of the config: protocol version 3,
    network timeout, no referrals, and TLS as configured (for
    OV_LDAP_TLS_START the TLS session is started). Nothing is bound yet.

    May block up to the network timeout. To be freed with
    ldap_unbind_ext_s.

    @returns a LDAP *, NULL on error
*/
void *ov_ldap_connect(const ov_ldap_config *config);

/*----------------------------------------------------------------------------*/

/**
    Config from JSON, either the object itself or its member "ldap":

        {
            "host" : "ldap.example.org",
            "tls" : {
                "mode" : "starttls" | "ldaps" | "none",
                "ca" : { "file" : "<path>", "path" : "<path>" }
            },
            "user_dn_tree" : "ou=people,dc=example,dc=org",
            "role_dn_tree" : "...",
            "user" : "...", "password" : "...", "domain" : "...",
            "filter" : "...", "roles" : false, "update_time" : "00:00:00",
            "timeout" : { "network" : <usec> },
            "threads" : { ... }
        }

    A string which does not fit, an unknown TLS mode or a timeout which is
    no positive number is an error: the config returned is empty (no host).
*/
ov_ldap_config ov_ldap_config_from_value(const ov_value *val);

#ifdef __cplusplus
}
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ldap_h */
