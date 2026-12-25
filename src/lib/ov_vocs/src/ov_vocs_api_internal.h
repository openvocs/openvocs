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
        @file           ov_vocs_api_internal.h
        @author         Markus Töpfer
        @date           2026-12-13

        Shared by the files of ov_vocs_api, see ov_vocs_api.h.

        ------------------------------------------------------------------------
*/
#ifndef ov_vocs_api_internal_h
#define ov_vocs_api_internal_h

#include "../include/ov_vocs_api.h"

#include <ov_arch/ov_arch_memory.h>

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_dict.h>
#include <ov_base/ov_error_codes.h>
#include <ov_base/ov_id.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_string.h>
#include <ov_base/ov_thread_lock.h>
#include <ov_base/ov_utils.h>
#include <ov_log/ov_log.h>

#include <ov_app/ov_app.h>
#include <ov_auth/ov_auth_throttle.h>
#include <ov_value/ov_value_api.h>
#include <ov_ice/ov_ice_string.h>
#include <ov_net/ov_timer_keep.h>
#include <ov_vocs_db/ov_vocs_db_api.h>

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define OV_VOCS_API_MAGIC_BYTES 0x70c9

/* A lock which is waited for that long is logged, see ov_thread_lock_lock */
#define LOCK_USEC (1000ULL * 1000)

/* Interval of ov_vocs_api_i_cb_check, and time until a connection is closed by
 * it */
#define CHECK_USEC (100ULL * 1000)
#define CLOSE_USEC (1000ULL)

/* RTP payload type of the mix, the one of the offer of the proxies */
#define PAYLOAD_TYPE 100

/* Requests of one connection which are not answered yet */
#define MAX_OPEN 100

/* Data of the socket, true: see cb_close */
#define KEY_CLOSED "closed"

/* Keys of the config */
#define KEY_MFA "mfa"
#define KEY_MEDIA_PER_USER "media_per_user"

/* Types of the messages which nobody asked for, known by the clients */
#define OV_BROADCAST_KEY_USER_BROADCAST "user_broadcast"
#define OV_BROADCAST_KEY_LOOP_BROADCAST "loop_broadcast"
#define OV_BROADCAST_KEY_SYSTEM_BROADCAST "system_broadcast"

/* Interests of the connections, see ov_app_set_interest. An id may be the one
 * of a user, and the one of a loop. */
#define INTEREST_USER "user:"
#define INTEREST_LOOP "loop:"
#define INTEREST_SYSTEM "system"
#define INTEREST_MERGES "merges"

/* Returned by a function of an event which is answered later */
#define LATER UINT64_MAX

/*----------------------------------------------------------------------------*/

struct ov_vocs_api {

    uint16_t magic_bytes;
    ov_vocs_api_config config;

    pthread_t thread; // the one of the event loop
    uint32_t timer;   // used by this thread only

    ov_app *app;
    ov_vocs_frontend *frontend;
    ov_vocs_backend *backend;
    ov_vocs_vad *vad; // NULL: not configured
    ov_vocs_merge *merge; // NULL: not configured

    ov_app_plugins *plugins; // used by the thread of the event loop only
    ov_license_store *license; // optional, gates plugin loading before dlopen

    /* Held while anything below is used, and while something is sent or
     * requested:
     *
     *  -   A socket found within conns cannot become the one of another
     *      connection meanwhile, as cb_close waits for the lock.
     *  -   An answer of frontend or backend is processed once the request is
     *      stored. They call nothing back within their functions, and hold no
     *      lock while they call back.
     *
     * ov_app_close is the exception: called by the thread of the event loop it
     * calls cb_close, see ov_vocs_api_i_close_unlocked. */
    ov_thread_lock lock;

    // true: no callback of frontend or backend does anything any more
    bool stopped;

    ov_dict *conns;    // socket -> Conn, each one logged in
    ov_dict *sessions; // id of the media session -> Conn (of conns)
    ov_dict *requests; // id -> Request, whatever an answer is expected for
    ov_dict *closing;  // socket -> any, to be closed by ov_vocs_api_i_cb_check

    ov_dict *voices; // names of the loops a voice is detected in
    bool came;       // some Loop.came is set

    // user -> BroadcastWindow, broadcasts of the admins, see ov_vocs_api_admin.c
    ov_dict *broadcasts;

    // user -> LogWindow, messages of the clients, see ov_vocs_api_log.c
    ov_dict *logs;
};

/*----------------------------------------------------------------------------*/

