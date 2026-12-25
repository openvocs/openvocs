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
        @file           ov_ldap.c
        @author         Markus Töpfer

        @date           2022-03-06


        ------------------------------------------------------------------------
*/
#include "../include/ov_ldap.h"
#include <ctype.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <ldap.h>
#include <ov_arch/ov_arch_memory.h>
#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_list.h>
#include <ov_base/ov_utils.h>
#include <ov_net/ov_timer_keep.h>

#define IMPL_DEFAULT_TYPE 0x0001
#define IMPL_DN_LENGTH (3 * OV_LDAP_USER_MAX + OV_LDAP_USER_DN_TREE + 8)
#define IMPL_URL_LENGTH (OV_HOST_NAME_MAX + 16)
#define IMPL_UUID_MAX 255

#define IMPL_MESSAGE_AUTHENTICATE (OV_THREAD_MESSAGE_START_USER_TYPES + 0x1da)

typedef struct StoredCallback {

    ov_ldap_auth_callback cb;
    uint64_t request_id;

} StoredCallback;

typedef struct Ldap {

    ov_ldap public;

    ov_thread_loop *thread_loop;

    /* Pending requests, uuid -> StoredCallback. */
    pthread_mutex_t store_lock;
    bool store_lock_init;
    ov_dict *store;

    /* Monotonic ID to distinguish cancelled/reused UUIDs. */
    uint64_t next_request_id;

    /* Requests which are with the threads or on their way back, counted
     * by their messages (see auth_message_free).
     *
     * The queue to the threads is a ringbuffer, which never refuses a
     * message: if it is full, the oldest message is dropped. The caller of
     * that request never got a result, so no more requests are accepted
     * than the queue is able to keep. */
    atomic_size_t in_flight;

    /* Results the loop did not take (its queue was full for longer than a
     * thread waits), oldest first, see result_keep. Guarded by store_lock.
     * They still count as in_flight. */
    struct {
        struct AuthMessage *first;
        struct AuthMessage *last;
    } parked;

    /* Sends the parked results from time to time, see cb_parked_retry.
     * Of the event loop: touched by the loop thread only. Set while
     * requests are in flight only (parked_retry_arm): a result is parked
     * for one of them, an idle instance has no timer. */
    uint32_t parked_retry_timer;

    /* The threads could not be started again by a reconfigure: nobody
     * takes a request, see threads_restart. Loop thread only. */
    bool threads_down;

    /* The thread of the event loop: the one which created the instance
     * (ov_ldap_create). Reconfigure and authenticate are refused from any
     * other thread. Set before any other thread can know the instance. It
     * was learnt from the first callback of the loop, before which every
     * thread was let through. */
    pthread_t loop_thread;

} Ldap;

/* Start of the threads, replaced by the tests to let it fail */
static bool (*impl_start_threads)(ov_thread_loop *) =
    ov_thread_loop_start_threads;

static pthread_once_t g_ldap_init_once = PTHREAD_ONCE_INIT;

static void ldap_global_init_once(void) {
    LDAPAPIInfo api_info = {0};
    api_info.ldapai_info_version = LDAP_API_INFO_VERSION;
    (void)ldap_get_option(NULL, LDAP_OPT_API_INFO, &api_info);
    if (api_info.ldapai_vendor_name)
        ldap_memfree(api_info.ldapai_vendor_name);
    if (api_info.ldapai_extensions)
        ldap_memvfree((void **)api_info.ldapai_extensions);
}

/*----------------------------------------------------------------------------*/

#define AS_DEFAULT_LDAP(x)                                                     \
    (((ov_ldap_cast(x) != 0) && (IMPL_DEFAULT_TYPE == ((ov_ldap *)x)->type))   \
         ? (Ldap *)(x)                                                         \
         : 0)

/*----------------------------------------------------------------------------*/

ov_ldap *ov_ldap_cast(const void *data) {

    if (!data)
        return NULL;

    if (ov_magic_u16(data) != OV_LDAP_MAGIC_BYTE)
        return NULL;

    return (ov_ldap *)data;
}

/*----------------------------------------------------------------------------*/

/* memset which is not removed by the compiler */
static void wipe(void *data, size_t size) {

    if (data && size)
        ov_arch_explicit_bzero(data, size);
}

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD MESSAGE
 *
 *      A request is no JSON message: the password within a JSON value is
 *      copied whenever the value is, and freed without being wiped.
 *
 *      ------------------------------------------------------------------------
 */

typedef struct AuthMessage {

    ov_thread_message public;

    char uuid[IMPL_UUID_MAX + 1];
    char user[OV_LDAP_USER_MAX + 1];
    char pass[OV_LDAP_PASSWORD_MAX + 1];

    uint64_t request_id;
    ov_ldap_auth_result result;

    atomic_size_t *in_flight;

    // the next one of Ldap.parked
    struct AuthMessage *next_parked;

} AuthMessage;

/*----------------------------------------------------------------------------*/

static ov_thread_message *auth_message_free(ov_thread_message *msg) {

    if (!msg || (IMPL_MESSAGE_AUTHENTICATE != msg->type))
        return msg;

    AuthMessage *auth = (AuthMessage *)msg;

    if (auth->in_flight)
        atomic_fetch_sub(auth->in_flight, 1);

    wipe(msg, sizeof(AuthMessage));
    free(msg);
    return NULL;
}

/*----------------------------------------------------------------------------*/

static AuthMessage *auth_message_create(const char *uuid, const char *user,
                                        const char *pass) {

    AuthMessage *msg = calloc(1, sizeof(AuthMessage));
    if (!msg)
        return NULL;

    msg->public.magic_bytes = OV_THREAD_MESSAGE_MAGIC_BYTES;
    msg->public.type = IMPL_MESSAGE_AUTHENTICATE;
    msg->public.free = auth_message_free;

    // the lengths are checked by the caller
    strncpy(msg->uuid, uuid, IMPL_UUID_MAX);
    strncpy(msg->user, user, OV_LDAP_USER_MAX);
    strncpy(msg->pass, pass, OV_LDAP_PASSWORD_MAX);

    return msg;
}

