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
*//**
        @file           ov_socket_async.h
        @author         Spacecomms GmbH

        @date           2026-12-11

        @ingroup        ov_socket

        @brief          Non-blocking asynchronous DNS resolution and socket
                        connect helper backed by ov_thread_loop.

        ------------------------------------------------------------------------
*/
#ifndef ov_socket_async_h
#define ov_socket_async_h

#include "ov_event_loop.h"
#include "ov_socket.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Opaque handle for asynchronous DNS resolution and connect operations. */
typedef struct ov_socket_async ov_socket_async;

/**
 * Callback invoked on the event-loop thread when ov_socket_async_resolve()
 * completes.
 *
 * @param userdata  caller-provided context pointer
 * @param ok        true if resolution succeeded, false on error
 * @param addr      resolved sockaddr_storage (valid when ok is true)
 * @param addrlen   length of *addr (valid when ok is true)
 * @param ip        normalized canonical IP string (valid when ok is true)
 * @param port      resolved port in host byte order
 * @param err       getaddrinfo / errno status on failure
 */
typedef void (*ov_socket_async_resolve_cb)(void *userdata, bool ok,
                                           const struct sockaddr_storage *addr,
                                           socklen_t addrlen, const char *ip,
                                           uint16_t port, ov_socket_error err);

/**
 * Callback invoked on the event-loop thread when ov_socket_async_connect()
 * completes.
 *
 * Ownership of socket (when >= 0) transfers to the callback.
 *
 * @param userdata  caller-provided context pointer
 * @param socket    connected non-blocking socket fd, or -1 on error
 * @param err       getaddrinfo / errno status on failure
 */
typedef void (*ov_socket_async_connect_cb)(void *userdata, int socket,
                                           ov_socket_error err);

/**
 * Optional cleanup callback invoked if an in-flight request is discarded
 * without firing its completion callback (e.g. during ov_socket_async_free()).
 * MAY be called in a worker thread, see ov_socket_async_free().
 *
 * @param userdata  caller-provided context pointer
 */
typedef void (*ov_socket_async_cancel_cb)(void *userdata);

/**
 * Create an asynchronous socket resolver/connector attached to an event loop.
 *
 * @param loop         event loop on which completion callbacks will execute
 * @param max_pending  maximum number of concurrent queued/in-flight requests
 *                     (0 selects default 256)
 * @param num_threads  worker thread count (0 selects default 2)
 * @returns            new handle, or NULL on error
 */
ov_socket_async *ov_socket_async_create(ov_event_loop *loop, size_t max_pending,
                                        size_t num_threads);

/**
 * Stop worker threads, discard pending requests (invoking on_cancel and closing
 * any undelivered sockets), and free the handle.
 *
 * MAY be called within a completion callback of the handle (the request of
 * the callback is done and not counted as pending any more when its callback
 * is called). MUST be called in the thread of the event loop, and MUST NOT be
 * called within an on_cancel callback.
 *
 * BLOCKS until the worker threads ended: a worker which is resolving a name
 * cannot be interrupted, so this call (and the event loop it is called in)
 * waits for as long as the resolver of the system takes to answer or to give
 * up (seconds, with an unreachable DNS server its whole timeout). A connect
 * is given up within 200 ms.
 *
 * on_cancel of a discarded request MAY be called in a worker thread. This
 * includes a request which was finished by its worker, but could not be
 * handed over to the event loop (handle being freed, queue to the loop
 * full): its completion callback is NOT called, on_cancel is, in the worker
 * thread, and a connected socket is closed. on_cancel MUST be safe to be
 * called in another thread than the one of the event loop.
 *
 * @param self  handle to free (NULL safe)
 * @returns     NULL on success, or self on failure
 */
ov_socket_async *ov_socket_async_free(ov_socket_async *self);

/**
 * Return the current number of pending (queued or in-flight) requests.
 *
 * @param self  async socket handle
 * @returns     number of pending requests, or 0 if self is NULL
 */
size_t ov_socket_async_pending(const ov_socket_async *self);

/**
 * Resolve host asynchronously on a worker thread and deliver the result on
 * the event-loop thread.
 *
 * @param self              async socket handle
 * @param host              hostname or IP literal to resolve
 * @param port              port in host byte order
 * @param transport         transport protocol (TCP, TLS, UDP, DTLS)
 * @param preferred_family  AF_INET, AF_INET6, or AF_UNSPEC
 * @param userdata          opaque context passed to callback / on_cancel
 * @param callback          completion callback (required)
 * @param on_cancel         optional cleanup callback invoked if cancelled
 * @returns                 true if queued, false on invalid input or queue full
 */
bool ov_socket_async_resolve(ov_socket_async *self, const char *host,
                             uint16_t port, ov_socket_transport transport,
                             int preferred_family, void *userdata,
                             ov_socket_async_resolve_cb callback,
                             ov_socket_async_cancel_cb on_cancel);

/**
 * Resolve and connect a non-blocking client socket asynchronously on a worker
 * thread with a per-address connect timeout, delivering the connected socket
 * fd (or -1) on the event-loop thread.
 *
 * @param self          async socket handle
 * @param config        target socket configuration
 * @param timeout_msec  per-address connect timeout in ms (0 uses default 5000)
 * @param userdata      opaque context passed to callback / on_cancel
 * @param callback      completion callback (required)
 * @param on_cancel     optional cleanup callback invoked if cancelled
 * @returns             true if queued, false on invalid input or queue full
 */
bool ov_socket_async_connect(ov_socket_async *self,
                             ov_socket_configuration config,
                             uint32_t timeout_msec, void *userdata,
                             ov_socket_async_connect_cb callback,
                             ov_socket_async_cancel_cb on_cancel);

#endif /* ov_socket_async_h */