/* What a request waits for */
typedef enum {

    REQUEST_CREATE,  // session of a proxy
    REQUEST_PROXY,   // proxy, nothing to be done afterwards
    REQUEST_ACQUIRE, // mixer of a session created
    REQUEST_LOOP,    // loop to switch
    REQUEST_VOLUME,  // loop to set the volume of
    REQUEST_STATE,   // state of the mixer of some session
    REQUEST_LEFT     // mixer of a connection closed

} RequestType;

/*----------------------------------------------------------------------------*/

/* Connection of a client logged in. */
typedef struct Conn {

    int socket;

    char *user;
    char *client; // id the client gave itself, NULL if it did not yet
    bool client_refused; // too long, which was logged
    char *role;   // NULL until authorized

    ov_id session; // media session, empty: none
    ov_id proxy;
    bool creating; // session requested
    bool ice;      // media flows between client and proxy
    bool mixer;    // mixer acquired
    bool ready;    // told to the client
    bool system;   // registered for the broadcasts of the admins

    ov_dict *loops; // name -> Loop

    ov_dict *interests; // names of the loops the client is told of

    size_t open; // requests of the client not answered

    struct {

        char *host; // of the messages, NULL until the first one
        double pid;
        uint64_t start; // of the time count is of
        size_t count;
        size_t bytes;

    } log; // see ov_vocs_api_log.c

} Conn;

/* The broadcasts of an admin (all of its connections), see
 * ov_vocs_api_admin.c */
typedef struct BroadcastWindow {

    uint64_t start; // of the window count is of
    size_t count;

} BroadcastWindow;

/* The log messages of all connections of a user, also after a reconnect */
typedef struct LogWindow {

    uint64_t start; // of the window count is of
    size_t count;
    size_t bytes;

} LogWindow;

/*----------------------------------------------------------------------------*/

/* Loop of a connection */
typedef struct Loop {

    char *name;
    ov_vocs_permission state;
    bool talking; // told to the others by the client, see event_talking
    bool ended;   // told for the client, which may tell it as well
    bool came;    // to be told who talks there, see tell_activities

    /* As joined, for the proxy as well: the group may be changed within the
     * DB, or the loop deleted, while the client still talks there */
    ov_mc_loop_data data;

    /* Requests are done one after the other: else two of them started from
     * the same state, and joined or left twice */
    bool busy;      // the one performed is part of ov_vocs_api.requests
    ov_list *queue; // Request, the ones to follow

} Loop;

/*----------------------------------------------------------------------------*/

/* The client gives its requests an uuid, which is not unique: whatever is
 * requested from frontend and backend gets one of our own (id) */
typedef struct Request {

    ov_id id;
    RequestType type;
    int socket; // key of the Conn

    ov_value *input; // event of the client, NULL: nobody is answered

    Loop *loop;               // of the Conn (REQUEST_LOOP, REQUEST_VOLUME)
    ov_vocs_permission start; // state when the request was started,
    ov_vocs_permission next;  // after the step asked for,
    ov_vocs_permission state; // and finally
    uint8_t volume;
    bool rejoin; // once none is reached: back to start, see group_changed
    bool rejoined; // none was reached, which the client was told

    Conn *left; // see REQUEST_LEFT

} Request;

/*----------------------------------------------------------------------------*/

struct search_request {

    int socket;
    Request *found;
};

/*
 *      ------------------------------------------------------------------------
 *
 *      DATA AND REQUESTS (ov_vocs_api_data.c)
 *
 *      ------------------------------------------------------------------------
 */

void *ov_vocs_api_i_request_free(void *data);

void *ov_vocs_api_i_loop_free(void *data);

void *ov_vocs_api_i_conn_free(void *data);

ov_dict *ov_vocs_api_i_dict_by_string(void *(*release)(void *));

ov_dict *ov_vocs_api_i_dict_by_socket(void *(*release)(void *));

bool ov_vocs_api_i_set_by_string(ov_dict *dict, const char *key, void *value);

void *ov_vocs_api_i_key_of(int socket);

bool ov_vocs_api_i_lock(ov_vocs_api *self);

void ov_vocs_api_i_unlock(ov_vocs_api *self);

bool ov_vocs_api_i_enter(ov_vocs_api *self);

bool ov_vocs_api_i_set(ov_value *object, const char *key, ov_value *value);

const char *ov_vocs_api_i_parameter(const ov_value *input, const char *key);

Request *ov_vocs_api_i_request_create_unlocked(Conn *conn, RequestType type,
                                               const ov_value *input);