/*----------------------------------------------------------------------------*/

static AuthMessage *auth_message_cast(ov_thread_message *msg) {

    if (!msg || (OV_THREAD_MESSAGE_MAGIC_BYTES != msg->magic_bytes) ||
        (IMPL_MESSAGE_AUTHENTICATE != msg->type))
        return NULL;

    return (AuthMessage *)msg;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      LDAP
 *
 *      ------------------------------------------------------------------------
 */

bool ov_ldap_user_dn(char *dn, size_t size, const char *user,
                     const char *tree) {

    static const char hex[] = "0123456789ABCDEF";

    if (!dn || (0 == size) || !user || !tree)
        goto error;

    size_t length = strlen(user);

    if ((0 == length) || (0 == tree[0]))
        goto error;

    size_t used = 0;

#define PUSH(c)                                                                \
    do {                                                                       \
        if (used + 1 >= size)                                                  \
            goto error;                                                        \
        dn[used++] = (c);                                                      \
    } while (0)

    PUSH('u');
    PUSH('i');
    PUSH('d');
    PUSH('=');

    for (size_t i = 0; i < length; i++) {

        unsigned char c = (unsigned char)user[i];

        // no part of a name, and within a log
        if ((c < 0x20) || (0x7f == c))
            goto error;

        bool escape = false;

        switch (c) {

            case '"':
            case '+':
            case ',':
            case ';':
            case '<':
            case '>':
            case '\\':
            case '=':
                escape = true;
                break;

            case ' ':
                escape = ((0 == i) || (length - 1 == i));
                break;

            case '#':
                escape = (0 == i);
                break;

            default:
                break;
        }

        if (escape) {

            // as hex: understood by each server, whatever the character is
            PUSH('\\');
            PUSH(hex[c >> 4]);
            PUSH(hex[c & 0x0f]);

        } else {

            PUSH((char)c);
        }
    }

    PUSH(',');

#undef PUSH

    size_t tree_length = strlen(tree);

    if (used + tree_length >= size)
        goto error;

    memcpy(dn + used, tree, tree_length);
    dn[used + tree_length] = 0;

    return true;
error:
    if (dn && (0 != size))
        dn[0] = 0;
    return false;
}

/*----------------------------------------------------------------------------*/

/* host or host:port, nothing which ends the host within the URL */
static bool host_is_valid(const char *host) {

    if (!host || (0 == host[0]))
        return false;

    for (const char *c = host; 0 != *c; c++) {

        if (isalnum((unsigned char)*c))
            continue;

        if (NULL == strchr(".-_:[]", *c))
            return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool path_is_regular_file(const char *path) {

    if (!path || (0 == path[0]))
        return false;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISREG(st.st_mode);
    close(fd);
    return ok;
}

static bool path_is_directory(const char *path) {

    if (!path || (0 == path[0]))
        return false;

    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return false;

    struct stat st = {0};
    bool ok = (0 == fstat(fd, &st)) && S_ISDIR(st.st_mode);
    close(fd);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* The timeouts of libldap are checked between its reads only: with a message
 * (or TLS record) of which some bytes are missing it stayed in recv for good.
 * So the socket has the timeout as well, set once it is connected and before
 * TLS. */
static int cb_connected(LDAP *ld, Sockbuf *sb, LDAPURLDesc *url,
                        struct sockaddr *address, struct ldap_conncb *self) {

    UNUSED(url);
    UNUSED(address);
    UNUSED(self);

    ber_socket_t fd = -1;
    struct timeval *timeout = NULL;

    ber_sockbuf_ctrl(sb, LBER_SB_OPT_GET_FD, &fd);

    bool ok =
        (0 <= fd) &&
        (LDAP_OPT_SUCCESS ==
         ldap_get_option(ld, LDAP_OPT_NETWORK_TIMEOUT, &timeout)) &&
        timeout &&
        (0 == setsockopt((int)fd, SOL_SOCKET, SO_RCVTIMEO, timeout,
                         sizeof(*timeout))) &&
        (0 == setsockopt((int)fd, SOL_SOCKET, SO_SNDTIMEO, timeout,
                         sizeof(*timeout)));

    if (timeout) ldap_memfree(timeout);

    // as before then, which works unless the server stops within a message
    if (!ok) ov_log_warning("LDAP: no timeout for the socket %i", (int)fd);

    return LDAP_SUCCESS;
}

/*----------------------------------------------------------------------------*/

static void cb_disconnected(LDAP *ld, Sockbuf *sb, struct ldap_conncb *self) {

    UNUSED(ld);
    UNUSED(sb);
    UNUSED(self);
}

/*----------------------------------------------------------------------------*/

// used by all handles, never written to
static struct ldap_conncb g_connection = {.lc_add = cb_connected,
                                          .lc_del = cb_disconnected};

/*----------------------------------------------------------------------------*/

void *ov_ldap_connect(const ov_ldap_config *config) {

    char url[IMPL_URL_LENGTH] = {0};

    LDAP *ld = NULL;
    int err = 0;

    if (!config || !memchr(config->host, 0, sizeof(config->host)) ||
        !memchr(config->tls.ca.file, 0, sizeof(config->tls.ca.file)) ||
        !memchr(config->tls.ca.path, 0, sizeof(config->tls.ca.path)))
        goto error;

    pthread_once(&g_ldap_init_once, ldap_global_init_once);

    if (!host_is_valid(config->host)) {
        ov_log_error("LDAP host missing or invalid");
        goto error;
    }

    const char *scheme = "ldap";

    switch (config->tls.mode) {

        case OV_LDAP_TLS_START:
        case OV_LDAP_TLS_NONE:
            break;

        case OV_LDAP_TLS_LDAPS:
            scheme = "ldaps";
            break;

        default:
            goto error;
    }

    int length = snprintf(url, sizeof(url), "%s://%s/", scheme, config->host);
    if ((length < 0) || ((size_t)length >= sizeof(url)))
        goto error;

    /* ldap_initialize does not connect, the handle is NULL if it fails
     * (ldap_unbind_ext_s of NULL is an assertion of the library). */

    err = ldap_initialize(&ld, url);
    if ((LDAP_SUCCESS != err) || !ld) {
        ov_log_error("LDAP %s: %s", url, ldap_err2string(err));
        ld = NULL;
        goto error;
    }

    uint64_t usec = config->timeout.network_timeout_usec;
    if (0 == usec)
        usec = OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC;

    struct timeval timeout = {.tv_sec = usec / 1000000,
                              .tv_usec = usec % 1000000};

    int version = LDAP_VERSION3;

    if ((LDAP_OPT_SUCCESS !=
         ldap_set_option(ld, LDAP_OPT_PROTOCOL_VERSION, &version)) ||
        (LDAP_OPT_SUCCESS !=
         ldap_set_option(ld, LDAP_OPT_NETWORK_TIMEOUT, &timeout)) ||
        (LDAP_OPT_SUCCESS != ldap_set_option(ld, LDAP_OPT_TIMEOUT, &timeout)) ||
        (LDAP_OPT_SUCCESS !=
         ldap_set_option(ld, LDAP_OPT_CONNECT_CB, &g_connection)) ||
        // credentials are never sent to a server some answer refers to
        (LDAP_OPT_SUCCESS !=
         ldap_set_option(ld, LDAP_OPT_REFERRALS, LDAP_OPT_OFF))) {

        ov_log_error("LDAP %s: failed to set options", url);
        goto error;
    }

    if (OV_LDAP_TLS_NONE == config->tls.mode) {

        ov_log_warning("LDAP %s without TLS, passwords are sent in cleartext",
                       url);
        return ld;
    }

    /* The certificate of the server is required and verified, including
     * its name. The options are set for this handle, the context of the
     * handle is created with them (NEWCTX). */

    int demand = LDAP_OPT_X_TLS_DEMAND;
    int tls_min = LDAP_OPT_X_TLS_PROTOCOL_TLS1_2;
    int client = 0;

    if (LDAP_OPT_SUCCESS !=
        ldap_set_option(ld, LDAP_OPT_X_TLS_REQUIRE_CERT, &demand))
        goto error_tls;

    if (LDAP_OPT_SUCCESS !=
        ldap_set_option(ld, LDAP_OPT_X_TLS_PROTOCOL_MIN, &tls_min))
        goto error_tls;

    if (0 != config->tls.ca.file[0]) {
        if (!path_is_regular_file(config->tls.ca.file)) {
            ov_log_error("LDAP %s: CA file is not a readable regular file: %s",
                         url, config->tls.ca.file);
            goto error_tls;
        }
        if (LDAP_OPT_SUCCESS !=
            ldap_set_option(ld, LDAP_OPT_X_TLS_CACERTFILE,
                            config->tls.ca.file))
            goto error_tls;
    }

    if (0 != config->tls.ca.path[0]) {
        if (!path_is_directory(config->tls.ca.path)) {
            ov_log_error("LDAP %s: CA path is not a readable directory: %s",
                         url, config->tls.ca.path);
            goto error_tls;
        }
        if (LDAP_OPT_SUCCESS !=
            ldap_set_option(ld, LDAP_OPT_X_TLS_CACERTDIR, config->tls.ca.path))
            goto error_tls;
    }

    if (LDAP_OPT_SUCCESS != ldap_set_option(ld, LDAP_OPT_X_TLS_NEWCTX, &client))
        goto error_tls;

    if (OV_LDAP_TLS_START == config->tls.mode) {

        err = ldap_start_tls_s(ld, NULL, NULL);

        if (LDAP_SUCCESS != err) {
            ov_log_error("LDAP %s: StartTLS failed: %s", url,
                         ldap_err2string(err));
            goto error;
        }
    }

    return ld;

error_tls:
    ov_log_error("LDAP %s: failed to set TLS options", url);
error:
    if (ld)
        ldap_unbind_ext_s(ld, NULL, NULL);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Runs in a thread, blocks up to the timeouts of the config. */
static ov_ldap_auth_result check_password(const ov_ldap_config *config,
                                          const char *user, const char *pass) {

    char dn[IMPL_DN_LENGTH] = {0};

    ov_ldap_auth_result result = OV_LDAP_AUTH_REJECTED;

    LDAP *ld = NULL;
    LDAPMessage *res = NULL;

    if (!config || !user || !pass)
        goto done;

    /* A bind with a DN and without password is an "unauthenticated bind"
     * (RFC 4513 5.1.2), which is no proof of anything and answered with
     * success. */

    size_t pass_length = strlen(pass);
    if (0 == pass_length)
        goto done;

    // a user whose name is none, unless the tree is not configured
    if (!ov_ldap_user_dn(dn, sizeof(dn), user, config->user_dn_tree)) {
        if (0 == config->user_dn_tree[0]) result = OV_LDAP_AUTH_ERROR;
        goto done;
    }

    // until the server said something about the password
    result = OV_LDAP_AUTH_ERROR;

    ld = ov_ldap_connect(config);
    if (!ld)
        goto done;

    ov_log_debug("LDAP bind at %s as %s", config->host, dn);

    struct berval cred = {.bv_len = pass_length, .bv_val = (char *)pass};

    int msgid = 0;

    if (LDAP_SUCCESS !=
        ldap_sasl_bind(ld, dn, LDAP_SASL_SIMPLE, &cred, NULL, NULL, &msgid))
        goto done;

    uint64_t usec = config->timeout.network_timeout_usec;
    if (0 == usec)
        usec = OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC;

    struct timeval timeout = {.tv_sec = usec / 1000000,
                              .tv_usec = usec % 1000000};

    int r = ldap_result(ld, msgid, LDAP_MSG_ALL, &timeout, &res);

    if (0 == r) {

        ov_log_error("LDAP bind at %s: timeout", config->host);
        ldap_abandon_ext(ld, msgid, NULL, NULL);
        goto done;
    }

    if ((LDAP_RES_BIND != r) || !res)
        goto done;

    int err = LDAP_OTHER;

    // freeit = 0 so done: always frees res even on parse failure
    if (LDAP_SUCCESS != ldap_parse_result(ld, res, &err, NULL, NULL, NULL,
                                          NULL, 0)) {
        goto done;
    }

    switch (err) {

    case LDAP_SUCCESS:
        result = OV_LDAP_AUTH_GRANTED;
        break;

    // the server checked user and password
    case LDAP_INVALID_CREDENTIALS:
    case LDAP_NO_SUCH_OBJECT:
    case LDAP_INAPPROPRIATE_AUTH:
    case LDAP_INSUFFICIENT_ACCESS:
        result = OV_LDAP_AUTH_REJECTED;
        break;

    /* This user is refused: locked after wrong passwords, or deactivated (389
     * Directory Server), or without a password (OpenLDAP) */
    case LDAP_CONSTRAINT_VIOLATION:
    case LDAP_UNWILLING_TO_PERFORM:
        ov_log_warning("LDAP bind at %s: user refused: %s", config->host,
                       ldap_err2string(err));
        result = OV_LDAP_AUTH_REJECTED;
        break;

    /* Nothing was checked (busy, a referral ...): it was a wrong password for whatever was not listed here, without any log */
    default:
        ov_log_error("LDAP bind at %s: %s", config->host, ldap_err2string(err));
    }

done:
    if (res)
        ldap_msgfree(res);
    if (ld)
        ldap_unbind_ext_s(ld, NULL, NULL);
    return result;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      THREAD LOOP
 *
 *      ------------------------------------------------------------------------
 */

/* Sends the results which were kept to the loop, oldest first, as far as
 * the loop takes them. Called with store_lock held: whoever keeps a result
 * and whoever sends the kept ones do not miss each other. */
static void results_kept_send(Ldap *ldap, ov_thread_loop *loop) {

    while (ldap->parked.first) {

        AuthMessage *auth = ldap->parked.first;
        AuthMessage *next = auth->next_parked;

        // once sent, the message is of the loop: nothing of it is touched
        auth->next_parked = NULL;

        if (!ov_thread_loop_send_message(loop, &auth->public,
                                         OV_RECEIVER_EVENT_LOOP)) {
            auth->next_parked = next;
            return;
        }

        ldap->parked.first = next;
        if (!next)
            ldap->parked.last = NULL;
    }
}

/*----------------------------------------------------------------------------*/

/* A result the loop did not take is kept, the header promises a callback
 * for each request which was accepted. It is sent
 *
 *  - right away, if the loop takes it by now, or
 *  - by the loop with the next message it handles (handle_loop_message):
 *    there is one, if the queue was full a moment ago, or
 *  - by the timer of the loop (cb_parked_retry): the loop may have refused
 *    for another reason than a full queue (its trigger could not be
 *    written e.g.), and no message is on its way then.
 */
static void result_keep(Ldap *ldap, ov_thread_loop *loop, AuthMessage *auth) {

    pthread_mutex_lock(&ldap->store_lock);

    auth->next_parked = NULL;

    if (ldap->parked.last) {
        ldap->parked.last->next_parked = auth;
    } else {
        ldap->parked.first = auth;
    }
    ldap->parked.last = auth;

    results_kept_send(ldap, loop);

    pthread_mutex_unlock(&ldap->store_lock);
}

/*----------------------------------------------------------------------------*/

static bool handle_thread_message(ov_thread_loop *loop,
                                  ov_thread_message *msg) {

    if (!loop || !msg)
        goto error;

    AuthMessage *auth = auth_message_cast(msg);
    ov_ldap *ldap = ov_ldap_cast(ov_thread_loop_get_data(loop));

    if (!auth || !ldap) {

        // (the content of a message is never logged)
        ov_log_error("LDAP thread received an unknown message");
        ov_thread_message_free(msg);
        goto error;
    }

    /* The config is changed with all threads stopped only, see
     * impl_ldap_reconfigure. */

    auth->result = check_password(&ldap->config, auth->user, auth->pass);

    // not needed for the result
    wipe(auth->pass, sizeof(auth->pass));

    /* A full queue to the loop refuses the message, which stays with this
     * thread: wait for the loop (up to a second), then keep the result for
     * the loop to fetch. It was dropped, and its callback never called. */

    bool sent = false;

    for (size_t i = 0; (i < 100) && !sent; i++) {

        sent = ov_thread_loop_send_message(loop, msg, OV_RECEIVER_EVENT_LOOP);

        if (!sent)
            usleep(10 * 1000);
    }

    if (!sent) {
        ov_log_error("LDAP result could not be sent to the loop - kept "
                     "until the loop takes it");
        Ldap *impl = AS_DEFAULT_LDAP(ldap);
        if (impl && impl->store_lock_init) {
            result_keep(impl, loop, auth);
            msg = NULL;
        } else {
            msg = ov_thread_message_free(msg);
        }
    }

    return true;
error:
    return false;
}

/*----------------------------------------------------------------------------*/

/* False for a thread which is not the loop thread. loop_thread is the
 * thread which called ov_ldap_create: it must stay the thread of the loop
 * for the whole life of the instance. Should it exit, POSIX may give its
 * pthread_t to a new thread, which would then pass here. */
static bool on_loop_thread(Ldap *ldap, const char *what) {

    if (pthread_equal(pthread_self(), ldap->loop_thread))
        return true;

    ov_log_error("LDAP %s refused: not called by the thread of the event "
                 "loop",
                 what);
    return false;
}

/*----------------------------------------------------------------------------*/

static bool handle_loop_message(ov_thread_loop *loop, ov_thread_message *msg) {

    if (!loop || !msg)
        goto error;

    AuthMessage *auth = auth_message_cast(msg);
    Ldap *ldap = AS_DEFAULT_LDAP(ov_thread_loop_get_data(loop));

    /* The loop takes messages again: results which were kept go into its
     * queue, whatever this message is. Before the callback of this one,
     * which may free everything. */

    if (ldap && ldap->store_lock_init) {
        pthread_mutex_lock(&ldap->store_lock);
        results_kept_send(ldap, loop);
        pthread_mutex_unlock(&ldap->store_lock);
    }

    if (!auth || !ldap)
        goto error;

    char uuid_copy[IMPL_UUID_MAX + 1] = {0};
    ov_ldap_auth_callback cb = {0};
    bool invoke = false;
    ov_ldap_auth_result result = auth->result;

    pthread_mutex_lock(&ldap->store_lock);
    StoredCallback *entry = ov_dict_get(ldap->store, auth->uuid);

    if (entry && (entry->request_id == auth->request_id)) {
        entry = ov_dict_remove(ldap->store, auth->uuid);
        if (entry) {
            cb = entry->cb;
            memcpy(uuid_copy, auth->uuid, sizeof(uuid_copy));
            uuid_copy[IMPL_UUID_MAX] = 0;
            invoke = (NULL != cb.callback);
            entry = ov_data_pointer_free(entry);
        }
    }
    pthread_mutex_unlock(&ldap->store_lock);

    /* Free message (decrementing ldap->in_flight) BEFORE invoking user
     * callback so the callback may safely call ov_ldap_free() or submit
     * another request. */
    ov_thread_message_free(msg);

    if (invoke)
        cb.callback(cb.userdata, uuid_copy, result);

    return true;
error:
    ov_thread_message_free(msg);
    return false;
}

/*----------------------------------------------------------------------------*/

/* How long a parked result waits at most for the loop to fetch it, if
 * nothing else makes the loop do so */
#define IMPL_PARKED_RETRY_USEC (500 * 1000)

static void parked_retry_arm(Ldap *ldap);

/* A result which was parked waited for the next message the loop handled.
 * If the loop had refused it with an empty queue, the next message was the
 * result of the next login, whenever that was. The loop looks now. */
static bool cb_parked_retry(uint32_t id, void *data) {

    UNUSED(id);

    Ldap *ldap = AS_DEFAULT_LDAP(data);
    if (!ldap)
        return false;

    // one shot: gone by now
    ldap->parked_retry_timer = OV_TIMER_INVALID;

    if (ldap->store_lock_init && ldap->thread_loop) {
        pthread_mutex_lock(&ldap->store_lock);
        results_kept_send(ldap, ldap->thread_loop);
        pthread_mutex_unlock(&ldap->store_lock);
    }

    /* A parked result counts as in flight until its message is freed:
     * with nothing in flight nothing is parked and nothing will be, until
     * the next request arms the timer again. It fired twice a second for
     * the lifetime of the instance. */
    if (0 != atomic_load(&ldap->in_flight))
        parked_retry_arm(ldap);

    return true;
}

/*----------------------------------------------------------------------------*/

static void parked_retry_arm(Ldap *ldap) {

    if (OV_TIMER_INVALID != ldap->parked_retry_timer)
        return;

    /* Without the timer everything works as long as the loop takes the
     * results: no reason to refuse a request */
    if (!ov_timer_keep_set(ldap->public.config.loop, IMPL_PARKED_RETRY_USEC,
                           ldap, cb_parked_retry, &ldap->parked_retry_timer))
        ov_log_error("LDAP: no timer to retry results the loop did not take");
}

/*
 *      ------------------------------------------------------------------------
 *
 *      IMPLEMENTATION
 *
 *      ------------------------------------------------------------------------
 */

static ov_ldap *impl_free(ov_ldap *self) {

    Ldap *ldap = AS_DEFAULT_LDAP(self);
    if (!ldap)
        return self;

    // (the timer does not hurt an instance which is kept below)
    ov_timer_keep_unset(ldap->public.config.loop, ldap->parked_retry_timer,
                        ldap, cb_parked_retry);
    ldap->parked_retry_timer = OV_TIMER_INVALID;

    // the threads are done before anything they use is freed
    ov_thread_loop_stop_threads(ldap->thread_loop);
    ldap->thread_loop = ov_thread_loop_free(ldap->thread_loop);

    /* A thread loop which could not be stopped is not freed, the
     * threads of it still run: everything they use is kept (leaked) */
    if (ldap->thread_loop) {
        ov_log_error("LDAP threads still run - not freed");
        return self;
    }

    // results nobody fetched: no thread is left which adds one
    while (ldap->parked.first) {
        AuthMessage *kept = ldap->parked.first;
        ldap->parked.first = kept->next_parked;
        ov_thread_message_free(&kept->public);
    }
    ldap->parked.last = NULL;

    ldap->store = ov_dict_free(ldap->store);
    if (ldap->store_lock_init) {
        pthread_mutex_destroy(&ldap->store_lock);
        ldap->store_lock_init = false;
    }

    // (the config contains the password of the import)
    wipe(ldap, sizeof(Ldap));
    ldap = ov_data_pointer_free(ldap);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The threads did not start after a reconfigure (impl_ldap_reconfigure).
 * A request was accepted nevertheless, went into the queue nobody reads
 * and its callback was never called. They are set up again with the config
 * in use; as long as that fails, requests are refused. Nothing is in flight
 * at this point: the reconfigure required that, and nothing was accepted
 * since. */
static bool threads_restart(Ldap *ldap) {

    if (!ldap->threads_down)
        return true;

    if (!ov_thread_loop_reconfigure(ldap->thread_loop,
                                    ldap->public.config.threads) ||
        !impl_start_threads(ldap->thread_loop))
        return false;

    ov_log_info("LDAP threads run again");
    ldap->threads_down = false;
    return true;
}

/*----------------------------------------------------------------------------*/

static bool impl_authenticate_password(ov_ldap *self, const char *user,
                                       const char *password, const char *uuid,
                                       ov_ldap_auth_callback callback) {

    AuthMessage *msg = NULL;
    StoredCallback *cb = NULL;
    char *key = NULL;
    bool reserved_slot = false;

    Ldap *ldap = AS_DEFAULT_LDAP(self);
    if (!ldap || !user || !password || !uuid || !callback.callback)
        goto error;

    size_t user_length = strlen(user);
    size_t pass_length = strlen(password);
    size_t uuid_length = strlen(uuid);

    if ((0 == user_length) || (user_length > OV_LDAP_USER_MAX))
        goto error;

    // no password is no authentication, see check_password
    if ((0 == pass_length) || (pass_length > OV_LDAP_PASSWORD_MAX))
        goto error;

    if ((0 == uuid_length) || (uuid_length > IMPL_UUID_MAX))
        goto error;

    // sets a timer of the loop, restarts the threads (threads_down)
    if (!on_loop_thread(ldap, "authenticate"))
        goto error;

    if (!threads_restart(ldap)) {
        ov_log_error("LDAP threads do not run - request refused");
        goto error;
    }

    /* The callback of a pending request with the same uuid was replaced,
     * its caller never got a result. */

    pthread_mutex_lock(&ldap->store_lock);
    bool exists = ov_dict_is_set(ldap->store, uuid);
    pthread_mutex_unlock(&ldap->store_lock);

    if (exists)
        goto error;

    // one slot of the queue stays free, see Ldap.in_flight (atomic reserve)
    size_t cap = self->config.threads.message_queue_capacity;
    size_t cur = atomic_load(&ldap->in_flight);
    do {
        if (cur + 1 >= cap) {
            ov_log_error("LDAP too many pending requests - request refused");
            goto error;
        }
    } while (!atomic_compare_exchange_weak(&ldap->in_flight, &cur, cur + 1));
    reserved_slot = true;

    msg = auth_message_create(uuid, user, password);
    cb = calloc(1, sizeof(StoredCallback));
    key = strdup(uuid);

    if (!msg || !cb || !key)
        goto error;

    cb->cb = callback;

    /* Stored before the message is sent: once sent, the message is owned
     * by the threads and nothing of it is to be freed here. */

    pthread_mutex_lock(&ldap->store_lock);
    uint64_t req_id = ++ldap->next_request_id;
    msg->request_id = req_id;
    cb->request_id = req_id;
    bool stored = !ov_dict_is_set(ldap->store, uuid) &&
                  ov_dict_set(ldap->store, key, cb, NULL);
    pthread_mutex_unlock(&ldap->store_lock);

    if (!stored)
        goto error;

    key = NULL;
    cb = NULL;

    msg->in_flight = &ldap->in_flight;
    reserved_slot = false;

    if (!ov_thread_loop_send_message(ldap->thread_loop,
                                     (ov_thread_message *)msg,
                                     OV_RECEIVER_THREAD)) {

        // not taken, the message is still ours
        pthread_mutex_lock(&ldap->store_lock);
        StoredCallback *cur_cb = ov_dict_get(ldap->store, uuid);
        if (cur_cb && (cur_cb->request_id == req_id))
            ov_dict_del(ldap->store, uuid);
        pthread_mutex_unlock(&ldap->store_lock);
        goto error;
    }

    // its result may get parked
    parked_retry_arm(ldap);

    return true;
error:
    if (reserved_slot)
        atomic_fetch_sub(&ldap->in_flight, 1);
    ov_thread_message_free((ov_thread_message *)msg);
    ov_data_pointer_free(cb);
    ov_data_pointer_free(key);
    return false;
}

/*----------------------------------------------------------------------------*/

static void set_defaults(ov_ldap_config *config) {

    if (0 == config->timeout.network_timeout_usec)
        config->timeout.network_timeout_usec =
            OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC;

    if (0 == config->threads.message_queue_capacity)
        config->threads.message_queue_capacity =
            OV_LDAP_DEFAULT_THREAD_QUEUE_CAPACITY;

    if (0 == config->threads.lock_timeout_usecs)
        config->threads.lock_timeout_usecs =
            OV_LDAP_DEFAULT_THREAD_LOCK_TIMEOUT_USEC;

    if (0 == config->threads.num_threads)
        config->threads.num_threads = OV_LDAP_DEFAULT_THREADS;

    if (config->threads.num_threads > 64)
        config->threads.num_threads = 64;

    // one request at least, see Ldap.in_flight
    if (config->threads.message_queue_capacity < 2)
        config->threads.message_queue_capacity = 2;

    if (config->threads.message_queue_capacity > 65536)
        config->threads.message_queue_capacity = 65536;

    // ov_ldap requires the return queue to deliver results back to the loop
    config->threads.disable_to_loop_queue = false;

    // whatever was copied into the config, its strings are strings
    config->time[sizeof(config->time) - 1] = 0;
    config->host[sizeof(config->host) - 1] = 0;
    config->user_dn_tree[sizeof(config->user_dn_tree) - 1] = 0;
    config->role_dn_tree[sizeof(config->role_dn_tree) - 1] = 0;
    config->filter[sizeof(config->filter) - 1] = 0;
    config->user[sizeof(config->user) - 1] = 0;
    config->pass[sizeof(config->pass) - 1] = 0;
    config->domain[sizeof(config->domain) - 1] = 0;
    config->tls.ca.file[sizeof(config->tls.ca.file) - 1] = 0;
    config->tls.ca.path[sizeof(config->tls.ca.path) - 1] = 0;
}

/*----------------------------------------------------------------------------*/

static bool impl_ldap_reconfigure(ov_ldap *self, ov_ldap_config config) {

    bool ok = false;

    Ldap *ldap = AS_DEFAULT_LDAP(self);
    if (!ldap)
        goto done;

    if (!config.loop || (config.loop != ldap->public.config.loop))
        goto done;

    if (!on_loop_thread(ldap, "reconfigure"))
        goto done;

    if (((int)config.tls.mode < OV_LDAP_TLS_START) ||
        (config.tls.mode > OV_LDAP_TLS_NONE))
        goto done;

    pthread_mutex_lock(&ldap->store_lock);
    bool store_empty = ov_dict_is_empty(ldap->store);
    pthread_mutex_unlock(&ldap->store_lock);

    if ((0 != atomic_load(&ldap->in_flight)) || !store_empty) {
        ov_log_error("LDAP cannot reconfigure while requests are in flight");
        goto done;
    }

    set_defaults(&config);

    /* the threads read the config, it is changed without them running
     * (threads which are down already cannot be stopped: the pool refuses
     * a stop which is not of a running one) */
    if ((!ldap->threads_down) &&
        !ov_thread_loop_stop_threads(ldap->thread_loop))
        goto done;

    ov_ldap_config old_config = ldap->public.config;
    bool result = ov_thread_loop_reconfigure(ldap->thread_loop, config.threads);

    if (result) {

        wipe(&ldap->public.config, sizeof(ldap->public.config));
        ldap->public.config = config;

    } else {

        // back to what was running, the threads stayed stopped
        ov_thread_loop_reconfigure(ldap->thread_loop, old_config.threads);
    }

    if (!impl_start_threads(ldap->thread_loop)) {

        bool started = false;

        if (result) {
            wipe(&ldap->public.config, sizeof(ldap->public.config));
            ldap->public.config = old_config;
            started = ov_thread_loop_reconfigure(ldap->thread_loop,
                                                 old_config.threads) &&
                      impl_start_threads(ldap->thread_loop);
        }

        if (!started) {
            ov_log_error("LDAP threads could not be started again - "
                         "requests are refused until they are");
            ldap->threads_down = true;
        }

        wipe(&old_config, sizeof(old_config));
        goto done;
    }

    ldap->threads_down = false;
    wipe(&old_config, sizeof(old_config));
    ok = result;
done:
    wipe(&config, sizeof(config));
    return ok;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

ov_ldap *ov_ldap_create(ov_ldap_config config) {

    Ldap *ldap = NULL;

    if (!config.loop)
        goto error;

    if (((int)config.tls.mode < OV_LDAP_TLS_START) ||
        (config.tls.mode > OV_LDAP_TLS_NONE))
        goto error;

    pthread_once(&g_ldap_init_once, ldap_global_init_once);

    set_defaults(&config);

    ldap = calloc(1, sizeof(Ldap));
    if (!ldap)
        goto error;

    ldap->public.magic_byte = OV_LDAP_MAGIC_BYTE;
    ldap->public.type = IMPL_DEFAULT_TYPE;

    // by contract (ov_ldap.h), the creating thread is the loop thread
    ldap->loop_thread = pthread_self();

    ldap->public.config = config;

    ldap->public.free = impl_free;
    ldap->public.authenticate.password = impl_authenticate_password;
    ldap->public.reconfigure = impl_ldap_reconfigure;

    ov_dict_config d_config = ov_dict_string_key_config(255);
    d_config.value.data_function.free = ov_data_pointer_free;

    atomic_init(&ldap->in_flight, 0);

    if (0 != pthread_mutex_init(&ldap->store_lock, NULL))
        goto error;
    ldap->store_lock_init = true;

    ldap->store = ov_dict_create(d_config);
    if (!ldap->store)
        goto error;

    ldap->thread_loop = ov_thread_loop_create(
        config.loop,
        (ov_thread_loop_callbacks){
            .handle_message_in_thread = handle_thread_message,
            .handle_message_in_loop = handle_loop_message},
        ldap);

    if (!ldap->thread_loop)
        goto error;

    if (!ov_thread_loop_reconfigure(ldap->thread_loop, config.threads))
        goto error;

    if (!ov_thread_loop_start_threads(ldap->thread_loop))
        goto error;

    // armed with the first request, see parked_retry_arm
    ldap->parked_retry_timer = OV_TIMER_INVALID;

    wipe(&config, sizeof(config));
    return ov_ldap_cast(ldap);
error:
    wipe(&config, sizeof(config));
    ov_ldap_free((ov_ldap *)ldap);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_ldap *ov_ldap_free(ov_ldap *self) {

    if (!self || !self->free)
        return self;

    return self->free(self);
}

/*----------------------------------------------------------------------------*/

bool ov_ldap_authenticate_password(ov_ldap *self, const char *user,
                                   const char *password, const char *uuid,
                                   ov_ldap_auth_callback callback) {

    if (!self || !self->authenticate.password)
        return false;

    return self->authenticate.password(self, user, password, uuid, callback);
}

/*----------------------------------------------------------------------------*/

struct cancel {

    const void *userdata;
    ov_list *keys;
    bool ok;
};

/*----------------------------------------------------------------------------*/

static bool collect_requests_of_userdata(const void *key, void *val,
                                         void *data) {

    if (!key)
        return true;

    StoredCallback *entry = val;
    struct cancel *cancel = data;

    if (!entry || (entry->cb.userdata != cancel->userdata))
        return true;

    char *copy = strdup(key);

    if (!copy || !ov_list_push(cancel->keys, copy)) {
        free(copy);
        cancel->ok = false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

int64_t ov_ldap_cancel_userdata(ov_ldap *self, const void *userdata) {

    int64_t result = -1;

    struct cancel cancel = {.userdata = userdata, .ok = true};

    Ldap *ldap = AS_DEFAULT_LDAP(self);
    if (!ldap)
        goto done;

    cancel.keys =
        ov_list_create((ov_list_config){.item.free = ov_data_pointer_free});
    if (!cancel.keys)
        goto done;

    pthread_mutex_lock(&ldap->store_lock);
    // the keys are collected first, nothing is deleted while iterating
    ov_dict_for_each(ldap->store, &cancel, collect_requests_of_userdata);

    result = 0;

    for (char *key = ov_list_pop(cancel.keys); key;
         key = ov_list_pop(cancel.keys)) {

        /* The result of the request arrives later on and finds no
         * callback, see handle_loop_message. */

        if (ov_dict_del(ldap->store, key))
            result++;

        free(key);
    }
    pthread_mutex_unlock(&ldap->store_lock);

    if (!cancel.ok)
        result = -1;

done:
    ov_list_free(cancel.keys);
    return result;
}

/*----------------------------------------------------------------------------*/

bool ov_ldap_reconfigure(ov_ldap *self, ov_ldap_config config) {

    if (!self || !self->reconfigure)
        return false;

    return self->reconfigure(self, config);
}

/*----------------------------------------------------------------------------*/

/* Copy an optional string of the config. A string which does not fit is an
 * error: it was cut (and left without termination). */
static bool config_string(char *target, size_t size, const ov_value *conf,
                          const char *pointer) {

    const ov_value *val = ov_value_pointer_get(conf, pointer);
    if (!val)
        return true;

    const char *str = ov_value_get_string(val);
    if (!str) {
        ov_log_error("LDAP config %s is no string", pointer);
        return false;
    }

    size_t length = strlen(str);
    if (length >= size) {
        ov_log_error("LDAP config %s too long (max %zu)", pointer, size - 1);
        return false;
    }

    memcpy(target, str, length + 1);
    return true;
}

/*----------------------------------------------------------------------------*/

ov_ldap_config ov_ldap_config_from_value(const ov_value *val) {

    ov_ldap_config config = {0};

    const ov_value *conf = ov_value_object_get(val, OV_KEY_LDAP);
    if (!conf)
        conf = val;

    if (!conf)
        goto error;

    /* "threads" is optional: without it the defaults of ov_thread_loop
     * apply, and asking the parser would log an error for nothing */
    ov_value *threads = ov_value_object_get(conf, OV_KEY_THREADS);
    if (threads)
        config.threads = ov_thread_loop_config_from_value(threads);

    if (!config_string(config.host, sizeof(config.host), conf,
                       "/" OV_KEY_HOST) ||
        !config_string(config.user_dn_tree, sizeof(config.user_dn_tree), conf,
                       "/" OV_KEY_USER_DN_TREE) ||
        !config_string(config.time, sizeof(config.time), conf,
                       "/update_time") ||
        !config_string(config.role_dn_tree, sizeof(config.role_dn_tree), conf,
                       "/" OV_KEY_ROLE_DN_TREE) ||
        !config_string(config.user, sizeof(config.user), conf, "/user") ||
        !config_string(config.domain, sizeof(config.domain), conf,
                       "/domain") ||
        !config_string(config.pass, sizeof(config.pass), conf, "/password") ||
        !config_string(config.filter, sizeof(config.filter), conf,
                       "/filter") ||
        !config_string(config.tls.ca.file, sizeof(config.tls.ca.file), conf,
                       "/" OV_KEY_TLS "/" OV_KEY_CA "/" OV_KEY_FILE) ||
        !config_string(config.tls.ca.path, sizeof(config.tls.ca.path), conf,
                       "/" OV_KEY_TLS "/" OV_KEY_CA "/" OV_KEY_PATH))
        goto error;

    const ov_value *mode =
        ov_value_pointer_get(conf, "/" OV_KEY_TLS "/" OV_KEY_MODE);

    if (mode) {

        const char *str = ov_value_get_string(mode);

        if (str && (0 == strcmp(str, "starttls"))) {
            config.tls.mode = OV_LDAP_TLS_START;
        } else if (str && (0 == strcmp(str, "ldaps"))) {
            config.tls.mode = OV_LDAP_TLS_LDAPS;
        } else if (str && (0 == strcmp(str, "none"))) {
            config.tls.mode = OV_LDAP_TLS_NONE;
        } else {
            ov_log_error("LDAP config tls mode unknown, use starttls, ldaps "
                         "or none");
            goto error;
        }
    }

    const ov_value *timeout =
        ov_value_pointer_get(conf, "/" OV_KEY_TIMEOUT "/" OV_KEY_NETWORK);

    if (timeout) {

        double usec = ov_value_get_number(timeout);

        // an hour, and nothing a double cannot be converted from
        if (!ov_value_is_number(timeout) || !(usec >= 1) ||
            !(usec <= 3600.0 * 1000 * 1000)) {

            ov_log_error("LDAP config timeout/network invalid");
            goto error;
        }

        config.timeout.network_timeout_usec = (uint64_t)usec;
    }

    if (ov_value_is_true(ov_value_pointer_get(conf, "/roles")))
        config.roles = true;

    return config;

error:
    wipe(&config, sizeof(config));
    return (ov_ldap_config){0};
}
