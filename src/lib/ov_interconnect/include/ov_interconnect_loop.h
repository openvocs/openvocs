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
        @file           ov_interconnect_loop.h
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_loop_h
#define ov_interconnect_loop_h

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Opaque handle representing a local interconnect audio loop. */
typedef struct ov_interconnect_loop ov_interconnect_loop;

/*----------------------------------------------------------------------------*/

#include "ov_interconnect.h"

/*----------------------------------------------------------------------------*/

/** Configuration for creating an ov_interconnect_loop. */
typedef struct ov_interconnect_loop_config {

    ov_event_loop *loop;               /**< Event loop for socket I/O. */
    ov_interconnect *base;             /**< Owning interconnect instance. */
    char name[OV_HOST_NAME_MAX];       /**< Unique loop name. */
    ov_socket_configuration multicast; /**< Multicast destination group. */
    ov_socket_configuration internal;  /**< Local interface for mixer RTP. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_interconnect_loop_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Create a loop: a UDP socket at config.internal.host (any port), which
 * receives the RTP of the mixer of the loop. What the remote interconnects
 * sent is not sent by this socket, but by one for all IPv4 multicast groups, on
 * the interface of ov_mc_socket_set_interface. If none is set it is the one of
 * internal.host, or of the routing table if this is a loopback address.
 *
 * @param config    loop, name, internal.host, multicast.host and
 *                  multicast.port are required. base MUST outlive the
 *                  loop, it gets the RTP received
 *                  (ov_interconnect_loop_io).
 *
 * NOTE Datagrams are taken from the host of the mixer which is assigned to
 * the loop only (the address is compared, not the port). Without a mixer
 * assigned all of them are ignored. An address is no proof of the sender:
 * the internal interface is expected to be reachable by the mixers only.
 *
 * Datagrams which are ignored (no mixer, another host, no RTP) and errors
 * of the socket are logged once, then at most every 10 seconds for each of
 * these reasons, with the number of events without a message.
 *
 * An error of the socket does not close or reopen it.
 */
ov_interconnect_loop *
ov_interconnect_loop_create(ov_interconnect_loop_config config);

/**
 * Closes the socket and drops the mixer of the loop, if one is assigned.
 *
 * @returns NULL
 */
void *ov_interconnect_loop_free(void *self);

/**
 * @returns the SSRC of the loop, never 0 for a loop
 */
uint32_t ov_interconnect_loop_get_ssrc(const ov_interconnect_loop *self);
/** Return the configured name of the loop, or NULL on error. */
const char *ov_interconnect_loop_get_name(const ov_interconnect_loop *self);

/** Return true if a mixer is currently assigned to this loop. */
bool ov_interconnect_loop_has_mixer(const ov_interconnect_loop *self);

/** Assign an available mixer to this loop and start forwarding. */
bool ov_interconnect_loop_assign_mixer(ov_interconnect_loop *self);
/** Unassign the mixer matching the given socket descriptor from this loop. */
bool ov_interconnect_loop_unassign_mixer(ov_interconnect_loop *self, int socket);

/** Return the socket descriptor of the assigned mixer, or -1 on error. */
int ov_interconnect_loop_get_mixer(const ov_interconnect_loop *self);

/** Return the mixer forwarding target descriptor for this loop. */
ov_mixer_forward
ov_interconnect_loop_get_forward(const ov_interconnect_loop *self);

/** Return the multicast loop data (address, name, and volume) for this loop. */
ov_mc_loop_data
ov_interconnect_loop_get_loop_data(const ov_interconnect_loop *self);

/**
 * Send a RTP frame to the multicast group of the loop, and to the loops
 * it is duplicated to, if any (ov_interconnect_loop_duplicate). A frame which
 * was not sent is logged, at most every 10 seconds for all loops.
 *
 * @returns true if the frame was sent to the multicast group of the loop
 */
bool ov_interconnect_loop_send(ov_interconnect_loop *self,
                               const uint8_t *buffer, size_t size);

/** Enable or disable duplicating outgoing RTP frames to the loop dest, for
 * all sessions which use the loop. A loop may be duplicated to several ones at
 * the same time, which are told apart by dest.name.
 *
 * @returns false if this is not possible: dest has no valid address, or there
 * are too many of them (16). The other ones are kept. */
bool ov_interconnect_loop_duplicate(ov_interconnect_loop *self,
                               ov_mc_loop_data dest, bool on);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_loop_h */
