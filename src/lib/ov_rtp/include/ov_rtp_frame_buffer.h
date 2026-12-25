/***

Copyright   2018        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     @file           ov_rtp_frame_buffer.h
     @author         Michael Beer

     The framebuffer keeps RTP frames.

     Whenever a frame is added, it is checked whether for the SSID of the
     frame there are already frames.
     If there are frames belonging to the particular SSID,
     they are stored ordered oldest first.
     The max number of frames stored is configurable.
     Other frames are silently dropped.

     The buffer can be asked to return a list of oldest frames, one frame
     per SSID.

     Cost: adding a frame takes constant time for a stream whose frames come
     in order (a frame out of order moves the younger frames of its stream
     only), independent of the number of streams buffered.

     Memory bound: at most 256 streams (SSRCs) are buffered at once, frames
     of one more stream are refused (handed back by ov_rtp_frame_buffer_add).
     Each stream holds at most num_frames_to_buffer_per_stream frames (at
     most 4096). The buffer thus holds at most
     256 * num_frames_to_buffer_per_stream frames, each of the size the
     caller allocated for it (an RTP datagram is at most 64 KiB). Besides,
     it keeps the position of at most 512 streams (some bytes each).

     Not thread-safe: a frame buffer is used by one thread at a time, the
     caller locks if it shares one.

 **/

#ifndef ov_rtp_frame_buffer_h
#define ov_rtp_frame_buffer_h

/*----------------------------------------------------------------------------*/

#include "ov_rtp_frame.h"
#include <stdbool.h>
#include <stddef.h>

#include <ov_base/ov_list.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *                                  TYPEDEFS
 ******************************************************************************/

/**
 * Base handle for an RTP frame jitter buffer organized per SSRC.
 *
 * The layout is frozen: no member is added within version 4.
 */
typedef struct {

    uint32_t magic_number; /**< Magic identifier for runtime type verification. */
    void *(*free)(void *); /**< Destructor callback freeing the buffer implementation. */

} ov_rtp_frame_buffer;

/**
 * Configuration parameters for creating an ov_rtp_frame_buffer.
 */
typedef struct {

    size_t num_frames_to_buffer_per_stream; /**< Maximum frames buffered per SSRC stream. */

    /** Gaps of up to this many frames keep their time: the frame behind is
     * handed out once as many calls as frames are missing got none of the
     * stream, so the caller may conceal them. 0: handed out at once, the
     * stream skips the gap. A frame shorter than the interval of the calls
     * (10 ms frames, taken each 20 ms) which is lost delays its stream by the
     * rest of the interval, up to num_frames_to_buffer_per_stream frames. */
    size_t hold_gaps;

    /** The first frame of a stream, and the one after a pause, waits for this
     * many calls or until as many more frames are buffered: without, a second
     * frame a little late is a gap at once. 0: handed out at once. */
    size_t prebuffer;

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_rtp_frame_buffer_config;

/******************************************************************************
 *                                 FUNCTIONS
 ******************************************************************************/

/**
 * Create a new RTP frame buffer with the given configuration.
 */
ov_rtp_frame_buffer *
ov_rtp_frame_buffer_create(ov_rtp_frame_buffer_config config);

/*----------------------------------------------------------------------------*/

/**
 * Free an RTP frame buffer and all buffered frames, returning NULL.
 */
ov_rtp_frame_buffer *ov_rtp_frame_buffer_free(ov_rtp_frame_buffer *self);

/*----------------------------------------------------------------------------*/

/**
 * tries to add a frame to the frame buffer.
 * If another frame had to be replaced or this frame could not be inserted,
 * returns a pointer to the frame not (any more) in buffer. Otherwise 0.
 *
 * A frame which is not younger than the last one handed out of its SSRC
 * (ov_rtp_frame_buffer_get_current_frames) came too late and is not
 * inserted. A stream which starts again is accepted: with the 2nd frame in
 * order if its sequence numbers are more than 100 behind (one alone may be a
 * duplicate which was delayed), otherwise with the 5th.
 */
ov_rtp_frame *ov_rtp_frame_buffer_add(ov_rtp_frame_buffer *restrict self,
                                      ov_rtp_frame *frame);

/*----------------------------------------------------------------------------*/

/**
 * @returns the buffered frame of this SSRC with this sequence number, NULL if
 * there is none. It is owned by the buffer.
 */
ov_rtp_frame *ov_rtp_frame_buffer_find(ov_rtp_frame_buffer *self, uint32_t ssrc,
                                       uint16_t sequence_number);

/*----------------------------------------------------------------------------*/

/**
 * Pop and return a list of the oldest buffered RTP frames, one per active SSRC.
 * Frames which have to wait (hold_gaps, prebuffer) stay in the buffer.
 *
 * To be called once per frame interval. If each of 500 calls in a row left
 * a frame of a stream in the buffer, the stream is delayed more than it has
 * to be: its next frame is dropped, its delay is one frame less from then
 * on. So after a stall of the network a stream without a pause is late for a
 * while, 10 seconds for each frame with 20 ms each: what is late now bridges
 * the next stall.
 */
ov_list *
ov_rtp_frame_buffer_get_current_frames(ov_rtp_frame_buffer *restrict self);

/*----------------------------------------------------------------------------*/

/**
 * Pop and return the oldest buffered frame of one stream, to be freed by the
 * caller. For streams of frames shorter than the interval of
 * ov_rtp_frame_buffer_get_current_frames (e.g. 10 ms frames, taken each
 * 20 ms): the caller takes the rest of the interval with this. The stream
 * counts as played up to the frame returned.
 *
 * @returns NULL if no frame of ssrc is buffered
 */
ov_rtp_frame *ov_rtp_frame_buffer_pop_frame(ov_rtp_frame_buffer *self,
                                            uint32_t ssrc);

/*----------------------------------------------------------------------------*/

/**
 * Print frame buffer to a stream.
 */
void ov_rtp_frame_buffer_print(FILE *stream, ov_rtp_frame_buffer const *buffer);

/*----------------------------------------------------------------------------*/

/**
 * Remove and free all frames currently stored in the buffer. What was handed
 * out before is forgotten, frames of any sequence number are accepted.
 */
bool ov_rtp_frame_buffer_clear(ov_rtp_frame_buffer *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_rtp_frame_buffer_h */