bool ov_vocs_api_i_request_store_unlocked(ov_vocs_api *self, Request *request);

Request *ov_vocs_api_i_request_take_unlocked(ov_vocs_api *self, const char *id);

void ov_vocs_api_i_request_done_unlocked(ov_vocs_api *self, Request *request,
                                         uint64_t code, const char *desc,
                                         ov_value *out);

Request *ov_vocs_api_i_find_request_unlocked(ov_vocs_api *self,
                                             struct search_request search);

/*
 *      ------------------------------------------------------------------------
 *
 *      SEND (ov_vocs_api_send.c)
 *
 *      ------------------------------------------------------------------------
 */

void ov_vocs_api_i_answer_unlocked(ov_vocs_api *self, int socket,
                                   const ov_value *input, uint64_t code,
                                   const char *desc, ov_value *out);

void ov_vocs_api_i_send_unlocked(ov_vocs_api *self, const Conn *conn,
                                 const char *event, ov_value *par);

bool ov_vocs_api_i_set_interest_unlocked(ov_vocs_api *self, int socket,
                                         const char *prefix, const char *id,
                                         bool on);

/* From now on (or not any more) the client is told what happens in the loop */
bool ov_vocs_api_i_set_loop_interest_unlocked(ov_vocs_api *self, Conn *conn,
                                              const char *loop, bool on);

void ov_vocs_api_i_broadcast_unlocked(ov_vocs_api *self, const Conn *conn,
                                      const char *event, const char *type,
                                      const char *prefix, const char *id,
                                      ov_value *par);

void ov_vocs_api_i_tell_unlocked(ov_vocs_api *self, const Conn *conn,
                                 const char *event, ov_value *par);

void ov_vocs_api_i_tell_talking_unlocked(ov_vocs_api *self, const Conn *conn,
                                         const char *loop, bool on);

void ov_vocs_api_i_tell_activity_unlocked(ov_vocs_api *self, const Conn *conn,
                                          const char *loop);

void ov_vocs_api_i_cb_vad(void *userdata, const char *loop, bool on);

/* Tell the merges to all who asked for them */
void ov_vocs_api_i_broadcast_merges_unlocked(ov_vocs_api *self);

void ov_vocs_api_i_cb_merges(void *userdata);

ov_value *ov_vocs_api_i_loop_to_value_unlocked(ov_vocs_api *self,
                                               const char *loop,
                                               ov_vocs_permission state);

void ov_vocs_api_i_broadcast_loop_unlocked(ov_vocs_api *self, const Conn *conn,
                                           const char *loop,
                                           ov_vocs_permission state);

/*
 *      ------------------------------------------------------------------------
 *
 *      END OF A CONNECTION (ov_vocs_api_conn.c)
 *
 *      ------------------------------------------------------------------------
 */

void ov_vocs_api_i_timer_set(ov_vocs_api *self, uint64_t usec);

void ov_vocs_api_i_close_unlocked(ov_vocs_api *self, int socket);

void ov_vocs_api_i_mark_closed_unlocked(ov_vocs_api *self, int socket);

void ov_vocs_api_i_left_unlocked(ov_vocs_api *self, Conn *conn);

void ov_vocs_api_i_drop_session_unlocked(ov_vocs_api *self, Conn *conn);

void ov_vocs_api_i_drop_unlocked(ov_vocs_api *self, Conn *conn);

void ov_vocs_api_i_drop_and_close_unlocked(ov_vocs_api *self, Conn *conn);

/*
 *      ------------------------------------------------------------------------
 *
 *      MEDIA (ov_vocs_api_media.c)
 *
 *      ------------------------------------------------------------------------
 */

Conn *ov_vocs_api_i_conn_of_session_unlocked(const ov_vocs_api *self,
                                             const char *id);

void ov_vocs_api_i_tell_ready_unlocked(ov_vocs_api *self, Conn *conn);

void ov_vocs_api_i_cb_session_created(void *userdata, const char *uuid,
                                      ov_result result,
                                      const ov_vocs_frontend_session *session);

void ov_vocs_api_i_cb_session_completed(void *userdata, const char *session_id);

void ov_vocs_api_i_cb_session_closed(void *userdata, const char *session_id,
                                     ov_vocs_frontend_closed reason);

void ov_vocs_api_i_cb_candidate(void *userdata, const char *session_id,
                                const ov_ice_candidate_info *info);

void ov_vocs_api_i_cb_end_of_candidates(void *userdata, const char *session_id);

