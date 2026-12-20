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

     \file               ov_amr_wb_frame.c
     \date               2026-12-16

     \ingroup            ov_amr_wb

 **/

#include "ov_amr_wb_internal.h"

#include <string.h>

/*----------------------------------------------------------------------------*/

/* Bits of a frame: 3GPP TS 26.201 Table 1b */
static const uint16_t BITS[] = {132, 177, 253, 285, 317, 365, 397, 461, 477};

/* Besides of its parameters a SID has a bit for its type and the mode */
#define SID_PARAMETER_BITS 35
#define SID_BITS 40

/*----------------------------------------------------------------------------*/

size_t ov_amr_wb_frame_octets(uint8_t type) {

    if (type < OV_AMR_WB_NUM_MODES) {
        return 1 + (BITS[type] + 7) / 8;
    }

    switch (type) {
    case OV_AMR_WB_TYPE_SID:
        return 1 + SID_BITS / 8;
    case OV_AMR_WB_TYPE_LOST:
    case OV_AMR_WB_TYPE_NO_DATA:
        return 1;
    default:
        return 0;
    }
}

/*----------------------------------------------------------------------------*/

size_t ov_amr_wb_bits_count(uint8_t type) {

    if (type < OV_AMR_WB_NUM_MODES) {
        return BITS[type];
    }

    return (OV_AMR_WB_TYPE_SID == type) ? SID_PARAMETER_BITS : 0;
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_bits_write(ov_amr_wb_bits *self, uint32_t value,
                          unsigned count) {

    if (0 == self) {
        return;
    }

    for (unsigned i = count; i > 0; --i) {
        if (self->position >= OV_AMR_WB_MAX_BITS) {
            return;
        }
        const unsigned shift = i - 1;
        self->values[self->position++] =
            (shift < 32) ? (uint8_t)((value >> shift) & 1) : 0;
    }
}

/*----------------------------------------------------------------------------*/

uint32_t ov_amr_wb_bits_read(ov_amr_wb_bits *self, unsigned count) {

    if ((0 == self) || (self->position >= OV_AMR_WB_MAX_BITS)) {
        return 0;
    }

    uint32_t value = 0;

    for (unsigned i = 0; i < count; ++i) {
        if (self->position >= OV_AMR_WB_MAX_BITS) {
            return 0;
        }
        value = (value << 1) | self->values[self->position++];
    }

    return value;
}

/*----------------------------------------------------------------------------*/

/* The bits of a SID are in order already */
static size_t bit_position(uint8_t type, size_t i) {
    return (type < OV_AMR_WB_NUM_MODES) ? OV_AMR_WB_BIT_ORDER[type][i] : i;
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_bits_pack(ov_amr_wb_bits const *self, uint8_t type,
                         uint8_t *octets) {

    const size_t count = ov_amr_wb_bits_count(type);

    memset(octets, 0, (count + 7) / 8);

    for (size_t i = 0; i < count; ++i) {
        octets[i / 8] |=
            (uint8_t)(self->values[bit_position(type, i)] << (7 - i % 8));
    }
}

/*----------------------------------------------------------------------------*/

void ov_amr_wb_bits_unpack(ov_amr_wb_bits *self, uint8_t type,
                           uint8_t const *octets) {

    const size_t count = ov_amr_wb_bits_count(type);

    memset(self, 0, sizeof(*self));

    for (size_t i = 0; i < count; ++i) {
        self->values[bit_position(type, i)] =
            (octets[i / 8] >> (7 - i % 8)) & 1;
    }
}
