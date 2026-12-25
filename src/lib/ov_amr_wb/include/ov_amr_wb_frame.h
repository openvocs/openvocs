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

     \file               ov_amr_wb_frame.h
     \date               2026-12-16

     \ingroup            ov_amr_wb

     \brief              Frames of AMR-WB (G.722.2)

 **/

#ifndef ov_amr_wb_frame_h
#define ov_amr_wb_frame_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Samples in a second */
#define OV_AMR_WB_SAMPLE_RATE_HERTZ 16000

/** Samples of a frame: 20 ms */
#define OV_AMR_WB_FRAME_SAMPLES 320

/** The modes: 6.60, 8.85, 12.65, 14.25, 15.85, 18.25, 19.85, 23.05 and
 * 23.85 kbit/s */
#define OV_AMR_WB_NUM_MODES 9

/* Types of frames besides of the modes 0 to 8 */

/** Comfort noise */
#define OV_AMR_WB_TYPE_SID 9
/** A frame which got lost */
#define OV_AMR_WB_TYPE_LOST 14
/** Nothing was sent */
#define OV_AMR_WB_TYPE_NO_DATA 15

/** Octets of the longest frame */
#define OV_AMR_WB_MAX_FRAME_OCTETS 61

/*----------------------------------------------------------------------------*/

/**
 * Frames are in the storage format of RFC 4867 5.3: an octet with type and
 * quality, followed by the bits of the frame.
 *
 * @return octets of a frame including the first one, 0 if there is no such type
 */
size_t ov_amr_wb_frame_octets(uint8_t type);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_amr_wb_frame_h */
