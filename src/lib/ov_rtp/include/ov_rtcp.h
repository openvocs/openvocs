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

        @file   ov_rtcp.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_RTCP_H
#define OV_RTCP_H

#include <ov_base/ov_buffer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * RTCP packet type identifiers (RFC 3550).
 */
typedef enum {

    OV_RTCP_INVALID = -1,          /**< Invalid or unknown RTCP packet type. */
    OV_RTCP_SENDER_REPORT = 200,   /**< Sender Report (SR). */
    OV_RTCP_RECEIVER_REPORT = 201, /**< Receiver Report (RR). */
    OV_RTCP_SOURCE_DESC = 202,     /**< Source Description (SDES). */
    OV_RTCP_BYE = 203,             /**< Goodbye (BYE). */

} ov_rtcp_type;

/**
 * Return a human-readable name for an RTCP packet type.
 */
char const *ov_rtcp_type_to_string(ov_rtcp_type type);

struct ov_rtcp_message_struct;

/**
 * Opaque representation of a single RTCP message.
 */
typedef struct ov_rtcp_message_struct ov_rtcp_message;

/**
 * Free an RTCP message and return NULL.
 */
ov_rtcp_message *ov_rtcp_message_free(ov_rtcp_message *self);

/**
 * Tries to decode next RTCP message.
 * On success, *buf points to the first octet AFTER the decoded message,
 * *lenoctets is set to the number of remaining unparsed octets
 *
 * 0 is returned in two cases, which differ in *lenoctets only:
 * - nothing was consumed (*buf and *lenoctets unchanged): there is no
 *   complete RTCP header / packet at *buf. Decoding the datagram ends here.
 * - one packet was skipped (*buf advanced, *lenoctets smaller than before):
 *   its framing was fine, its content was not (bad padding count, malformed
 *   SDES, out of memory). The packets behind it can still be decoded.
 * A loop over a compound packet should use ov_rtcp_message_decode_next,
 * which tells the two apart.
 */
ov_rtcp_message *ov_rtcp_message_decode(uint8_t const **buf, size_t *lenoctets);

/**
 * Decodes the next RTCP packet of a compound packet, like
 * ov_rtcp_message_decode, but tells "skipped" from "nothing left to decode":
 *
 *     ov_rtcp_message *msg = 0;
 *     while (ov_rtcp_message_decode_next(&data, &len, &msg)) {
 *         if (0 != msg) { ...; msg = ov_rtcp_message_free(msg); }
 *     }
 *
 * @param buf pointer to the current position in the RTCP datagram; advanced
 * past the consumed packet when returning true, unchanged otherwise.
 * @param lenoctets pointer to the remaining byte count; decremented by the
 * consumed packet length when returning true, unchanged otherwise.
 * @param msg receives the decoded message (to be freed by the caller), or 0
 * if the packet was skipped or nothing was consumed. Must not be 0.
 * @return true if one packet was consumed (decoded or skipped): go on.
 * false if nothing was consumed: the end of the data, or what is left is no
 * RTCP packet (*lenoctets tells which).
 */
bool ov_rtcp_message_decode_next(uint8_t const **buf, size_t *lenoctets,
                                 ov_rtcp_message **msg);

/**
 * Encode one or more RTCP messages into a compound RTCP packet buffer.
 * See ov_rtcp_messages_encode.
 */
#define ov_rtcp_message_encode(...)                                            \
    ov_rtcp_messages_encode((ov_rtcp_message const *[]){__VA_ARGS__, 0})

/**
 * Encode a NULL-terminated array of RTCP messages into a newly allocated buffer.
 * Only SDES messages are encoded: if any message is of another type (e.g.
 * one decoded from a sender report or BYE), nothing is encoded.
 * @return the compound packet, NULL on error or for an empty array.
 */
ov_buffer *ov_rtcp_messages_encode(ov_rtcp_message const *msgs[]);

/**
 * Return the RTCP packet type of a message, or OV_RTCP_INVALID if NULL.
 */
ov_rtcp_type ov_rtcp_message_type(ov_rtcp_message const *self);

/**
 * Get number of octets this message consumes when encoded. For a message which
 * was decoded it is the length it was received with: a SDES may be shorter once
 * it is encoded again (items which are not supported, padding).
 */
size_t ov_rtcp_message_len_octets(ov_rtcp_message const *self);

/**
 * Create an Service description RTCP message.
 * We only support ONE SSRC/CNAME pair for now
 */
ov_rtcp_message *ov_rtcp_message_sdes(char const *cname, uint32_t ssrc);

/**
 * Return the SSRC identifier of the specified SDES chunk.
 */
uint32_t ov_rtcp_message_sdes_ssrc(ov_rtcp_message const *self,
                                   size_t chunk_index);

/**
 * Return the CNAME string of the specified SDES chunk, or NULL if unavailable.
 */
char const *ov_rtcp_message_sdes_cname(ov_rtcp_message const *self,
                                       size_t chunk_index);

/**
 * Enable internal object caching for RTCP messages up to the given capacity.
 */
void ov_rtcp_enable_caching(size_t capacity);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
