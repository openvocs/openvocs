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
        @file           ov_ice_proxy_multiplexing.h
        @author         Markus Toepfer

        @date           2024-07-26
        
        Implementation of a multiplexing ICE proxy. This proxy multiplexes 
        connections over one port. 
        

        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_multiplexing_h
#define ov_ice_proxy_multiplexing_h

#include "ov_ice_proxy_generic.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/**
 * Sessions a multiplexing proxy holds at once. Each session holds a timer
 * and the state of its streams: further sessions are refused (create
 * session fails) until one is dropped, which bounds the state a flood of
 * offers may make. Each proxy (process) has its own.
 */
#define OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX 4096

/** Smallest time between consent checks config.timeouts.stun.keepalive_usecs
 *  is taken as. */
#define OV_ICE_PROXY_MULTIPLEXING_KEEPALIVE_MIN_USECS 500000

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/**
 * Create a single-port multiplexing ICE proxy implementing the
 * ov_ice_proxy_generic interface.
 *
 * At most OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX sessions at once.
 *
 * config.timeouts.stun.keepalive_usecs (0: default) is the mean time between
 * two consent checks (RFC 7675) of a selected pair, which keep the bindings
 * of NATs open as well: randomized by +-20 %, within
 * OV_ICE_PROXY_MULTIPLEXING_KEEPALIVE_MIN_USECS and a third of the time
 * consent is lost without answer (30 s). Default is a check every 4 to 6 s.
 *
 * config.config.limits.deny_private_candidates is false by default (a LAN
 * deployment has private addresses only): remote candidates of loopback,
 * private, link-local addresses are taken then, and a warning is logged at
 * creation. Set it true for a proxy facing the internet.
 */
ov_ice_proxy_generic *
ov_ice_proxy_multiplexing_create(ov_ice_proxy_generic_config config);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_multiplexing_h */
