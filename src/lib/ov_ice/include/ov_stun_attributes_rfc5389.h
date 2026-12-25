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
        @file           ov_stun_attributes_rfc5389.h
        @author         Markus Toepfer

        @date           2018-10-23

        @ingroup        ov_stun

        @brief          Definition of header including all attributes of 
                        RFC 5389


        ------------------------------------------------------------------------
*/
#ifndef ov_stun_attributes_rfc5389_h
#define ov_stun_attributes_rfc5389_h

#include "ov_stun_fingerprint.h"
#include "ov_stun_message_integrity.h"

#include "ov_stun_error_code.h"
#include "ov_stun_unknown_attributes.h"

#include "ov_stun_alternate_server.h"
#include "ov_stun_mapped_address.h"
#include "ov_stun_xor_mapped_address.h"

#include "ov_stun_nonce.h"
#include "ov_stun_realm.h"
#include "ov_stun_username.h"

#include "ov_stun_software.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_stun_attributes_rfc5389_h */
