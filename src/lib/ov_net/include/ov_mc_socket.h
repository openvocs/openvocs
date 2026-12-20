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

/** Leave the multicast group associated with socket. */
bool ov_mc_socket_drop_membership(int socket);

#endif /* ov_mc_socket_h */
