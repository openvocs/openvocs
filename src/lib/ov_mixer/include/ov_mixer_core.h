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
        @file           ov_mixer_core.h
        @author         Markus Töpfer
        @author         Michael Beer

        @date           2023-01-21


        ------------------------------------------------------------------------
*/
#ifndef ov_mixer_core_h
#define ov_mixer_core_h

#include <ov_net/ov_event_loop.h>
#include <ov_net/ov_socket.h>

#include <ov_loop/ov_mc_loop_data.h>
#include <ov_loop/ov_mixer_msg.h>
#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** A mixer for one user: receives the loops (multicast, RTP with Opus) joined,
 * mixes them each 20 ms, and sends the mix to the forward, or hands it to a
 * function as PCM (ov_mixer_core_set_pcm), or both. All functions are to
 * be called on the event loop thread.
 *
 * Senders may use Opus frames of any length (2.5 to 120 ms). Each 20 ms, 20 ms
 * of each stream are mixed: frames longer than that are mixed in pieces over
 * the next mixes, shorter ones are collected from the buffer up to 20 ms (a
 * stream short of that is mixed with the next frame). Of a stream at most one
 * frame and 20 ms are pending; what comes faster is dropped, the oldest PCM
 * first. Frames which cannot be decoded are not mixed, logged once per
 * stream. */
typedef struct ov_mixer_core ov_mixer_core;

/** Streams (SSRCs) decoded at once. Beyond, the stream unused longest is
 * replaced if idle for 2 seconds; else the sender address holding most
 * streams gives up its stream unused longest, if it holds more than the new
 * sender would; frames of new streams are dropped else. */
#define OV_MIXER_CORE_MAX_STREAMS 256

/** Audio and buffer settings (ov_mixer_msg.h), each 0 for its default:
 *
 *  agc             with agc.enabled the level of each speaker is brought to
 *                  agc.target_level_dbfs (see ov_pcm_agc.h). The volume of the
 *                  loop is applied afterwards: volume 100 is the target level,
 *                  50 half of its amplitude. The mix is always limited softly,
 *                  agc.soft_limiter is ignored.
 *  incoming_vad    frames without voice (see vad) do not change the gain of the
 *                  agc: pauses and noise are not raised
 *  drop_no_va      with incoming_vad: frames without voice are not mixed
 *  samplerate_hz   ignored, the mixer runs at 48 kHz (Opus)
 *  comfort_noise_max_amplitude
 *                  level of the comfort noise in dB, at most 0 (a config
 *                  with a level above 0 dB is refused)
 *  normalize_input ignored, see agc
 *  rtp_keepalive   comfort noise is sent while there is nothing to mix
 *  max_num_frames_to_mix
 *                  most frames mixed at once (the loudest), 0 for all
 *  normalize_mixing_result_by_square_root
 *                  the mix of n frames is scaled by 1/sqrt(n)
 *  limit.frame_buffer_max
 *                  frames buffered per stream, 0 for 10, at most 100
 *  limit.streams_per_sender
 *                  streams (SSRCs) one sender address holds at most, 0 for
 *                  all (OV_MIXER_CORE_MAX_STREAMS). With a share, a sender
 *                  at it replaces its own stream unused longest if idle for
 *                  2 seconds, and a flood of SSRCs of one sender does not
 *                  lock out the others. The ice proxy sends the streams of
 *                  all its clients from one address: a share below the
 *                  speakers it carries silences some of them.
 *
 *  Whatever the limits, at most 32 new streams a second are taken, 16 of them
 *  of one sender address: each costs a decoder. If more than 16 clients of one
 *  ice proxy talk at once when a mixer joins a loop, some are heard a second
 *  later.
 */
