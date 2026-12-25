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
        @file           ov_ice_proxy_vocs_stream_forward.h
        @author         Markus Toepfer

        @date           2024-05-08


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_vocs_stream_forward_h
#define ov_ice_proxy_vocs_stream_forward_h

#include <ov_base/ov_config_keys.h>
#include <ov_value/ov_value.h>
#include <ov_net/ov_socket.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Stream forwarding target describing stream ID, SSRC, and destination socket. */
typedef struct {

    uint16_t id;                    /**< Media stream identifier within the session. */
    uint32_t ssrc;                  /**< RTP SSRC for the forwarded stream. */
    ov_socket_configuration socket; /**< Destination socket configuration for forwarded packets. */

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_ice_proxy_vocs_stream_forward_data;

/*----------------------------------------------------------------------------*/

/**
    Create the forward data from some resmgr response.

    e.g.
    {
        "response": {
            "media": {
                "port": 38737,
                "host": "10.61.11.225",
                "type": "UDP"
            },
            "msid": 32000
        }
    }

    This function will set the id to 1 on success.
*/
ov_ice_proxy_vocs_stream_forward_data
ov_ice_proxy_vocs_stream_forward_data_from_resmgr_response(
    const ov_value *response);

/*----------------------------------------------------------------------------*/

/** Parse ov_ice_proxy_vocs_stream_forward_data from an ov_value object. */
ov_ice_proxy_vocs_stream_forward_data
ov_ice_proxy_vocs_stream_forward_data_from_value(const ov_value *input);

/*----------------------------------------------------------------------------*/

/** Serialize ov_ice_proxy_vocs_stream_forward_data to an ov_value object. */
ov_value *ov_ice_proxy_vocs_stream_forward_data_to_value(
    ov_ice_proxy_vocs_stream_forward_data data);

/*----------------------------------------------------------------------------*/

/** Return true if data contains a valid stream ID, SSRC, and socket configuration. */
bool ov_ice_proxy_vocs_stream_forward_data_check_valid(
    const ov_ice_proxy_vocs_stream_forward_data *data);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_vocs_stream_forward_h */
