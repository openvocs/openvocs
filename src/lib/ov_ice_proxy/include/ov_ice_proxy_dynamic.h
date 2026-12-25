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
        @file           ov_ice_proxy_dynamic.h
        @author         Markus Toepfer

        @date           2024-07-29

        Implementation of a dynamic ICE proxy using dynamic ports and external 
        ICE gathering. 

        ------------------------------------------------------------------------
*/
#ifndef ov_ice_proxy_dynamic_h
#define ov_ice_proxy_dynamic_h

#include "ov_ice_proxy_generic.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

/** Create a dynamic-port ICE proxy implementing the ov_ice_proxy_generic interface. */
ov_ice_proxy_generic *
ov_ice_proxy_dynamic_create(ov_ice_proxy_generic_config config);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_proxy_dynamic_h */
