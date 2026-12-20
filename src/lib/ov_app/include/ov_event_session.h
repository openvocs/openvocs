/***
        ------------------------------------------------------------------------

        Copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_session.h
        @author         Markus Töpfer

        @date           2023-12-09

        ov_event_session provides a session password for some user login.
        The session has a default runtime of 1 hour and can be updated within
        that timespan to be valid for another hour.

        ------------------------------------------------------------------------
*/
#ifndef ov_event_session_h
#define ov_event_session_h

#include <ov_base/ov_id.h>
#include <ov_net/ov_event_loop.h>

#define OV_EVENT_SESSIONS_PATH "/var/lib/openvocs/sessions" /**< Default directory path for persisted session files. */
#define OV_EVENT_SESSIONS_FILE "sessions.json"      /**< Default filename for persisted session data. */

/*----------------------------------------------------------------------------*/

/** Opaque user login session manager handle. */
typedef struct ov_event_session ov_event_session;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_event_session instance. */
typedef struct ov_event_session_config {

    ov_event_loop *loop; /**< Event loop driving periodic session cleanup timers. */

    char path[PATH_MAX + 100]; /**< Directory or file path for persisting sessions. */

    struct {

        uint64_t max_lifetime_usec;          /**< Sliding session expiration timeout in microseconds. */
        uint64_t max_absolute_lifetime_usec; /**< Maximum absolute session lifetime from creation in microseconds. */
        uint64_t threadlock_timeout_usec;    /**< Thread lock acquisition timeout in microseconds. */

        /** Sessions of one user at once, the one unused longest goes for
         * a new one (default 16) */
        uint64_t max_sessions_per_user;

    } limit; /**< Session lifetime and concurrency limits. */

} ov_event_session_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new event session manager with the given configuration. */
ov_event_session *ov_event_session_create(ov_event_session_config config);
/** Free an event session manager and return NULL. */
ov_event_session *ov_event_session_free(ov_event_session *self);
/** Cast a generic pointer to ov_event_session if valid, otherwise NULL. */
ov_event_session *ov_event_session_cast(const void *data);

/*----------------------------------------------------------------------------*/

/**
        Thread-safe session creation that copies the new session id into out
        while holding the internal lock (avoids returning a raw pointer into
        internal session storage).
*/
bool ov_event_session_init_id(ov_event_session *self, const char *client,
                              const char *user, ov_id out);

/*----------------------------------------------------------------------------*/

/**
        Replace the id of a session by a new one, if id is the one of the
        session of client and user (and it is not expired). The session
        keeps its time of creation: the absolute lifetime counts from the
        login which created it (ov_event_session_init_id), whatever the
        number of renewals.

        @param self     sessions
        @param client   key of the session
        @param user     user of the session
        @param id       current id of the session
        @param out      new id of the session
        @returns false if there is no such session, out is unchanged then
*/
bool ov_event_session_renew_id(ov_event_session *self, const char *client,
                               const char *user, const char *id, ov_id out);

/*----------------------------------------------------------------------------*/

/**
        Delete all sessions of a user, e.g. when the password was changed
        or the user was deleted.

        @param self     sessions
        @param user     user of the sessions
        @returns number of sessions deleted
*/
size_t ov_event_session_delete_user(ov_event_session *self, const char *user);

/*----------------------------------------------------------------------------*/

/** Delete the session associated with client. */
bool ov_event_session_delete(ov_event_session *self, const char *client);

/*----------------------------------------------------------------------------*/

/** Refresh the expiration timestamp of an existing session matching client, user, and id. */
bool ov_event_session_update(ov_event_session *self, const char *client,
                             const char *user, const char *id);

/*----------------------------------------------------------------------------*/

/**
        Thread-safe lookup that copies the session's username into out while
        holding the internal lock (avoids returning a raw pointer into
        internal session storage).
*/
bool ov_event_session_get_user_copy(ov_event_session *self, const char *client,
                                    char *out, size_t out_size);

/*----------------------------------------------------------------------------*/

/** Verify that a non-expired session exists matching client, user, and id. */
bool ov_event_session_verify(ov_event_session *self, const char *client,
                             const char *user, const char *id);

/*----------------------------------------------------------------------------*/

/** Persist all active sessions to disk at the configured path. */
bool ov_event_session_save(ov_event_session *self);

/*----------------------------------------------------------------------------*/

/** Load previously persisted sessions from disk at the configured path. */
bool ov_event_session_load(ov_event_session *self);

#endif /* ov_event_session_h */
