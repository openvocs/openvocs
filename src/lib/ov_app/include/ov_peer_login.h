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
        @file           ov_peer_login.h
        @author         Markus Töpfer
        @date           2026-12-13

        Login of a service at its manager (e.g. an ICE proxy or a mixer at
        ov_vocs), with a password both have in a file. It is sent with the
        event OV_PEER_LOGIN_EVENT. (Users log in with ov_app_enable_login.)

        ov_app does both sides, see "peer" of ov_app_config. Use this module
        if whoever logs in is to be told apart further.

        All functions but create and free may be called by any thread.

        ------------------------------------------------------------------------
*/
#ifndef ov_peer_login_h
#define ov_peer_login_h

#include <ov_net/ov_socket.h>
#include <ov_value/ov_value.h>

#include <stdbool.h>
#include <stdint.h>

/** Event of the login, sent by whoever opened the connection. */
#define OV_PEER_LOGIN_EVENT "broker_login"

/** Opaque login instance. */
typedef struct ov_peer_login ov_peer_login;

/** @param path     file with the password, read with each login
 *  @param peers    who logs in, for the log */
ov_peer_login *ov_peer_login_create(const char *path, const char *peers);

/** @returns NULL */
ov_peer_login *ov_peer_login_free(ov_peer_login *self);

/** Check the password of input, the event received at socket. A peer which
 * failed too often is refused for some time.
 * @returns 0 if the password is right, an error code otherwise */
uint64_t ov_peer_login_check(ov_peer_login *self, int socket,
                             const ov_value *input);

/** To be called if a connection is closed. */
void ov_peer_login_closed(ov_peer_login *self, int socket);

/** The login to be sent to a manager.
 * @param path file with the password
 * @returns the event, to be wiped with ov_peer_login_message_free, or NULL if
 * there is no password in the file */
ov_value *ov_peer_login_message(const char *path);

/** Wipe the password of msg, and free it. @returns NULL */
ov_value *ov_peer_login_message_free(ov_value *msg);

/** Log a warning if the file is accessible by others, or has the password of
 * the examples: whoever knows it connects as a service. */
void ov_peer_login_check_file(const char *path);

/** Whether a peer login may be sent, or accepted, over socket: the password
 * is in the clear over TCP. TLS and local sockets are always allowed, TCP
 * only to or at a loopback address (127.0.0.0/8, the IPv6 loopback, IPv4
 * loopback mapped to IPv6, "localhost"). Any other host (e.g. 0.0.0.0, a
 * name) with TCP only if plaintext is set: a warning is logged then. An error
 * is logged for each socket refused.
 *
 * @param socket     the listener or the socket connected to
 * @param plaintext  config "plaintext": the network is protected otherwise
 * @param name       of the socket, for the log
 * @returns true if allowed */
bool ov_peer_login_socket_allowed(const ov_socket_configuration *socket,
                                  bool plaintext, const char *name);

/** Whether path is a readable regular file below dir, without "..", without
 * symbolic links in any component below dir or at the file itself, and not a
 * key/certificate or vocs control password file.
 *
 * @param path  candidate password file path
 * @param dir   allowed base directory (must be absolute, e.g.
 *              "/etc/openvocs/services/")
 * @returns true if allowed */
bool ov_peer_login_path_allowed(const char *path, const char *dir);

#endif /* ov_peer_login_h */
