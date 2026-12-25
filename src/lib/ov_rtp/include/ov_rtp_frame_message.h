/***
        ------------------------------------------------------------------------

        Copyright (c) 2020 German Aerospace Center DLR e.V. (GSOC)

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

        @file           ov_rtp_frame_message.h
        @author         Michael J. Beer

        ------------------------------------------------------------------------
*/
#ifndef OV_RTP_FRAME_MESSAGE_H
#define OV_RTP_FRAME_MESSAGE_H

/*----------------------------------------------------------------------------*/

#include "ov_rtp_frame.h"
#include <ov_net/ov_thread_message.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Thread message type identifier for ov_rtp_frame_message. */
#define OV_RTP_FRAME_MESSAGE_TYPE                                              \
    ((int)(OV_THREAD_MESSAGE_START_USER_TYPES + 'r' + '0'))

/*----------------------------------------------------------------------------*/

/**
 * Thread message wrapper carrying an ov_rtp_frame pointer.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    ov_thread_message public; /**< Base thread message header. */

    ov_rtp_frame *frame; /**< Contained RTP frame payload. */

} ov_rtp_frame_message;

/*----------------------------------------------------------------------------*/

/**
 * Enable internal object caching for RTP frame messages up to cache_size entries.
 */
void ov_rtp_frame_message_enable_caching(size_t cache_size);

/*----------------------------------------------------------------------------*/

/**
 * Wrap an RTP frame in a new ov_thread_message of type OV_RTP_FRAME_MESSAGE_TYPE.
 */
ov_thread_message *ov_rtp_frame_message_create(ov_rtp_frame *frame);

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