void ov_vocs_api_i_cb_mixer_lost(void *userdata, const char *user);

void ov_vocs_api_i_cb_frontend_response(void *userdata,
                                        ov_vocs_frontend_request type,
                                        const char *uuid,
                                        const char *session_id,
                                        ov_result result);

/*
 *      ------------------------------------------------------------------------
 *
 *      LOOPS (ov_vocs_api_loops.c)
 *
 *      ------------------------------------------------------------------------
 */

void ov_vocs_api_i_loop_answered_unlocked(ov_vocs_api *self, Conn *conn,
                                          Request *request, ov_result result);

uint64_t ov_vocs_api_i_loop_request_unlocked(ov_vocs_api *self, Conn *conn,
                                             const char *name, RequestType type,
                                             const ov_value *input,
                                             ov_vocs_permission state,
                                             uint8_t volume);

/* If the loop is joined with another multicast group than the one of the DB: to
 * leave it and to join the one of the DB, without any request of the client */
void ov_vocs_api_i_loop_update_group_unlocked(ov_vocs_api *self, Conn *conn,
                                              Loop *loop);

void ov_vocs_api_i_cb_backend_response(
    void *userdata, const ov_vocs_backend_response *response);

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE CLIENTS (ov_vocs_api_events.c)
 *
 *      ------------------------------------------------------------------------
 */

/* An event of the clients. run is called with the lock held and returns 0, an
 * error code, or LATER. */
typedef struct {

    const char *name;
    bool admin; // of admins only
    uint64_t (*run)(ov_vocs_api *self, Conn *conn, const ov_value *input,
                    ov_value **out);

} ov_vocs_api_event;

extern const ov_vocs_api_event ov_vocs_api_i_events[];
extern const size_t ov_vocs_api_i_events_count;

bool ov_vocs_api_i_register_events(ov_vocs_api *self);

/* Answer of a DB event run unlocked for user. The socket may be closed
 * meanwhile, or be the one of another client: answered only if user is still
 * logged in there. out is taken. */
void ov_vocs_api_i_db_event_done_unlocked(ov_vocs_api *self, const char *name,
                                          int socket, const ov_value *input,
                                          const char *user, uint64_t code,
                                          ov_value *out);

/* Answer of a get_ice_servers request run unlocked for user. Same socket-reuse
 * and OOM guard as ov_vocs_api_i_db_event_done_unlocked. out is taken. */
void ov_vocs_api_i_ice_servers_done_unlocked(ov_vocs_api *self, int socket,
                                             const ov_value *input,
                                             const char *user, uint64_t code,
                                             ov_value *out);

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENTS OF THE ADMINS (ov_vocs_api_admin.c)
 *
 *      ------------------------------------------------------------------------
 */

/* Forgets the broadcast windows (of users) which are over at now */
void ov_vocs_api_i_broadcasts_forget(ov_vocs_api *self, uint64_t now);

uint64_t ov_vocs_api_i_event_broadcast(ov_vocs_api *self, Conn *conn,
                                       const ov_value *input, ov_value **out);

uint64_t ov_vocs_api_i_event_state_mixer(ov_vocs_api *self, Conn *conn,
                                         const ov_value *input, ov_value **out);

ov_value *ov_vocs_api_i_session_to_value_unlocked(const Conn *conn);

/* Whether admin is admin of the domain of the user or role of conn */
bool ov_vocs_api_i_admin_of_conn(const ov_vocs_api *self, const char *admin,
                                 const Conn *conn);

uint64_t ov_vocs_api_i_event_state_session(ov_vocs_api *self, Conn *conn,
                                           const ov_value *input,
                                           ov_value **out);

uint64_t ov_vocs_api_i_event_get_clients(ov_vocs_api *self, Conn *conn,
                                         const ov_value *input, ov_value **out);

/*
 *      ------------------------------------------------------------------------
 *
 *      LOG MESSAGES OF THE CLIENTS (ov_vocs_api_log.c)
 *
 *      ------------------------------------------------------------------------
 */

uint64_t ov_vocs_api_i_event_log(ov_vocs_api *self, Conn *conn,
                                 const ov_value *input, ov_value **out);

/*
 *      ------------------------------------------------------------------------
 *
 *      EVENT LOOP (ov_vocs_api.c)
 *
 *      ------------------------------------------------------------------------
 */

bool ov_vocs_api_i_cb_check(uint32_t id, void *userdata);

#endif /* ov_vocs_api_internal_h */
