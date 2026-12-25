/***

Copyright   2017        German Aerospace Center DLR e.V.,
                        German Space Operations Center (GSOC)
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

    This file is part of the openvocs project. http://openvocs.org

***/ /**

     \file               ov_codec.h
     \author             Michael J. Beer, DLR/GSOC <michael.beer@dlr.de>
     \date               2017-12-06

     @ingroup        ov_codec

     Media Codec structure.

     Internally, the openvocs uses PCM, 16bit signed integer at 48kHz
     (more specific OV_DEFAULT_SAMPLERATE ) with platform specific endianness.
     Codecs are meant to convert to/from this media format.

     A bare codec only decodes/encodes to PCM 16bit signed integers without
     changing the sample rate.

     Automatic conversion of the sample rates can be enabled by
     `ov_codec_enable_resampling` .

     If the codec is created by the codec factory and the codec operates
     on another sample rate than OV_DEFAULT_SAMPLERATE, resampling is activated
     automatically:

     - opus and mp3 operate on the rate given by the JSON parameter `sample_rate_hz`
       (OV_KEY_SAMPLE_RATE_HERTZ), if there is none on OV_DEFAULT_SAMPLERATE
     - G.711 always operates on 8000 Hz, amr_wb on 16000 Hz
     - raw and pcm16_signed do not look at `sample_rate_hz`, they are never
       resampled

     Resampling filters the stream of one codec as one continuous signal and
     delays it by some milliseconds.

     Threads: a codec instance is NOT thread safe. It keeps the state of its
     stream (resampler history, encoder / decoder state, its buffers), so
     each instance MUST be used by one thread at a time (encode, decode,
     ov_codec_to_value, free): use one codec per stream and thread, or lock
     around it. Different instances may be used in parallel, also of the same
     type. The factory itself is safe from several threads, see
     ov_codec_factory.h.

     Generally, use the codec factory to create your codecs!

     JSON support:
     - To JSON: `ov_codec_to_value`
     - From JSON: `ov_codec_factory_get_codec_from_value`, see ov_codec_factory.h

     Dont handle codecs on your own, let them register with a factory and
     then let the factory create them either via
     - the codec's name: Use ov_codec_factory_get_codec
     - JSON: See above.

     For codec implementers:

     Look at ov_codec_raw.h / ov_codec_raw.c .
     and `ov_codec_factory_create_standard` on how to implement and register
     with a factory.

     If there are standard accessors for certain parameters you want to use,

     FOR GOD'S SAKE USE THE STANDARD ACCESSORS!!!

 **/

#ifndef ov_codec_h
#define ov_codec_h

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include <ov_value/ov_value.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/******************************************************************************
 *  TYPES
 ******************************************************************************/

struct ov_codec_struct;

typedef struct ov_codec_struct ov_codec;

/*****************************************************************************
                             Neat function wrappers
 ****************************************************************************/

/**
 * Free a codec instance and any associated resampler state.
 * @return NULL on success, or @p codec if freeing failed.
 */
ov_codec *ov_codec_free(ov_codec *codec);

/*----------------------------------------------------------------------------*/

/**
 * Return the codec type identifier string (e.g. "opus", "raw"), or a fallback
 * string if @p codec is NULL.
 */
char const *ov_codec_type_id(ov_codec const *codec);

/*----------------------------------------------------------------------------*/

/**
 * encodes data at `input` with length `length` and writes result to
 * `output`. Writes at most `max_out_length` bytes.
 * Input is expected to be 16bit signed integer PCM.
 * `length` therefore must be `input_samples * 2` .
 * If the codec is resampled, an odd `length` is an error.
 * The buffers need not be aligned for 16 bit samples.
 * With resampling, the sizes are checked before the resampler takes the
 * input (codecs of ov_codec): a call refused for its sizes changes nothing.
 * @return number of written bytes or a negative number in case of
 * error. 0 is no error: There was just nothing to write.
 */
int32_t ov_codec_encode(ov_codec *codec, const uint8_t *input,
                        size_t length_bytes, uint8_t *output,
                        size_t max_out_length_bytes);

/*----------------------------------------------------------------------------*/

