/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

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
        @file           ov_codec_internal.h
        @author         Markus Töpfer

        @date           2026-12-11

        Private helpers shared by the codec implementations
        (ov_codec_g711.c, ov_codec_opus.c, ov_codec_amr_wb.c, ov_codec_mp3.c). Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_codec_internal_h
#define ov_codec_internal_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ov_base/ov_config_keys.h>
#include <ov_base/ov_constants.h>
#include <ov_log/ov_log.h>
#include <ov_value/ov_value.h>

/*----------------------------------------------------------------------------*/

/* raw and pcm16_signed have no rate of their own: whoever gives one expects
 * that it is resampled. It is not refused, as configurations with it are valid. */
static inline void ov_codec_warn_sample_rate(const char *codec,
                                             const ov_value *parameters) {

    const ov_value *rate =
        parameters ? ov_value_pointer_get(parameters, "/" OV_KEY_SAMPLE_RATE_HERTZ)
                   : NULL;

    if (rate && (OV_DEFAULT_SAMPLERATE != ov_value_get_number(rate)))
        ov_log_warning("codec %s: %s is not looked at, the samples are taken "
                       "for %i Hz",
                       codec, OV_KEY_SAMPLE_RATE_HERTZ, OV_DEFAULT_SAMPLERATE);
}

/*----------------------------------------------------------------------------*/

/* Whether the ranges [a, a + a_length) and [b, b + b_length) share a byte
 * (compared as numbers: the buffers may be different objects) */
static inline bool ov_codec_ranges_overlap(const uint8_t *a, size_t a_length,
                                           const uint8_t *b, size_t b_length) {

    uintptr_t pa = (uintptr_t)a;
    uintptr_t pb = (uintptr_t)b;

    return (pa <= pb) ? (pb - pa < a_length) : (pa - pb < b_length);
}

/*----------------------------------------------------------------------------*/

/**
 * Number of packets which got lost between the one seen last and `seq_number`.
 * 0 if nothing is missing, or the packet is a duplicate or arrives too late.
 */
static inline uint64_t ov_codec_lost_packets(bool seen, uint64_t last,
                                             uint64_t seq_number) {

    if (!seen) {
        return 0;
    }

    uint64_t distance = seq_number - last;

    if ((UINT16_MAX >= seq_number) && (UINT16_MAX >= last)) {

        /* Sequence numbers of RTP - they wrap around at 16 bit */
        distance &= UINT16_MAX;

        if (distance > (UINT16_MAX / 2)) {
            /* Rather an old packet than 32000 lost ones */
            return 0;
        }
    }

    if ((0 == distance) || (distance > (UINT64_MAX / 2))) {
        return 0;
    }

    return distance - 1;
}

/*----------------------------------------------------------------------------*/

/* A packet which is further behind the last one than this is none which was
 * overtaken by others, but one of a sender which started again, or which was
 * not listened to for that long: 11 minutes and more are "behind" with 16 bit */
#define OV_CODEC_MAX_REORDERED 1000

/* Whether `seq_number` is to be kept as the last one */
static inline bool ov_codec_is_newer(bool seen, uint64_t last,
                                     uint64_t seq_number) {

    if (!seen) {
        return true;
    }

    if ((UINT16_MAX < seq_number) || (UINT16_MAX < last)) {
        return seq_number >= last;
    }

    return ((uint16_t)(seq_number - last) < 0x8000U) ||
           ((uint16_t)(last - seq_number) > OV_CODEC_MAX_REORDERED);
}

/*----------------------------------------------------------------------------*/

/* Whether the encode of `length` octets of PCM (at the rate of the codec)
 * into `max_out_length` octets is not refused for its sizes. Changes
 * nothing. ov_codec_encode asks before it resamples: the resampler would
 * have taken the samples of a call which fails, they were lost for the next
 * one. */

struct ov_codec_struct;

/* True if codec really is the built-in implementation (checked by the type
 * magic, not by the id string - a plugin may be installed under a built-in
 * id) */
bool ov_codec_g711_is_builtin(struct ov_codec_struct const *codec);
bool ov_codec_opus_is_builtin(struct ov_codec_struct const *codec);
bool ov_codec_amr_wb_is_builtin(struct ov_codec_struct const *codec);
bool ov_codec_mp3_is_builtin(struct ov_codec_struct const *codec);

bool ov_codec_g711_encode_size_ok(struct ov_codec_struct const *codec,
                                  size_t length, size_t max_out_length);

bool ov_codec_opus_encode_size_ok(struct ov_codec_struct const *codec,
                                  size_t length, size_t max_out_length);

bool ov_codec_amr_wb_encode_size_ok(struct ov_codec_struct const *codec,
                                    size_t length, size_t max_out_length);

bool ov_codec_mp3_encode_size_ok(struct ov_codec_struct const *codec,
                                 size_t length, size_t max_out_length);

/*----------------------------------------------------------------------------*/

#endif /* ov_codec_internal_h */
