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

        @file   ov_rtp_stream_buffer.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2023 German Aerospace Center DLR e.V. (GSOC)

        The sliding window works on the distance of sequence numbers
        modulo 2^16: a stream which wraps from 65535 to 0 is continued
        without a glitch.

        ------------------------------------------------------------------------
*/
#ifndef OV_STREAM_BUFFER_H
#define OV_STREAM_BUFFER_H
/*----------------------------------------------------------------------------*/

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>

#include "ov_rtp_frame.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

struct ov_rtp_stream_buffer;
/**
 * Opaque per-stream RTP sliding-window reorder buffer, for one SSRC at a
 * time (see ov_rtp_stream_buffer_accept).
 *
 * Thread safety: each buffer has its own lock, taken by every function
 * below. Several threads may put, get, look ahead and configure the same
 * buffer at the same time (e.g. one thread receiving, another one mixing).
 * A lookahead is a snapshot: another thread might get the frames before the
 * caller does. ov_rtp_stream_buffer_free is the exception - nobody may use
 * the buffer while or after it is freed.
 */
typedef struct ov_rtp_stream_buffer ov_rtp_stream_buffer;

/*----------------------------------------------------------------------------*/

/**
 * Create a new RTP stream buffer holding at most max_num_frames frames.
 */
ov_rtp_stream_buffer *ov_rtp_stream_buffer_create(size_t max_num_frames);

/**
 * Free an RTP stream buffer and all buffered frames, returning NULL.
 */
ov_rtp_stream_buffer *ov_rtp_stream_buffer_free(ov_rtp_stream_buffer *self);

/*----------------------------------------------------------------------------*/

/**
 * Configure the inclusive SSRC range [bottom_ssid, top_ssid] accepted by the
 * buffer.
 *
 * One active SSRC at a time: the buffer is ONE stream. Its slots are keyed
 * by the sequence number only, the SSRC of a frame is not part of the key.
 * Frames of several SSRCs of the range put at the same time are mixed into
 * one sequence (a frame of one SSRC is taken for a duplicate of, or is
 * handed out in place of, the frame of another one with the same sequence
 * number). The range is meant for a stream whose SSRC may change (e.g. a
 * sender which restarts): use one buffer per SSRC for several senders at
 * once.
 */
bool ov_rtp_stream_buffer_accept(ov_rtp_stream_buffer *self,
                                 uint32_t bottom_ssid, uint32_t top_ssid);

/*----------------------------------------------------------------------------*/

/**
 * Set specific SSRC to block.
 * Only one SSRC can be blocked at the same time - if you call
 *
 * ov_rtp_stream_buffer_set_blocked_ssid(rtpbuf, 12); // No more frames with
 * SSRC 12 will be accepted ov_rtp_stream_buffer_set_blocked_ssid(rtpbuf, 13);
 * // SSRC 12 will be accepted again. SSRC 13 will not be accepted any more
 *
 * Does not affect the SSRC range to accept.
 */
bool ov_rtp_stream_buffer_set_blocked_ssid(ov_rtp_stream_buffer *self,
                                           uint32_t blocked_ssid);

/*----------------------------------------------------------------------------*/

/**
 * Reject all incoming SSRCs until ov_rtp_stream_buffer_accept is called again.
 */
bool ov_rtp_stream_buffer_dont_accept_any(ov_rtp_stream_buffer *self);

/*----------------------------------------------------------------------------*/

/**
 * Insert an RTP frame into the stream buffer if its SSRC is accepted.
 *
 * Ownership: if true is returned, the frame belongs to the buffer - it is
 * handed out again by ov_rtp_stream_buffer_get, or freed by the buffer
 * (frames skipped as lost, reset of the stream, free of the buffer). The
 * caller must not use or free it any more.
 * If false is returned (SSRC not accepted, duplicate, outside of the
 * window, no buffer), the frame is still the caller's, who has to free it.
 */
bool ov_rtp_stream_buffer_put(ov_rtp_stream_buffer *self, ov_rtp_frame *frame);

/*----------------------------------------------------------------------------*/

/**
 * Summary of contiguous RTP frames ready to be read from the stream buffer.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {
    size_t number_of_frames_ready; /**< Number of ready frames currently available. */
    uint16_t sequence_number;      /**< Sequence number of the next ready frame. */
} ov_rtp_stream_buffer_lookahead_info;

/**
 * Inspect the currently ready frames without removing them from the buffer.
 */
ov_rtp_stream_buffer_lookahead_info
ov_rtp_stream_buffer_lookahead(ov_rtp_stream_buffer const *self);

/**
 * Returns number of frames actually put into array.
 * The frames returned belong to the caller, who has to free them.
 */
ssize_t ov_rtp_stream_buffer_get(ov_rtp_stream_buffer *self,
                                 ov_rtp_frame **array, size_t frames_to_return);

/*----------------------------------------------------------------------------*/

/**
 * Print a human-readable dump of the stream buffer state to out.
 */
void ov_rtp_stream_buffer_print(ov_rtp_stream_buffer const *self, FILE *out);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
