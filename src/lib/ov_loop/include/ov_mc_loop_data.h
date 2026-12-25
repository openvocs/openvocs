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
        @file           ov_mc_loop_data.h
        @author         Markus

        @date           2022-11-10

        Definition data for some multicast loop. 

        MUST be at least the name of the loop and the multicast IP to be used. 

        ------------------------------------------------------------------------
*/
#ifndef ov_mc_loop_data_h
#define ov_mc_loop_data_h

#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

#define OV_MC_LOOP_NAME_MAX 255 /**< Maximum byte length of a multicast loop name buffer. */

/** Descriptor for a multicast audio loop. */
typedef struct ov_mc_loop_data {

    ov_socket_configuration socket; /**< Multicast socket address and port of the loop. */
    char name[OV_MC_LOOP_NAME_MAX]; /**< Null-terminated loop name. */
    uint8_t volume;                 /**< Loop volume level in the range 0..100. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];

} ov_mc_loop_data;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Reads { "socket" : {...}, "name" : "...", "volume" : 0..100 }
 *
 * The name is always zero terminated. A name of OV_MC_LOOP_NAME_MAX bytes or
 * more does not fit: all of the result is zero then (name[0] == 0), as it is
 * without input.
 * A volume below 0 or not a number is 0, a volume above 100 is 100.
 */
ov_mc_loop_data ov_mc_loop_data_from_value(const ov_value *value);
/** Serialize an ov_mc_loop_data structure into a newly allocated JSON value. */
ov_value *ov_mc_loop_data_to_value(ov_mc_loop_data data);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_mc_loop_data_h */