/**
 * What a payload of the codecs with frames is decoded to at most, in octets:
 * 12 frames of 1152 stereo samples (mp3). An opus packet is up to 120 ms, less
 * than half of it. Codecs without frames make up to 2 octets of each one of the
 * input (G.711).
 */
#define OV_CODEC_MAX_DECODED_OCTETS (12 * 1152 * 2 * 2)

/**
 * The same if the codec is resampled to OV_DEFAULT_SAMPLERATE: 12 frames of 576
 * stereo samples at 8000 Hz, and what the resampler kept before.
 */
#define OV_CODEC_MAX_RESAMPLED_OCTETS (12 * 576 * 6 * 2 * 2 + 256)

/**
 * Decodes data at `input` with length `length` and writes result to
 * `output`. Writes at most `max_out_length` bytes.
 * Output will be 16bit signed integer PCM.
 * For `n` samples, the output buffer must hold at least `2 * n` bytes.
 * If the codec is resampled, that is `n` samples at OV_DEFAULT_SAMPLERATE -
 * if they do not fit, decoding fails, nothing is truncated. A codec of
 * ov_codec refuses then before its state (decoder, last sequence number)
 * changes.
 * @return number of written bytes or a negative number in case of
 * error.
 */
int32_t ov_codec_decode(ov_codec *codec, uint64_t seq_number,
                        const uint8_t *input, size_t length_bytes,
                        uint8_t *output, size_t max_out_length_bytes);

/*----------------------------------------------------------------------------*/

/**
 * Get standard payload type for RTP for this codec.
 * If there is no standard payload type (like for Opus, where the payload type
 * has to be negotiated amongst RTP peers), a negative number will be returned.
 * A negative number is returned as well if there is no codec at all.
 */
int8_t ov_codec_get_rtp_payload_type(ov_codec const *codec);

/*----------------------------------------------------------------------------*/

/**
 * Create and return a JSON object resembling specific parameters.
 * These might include some definition of output bandwidth etc.
 */
ov_value *ov_codec_get_parameters(const ov_codec *);

/**
 * Return the codec's native sample rate in Hertz, OV_DEFAULT_SAMPLERATE if not
 * overridden by the codec, or 0 if @p codec is NULL.
 */
uint32_t ov_codec_get_samplerate_hertz(ov_codec const *codec);

/**
 * Return the codec's channel count (1 for mono, 2 for stereo), defaulting to 1
 * if not overridden by the codec, or 0 if @p codec is NULL.
 */
uint8_t ov_codec_get_channels(ov_codec const *codec);

/******************************************************************************
 * FUNCTIONS
 ******************************************************************************/

/**
 * Output:
 *
 * {
 *     'codec' : type,
 *     [codec parameters]
 * }
 *
 * To turn a json description back into a codec, use
 * `ov_codec_factory_get_codec_from_value`
 *
 * Will not work properly unless codec->get_parameters has been set and works!
 *
 */
ov_value *ov_codec_to_value(const ov_codec *codec);

/******************************************************************************
 *                  ACCESSORS FOR STANDARD CODEC PARAMETERS
 ******************************************************************************/

/**
 * Returns the sample rate set in json (key OV_KEY_SAMPLE_RATE_HERTZ) or
 * OV_DEFAULT_SAMPLERATE if there is none or it is no valid 32 bit rate.
 */
uint32_t ov_codec_parameters_get_sample_rate_hertz(const ov_value *json);

/**
 * Add/Alter the sample rate in json.
 * @return true if successful, false otherwise.
 */
bool ov_codec_parameters_set_sample_rate_hertz(ov_value *json,
                                               uint32_t sample_rate_hertz);

/**
 * Return the channel count configured in @p json (key OV_KEY_CHANNELS).
 * Returns 1 (mono) when @p json is NULL or OV_KEY_CHANNELS is absent; returns
 * 0 if OV_KEY_CHANNELS is present with an invalid value (non-integer, < 1, or
 * > UINT8_MAX).
 */
uint8_t ov_codec_parameters_get_channels(const ov_value *json);

/**
 * Set the channel count (key OV_KEY_CHANNELS) in @p json.
 * @return true if successful, false otherwise.
 */
