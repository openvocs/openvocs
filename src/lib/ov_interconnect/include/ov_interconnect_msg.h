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
        @file           ov_interconnect_msg.h
        @author         Töpfer, Markus

        @date           2026-01-15


        ------------------------------------------------------------------------
*/
#ifndef ov_interconnect_msg_h
#define ov_interconnect_msg_h

#include <ov_value/ov_value.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Version of the signaling this library speaks: 2. A remote
 * which sends none (as former versions of this library) speaks version 1.
 * It is raised if some later message means something else to a
 * remote which knows it; what a remote does not know it ignores. */
#define OV_INTERCONNECT_MSG_PROTOCOL 2

/** Optional key of the parameter of a register, and of the response to it:
 * OV_INTERCONNECT_MSG_PROTOCOL of the sender, a number. */
#define OV_INTERCONNECT_MSG_VERSION "version"

/** Optional key beside OV_INTERCONNECT_MSG_VERSION: what the sender is able
 * to do, an array of strings. An unknown one is to be ignored. */
#define OV_INTERCONNECT_MSG_CAPABILITIES "capabilities"

/** Capability: keepalives with MESSAGE-INTEGRITY
 * (OV_INTERCONNECT_MSG_KEEPALIVE_KEY) */
#define OV_INTERCONNECT_CAPABILITY_SIGNED_KEEPALIVE "signed_keepalive"

/** Set version and capabilities of this library at the parameter of a
 * register, or the response to it. */
bool ov_interconnect_msg_set_capabilities(ov_value *object);

/** The version of the signaling of the sender of object (parameter of a
 * register, or the response to it). 1 if it tells none, or no valid one. */
uint32_t ov_interconnect_msg_get_version(const ov_value *object);

/** Does the sender of object tell that it has the capability? A remote
 * of version 1 tells none, whatever it is able to do. */
bool ov_interconnect_msg_has_capability(const ov_value *object,
                                        const char *capability);

/*----------------------------------------------------------------------------*/

/** Create a signaling register message with instance name and password. */
ov_value *ov_interconnect_msg_register(const char *name, const char *pass);

/*----------------------------------------------------------------------------*/

/**
 *  Request of the client role for a media session.
 *
 *  @param name         loop name of the media session
 *  @param codec        codec name to negotiate
 *  @param host         media address of the sender
 *  @param port         media port of the sender (1 ... 65535)
 *  @param fingerprint  fingerprint of the certificate the sender uses for
 *                      DTLS ("sha-256 AB:CD:.."), the receiver verifies the
 *                      DTLS handshake against it. MAY be NULL only for
 *                      instances which run without encryption: the
 *                      parameter is not set then, and the request is
 *                      refused by an instance with encryption.
 */
ov_value *ov_interconnect_msg_connect_media(const char *name,
                                                 const char *codec,
                                                 const char *host,
                                                 uint32_t port,
                                                 const char *fingerprint);

/*----------------------------------------------------------------------------*/

/** Key of a connect_media request (parameter) and of its response: what
 * the sender adds to the key of the keepalives of the session, as hex. */
#define OV_INTERCONNECT_MSG_KEEPALIVE_KEY "keepalive_key"

/**
 *  Set OV_INTERCONNECT_MSG_KEEPALIVE_KEY of the parameter of a connect_media
 *  request, or of the response to it.
 *
 *  @param object   parameter or response object
 *  @param part     bytes of the sender
 *  @param size     number of bytes (1 ... 64)
 */
bool ov_interconnect_msg_set_keepalive_key(ov_value *object,
                                           const uint8_t *part, size_t size);

/*----------------------------------------------------------------------------*/

/**
 *  Read OV_INTERCONNECT_MSG_KEEPALIVE_KEY of object.
 *
 *  @returns false if there is none, or if it is no hex string of exactly
 *  size bytes. A remote without it does not sign its keepalives.
 */
bool ov_interconnect_msg_get_keepalive_key(const ov_value *object,
                                           uint8_t *part, size_t size);

/*----------------------------------------------------------------------------*/

/** Create a signaling connect_loops message to announce loops to a peer. */
ov_value *ov_interconnect_msg_connect_loops(void);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_interconnect_msg_h */
