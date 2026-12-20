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
        @file           ov_mixer_msg.h
        @author         Markus Töpfer

        @date           2022-11-11

        Message generation for ov_mixer

        ------------------------------------------------------------------------
*/
#ifndef ov_mixer_msg_h
#define ov_mixer_msg_h

#include <ov_base/ov_config_keys.h>
#include <ov_pcm16s/ov_pcm_agc.h>
#include <ov_value/ov_value.h>
#include <ov_value/ov_vad_config.h>

#include <ov_value/ov_value_api.h>
#include "ov_mc_loop_data.h"

#ifndef OV_KEY_SOFT_LIMITER
/** Key of the soft limiter of the AGC in a mixer configuration. */
#define OV_KEY_SOFT_LIMITER "soft_limiter"
#endif

#ifndef OV_KEY_STREAMS_PER_SENDER
/** Key of limit.streams_per_sender in a mixer configuration. */
#define OV_KEY_STREAMS_PER_SENDER "streams_per_sender"
#endif

/** RTP forwarding target parameters for a mixer stream. */
typedef struct ov_mixer_forward {

    ov_socket_configuration socket; /**< Destination socket configuration for forwarded RTP packets. */
    uint32_t ssrc;                  /**< RTP Synchronization Source identifier. */
    uint32_t payload_type;          /**< RTP payload type number. */

} ov_mixer_forward;

/*----------------------------------------------------------------------------*/

/** Audio processing and buffering configuration for a mixer instance. */
typedef struct ov_mixer_config {

    ov_vad_config vad; /**< Voice activity detection parameters. */
    bool incoming_vad; /**< Enable VAD on incoming audio streams. */
    bool drop_no_va;   /**< With incoming_vad: do not mix frames without voice. */

    /** Automatic gain control of each incoming stream, before the volume of its
     * loop is applied. target_level_dbfs is the level it is brought to. Items
     * which are 0 have the default of ov_pcm_agc.h, soft_limiter is not part
     * of the messages. */
    ov_pcm_agc_config agc;

    uint64_t samplerate_hz; /**< Audio sample rate in Hertz. */

    /** Level of the comfort noise in dB (0 is full scale, e.g. -50). 0 is the
     * default, OV_DEFAULT_COMFORT_NOISE_LEVEL_DB. Above 0 the mixer refuses
     * the config. The mixer keeps the maximum
     * amplitude which belongs to it here. */
    int16_t comfort_noise_max_amplitude;

    bool normalize_input; /**< Normalize incoming audio frames before mixing. */

    bool rtp_keepalive; /**< Send periodic RTP keepalive packets when idle. */

    size_t max_num_frames_to_mix;                /**< Maximum number of frames mixed per output cycle. */
    bool normalize_mixing_result_by_square_root; /**< Scale mixed output by the square root of active inputs. */

    struct {

        size_t frame_buffer_max; /**< Maximum number of frames held in the frame buffer. */

        /** Streams one sender address may hold at once, 0 for all of them.
         * The ice proxy sends the streams of all its clients from one
         * address. */
        size_t streams_per_sender;

    } limit; /**< Mixer buffer limits. */

} ov_mixer_config;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a mixer registration event message with uuid and type. */
ov_value *ov_mixer_msg_register(const char *uuid, const char *type);

/** Create a mixer configure event message from config. */
ov_value *ov_mixer_msg_configure(ov_mixer_config config);
/** Parse an ov_mixer_config from a mixer configure event message. */
ov_mixer_config ov_mixer_msg_configure_from_value(const ov_value *json);
/**
    Parse an ov_mixer_config from a JSON configuration object ("mixer" or the
    top level), each item is optional:

    {
        "vad" : {
            "enabled" : true,
            "drop" : false,
            "zero_crossings_rate_hertz" : 50000,
            "powerlevel_density_dbfs" : -500
        },
        "agc" : {
            "enabled" : true,
            "target_level_dbfs" : -18,
            "min_gain_db" : -12,
            "max_gain_db" : 24,
            "noise_gate_dbfs" : -55,
            "attack_ms" : 10,
            "release_ms" : 250
        },
        "frame_buffer" : 10,
        "streams_per_sender" : 0
    }
*/
ov_mixer_config ov_mixer_config_from_value(const ov_value *json);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"acquire",
    "parameter":
    {
        "name" : "username",
        "socket":
        {
            "host":"127.0.0.1",
            "port":1234,
            "type":"UDP"
        },
        "ssrc":1,
        "payload_type" : 100
    },
    "uuid":"13916c23-1029-4b4a-aad1-ce31db07e437"
    }
*/
ov_value *ov_mixer_msg_acquire(const char *username,
                                    ov_mixer_forward data);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"forward",
    "parameter":
    {
        "name" : "username",
        "socket":
        {
            "host":"127.0.0.1",
            "port":1234,
            "type":"UDP"
        },
        "ssrc":1,
        "payload_type" : 100
    },
    "uuid":"13916c23-1029-4b4a-aad1-ce31db07e437"
    }
*/
ov_value *ov_mixer_msg_forward(const char *username,
                                    ov_mixer_forward data);

/*----------------------------------------------------------------------------*/

/** Extract the username string from a mixer acquire or forward message. */
const char *ov_mixer_msg_acquire_get_username(const ov_value *m);
/** Extract the forwarding parameters from a mixer acquire or forward message. */
ov_mixer_forward ov_mixer_msg_acquire_get_forward(const ov_value *m);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"release",
    "uuid":"3bc4a60c-6adf-486c-ab62-61ae041d054e",
    "parameter":
    {
        "name" : "username"
    }
*/
ov_value *ov_mixer_msg_release(const char *name);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"join",
    "parameter":
    {
        "name":"loop1",
        "socket":
        {
            "host":"224.0.0.1",
            "port":12345,
            "type":"UDP"
        },
        "volume":50
    },
    "uuid":"3bc4a60c-6adf-486c-ab62-61ae041d054e"
    }
*/
ov_value *ov_mixer_msg_join(ov_mc_loop_data data);
/** Parse multicast loop data from a mixer join event message. */
ov_mc_loop_data ov_mixer_msg_join_from_value(const ov_value *msg);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"leave",
    "parameter":
    {
        "loop":"loop1"
    },
    "uuid":"e74aecdc-22c5-4083-b387-2e039baa4321"
    }
*/
ov_value *ov_mixer_msg_leave(const char *loopname);
/** Extract the loop name string from a mixer leave event message. */
const char *ov_mixer_msg_leave_from_value(const ov_value *msg);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"volume",
    "parameter":
    {
        "loop":"loop1",
        "volume" : 100
    },
    "uuid":"e74aecdc-22c5-4083-b387-2e039baa4321"
    }
*/
ov_value *ov_mixer_msg_volume(const char *loopname, uint8_t vol);
/** Extract the loop name string from a mixer volume event message. */
const char *ov_mixer_msg_volume_get_name(const ov_value *msg);
/** Extract the volume level from a mixer volume event message. */
uint8_t ov_mixer_msg_volume_get_volume(const ov_value *msg);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"shutdown",
    "uuid":"3bc4a60c-6adf-486c-ab62-61ae041d054e"
    }
*/
ov_value *ov_mixer_msg_shutdown(void);

/*----------------------------------------------------------------------------*/

/**
 * {
    "event":"state",
    "uuid":"3bc4a60c-6adf-486c-ab62-61ae041d054e"
    }
*/
ov_value *ov_mixer_msg_state(void);

/*----------------------------------------------------------------------------*/

#endif /* ov_mixer_msg_h */
