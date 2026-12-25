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
        @file           ov_mixer_msg.c
        @author         Markus Töpfer

        @date           2022-11-11


        ------------------------------------------------------------------------
*/
#include "../include/ov_mixer_msg.h"
#include <math.h>

ov_value *ov_mixer_msg_register(const char *uuid, const char *type) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!uuid || !type)
        goto error;

    out = ov_value_api_message_create(OV_KEY_REGISTER, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    if (!ov_value_api_set_uuid(par, uuid))
        goto error;
    if (!ov_value_api_set_type(par, type))
        goto error;

    return out;

error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_configure(ov_mixer_config config) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    const struct {

        const char *key;
        double value;

    } agc_items[] = {{OV_KEY_TARGET_LEVEL_DBFS, config.agc.target_level_dbfs},
                     {OV_KEY_MIN_GAIN_DB, config.agc.min_gain_db},
                     {OV_KEY_MAX_GAIN_DB, config.agc.max_gain_db},
                     {OV_KEY_NOISE_GATE_DBFS, config.agc.noise_gate_dbfs},
                     {OV_KEY_ATTACK_MS, config.agc.attack_ms},
                     {OV_KEY_RELEASE_MS, config.agc.release_ms}};

    if (!isfinite(config.vad.zero_crossings_rate_threshold_hertz) ||
        !isfinite(config.vad.powerlevel_density_threshold_db))
        goto error;

    for (size_t i = 0; i < sizeof(agc_items) / sizeof(agc_items[0]); i++) {
        if (!isfinite(agc_items[i].value))
            goto error;
    }

    out = ov_value_api_message_create(OV_KEY_CONFIGURE, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    val = ov_value_object();
    if (!ov_value_object_set(par, OV_KEY_VAD, val))
        goto error;

    ov_value *vad = val;
    val = NULL;

    val = ov_value_number(config.vad.zero_crossings_rate_threshold_hertz);
    if (!ov_value_object_set(vad, OV_KEY_ZERO_CROSSINGS_RATE_HERTZ, val))
        goto error;
    val = NULL;

    val = ov_value_number(config.vad.powerlevel_density_threshold_db);
    if (!ov_value_object_set(vad, OV_KEY_POWERLEVEL_DENSITY_DB, val))
        goto error;
    val = NULL;

    if (config.incoming_vad) {
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }
    if (!ov_value_object_set(vad, OV_KEY_ENABLED, val))
        goto error;
    val = NULL;

    val = config.drop_no_va ? ov_value_true() : ov_value_false();
    if (!ov_value_object_set(vad, OV_KEY_DROP, val))
        goto error;
    val = NULL;

    val = ov_value_object();
    if (!ov_value_object_set(par, OV_KEY_AGC, val))
        goto error;

    ov_value *agc = val;
    val = NULL;

    val = config.agc.enabled ? ov_value_true() : ov_value_false();
    if (!ov_value_object_set(agc, OV_KEY_ENABLED, val))
        goto error;
    val = NULL;

    val = config.agc.soft_limiter ? ov_value_true() : ov_value_false();
    if (!ov_value_object_set(agc, OV_KEY_SOFT_LIMITER, val))
        goto error;
    val = NULL;

    for (size_t i = 0; i < sizeof(agc_items) / sizeof(agc_items[0]); i++) {

        val = ov_value_number(agc_items[i].value);
        if (!ov_value_object_set(agc, agc_items[i].key, val))
            goto error;
        val = NULL;
    }

    val = ov_value_number((double)config.samplerate_hz);
    if (!ov_value_object_set(par, OV_KEY_SAMPLE_RATE_HERTZ, val))
        goto error;

    val = ov_value_number(config.comfort_noise_max_amplitude);
    if (!ov_value_object_set(par, OV_KEY_COMFORT_NOISE, val))
        goto error;

    val = ov_value_number((double)config.max_num_frames_to_mix);
    if (!ov_value_object_set(par, OV_KEY_MAX_NUM_FRAMES, val))
        goto error;

    val = ov_value_number((double)config.limit.frame_buffer_max);
    if (!ov_value_object_set(par, OV_KEY_FRAME_BUFFER, val))
        goto error;

    val = ov_value_number((double)config.limit.streams_per_sender);
    if (!ov_value_object_set(par, OV_KEY_STREAMS_PER_SENDER, val))
        goto error;

    if (config.normalize_input) {
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }
    if (!ov_value_object_set(par, OV_KEY_NORMALIZE_INPUT, val))
        goto error;

    if (config.rtp_keepalive) {
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }
    if (!ov_value_object_set(par, OV_KEY_RTP_KEEPALIVE, val))
        goto error;

    if (config.normalize_mixing_result_by_square_root) {
        val = ov_value_true();
    } else {
        val = ov_value_false();
    }
    if (!ov_value_object_set(par, OV_KEY_ROOT_MIX, val))
        goto error;

    return out;
error:
    ov_value_free(val);
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* Numbers of a message come from outside. A double which is out of the range
 * of the integer it is cast to is undefined behaviour ("ssrc":-1 became
 * 4294967295), hence every number is checked before it is cast.
 *
 * @return the number without its fraction, or 0 - as if it was not there at
 * all - if value is no number or not within min ... max
 */
static double number_within(const ov_value *value, double min,
                            double max) {

    if (!ov_value_is_number(value))
        return 0;

    double number = ov_value_get_number(value);

    if (!isfinite(number) || (floor(number) != number) ||
        !(number >= min) || !(number <= max))
        return 0;

    return number;
}

/* A double holds integers exactly up to 2^53. */
#define COUNT_MAX 9007199254740992.0

/*----------------------------------------------------------------------------*/

static double finite_number(const ov_value *value) {

    if (!ov_value_is_number(value))
        return 0;

    double number = ov_value_get_number(value);
    return isfinite(number) ? number : 0;
}

/*----------------------------------------------------------------------------*/

static ov_mixer_config config_from_parameter(const ov_value *par) {

    ov_mixer_config config = (ov_mixer_config){0};

    config.vad.zero_crossings_rate_threshold_hertz = finite_number(
        ov_value_pointer_get(par, "/" OV_KEY_VAD "/" OV_KEY_ZERO_CROSSINGS_RATE_HERTZ));

    config.vad.powerlevel_density_threshold_db = finite_number(
        ov_value_pointer_get(par, "/" OV_KEY_VAD "/" OV_KEY_POWERLEVEL_DENSITY_DB));

    config.incoming_vad =
        ov_value_is_true(ov_value_pointer_get(par, "/" OV_KEY_VAD "/" OV_KEY_ENABLED));

    config.drop_no_va =
        ov_value_is_true(ov_value_pointer_get(par, "/" OV_KEY_VAD "/" OV_KEY_DROP));

    const ov_value *agc = ov_value_object_get(par, OV_KEY_AGC);

    /* The ranges are checked by whoever uses it (ov_pcm_agc_config_valid) */
    config.agc = (ov_pcm_agc_config){
        .enabled = ov_value_is_true(ov_value_object_get(agc, OV_KEY_ENABLED)),
        .target_level_dbfs = finite_number(
            ov_value_object_get(agc, OV_KEY_TARGET_LEVEL_DBFS)),
        .min_gain_db =
            finite_number(ov_value_object_get(agc, OV_KEY_MIN_GAIN_DB)),
        .max_gain_db =
            finite_number(ov_value_object_get(agc, OV_KEY_MAX_GAIN_DB)),
        .noise_gate_dbfs = finite_number(
            ov_value_object_get(agc, OV_KEY_NOISE_GATE_DBFS)),
        .attack_ms =
            finite_number(ov_value_object_get(agc, OV_KEY_ATTACK_MS)),
        .release_ms =
            finite_number(ov_value_object_get(agc, OV_KEY_RELEASE_MS)),
        .soft_limiter =
            ov_value_is_true(ov_value_object_get(agc, OV_KEY_SOFT_LIMITER))};

    config.samplerate_hz = (uint64_t)number_within(
        ov_value_pointer_get(par, "/" OV_KEY_SAMPLE_RATE_HERTZ), 0, COUNT_MAX);

    config.comfort_noise_max_amplitude = (int16_t)number_within(
        ov_value_pointer_get(par, "/" OV_KEY_COMFORT_NOISE), INT16_MIN, INT16_MAX);

    config.max_num_frames_to_mix = (size_t)number_within(
        ov_value_pointer_get(par, "/" OV_KEY_MAX_NUM_FRAMES), 0, COUNT_MAX);

    config.limit.frame_buffer_max = (size_t)number_within(
        ov_value_pointer_get(par, "/" OV_KEY_FRAME_BUFFER), 0, COUNT_MAX);

    config.limit.streams_per_sender = (size_t)number_within(
        ov_value_pointer_get(par, "/" OV_KEY_STREAMS_PER_SENDER), 0,
        COUNT_MAX);

    if (ov_value_is_true(ov_value_pointer_get(par, "/" OV_KEY_NORMALIZE_INPUT))) {
        config.normalize_input = true;
    } else {
        config.normalize_input = false;
    }

    if (ov_value_is_true(ov_value_pointer_get(par, "/" OV_KEY_RTP_KEEPALIVE))) {
        config.rtp_keepalive = true;
    } else {
        config.rtp_keepalive = false;
    }

    if (ov_value_is_true(ov_value_pointer_get(par, "/" OV_KEY_ROOT_MIX))) {
        config.normalize_mixing_result_by_square_root = true;
    } else {
        config.normalize_mixing_result_by_square_root = false;
    }

    return config;
}

/*----------------------------------------------------------------------------*/

ov_mixer_config ov_mixer_config_from_value(const ov_value *json) {

    const ov_value *par = ov_value_pointer_get(json, "/mixer");
    if (!par)
        par = json;

    return config_from_parameter(par);
}

/*----------------------------------------------------------------------------*/

ov_mixer_config ov_mixer_msg_configure_from_value(const ov_value *json) {

    if (!ov_value_api_event_is(json, OV_KEY_CONFIGURE))
        goto error;

    ov_value *par = ov_value_api_get_parameter(json);
    if (!par)
        goto error;

    return config_from_parameter(par);

error:
    return (ov_mixer_config){0};
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_acquire(const char *username,
                                    ov_mixer_forward data) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!username || (data.payload_type > 127))
        goto error;

    out = ov_value_api_message_create(OV_KEY_ACQUIRE, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    val = NULL;
    if (!ov_socket_configuration_to_value(data.socket, &val))
        goto error;
    if (!ov_value_object_set(par, OV_KEY_SOCKET, val))
        goto error;

    val = ov_value_number(data.ssrc);
    if (!ov_value_object_set(par, OV_KEY_SSRC, val))
        goto error;

    val = ov_value_number(data.payload_type);
    if (!ov_value_object_set(par, OV_KEY_PAYLOAD_TYPE, val))
        goto error;

    val = ov_value_string(username);
    if (!ov_value_object_set(par, OV_KEY_NAME, val))
        goto error;

    return out;

error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_forward(const char *username,
                                    ov_mixer_forward data) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!username || (data.payload_type > 127))
        goto error;

    out = ov_value_api_message_create(OV_KEY_FORWARD, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    val = NULL;
    if (!ov_socket_configuration_to_value(data.socket, &val))
        goto error;
    if (!ov_value_object_set(par, OV_KEY_SOCKET, val))
        goto error;

    val = ov_value_number(data.ssrc);
    if (!ov_value_object_set(par, OV_KEY_SSRC, val))
        goto error;

    val = ov_value_number(data.payload_type);
    if (!ov_value_object_set(par, OV_KEY_PAYLOAD_TYPE, val))
        goto error;

    val = ov_value_string(username);
    if (!ov_value_object_set(par, OV_KEY_NAME, val))
        goto error;

    return out;

error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

/* The parameter of a message, or msg itself if it is the parameter object
 * already (no event). A message without parameter is refused: its keys of
 * the top level (event, uuid, ...) were read as parameters. No producer of
 * these messages puts their parameters at the top level. */
static const ov_value *parameter_of(const ov_value *msg) {

    const ov_value *par = ov_value_api_get_parameter(msg);

    if (par)
        return par;

    if (!ov_value_is_object(msg) || ov_value_api_get_event(msg))
        return NULL;

    return msg;
}

/*----------------------------------------------------------------------------*/

static ov_mixer_forward msg_forward_from_value(const ov_value *msg) {

    ov_mixer_forward out = {0};

    if (!msg)
        goto error;

    const ov_value *par = parameter_of(msg);
    if (!par)
        goto error;

    out.socket = ov_socket_configuration_from_value(
        ov_value_pointer_get(par, "/" OV_KEY_SOCKET), (ov_socket_configuration){0});

    out.ssrc = (uint32_t)number_within(ov_value_pointer_get(par, "/" OV_KEY_SSRC), 0,
                                       UINT32_MAX);
    out.payload_type = (uint32_t)number_within(
        ov_value_pointer_get(par, "/" OV_KEY_PAYLOAD_TYPE), 0, 127);

    return out;
error:
    return (ov_mixer_forward){0};
}

/*----------------------------------------------------------------------------*/

ov_mixer_forward ov_mixer_msg_acquire_get_forward(const ov_value *m) {

    return msg_forward_from_value(m);
}

/*----------------------------------------------------------------------------*/

const char *ov_mixer_msg_acquire_get_username(const ov_value *msg) {

    if (!msg)
        goto error;

    const ov_value *par = parameter_of(msg);
    if (!par)
        goto error;

    const char *loop = ov_value_get_string(ov_value_pointer_get(par, "/" OV_KEY_NAME));
    return loop;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_release(const char *name) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!name)
        goto error;

    out = ov_value_api_message_create(OV_KEY_RELEASE, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    val = ov_value_string(name);
    if (!ov_value_object_set(par, OV_KEY_NAME, val))
        goto error;

    return out;

error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_join(ov_mc_loop_data data) {

    ov_value *out = NULL;
    ov_value *val = NULL;

    if (0 == data.name[0] || 0 == data.socket.host[0])
        goto error;

    out = ov_value_api_message_create(OV_KEY_JOIN, NULL, 0);
    val = ov_mc_loop_data_to_value(data);
    if (!ov_value_object_set(out, OV_KEY_PARAMETER, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_mc_loop_data ov_mixer_msg_join_from_value(const ov_value *msg) {

    if (!msg)
        goto error;

    const ov_value *par = parameter_of(msg);
    if (!par)
        goto error;

    return ov_mc_loop_data_from_value(par);
error:
    return (ov_mc_loop_data){0};
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_leave(const char *loopname) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!loopname)
        goto error;

    out = ov_value_api_message_create(OV_KEY_LEAVE, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    val = ov_value_string(loopname);
    if (!ov_value_object_set(par, OV_KEY_LOOP, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_mixer_msg_leave_from_value(const ov_value *msg) {

    if (!msg)
        goto error;

    const ov_value *par = parameter_of(msg);
    if (!par)
        goto error;

    const char *loop = ov_value_get_string(ov_value_pointer_get(par, "/" OV_KEY_LOOP));
    return loop;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_volume(const char *loopname, uint8_t vol) {

    ov_value *out = NULL;
    ov_value *val = NULL;
    ov_value *par = NULL;

    if (!loopname)
        goto error;

    out = ov_value_api_message_create(OV_KEY_VOLUME, NULL, 0);
    par = ov_value_api_set_parameter(out);
    if (!par)
        goto error;

    val = ov_value_string(loopname);
    if (!ov_value_object_set(par, OV_KEY_LOOP, val))
        goto error;

    val = ov_value_number(vol);
    if (!ov_value_object_set(par, OV_KEY_VOLUME, val))
        goto error;

    return out;
error:
    ov_value_free(out);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

const char *ov_mixer_msg_volume_get_name(const ov_value *msg) {

    if (!msg)
        goto error;

    const ov_value *par = parameter_of(msg);
    if (!par)
        goto error;

    const char *loop = ov_value_get_string(ov_value_pointer_get(par, "/" OV_KEY_LOOP));
    return loop;
error:
    return NULL;
}

/*----------------------------------------------------------------------------*/

uint8_t ov_mixer_msg_volume_get_volume(const ov_value *msg) {

    if (!msg)
        goto error;

    const ov_value *par = parameter_of(msg);
    if (!par)
        goto error;

    double vol = ov_value_get_number(ov_value_pointer_get(par, "/" OV_KEY_VOLUME));

    if (vol > 100)
        vol = 100;

    if (!(vol > 0))
        vol = 0;

    return (uint8_t)vol;
error:
    return 0;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_ignore(const uint32_t *ssrcs, size_t count) {

    ov_value *out = NULL;
    ov_value *array = NULL;
    ov_value *val = NULL;

    if ((count > OV_MIXER_MSG_IGNORE_MAX) || (!ssrcs && (0 < count)))
        goto error;

    array = ov_value_array();
    if (!array)
        goto error;

    for (size_t i = 0; i < count; i++) {

        if (0 == ssrcs[i])
            goto error;

        val = ov_value_number(ssrcs[i]);
        if (!ov_value_array_push(array, val))
            goto error;

        val = NULL;
    }

    out = ov_value_api_message_create(OV_MIXER_MSG_IGNORE, NULL, 0);

    if (!ov_value_object_set(ov_value_api_set_parameter(out),
                             OV_MIXER_MSG_KEY_SSRCS, array))
        goto error;

    return out;

error:
    ov_value_free(out);
    ov_value_free(array);
    ov_value_free(val);
    return NULL;
}

/*----------------------------------------------------------------------------*/

bool ov_mixer_msg_ignore_get_ssrcs(const ov_value *msg, uint32_t *ssrcs,
                                   size_t *count) {

    if (!ssrcs || !count)
        return false;

    *count = 0;

    ov_value *array =
        ov_value_object_get(parameter_of(msg), OV_MIXER_MSG_KEY_SSRCS);

    const size_t items = ov_value_array_count(array);

    if (!ov_value_is_array(array) || (items > OV_MIXER_MSG_IGNORE_MAX))
        return false;

    for (size_t i = 0; i < items; i++) {

        ssrcs[i] = (uint32_t)number_within(ov_value_array_get(array, i), 1,
                                           UINT32_MAX);
        if (0 == ssrcs[i])
            return false;
    }

    *count = items;
    return true;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_shutdown(void) {

    return ov_value_api_message_create(OV_KEY_SHUTDOWN, NULL, 0);
}

/*----------------------------------------------------------------------------*/

ov_value *ov_mixer_msg_state(void) {

    return ov_value_api_message_create(OV_KEY_STATE, NULL, 0);
}
