/***
        ------------------------------------------------------------------------

        Copyright (c) 2021 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_websocket_message.h
        @author         Markus Töpfer

        @date           2021-01-12

        Definition of websocket message configuration for ov_webserver_base.

        Websockets are supported in 2 modes. Frame by frame delivery, as well
        as message delivery. Control frames will alwayse be processed within
        ov_webserver_base.

        For frame by frame delivery use config.fragmented of the config,
        to receive any content frame in order of its arrival.

        For message based delivery, independent of fragmented or unfragmented
        frames, use config.callback of the config. This will callback with
        defragmented content data of the frames. So even if some message is
        deliveres over multiple frames, the callback will return with the
        whole message.

        NOTE to limit frames max_frames may be used to prevent memory blowups
        due to unclosed websockets frame chains, which are buffered within
        ov_io until the frame chain is completed.

        NOTE max_frames SHOULD be set to some reasonable value for the expected
        content.

        ------------------------------------------------------------------------
*/
#ifndef ov_websocket_message_h
#define ov_websocket_message_h

#include <limits.h>
#include <stdbool.h>

#include "ov_websocket_pointer.h"
#include <ov_base/ov_memory_pointer.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*----------------------------------------------------------------------------*/

/**
 * Configuration and callbacks for WebSocket message handling on a URI.
 */
typedef struct {

    char uri[PATH_MAX]; /**< Target WebSocket endpoint URI path. */

    void *userdata; /**< Opaque user pointer passed to all callbacks. */

    /** Maximum number of frames buffered in defragmented delivery mode. */
    uint32_t max_frames;

    /**
     * Callback delivering completed (defragmented) WebSocket message content,
     * independent of frame fragmentation.
     */
    bool (*callback)(void *userdata, int socket, const ov_memory_pointer domain,
                     const char *uri, ov_memory_pointer content, bool text);

    /** Callback delivering each non-control WebSocket frame as received. */
    bool (*fragmented)(void *userdata, int socket,
                       const ov_memory_pointer domain, const char *uri,
                       ov_websocket_frame *frame);

    /** Callback invoked when the WebSocket connection socket is closed. */
    void (*close)(void *userdata, int socket);

    /** For later versions, MUST be 0. */
    uint64_t reserved[8];
} ov_websocket_message_config;

/*----------------------------------------------------------------------------*/

/**
    Create some websocket upgrade message

    @param host     host to set (e.g. domain)
    @param uri      uri to use
    @param sec_key  sec_key to use

    @return upgrade message or null on error
*/
ov_http_message *ov_websocket_upgrade_request(const char *host, const char *uri,
                                              ov_memory_pointer sec_key);

/*----------------------------------------------------------------------------*/

/**
 * Validate whether msg is a valid HTTP 101 WebSocket upgrade response matching sec_key.
 */
bool ov_websocket_is_upgrade_response(const ov_http_message *msg,
                                      ov_memory_pointer sec_key);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_websocket_message_h */
