/***
        ------------------------------------------------------------------------

        Copyright (c) 2024 German Aerospace Center DLR e.V. (GSOC)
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
        @file           ov_ice_base_internal.h
        @author         Markus

        @date           2024-09-18

        Private internal declarations shared across the ov_ice_base
        implementation modules (ov_ice_base_core.c, ov_ice_base_stun.c,
        ov_ice_base_turn.c). Not installed publicly.

        ------------------------------------------------------------------------
*/
#ifndef ov_ice_base_internal_h
#define ov_ice_base_internal_h

#include "../include/ov_ice_base.h"

#include "../include/ov_stun_attributes_rfc5245.h" // RFC ICE
#include "../include/ov_stun_attributes_rfc5389.h" // RFC STUN
#include "../include/ov_stun_attributes_rfc8489.h"
#include "../include/ov_stun_attributes_rfc8656.h"
#include "../include/ov_stun_binding.h"
#include "../include/ov_stun_frame.h"
#include "../include/ov_stun_ice_auth.h"
#include "../include/ov_stun_nonce.h"
#include "../include/ov_stun_realm.h"
#include "../include/ov_turn_allocate.h"
#include "../include/ov_turn_attr_data.h"
#include "../include/ov_turn_attr_lifetime.h"
#include "../include/ov_turn_attr_xor_peer_address.h"
#include "../include/ov_turn_attr_xor_relayed_address.h"
#include "../include/ov_turn_channel_bind.h"
#include "../include/ov_turn_create_permission.h"
#include "../include/ov_turn_data.h"
#include "../include/ov_turn_refresh.h"
#include "../include/ov_turn_send.h"

#include <limits.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <ov_base/ov_dump.h>
#include <ov_base/ov_linked_list.h>
#include <ov_base/ov_random.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility push(hidden)
#endif

/*----------------------------------------------------------------------------*/

#define IMPL_STUN_ATTR_FRAMES 50

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_ice_base_core.c                              */
/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_pair_on_path(const ov_ice_base *base,
                                const ov_ice_pair *pair);
bool ov_ice_base_i_sender_is_server(const ov_ice_candidate *candidate,
                                    const ov_socket_data *remote);
bool ov_ice_base_i_response_is_for_base(const ov_ice_base *base, void *data,
                                        const ov_socket_data *remote);
ssize_t ov_ice_base_i_send_to_server(ov_ice_base *base,
                                     const ov_ice_candidate *candidate,
                                     const uint8_t *buffer, size_t size);
ssize_t ov_ice_base_i_send(ov_ice_base *base, const ov_socket_data *remote,
                           const uint8_t *buffer, size_t size);
bool ov_ice_base_i_io_dispatch(ov_ice_base *base, uint8_t *buffer, size_t bytes,
                               const ov_socket_data *remote);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_ice_base_stun.c                              */
/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_stun_process(ov_ice_base *base,
                                const ov_socket_data *remote,
                                const uint8_t *buffer, size_t length,
                                uint8_t *attr[], size_t attr_size);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_ice_base_turn.c                              */
/*----------------------------------------------------------------------------*/

bool ov_ice_base_i_turn_process_allocate(ov_ice_base *base,
                                         const ov_socket_data *remote,
                                         const uint8_t *buffer, size_t length,
                                         uint8_t *attr[], size_t attr_size);
bool ov_ice_base_i_turn_process_refresh(ov_ice_base *base,
                                        const ov_socket_data *remote,
                                        const uint8_t *buffer, size_t length,
                                        uint8_t *attr[], size_t attr_size);
bool ov_ice_base_i_turn_process_data(ov_ice_base *base,
                                     const ov_socket_data *remote,
                                     const uint8_t *buffer, size_t length,
                                     uint8_t *attr[], size_t attr_size);
bool ov_ice_base_i_turn_process_create_permission(
    ov_ice_base *base, const ov_socket_data *remote, const uint8_t *buffer,
    size_t length, uint8_t *attr[], size_t attr_size);
void ov_ice_base_i_turn_deallocate(ov_ice_base *base);
bool ov_ice_base_i_turn_allocate_resend(ov_ice_base *base,
                                        ov_ice_candidate *candidate);

/*----------------------------------------------------------------------------*/
/* Internal cross-module API: ov_ice_gather.c                                 */
/*----------------------------------------------------------------------------*/

bool ov_ice_gather_i_request_sent(ov_ice_candidate *candidate);


#if defined(__GNUC__) || defined(__clang__)
#pragma GCC visibility pop
#endif

#endif /* ov_ice_base_internal_h */
