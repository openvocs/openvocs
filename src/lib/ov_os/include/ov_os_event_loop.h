/***
        ------------------------------------------------------------------------

        Copyright (c) 2018 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_os_event_loop.h
        @author         Michael Beer

        Returns an event loop that best suits the OV_ARCH architecture

        ------------------------------------------------------------------------
*/
#ifndef ov_os_event_loop_h
#define ov_os_event_loop_h

#include <ov_net/ov_event_loop.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * @return the event loop of this system: ov_event_loop_linux (epoll) on
 * Linux, ov_event_loop_kqueue (kqueue) on macOS, ov_event_loop_default (poll)
 * anywhere else.
 */
ov_event_loop *ov_os_event_loop(ov_event_loop_config config);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_os_event_loop_h */