bool ov_codec_parameters_set_channels(ov_value *json, uint8_t channels);

/*****************************************************************************
                             For the Codec Factory
 ****************************************************************************/

/**
 * If the codec is configured for something different than the
 * internally used OV_DEFAULT_SAMPLERATE,
 * resample to proper samplerate before encoding / after decoding.
 * @return false if resampling is required, but could not be set up. The
 * codec must not be used then: It would treat PCM as if it had its own rate.
 */
bool ov_codec_enable_resampling(ov_codec *codec);

/*****************************************************************************
                                   Data types
 ****************************************************************************/

/**
 * Internally used only
 */
struct resampling;

/**
 * Generic structure to keep a media codec.
 * For an actual implementation, a codec generator function must be implemented
 * that creates an appropriate coded structure.
 * @see ov_codec_factory
 */
struct ov_codec_struct {

    /**
     * Each particular codec should be identiable by a magic number.
     * This number should be kept in here, in order for `terminate`,
     * `encode`
     * etc. to verify that they operate on the correct codec structure.
     * Thus before using, each of those functions should first do a
     * if(MY_MAGIC_NUMBER != *(uint32_t)codec) goto error;
     *
     * before starting to use codec as codec strcture.
     */
    uint32_t type;

    /**
     * Return id of the codec type (like 'raw', 'opus' ...)
     */
    const char *(*type_id)(const ov_codec *codec);

    /**
     * Free this codec instance and release codec-specific resources.
     */
    ov_codec *(*free)(ov_codec *codec);

    /**
     * encode / decode return the number of bytes written, or a negative
     * number in case of error.
     *
     * Input and output (output up to max_out_length) MAY overlap as
     * follows, overlap which is not allowed is refused (negative result):
     *
     * - raw, pcm16_signed: any overlap, in place included
     * - g711 encode: in place (output == input), or an output which
     *   starts before the input; not an output which starts behind the
     *   start of the input within it
     * - g711 decode: no overlap at all (two bytes are written for each one
     *   which is read)
     * - opus: no overlap at all (libopus does not allow it)
     * - amr_wb, mp3: any overlap
     *
     * Through ov_codec_encode with resampling (a codec whose sample rate
     * is not OV_DEFAULT_SAMPLERATE, e.g. g711 always) the codec encodes
     * from a resampled copy of the input: any overlap is fine. Through
     * ov_codec_decode with resampling the codec decodes into the output
     * first and the result is resampled from there: the rules of the
     * decode of the codec above apply.
     */
    int32_t (*encode)(ov_codec *codec, const uint8_t *input, size_t length,
                      uint8_t *output, size_t max_out_length);

    /**
     * Decode an encoded media frame into 16-bit signed PCM. Returns the number
     * of bytes written, or a negative value on error.
     */
    int32_t (*decode)(ov_codec *codec, uint64_t seq_number,
                      const uint8_t *input, size_t length, uint8_t *output,
                      size_t max_out_length);

    /**
     * Return a newly allocated ov_value object describing codec parameters.
     */
    ov_value *(*get_parameters)(const ov_codec *);

    /**
     * Return the codec's native sample rate in Hertz (optional; defaults to
     * OV_DEFAULT_SAMPLERATE when NULL).
     */
    uint32_t (*get_samplerate_hertz)(const ov_codec *codec);

    /**
     * SSID of the stream this codec is associated with.
     */
    uint32_t ssid;

    /**
     * Payload type number for RTP streams of this codec if defined.
     * A negative number indicates that there is no fixed payload type for this
     * codec defined. You have to get your payload type somewhere else.
     * In that case, you can leave this function pointer at 0.
     */
    int8_t (*rtp_payload_type)(ov_codec const *);

    /**
     * Don't touch!
     */
    struct resampling *resampling;

    /**
     * Return the codec's channel count (optional; defaults to 1 when NULL).
     */
    uint8_t (*get_channels)(const ov_codec *codec);

    void (*reserved[4])(void); /**< For later versions, MUST be 0. */
};

/*----------------------------------------------------------------------------*/


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_codec_h */
