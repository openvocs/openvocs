/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_participation_state.h
        @author Michael J. Beer, DLR/GSOC
        @copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)

        ------------------------------------------------------------------------
*/
#ifndef OV_PARTICIPATION_STATE_H
#define OV_PARTICIPATION_STATE_H

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif
/*----------------------------------------------------------------------------*/

/** Audio loop participation state of a client or endpoint. */
typedef enum {

    OV_PARTICIPATION_STATE_NONE = 0, /**< Not participating in the loop. */
    OV_PARTICIPATION_STATE_RECV,     /**< Receiving audio from the loop. */
    OV_PARTICIPATION_STATE_RECV_OFF, /**< Receive temporarily turned off. */
    OV_PARTICIPATION_STATE_SEND,     /**< Sending audio into the loop. */
    OV_PARTICIPATION_STATE_SEND_OFF, /**< Send temporarily turned off. */
    OV_PARTICIPATION_STATE_PTT,      /**< Push-to-talk active. */
    OV_PARTICIPATION_STATE_PTT_OFF   /**< Push-to-talk inactive. */

} ov_participation_state;

/** Return the string representation of a participation state, or NULL. */
char const *ov_participation_state_to_string(ov_participation_state state);
/** Parse a participation state string into an ov_participation_state enum value. */
ov_participation_state ov_participation_state_from_string(char const *state);

/*----------------------------------------------------------------------------*/

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif
