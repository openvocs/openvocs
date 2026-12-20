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
*/
/**

     \file               ov_mp3_frame.c
     \date               2026-12-16

     \ingroup            ov_mp3

 **/

#include "ov_mp3_internal.h"

/*----------------------------------------------------------------------------*/

const ov_mp3_rate OV_MP3_RATES[OV_MP3_NUM_RATES] = {
    {44100, OV_MP3_VERSION_1, 0},  {48000, OV_MP3_VERSION_1, 1},
    {32000, OV_MP3_VERSION_1, 2},  {22050, OV_MP3_VERSION_2, 0},
    {24000, OV_MP3_VERSION_2, 1},  {16000, OV_MP3_VERSION_2, 2},
    {11025, OV_MP3_VERSION_25, 0}, {12000, OV_MP3_VERSION_25, 1},
    {8000, OV_MP3_VERSION_25, 2}};

#define NUM_BITRATES 15

/* kbit/s by the index within the header, 0 is the `free format` */
static const uint16_t BITRATES[2][NUM_BITRATES] = {
    {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
    {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}};

/*----------------------------------------------------------------------------*/

static uint16_t const *bitrates(uint8_t version) {
    return BITRATES[(OV_MP3_VERSION_1 == version) ? 1 : 0];
}

/*----------------------------------------------------------------------------*/

static size_t rate_samples(ov_mp3_rate const *rate) {
    return (OV_MP3_VERSION_1 == rate->version) ? 2 * OV_MP3_GRANULE
                                               : OV_MP3_GRANULE;
}

/*----------------------------------------------------------------------------*/

static size_t rate_octets(ov_mp3_rate const *rate, uint16_t kbps) {
    return rate_samples(rate) / 8 * kbps * 1000 / rate->hertz;
}

/*----------------------------------------------------------------------------*/

size_t ov_mp3_rate_find(uint32_t hertz) {

    size_t i = 0;

    while ((i < OV_MP3_NUM_RATES) && (hertz != OV_MP3_RATES[i].hertz)) {
        ++i;
    }

    return i;
}

/*----------------------------------------------------------------------------*/

uint8_t ov_mp3_bitrate_index(uint8_t version, uint16_t kbps) {

    for (uint8_t i = 1; i < NUM_BITRATES; ++i) {
        if (kbps == bitrates(version)[i]) {
            return i;
        }
    }

    return 0;
}

/*----------------------------------------------------------------------------*/

size_t ov_mp3_side_info_octets(uint8_t version, uint8_t channels) {

    if (OV_MP3_VERSION_1 == version) {
        return (1 == channels) ? 17 : 32;
    }

    return (1 == channels) ? 9 : 17;
}

/*----------------------------------------------------------------------------*/

size_t ov_mp3_frame_samples(uint32_t sample_rate_hertz) {

    const size_t rate = ov_mp3_rate_find(sample_rate_hertz);
    return (OV_MP3_NUM_RATES > rate) ? rate_samples(OV_MP3_RATES + rate) : 0;
}

/*----------------------------------------------------------------------------*/

size_t ov_mp3_frame_octets(uint32_t sample_rate_hertz, uint16_t bitrate_kbps) {

    const size_t rate = ov_mp3_rate_find(sample_rate_hertz);

    if ((OV_MP3_NUM_RATES <= rate) ||
        (0 == ov_mp3_bitrate_index(OV_MP3_RATES[rate].version, bitrate_kbps))) {
        return 0;
    }

    return rate_octets(OV_MP3_RATES + rate, bitrate_kbps);
}

/*----------------------------------------------------------------------------*/

/*
 * Header of a frame, ISO 11172-3 2.4.1.3:
 *
 * sync (11 bits, all set) | version (2) | layer (2, III is 1) | no CRC (1)
 * bit rate (4) | sample rate (2) | padding (1) | private (1)
 * channel mode (2) | mode extension (2) | ...
 */
bool ov_mp3_frame_parse(uint8_t const *data, size_t length,
                        ov_mp3_frame *frame) {

    if ((0 == data) || (0 == frame) || (OV_MP3_HEADER_OCTETS > length) ||
        (0xff != data[0]) || (0xe0 != (data[1] & 0xe0)) ||
        (1 != ((data[1] >> 1) & 0x03))) {
        return false;
    }

    const uint8_t version = (data[1] >> 3) & 0x03;
    const uint8_t index = (data[2] >> 2) & 0x03;
    const uint8_t bitrate = data[2] >> 4;

    if ((0 == bitrate) || (NUM_BITRATES <= bitrate)) {
        return false;
    }

    for (size_t i = 0; i < OV_MP3_NUM_RATES; ++i) {

        ov_mp3_rate const *rate = OV_MP3_RATES + i;

        if ((version != rate->version) || (index != rate->index)) {
            continue;
        }

        const uint16_t kbps = bitrates(version)[bitrate];

        const ov_mp3_frame parsed = {
            .sample_rate_hertz = rate->hertz,
            .bitrate_kbps = kbps,
            .channels = (OV_MP3_MODE_MONO == (data[3] >> 6)) ? 1 : 2,
            .samples = rate_samples(rate),
            .octets = rate_octets(rate, kbps) + ((data[2] >> 1) & 0x01),
        };

        if (parsed.octets > length) {
            return false;
        }

        *frame = parsed;
        return true;
    }

    /* (a reserved version or sample rate) */
    return false;
}
