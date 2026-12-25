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
        @file           ov_event_loop_linux.h
        @author         Michael Beer

        @date           2019-09-04

        @ingroup        ov_event_loop

        @see            ov_event_loop

        Provides a linux - specific implementation of the ov_event_loop.
        Facilitating native features of the linux kernel it ought to
        be less resource-hungry and more performant.

        However, at least memory wise, the default implementation is not far
        off, with the code being about 150% of the default implementation.

        Considerable effort had to be spent to render this loop conformant
        to the specification of an ov_event_loop.

        It could have been substancially better be implemented if these
        requirements where somewhat relieved (e.g. having the loop close
        all open sockets automatically on exit, forcing an expensive
        book - keeping portion ...).

        As it is, it stands to reason whether the adaptions actually really pay
        off.

        Thread-safe for callback/timer registration, unregistration, and stop()
        from non-loop threads (dispatch remains single-threaded).

        ------------------------------------------------------------------------
*/
#if defined __linux__

#ifndef ov_event_loop_linux_h
#define ov_event_loop_linux_h

#include <ov_net/ov_event_loop.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

ov_event_loop *ov_event_loop_linux(ov_event_loop_config config);

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_event_loop_linux_h */

#endif /* linux */
