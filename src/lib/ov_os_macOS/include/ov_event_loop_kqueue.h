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
        @file           ov_event_loop_kqueue.h
        @author         Markus Toepfer

        @date           2026-12-10

        @ingroup        ov_event_loop

        @see            ov_event_loop

        Provides a kqueue-based implementation of ov_event_loop for macOS / BSD.

        Thread-safety:
        - callback.set, callback.unset, timer.set, timer.unset, is_running,
          and stop() are thread-safe from non-loop threads.
        - stop() is async-signal-safe and lock-free.
        - Unregistering a socket or timer from another thread waits until any
          currently executing callback for that socket/timer completes.
        - run() dispatch is single-threaded (concurrent or nested run() calls
          are rejected); free() must only be called when the loop is stopped
          and no other thread is accessing it.

        ------------------------------------------------------------------------
*/
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) ||      \
    defined(__NetBSD__)

#ifndef ov_event_loop_kqueue_h
#define ov_event_loop_kqueue_h

#include <ov_net/ov_event_loop.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * Create a kqueue-based event loop.
 *
 * Uses native EVFILT_READ / EVFILT_WRITE filters for socket I/O, EVFILT_USER
 * for zero-FD cross-thread and signal-safe wakeups, and an indexed min-heap
 * for O(log N) timer management with nanosecond kevent() timeouts.
 *
 * Thread-safe for callback/timer registration, unregistration, and stop()
 * from non-loop threads (dispatch remains single-threaded).
 *
 * @param config    maximum socket and timer capacity configuration
 * @return          newly allocated ov_event_loop or NULL on error
 */
ov_event_loop *ov_event_loop_kqueue(ov_event_loop_config config);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_event_loop_kqueue_h */

#endif /* kqueue platforms */
