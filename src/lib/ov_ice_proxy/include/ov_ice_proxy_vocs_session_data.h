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
        @file           ov_ice_proxy_vocs_session_data.h
        @author         Markus Toepfer

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_vocs_session_data_h
#define ov_ice_proxy_vocs_session_data_h

#include <ov_base/ov_id.h>
#include <ov_value/ov_value.h>
#include <ov_sdp/ov_sdp.h>
#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/** Metadata and SDP description returned when creating a VOCS ICE proxy session. */
typedef struct ov_ice_proxy_vocs_session_data {

    ov_id uuid;           /**< Unique session identifier. */
    uint32_t ssrc;        /**< Local RTP SSRC assigned to the session stream. */
    ov_sdp_session *desc; /**< Generated local SDP session description. */
    ov_socket_data proxy; /**< Internal proxy socket address allocated for the session. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_vocs_session_data;

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Free owned fields of self and return a zeroed ov_ice_proxy_vocs_session_data. */
ov_ice_proxy_vocs_session_data
ov_ice_proxy_vocs_session_data_clear(ov_ice_proxy_vocs_session_data *self);

/*---------------------------------------------------------------------------*/

/** Serialize the SDP description field of data into an ov_value object. */
ov_value *ov_ice_proxy_vocs_session_data_description_to_value(
    const ov_ice_proxy_vocs_session_data *data);

/*---------------------------------------------------------------------------*/

/** Serialize a complete ov_ice_proxy_vocs_session_data structure into an ov_value object. */
ov_value *ov_ice_proxy_vocs_session_data_to_value(
    const ov_ice_proxy_vocs_session_data *data);

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_vocs_session_data_h */
