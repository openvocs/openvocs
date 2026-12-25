/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_event_cc.h
        @author         Töpfer, Markus

        @date           2026-08-24


        ------------------------------------------------------------------------
*/
#ifndef ov_event_cc_h
#define ov_event_cc_h

#include <ov_net/ov_event_loop.h>
#include <ov_io/ov_io.h>

#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Opaque command-and-control event logger handle. */
typedef struct ov_event_cc ov_event_cc;

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_event_cc instance. */
typedef struct ov_event_cc_config {

    ov_event_loop *loop; /**< Event loop driving reconnect timers and I/O. */
    ov_io *io;           /**< I/O manager used for the CC socket connection. */

    char name[PATH_MAX]; /**< Name identifying the reporting component. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_event_cc_config;


/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a new command-and-control event logger instance. */
ov_event_cc *ov_event_cc_create(ov_event_cc_config config);
/** Free a command-and-control event logger instance and return NULL. */
ov_event_cc *ov_event_cc_free(ov_event_cc *self);
/** Cast a generic pointer to ov_event_cc if valid, otherwise NULL. */
ov_event_cc *ov_event_cc_cast(const void *data);

/*----------------------------------------------------------------------------*/

/** Connect to a command-and-control endpoint using the given socket config. */
bool ov_event_cc_connect(ov_event_cc *self, ov_io_socket_config socket);

/*----------------------------------------------------------------------------*/

#define OV_EVENT_CC_KEY_PASSWORD "password" /**< JSON key name redacted from logged messages. */
#define OV_EVENT_CC_REDACTED "***"          /**< Replacement string substituted for redacted values. */

/**
    Send a copy of msg to the cc connection. Secrets, e.g. passwords, are not
    part of the copy (see ov_event_cc_redact).
*/
bool ov_event_cc_log(ov_event_cc *self, int socket, const ov_value *msg);

/*----------------------------------------------------------------------------*/

/**
    Create a copy of msg with each secret replaced by OV_EVENT_CC_REDACTED:
    the value of "password", "pass", "session", "secret", "token",
    "credential", "authorization", "cookie", "totp", "otp", "api_key",
    "private_key", "ice-pwd", "ice_pwd", "challenge" and "signature", in any
    object within msg, the key in upper or lower case. The password of ICE
    within a SDP ("a=ice-pwd:") is overwritten with '*'.

    @returns the copy, NULL on error (e.g. msg nested deeper than 32 levels)
*/
ov_value *ov_event_cc_redact(const ov_value *msg);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_event_cc_h */
