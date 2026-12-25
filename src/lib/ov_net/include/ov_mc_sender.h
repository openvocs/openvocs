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
        @file           ov_mc_sender.h
        @date           2026-12-22

        Sends to the multicast groups of the loops, for whoever has a socket
        bound to an internal address.

        ------------------------------------------------------------------------
*/
#ifndef ov_mc_sender_h
#define ov_mc_sender_h

#include "ov_socket.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * A socket which sends to any number of IPv4 multicast groups. It is opened
 * with the first datagram, and again if it fails (e.g. its interface was
 * created again), or takes nothing for a second as if its buffer was full, at
 * most once per second. It sends from the same port again if this is possible:
 * who gets the datagrams may tell the talkers by it (ov_merge).
 *
 * All 0 is one which is not open. Not to be used by several threads at once.
 */
typedef struct ov_mc_sender {

    bool open; /**< There is a socket. */
    int fd;    /**< The socket, if open. */
    int error; /**< errno of the last try to open it, 0 if it was opened. */

    uint64_t opened_usec; /**< Time of the last try to open it, 0: never. */

    uint64_t full_usec; /**< Its buffer is full since then, 0: it is not. */
    uint64_t last_usec; /**< Time it was full at last. */
    uint16_t port;      /**< Port it sends from, 0: not known yet. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[4];

} ov_mc_sender;

/** Datagrams which were not sent, for a log message once in a while. All 0
 * before the first one.
 * The layout is frozen: no member is added within version 4. */
typedef struct ov_mc_sender_log {

    uint64_t failed;      /**< Not sent since the last message. */
    uint64_t logged_usec; /**< Time of the last message, 0: none. */

} ov_mc_sender_log;

/*----------------------------------------------------------------------------*/

/**
 * The address of a loop, for ov_mc_sender_send: an IPv4 multicast group is
 * one whatever family is, any other host has to be an address of family.
 *
 * @param family    the one of the socket at the internal address
 * @param to        host and port of the loop
 * @param address   set to the address
 * @param length    set to the length of the address
 * @returns false if there is none
 */
bool ov_mc_sender_address(sa_family_t family, const ov_socket_configuration *to,
                          struct sockaddr_storage *address, socklen_t *length);

/**
 * Send a datagram to a loop.
 *
 * To an IPv4 multicast group it is not sent from socket: this is bound to an
 * internal address, and Linux sends from the interface of it whatever the
 * routing table has. From a loopback address nobody who joined the group on
 * the network got it, and there was no error. It is sent by self, on the
 * interface of ov_mc_socket_set_interface; without one on the interface of the
 * internal address, or if this is a loopback address on the one the routing
 * table has for the group.
 *
 * To any other address it is sent from socket.
 *
 * @param self      the sender to groups
 * @param socket    bound to the internal address
 * @param local     the internal address (ov_socket_get_data of socket)
 * @param address   of the loop, see ov_mc_sender_address
 * @param length    of the address
 * @param data      the datagram
 * @param size      of the datagram
 * @returns false with errno if it was not sent
 */
bool ov_mc_sender_send(ov_mc_sender *self, int socket,
                       const ov_socket_data *local,
                       const struct sockaddr_storage *address, socklen_t length,
                       const uint8_t *data, size_t size);

/** Close the socket, if it is open. self may be used again. */
void ov_mc_sender_close(ov_mc_sender *self);

/**
 * Count a datagram which was not sent.
 *
 * @param self      of all datagrams which share the message
 * @param failed    number of them since the last message, with this one
 * @returns true if it is to be logged: the first one, then once in 10 seconds
 */
bool ov_mc_sender_log_due(ov_mc_sender_log *self, uint64_t *failed);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mc_sender_h */
