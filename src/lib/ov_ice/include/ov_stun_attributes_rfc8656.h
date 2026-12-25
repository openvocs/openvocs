/***
        ------------------------------------------------------------------------

        Copyright (c) 2022 German Aerospace Center DLR e.V. (GSOC)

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
        @file           ov_stun_attributes_rfc8656.h
        @author         Markus Töpfer

        @date           2022-01-29


        ------------------------------------------------------------------------
*/
#ifndef ov_stun_attributes_rfc8656_h
#define ov_stun_attributes_rfc8656_h

/*
 *      ------------------------------------------------------------------------
 *
 *      GENERIC FUNCTIONS
 *
 *      ------------------------------------------------------------------------
 */

#include "ov_stun_attributes_rfc8489.h"

/* NEW RFC 8656 */

#include "ov_turn_attr_additional_address_family.h"
#include "ov_turn_attr_address_error_code.h"
#include "ov_turn_attr_channel_number.h"
#include "ov_turn_attr_data.h"
#include "ov_turn_attr_dont_fragment.h"
#include "ov_turn_attr_even_port.h"
#include "ov_turn_attr_icmp.h"
#include "ov_turn_attr_lifetime.h"
#include "ov_turn_attr_requested_addr_family.h"
#include "ov_turn_attr_requested_transport.h"
#include "ov_turn_attr_reservation_token.h"
#include "ov_turn_attr_xor_peer_address.h"
#include "ov_turn_attr_xor_relayed_address.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(default)
#endif


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_stun_attributes_rfc8656_h */