typedef struct ov_mixer_core_config {

    ov_event_loop *loop;   /**< Event loop, left to the caller (required). */
    ov_mixer_config mixer; /**< Audio and buffer settings. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_mixer_core_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a mixer. @returns NULL on error */
ov_mixer_core *ov_mixer_core_create(ov_mixer_core_config config);
/** Leave all loops and free the mixer. */
ov_mixer_core *ov_mixer_core_free(ov_mixer_core *self);
/** data as ov_mixer_core, NULL if it is none. */
ov_mixer_core *ov_mixer_core_cast(const void *data);

/*----------------------------------------------------------------------------*/

/** Applies config, the loops joined and the forward are kept. */
bool ov_mixer_core_reconfigure(ov_mixer_core *self, ov_mixer_config config);

/*----------------------------------------------------------------------------*/

/** Name of the user of the mixer. */
bool ov_mixer_core_set_name(ov_mixer_core *self, const char *name);
/** Name of the user, NULL if the mixer is not used. */
const char *ov_mixer_core_get_name(const ov_mixer_core *self);

/*----------------------------------------------------------------------------*/

/** UDP socket, SSRC and payload type (1 to 127) are set. */
bool ov_mixer_core_forward_data_is_valid(const ov_mixer_forward *data);

/**
 *  Sends the mix to data.socket - an IPv4 or IPv6 address, no name - with
 *  data.ssrc and data.payload_type. Frames of the loops with data.ssrc (the
 *  user's own) are not mixed.
 *
 *  @returns false if not set, the mixer forwards nothing then
 */
bool ov_mixer_core_set_forward(ov_mixer_core *self,
                                  ov_mixer_forward data);

/**
 *  Ask accept for each frame of the loops: the ones of an SSRC it returns false
 *  for are not mixed. It is called on the event loop thread, and must not call
 *  the mixer. NULL: all are mixed (default). ov_mixer_core_release drops it.
 *
 *  @returns false without self
 */
bool ov_mixer_core_set_filter(ov_mixer_core *self,
                              bool (*accept)(void *userdata, uint32_t ssrc),
                              void *userdata);

/**
 *  Frames of the loops with one of these SSRCs are not mixed, as the ones with
 *  the SSRC of the forward. They replace the former ones, 0 SSRCs drop them.
 *  Kept by ov_mixer_core_set_forward and ov_mixer_core_reconfigure, dropped by
 *  ov_mixer_core_release. Independent of ov_mixer_core_set_filter.
 *
 *  @returns false with more than OV_MIXER_MSG_IGNORE_MAX, with a SSRC which
 *           is 0, or out of memory: the former ones are kept then
 */
bool ov_mixer_core_set_ignored(ov_mixer_core *self, const uint32_t *ssrcs,
                               size_t count);

/** Receives the mix of each 20 ms as PCM (see ov_mixer_core_set_pcm).
 *
 *  @param userdata the one given to ov_mixer_core_set_pcm
 *  @param samples  the mix, 48 kHz, mono, signed 16 bit, limited as the mix
 *                  which is encoded for the forward
 *  @param count    samples of the mix: those of 20 ms (960)
 *  @param marked   the first mix after a pause (a talkspurt starts), as the
 *                  marker bit of the forward
 */
typedef void (*ov_mixer_core_pcm)(void *userdata, const int16_t *samples,
                                  size_t count, bool marked);

/**
 *  Hand the mix to pcm as well, unencoded: for a user on the same host
 *  (a sound card) there is no need to encode it, send it over a socket and
 *  decode it again. Without a forward, nothing is encoded or sent at all; with
 *  a forward, it gets the mix as before. Comfort noise (rtp_keepalive) is
 *  handed to pcm as well.
 *
 *  pcm is called on the event loop thread, within the timer of the mix. It
 *  may keep nothing of samples, and must not free or release the mixer.
 *  NULL: none (default). ov_mixer_core_release drops it.
 *
 *  @returns false without self
 */
bool ov_mixer_core_set_pcm(ov_mixer_core *self, ov_mixer_core_pcm pcm,
                           void *userdata);

/** The forward set, all 0 if there is none. */
ov_mixer_forward ov_mixer_core_get_forward(ov_mixer_core *self);

/*----------------------------------------------------------------------------*/

/**
 *  Join some multicast loop. One of the same name is joined anew, with the
 *  socket and volume of loop (volume 0 is muted). It stays as it was, if that
 *  fails.
 *
 *  @param self     instance pointer
 *  @param loop     name and host of multicast loop to join
 *
 *  @returns true if the multicast group is joined
 */
bool ov_mixer_core_join(ov_mixer_core *self, ov_mc_loop_data loop);

/*----------------------------------------------------------------------------*/

/**
 *  Leave some multicast group by loop name. One which is not joined is left
 *  already: true.
 *
 *  @param self     instance pointer
 *  @param name     loopname to leave
 */
bool ov_mixer_core_leave(ov_mixer_core *self, const char *name);

/*----------------------------------------------------------------------------*/

/**
 *  Release the mixer from its user: name, forward and loops are dropped, the
 *  config is kept.
 *
 *  @param self     instance pointer
 */
bool ov_mixer_core_release(ov_mixer_core *self);

/*----------------------------------------------------------------------------*/

/** Volume of a loop joined, above 100: 100. @returns false if not joined */
bool ov_mixer_core_set_volume(ov_mixer_core *self, const char *name,
                                 uint8_t vol);
/** Volume of a loop, 0 if not joined. */
uint8_t ov_mixer_core_get_volume(const ov_mixer_core *self,
                                    const char *name);

/*----------------------------------------------------------------------------*/

/** State for debugging: pid, forward, loops, output, and how many SSRCs are
 * ignored (ov_mixer_core_set_ignored). */
ov_value *ov_mixer_core_state(ov_mixer_core *self);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mixer_core_h */
