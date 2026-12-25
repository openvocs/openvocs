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
        @file           ov_mc_socket.h
        @author         Markus Töpfer

        @date           2022-11-09


        ------------------------------------------------------------------------
*/
#ifndef ov_mc_socket_h
#define ov_mc_socket_h

#include "ov_socket.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Default UDP port used for multicast sockets. */
#define OV_MC_SOCKET_PORT 12345

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Set the interface the sockets of ov_mc_socket opened afterwards join their
 * group on, and send multicast from, for the whole process. Without, it is
 * the one the routing table has for the group: on a host with several
 * networks maybe not the one of the loops (whoever is on that other network
 * talks into the loops, their RTP is unauthenticated).
 *
 * @param address IPv4 address of the interface; NULL or "": the one of the
 *                routing table
 * @return false (and the former one kept) for anything but a unicast IPv4
 *         address
 */
bool ov_mc_socket_set_interface(const char *address);

/** Open a UDP multicast socket and join the multicast group in config, on the
 * interface of ov_mc_socket_set_interface. Returns fd or -1. */
int ov_mc_socket(ov_socket_configuration config);

/** Open a non-blocking UDP socket to send to the multicast group in config, on
 * the interface of ov_mc_socket_set_interface. It is connected with the group:
 * send() is used with it, and its local address (getsockname) is the source
 * its datagrams have. It is no member of the group and receives nothing.
 * Programs at this host get the datagrams as well.
 * @returns fd or -1, e.g. without a route to the group */
int ov_mc_socket_sender(ov_socket_configuration config);

/** As ov_mc_socket_sender, but not connected: sendto() is used with it, for any
 * number of IPv4 groups. It has no local address: the system selects the one
 * of the interface for each datagram. With an interface set
 * (ov_mc_socket_set_interface) which was deleted and created again sendto()
 * fails: close it, and open another one.
 *
 * Do not send to a group from a socket which is bound to an address: Linux
 * sends from the interface of that address, whatever the routing table has for
 * the group. From a loopback address it reaches only who joined the group on
 * the loopback interface.
 *
 * @param otherwise IPv4 address of the interface to send from if none is set
 *                  with ov_mc_socket_set_interface; NULL: the one of the
 *                  routing table
 * @returns fd or -1 with errno, e.g. if no interface has the address */
int ov_mc_socket_sender_any(const char *otherwise);

/** Leave the multicast group associated with socket. */
bool ov_mc_socket_drop_membership(int socket);

/**
 * Is a socket of ov_mc_socket no member of its group any more, although it
 * could be one? The kernel ends a membership with its interface and tells
 * nobody: if the interface is deleted and created again (a VLAN, a bridge,
 * a network of a container), the socket stays open without errors, but
 * receives nothing, and what is sent over it fails with ENODEV. Without
 * an interface set (ov_mc_socket_set_interface) the socket is also none if
 * the routing table has another interface for the group than when it was
 * opened: that is where whoever joins now receives, and sends to.
 *
 * To be asked now and then (every few seconds, it is one system call) by
 * whoever keeps such a socket. If it is so: close the socket, and open it
 * again with ov_mc_socket.
 *
 * @return true if the membership is lost. false if it is there, if the group
 *         cannot be joined now (no interface: ask again later), or if socket
 *         is none of ov_mc_socket.
 */
bool ov_mc_socket_membership_lost(int socket);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mc_socket_h */
