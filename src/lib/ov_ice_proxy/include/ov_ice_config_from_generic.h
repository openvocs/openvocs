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
        @file           ov_ice_config_from_generic.h
        @author         Markus

        @date           2024-09-11


        ------------------------------------------------------------------------
*/
#ifndef ov_ice_config_from_generic_h
#define ov_ice_config_from_generic_h

#include "ov_ice_proxy_generic.h"
#include <ov_ice/ov_ice.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif

/** Convert an ov_ice_proxy_generic_config into an ov_ice_config for the core ICE engine. */
ov_ice_config ov_ice_config_from_generic(ov_ice_proxy_generic_config c);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_core_config_from_generic_h */
